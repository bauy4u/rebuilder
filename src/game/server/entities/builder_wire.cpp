#include "builder_wire.h"

#include "builder_seat.h"
#include "builder_signal.h"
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

CBuilderWire::CBuilderWire(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB, int WireType) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, vec2(0.0f, 0.0f), 0),
	m_OwnerId(OwnerId),
	m_AnchorA(AnchorA),
	m_AnchorB(AnchorB),
	m_WireType(WireType),
	m_LaserId(Server()->SnapNewId()),
	m_SignalStrength(0)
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
	for(int Id : m_vSignalIds)
		Server()->SnapFreeId(Id);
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

	if(IsControlWire())
	{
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
	}

	if(IsSuiteGroupWire())
	{
		if(m_AnchorA.m_Type == ERopeAnchorType::WINCH && m_AnchorB.m_Type == ERopeAnchorType::WINCH)
		{
			CBuilderWinch *pA = m_AnchorA.m_pWinch;
			CBuilderWinch *pB = m_AnchorB.m_pWinch;
			if(!pA || !pB || pA->IsMarkedForDestroy() || pB->IsMarkedForDestroy())
				return false;
			CBuilderSeat *pSeatA = pController->GetDrivingSeatForWinch(pA);
			return pSeatA && pSeatA == pController->GetDrivingSeatForWinch(pB);
		}
		if(m_AnchorA.m_Type == ERopeAnchorType::THRUSTER && m_AnchorB.m_Type == ERopeAnchorType::THRUSTER)
		{
			CBuilderThruster *pA = m_AnchorA.m_pThruster;
			CBuilderThruster *pB = m_AnchorB.m_pThruster;
			if(!pA || !pB || pA->IsMarkedForDestroy() || pB->IsMarkedForDestroy())
				return false;
			CBuilderSeat *pSeatA = pController->GetDrivingSeatForThruster(pA);
			return pSeatA && pSeatA == pController->GetDrivingSeatForThruster(pB);
		}
	}

	if(IsSignalWire())
	{
		vec2 PosA;
		vec2 PosB;
		return GetAnchorPos(m_AnchorA, &PosA) && GetAnchorPos(m_AnchorB, &PosB);
	}

	return false;
}

void CBuilderWire::RemoveControlConnection()
{
	if(!IsControlWire())
		return;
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

void CBuilderWire::SetSignalStrength(int Strength)
{
	m_SignalStrength = std::clamp(Strength, 0, 100);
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

	if(IsSignalWire() && m_SignalStrength > 0)
	{
		const float Len = distance(PosA, PosB);
		if(Len > 1.0f)
		{
			const vec2 Dir = (PosB - PosA) / Len;
			const vec2 Perp = vec2(-Dir.y, Dir.x);
			const int FlakeCount = std::clamp((m_SignalStrength + 24) / 25, 1, 4);
			const int FlakesPerStep = 2;
			const int NeededIds = FlakeCount * FlakesPerStep;
			while((int)m_vSignalIds.size() < NeededIds)
				m_vSignalIds.push_back(Server()->SnapNewId());
			while((int)m_vSignalIds.size() > NeededIds)
			{
				Server()->SnapFreeId(m_vSignalIds.back());
				m_vSignalIds.pop_back();
			}
			const float Travel = fmodf(Server()->Tick() * 0.08f, 1.0f);
			for(int i = 0; i < FlakeCount; i++)
			{
				const float t = fmodf(Travel + i / (float)FlakeCount, 1.0f);
				const vec2 Center = PosA + Dir * (Len * t);
				for(int j = 0; j < FlakesPerStep; j++)
				{
					const float Side = j == 0 ? -1.0f : 1.0f;
					const vec2 Pos = Center + Perp * (Side * 3.0f);
					GameServer()->SnapLaserObject(
						CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
						m_vSignalIds[i * FlakesPerStep + j],
						Pos,
						Pos + vec2(1.0f, 0.0f),
						Server()->Tick(),
						-1,
						LASERTYPE_FREEZE,
						0,
						0xBFE9FF);
				}
			}
		}
	}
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

bool CBuilderWire::ConnectsWinches(CBuilderWinch *pA, CBuilderWinch *pB) const
{
	if(!IsSuiteGroupWire() || !pA || !pB)
		return false;
	return (m_AnchorA.m_Type == ERopeAnchorType::WINCH && m_AnchorB.m_Type == ERopeAnchorType::WINCH) &&
		((m_AnchorA.m_pWinch == pA && m_AnchorB.m_pWinch == pB) || (m_AnchorA.m_pWinch == pB && m_AnchorB.m_pWinch == pA));
}

bool CBuilderWire::ConnectsThrusters(CBuilderThruster *pA, CBuilderThruster *pB) const
{
	if(!IsSuiteGroupWire() || !pA || !pB)
		return false;
	return (m_AnchorA.m_Type == ERopeAnchorType::THRUSTER && m_AnchorB.m_Type == ERopeAnchorType::THRUSTER) &&
		((m_AnchorA.m_pThruster == pA && m_AnchorB.m_pThruster == pB) || (m_AnchorA.m_pThruster == pB && m_AnchorB.m_pThruster == pA));
}
