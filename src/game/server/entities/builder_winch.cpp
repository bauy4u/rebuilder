#include "builder_winch.h"

#include "builder_rope.h"
#include "physical_block.h"

#include <algorithm>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

CBuilderWinch::CBuilderWinch(CGameWorld *pGameWorld, vec2 Pos, int OwnerId) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, 20.0f),
	m_OwnerId(OwnerId),
	m_pAttachedBlock(nullptr),
	m_pRope(nullptr),
	m_LocalPos(0.0f, 0.0f)
{
	GameWorld()->InsertEntity(this);
}

CBuilderWinch::~CBuilderWinch()
{
	if(m_pRope && !m_pRope->IsMarkedForDestroy())
		m_pRope->OnWinchDestroyed(this);
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderWinch::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

vec2 CBuilderWinch::GetAttachPos() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
		return m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
	return m_Pos;
}

void CBuilderWinch::AttachToPhysicalBlock(CPhysicalBlock *pBlock)
{
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(GetAttachPos());
}

bool CBuilderWinch::CanBindRope() const
{
	return !m_pRope || m_pRope->IsMarkedForDestroy();
}

void CBuilderWinch::BindRope(CBuilderRope *pRope)
{
	if(CanBindRope())
		m_pRope = pRope;
}

void CBuilderWinch::UnbindRope(CBuilderRope *pRope)
{
	if(m_pRope == pRope)
		m_pRope = nullptr;
}

CBuilderRope *CBuilderWinch::GetRope() const
{
	if(!m_pRope || m_pRope->IsMarkedForDestroy())
		return nullptr;
	return m_pRope;
}

bool CBuilderWinch::HasUsableRope() const
{
	return GetRope() != nullptr;
}

bool CBuilderWinch::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
{
	const vec2 Pos = GetAttachPos();
	const vec2 Delta = To - From;
	const float LenSq = length_squared(Delta);
	float t = 0.0f;
	if(LenSq > 0.0001f)
		t = std::clamp(dot(Pos - From, Delta) / LenSq, 0.0f, 1.0f);
	const vec2 Closest = From + Delta * t;
	if(distance(Pos, Closest) > 24.0f)
		return false;
	if(pOutHit)
		*pOutHit = Pos;
	return true;
}

void CBuilderWinch::Tick()
{
	if(m_pAttachedBlock && m_pAttachedBlock->IsMarkedForDestroy())
		m_pAttachedBlock = nullptr;
	if(m_pAttachedBlock)
		m_Pos = GetAttachPos();
	if(m_pRope && m_pRope->IsMarkedForDestroy())
		m_pRope = nullptr;
}

void CBuilderWinch::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient))
		return;
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;

	EnsureLaserIds(8);
	const vec2 Pos = GetAttachPos();
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = HasUsableRope() ? 0x66CCFF : 0xD0D0D0;
	const float R = 18.0f;
	for(int i = 0; i < 6; i++)
	{
		const vec2 A = Pos + direction(i * 2.0f * pi / 6.0f) * R;
		const vec2 B = Pos + direction(((i + 1) % 6) * 2.0f * pi / 6.0f) * R;
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[i], A, B, Server()->Tick(), -1, LASERTYPE_DOOR, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[6], Pos + vec2(-10.0f, 0.0f), Pos + vec2(10.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[7], Pos + vec2(0.0f, -10.0f), Pos + vec2(0.0f, 10.0f), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
}
