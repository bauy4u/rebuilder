#include "builder_wire.h"

#include "builder_seat.h"
#include "builder_thruster.h"
#include "builder_winch.h"

#include <algorithm>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

static float WireDistancePointSegment(vec2 Point, vec2 From, vec2 To, vec2 *pClosest = nullptr)
{
	const vec2 Delta = To - From;
	const float LenSq = length_squared(Delta);
	float t = 0.0f;
	if(LenSq > 0.0001f)
		t = std::clamp(dot(Point - From, Delta) / LenSq, 0.0f, 1.0f);
	const vec2 Closest = From + Delta * t;
	if(pClosest)
		*pClosest = Closest;
	return distance(Point, Closest);
}

CBuilderWire::CBuilderWire(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, vec2(0.0f, 0.0f), 0),
	m_OwnerId(OwnerId),
	m_AnchorA(AnchorA),
	m_AnchorB(AnchorB),
	m_LaserId(Server()->SnapNewId())
{
	vec2 PosA;
	vec2 PosB;
	if(GetAnchorPos(m_AnchorA, &PosA) && GetAnchorPos(m_AnchorB, &PosB))
		m_Pos = (PosA + PosB) * 0.5f;
	GameWorld()->InsertEntity(this);
}

CBuilderWire::~CBuilderWire()
{
	RemoveControlConnection();
	Server()->SnapFreeId(m_LaserId);
}

bool CBuilderWire::GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos)
{
	return CBuilderRope::GetAnchorWorldPos(Anchor, pOutPos);
}

bool CBuilderWire::IsConnectionAlive()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return true;

	CBuilderSeat *pSeat = nullptr;
	if(m_AnchorA.m_Type == ERopeAnchorType::DRIVING_SEAT)
		pSeat = m_AnchorA.m_pSeat;
	else if(m_AnchorB.m_Type == ERopeAnchorType::DRIVING_SEAT)
		pSeat = m_AnchorB.m_pSeat;
	if(!pSeat || pSeat->IsMarkedForDestroy())
		return false;

	CBuilderWinch *pWinch = m_AnchorA.m_Type == ERopeAnchorType::WINCH ? m_AnchorA.m_pWinch : m_AnchorB.m_pWinch;
	if(pWinch)
		return !pWinch->IsMarkedForDestroy() && pController->GetDrivingSeatForWinch(pWinch) == pSeat;

	CBuilderThruster *pThruster = m_AnchorA.m_Type == ERopeAnchorType::THRUSTER ? m_AnchorA.m_pThruster : m_AnchorB.m_pThruster;
	if(pThruster)
		return !pThruster->IsMarkedForDestroy() && pController->GetDrivingSeatForThruster(pThruster) == pSeat;

	return false;
}

void CBuilderWire::RemoveControlConnection()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return;

	CBuilderWinch *pWinch = m_AnchorA.m_Type == ERopeAnchorType::WINCH ? m_AnchorA.m_pWinch : m_AnchorB.m_pWinch;
	if(pWinch)
		pController->RemoveWinchSeatConnection(pWinch);

	CBuilderThruster *pThruster = m_AnchorA.m_Type == ERopeAnchorType::THRUSTER ? m_AnchorA.m_pThruster : m_AnchorB.m_pThruster;
	if(pThruster)
		pController->RemoveThrusterSeatConnection(pThruster);
}

void CBuilderWire::Tick()
{
	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB) || !IsConnectionAlive())
	{
		Reset();
		return;
	}
	m_Pos = (PosA + PosB) * 0.5f;
}

void CBuilderWire::Snap(int SnappingClient)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->ShouldShowBuilderWire(SnappingClient, m_OwnerId))
		return;

	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB))
		return;
	if(NetworkClippedLine(SnappingClient, PosA, PosB))
		return;

	const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserId,
		PosA,
		PosB,
		Server()->Tick(),
		-1,
		LASERTYPE_FREEZE,
		0,
		0);
}

bool CBuilderWire::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit)
{
	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB))
		return false;

	vec2 Closest;
	const float Dist = WireDistancePointSegment((From + To) * 0.5f, PosA, PosB, &Closest);
	if(Dist > 24.0f)
		return false;
	if(pOutHit)
		*pOutHit = Closest;
	return true;
}
