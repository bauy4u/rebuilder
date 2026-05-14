#include "builder_winch.h"

#include "builder_rope.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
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

vec2 CBuilderWinch::FindMountDirection()
{
	const vec2 Pos = GetAttachPos();
	const int Gx = (int)floor(Pos.x / 32.0f);
	const int Gy = (int)floor(Pos.y / 32.0f);
	const vec2 aDirs[] = {
		vec2(0.0f, 1.0f),
		vec2(1.0f, 0.0f),
		vec2(0.0f, -1.0f),
		vec2(-1.0f, 0.0f),
	};
	const int aDx[] = {0, 1, 0, -1};
	const int aDy[] = {1, 0, -1, 0};

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	for(int i = 0; i < 4; i++)
	{
		if(pController && pController->GetBlockAtGrid(Gx + aDx[i], Gy + aDy[i]))
			return aDirs[i];
		if(GameServer()->Collision()->TestBox(Pos + aDirs[i] * 32.0f, vec2(28.0f, 28.0f)))
			return aDirs[i];
	}
	return vec2(0.0f, 1.0f);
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

	EnsureLaserIds(2);
	const vec2 Pos = GetAttachPos();
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = HasUsableRope() ? 0x66CCFF : 0xD0D0D0;
	const vec2 MountDir = FindMountDirection();
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], Pos, Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], Pos, Pos + MountDir * 16.0f, Server()->Tick(), -1, LASERTYPE_DOOR, 0, Color);
}
