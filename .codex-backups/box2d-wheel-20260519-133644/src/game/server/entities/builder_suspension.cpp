#include "builder_suspension.h"

#include "builder_block.h"
#include "builder_seat.h"
#include "builder_thruster.h"
#include "builder_wheel.h"
#include "builder_winch.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

static vec2 NormalizeOrDown(vec2 Dir)
{
	if(length_squared(Dir) <= 0.0001f)
		return vec2(0.0f, 1.0f);
	return normalize(Dir);
}

CBuilderSuspension::CBuilderSuspension(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(30.0f, 30.0f)),
	m_pAttachedBlock(nullptr),
	m_LocalPos(0.0f, 0.0f),
	m_OutDir(0.0f, 1.0f),
	m_LocalOutDir(0.0f, 1.0f)
{
	m_ProximityRadius = 22.0f;
	SetShowToAllClients(false);
	SetPreviewColor(0xB7E6FF);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderSuspension::~CBuilderSuspension()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		pController->OnBuilderSuspensionDestroyed(this);
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderSuspension::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

vec2 CBuilderSuspension::GetAttachPos() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
		return m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
	return m_Pos;
}

vec2 CBuilderSuspension::GetOutDir() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
	{
		const vec2 Base = m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
		const vec2 Tip = m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos + m_LocalOutDir);
		const vec2 Dir = Tip - Base;
		if(length_squared(Dir) > 0.0001f)
			return normalize(Dir);
	}
	return m_OutDir;
}

vec2 CBuilderSuspension::GetWorldPoint(float Along, float Side) const
{
	const vec2 Dir = GetOutDir();
	const vec2 Perp = vec2(-Dir.y, Dir.x);
	return GetAttachPos() + Dir * Along + Perp * Side;
}

void CBuilderSuspension::AttachToPhysicalBlock(CPhysicalBlock *pBlock)
{
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	const vec2 AttachPos = GetAttachPos();
	const vec2 Dir = GetOutDir();
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(AttachPos);
	m_LocalOutDir = pBlock->WorldToLocalAnchor(AttachPos + Dir) - m_LocalPos;
	m_Pos = AttachPos;
}

CPhysicalBlock *CBuilderSuspension::GetAttachedPhysicalBlock() const
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pAttachedBlock;
}

bool CBuilderSuspension::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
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

bool CBuilderSuspension::FindMountDirection(vec2 GridPos, vec2 *pOutDir)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return false;

	std::vector<CBuilderBlock *> vpAdjacentBlocks;
	vec2 FirstOutDir(0.0f, 1.0f);
	const int Gx = (int)floor(GridPos.x / 32.0f);
	const int Gy = (int)floor(GridPos.y / 32.0f);
	const int aDx[] = {0, 1, 0, -1};
	const int aDy[] = {-1, 0, 1, 0};
	for(int i = 0; i < 4; i++)
	{
		CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx + aDx[i], Gy + aDy[i]);
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
			continue;
		if((pBlock->GetBlockType() == 0 || pBlock->GetBlockType() == 2) && pController->IsBlockVisibleTo(pBlock->GetOwnerId(), m_OwnerId))
		{
			if(vpAdjacentBlocks.empty())
				FirstOutDir = vec2(-(float)aDx[i], -(float)aDy[i]);
			vpAdjacentBlocks.push_back(pBlock);
		}
	}
	if(vpAdjacentBlocks.empty())
		return false;

	std::set<CBuilderBlock *> Group = pController->FindConnectedGroup(vpAdjacentBlocks[0]);
	for(CBuilderBlock *pBlock : vpAdjacentBlocks)
	{
		if(Group.find(pBlock) == Group.end())
			return false;
	}

	if(pOutDir)
		*pOutDir = NormalizeOrDown(FirstOutDir);
	return true;
}

void CBuilderSuspension::Tick()
{
	if(m_State == STATE_PREVIEW)
	{
		if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		{
			if(pController->ShouldSuppressPreviewPlacement(m_OwnerId))
				return;
		}
		CPreviewableEntity::Tick();
		return;
	}

	if(m_pAttachedBlock && m_pAttachedBlock->IsMarkedForDestroy())
		m_pAttachedBlock = nullptr;
	if(m_pAttachedBlock)
	{
		m_Pos = GetAttachPos();
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		const float Strength = pController && pController->IsSuspensionConnectedToWheel(this) ? 1.12f : 1.0f;
		m_pAttachedBlock->ApplySuspensionSupport(m_LocalPos, m_LocalOutDir, Strength);
	}
}

void CBuilderSuspension::DrawSuspension(int SnappingClient, bool Preview)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	const bool WheelConnected = !Preview && pController && pController->IsSuspensionConnectedToWheel(this);
	EnsureLaserIds(WheelConnected ? 8 : 7);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (IsAttachedToPhysicalBlock() ? 0xB7E6FF : 0x808080);

	vec2 Points[7];
	Points[0] = GetWorldPoint(-13.0f, 0.0f);
	Points[1] = GetWorldPoint(-7.0f, -8.0f);
	Points[2] = GetWorldPoint(-2.0f, 8.0f);
	Points[3] = GetWorldPoint(3.0f, -8.0f);
	Points[4] = GetWorldPoint(8.0f, 8.0f);
	Points[5] = GetWorldPoint(13.0f, -8.0f);
	Points[6] = GetWorldPoint(17.0f, 0.0f);
	for(int i = 0; i < 6; i++)
	{
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[i], Points[i], Points[i + 1],
			Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[6], GetAttachPos(), GetAttachPos() + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	if(WheelConnected)
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[7], GetWorldPoint(0.0f, -14.0f), GetWorldPoint(0.0f, -13.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, 0xA6E36A);
}

void CBuilderSuspension::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient))
		return;
	if(m_State == STATE_PREVIEW)
	{
		if(SnappingClient != m_OwnerId)
			return;
		if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		{
			if(pController->ShouldSuppressPreviewPlacement(m_OwnerId))
				return;
		}
		DrawSuspension(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawSuspension(SnappingClient, false);
}

void CBuilderSuspension::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderSuspensionPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderSuspension::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos) || GameServer()->Collision()->TestBox(GridPos, vec2(24.0f, 24.0f)))
		return false;

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController || pController->GetBlockAtPos(GridPos))
		return false;
	vec2 OutDir;
	if(!FindMountDirection(GridPos, &OutDir))
		return false;
	m_OutDir = OutDir;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderSuspension *pSuspension = dynamic_cast<CBuilderSuspension *>(pEnt))
		{
			if(pSuspension != this && !pSuspension->IsMarkedForDestroy() && length_squared(pSuspension->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(!pWheel->IsMarkedForDestroy() && length_squared(pWheel->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
		if(CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt))
		{
			if(!pWinch->IsMarkedForDestroy() && length_squared(pWinch->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
		if(CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt))
		{
			if(!pSeat->IsMarkedForDestroy() && length_squared(pSeat->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
		if(CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt))
		{
			if(!pThruster->IsMarkedForDestroy() && length_squared(pThruster->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
	}
	return true;
}

void CBuilderSuspension::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	if(CanPlaceAt(GridPos))
		m_Pos = GridPos;
}
