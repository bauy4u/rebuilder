#include "builder_wheel.h"

#include "builder_block.h"
#include "builder_seat.h"
#include "builder_suspension.h"
#include "builder_thruster.h"
#include "builder_winch.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

CBuilderWheel::CBuilderWheel(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(30.0f, 30.0f)),
	m_pAttachedBlock(nullptr),
	m_LocalPos(0.0f, 0.0f)
{
	m_ProximityRadius = 22.0f;
	SetShowToAllClients(false);
	SetPreviewColor(0xA6E36A);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderWheel::~CBuilderWheel()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		pController->OnBuilderWheelDestroyed(this);
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderWheel::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

vec2 CBuilderWheel::GetAttachPos() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
		return m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
	return m_Pos;
}

void CBuilderWheel::AttachToPhysicalBlock(CPhysicalBlock *pBlock)
{
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	const vec2 AttachPos = GetAttachPos();
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(AttachPos);
	m_Pos = AttachPos;
}

CPhysicalBlock *CBuilderWheel::GetAttachedPhysicalBlock() const
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pAttachedBlock;
}

bool CBuilderWheel::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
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

void CBuilderWheel::Tick()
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
		const float Strength = pController && pController->IsWheelConnectedToSuspension(this) ? 1.15f : 1.0f;
		m_pAttachedBlock->ApplyWheelContact(m_LocalPos, Strength);
	}
}

void CBuilderWheel::DrawWheel(int SnappingClient, bool Preview)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	const bool SuspensionConnected = !Preview && pController && pController->IsWheelConnectedToSuspension(this);
	EnsureLaserIds(SuspensionConnected ? 14 : 13);

	const vec2 Pos = GetAttachPos();
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (IsAttachedToPhysicalBlock() ? 0xA6E36A : 0x808080);
	constexpr int Segments = 12;
	const float Radius = 14.0f;
	const float Spin = Server()->Tick() * 0.055f;
	for(int i = 0; i < Segments; i++)
	{
		const float A = Spin + i * 6.28318530718f / Segments;
		const float B = Spin + (i + 1) * 6.28318530718f / Segments;
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[i],
			Pos + vec2(cosf(A), sinf(A)) * Radius,
			Pos + vec2(cosf(B), sinf(B)) * Radius,
			Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[12], Pos, Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	if(SuspensionConnected)
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[13], Pos + vec2(0.0f, -17.0f), Pos + vec2(1.0f, -17.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, 0xB7E6FF);
}

void CBuilderWheel::Snap(int SnappingClient)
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
		DrawWheel(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawWheel(SnappingClient, false);
}

void CBuilderWheel::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderWheelPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderWheel::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos) || GameServer()->Collision()->TestBox(GridPos, vec2(24.0f, 24.0f)))
		return false;

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController || pController->GetBlockAtPos(GridPos))
		return false;

	std::vector<CBuilderBlock *> vpAdjacentBlocks;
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
			vpAdjacentBlocks.push_back(pBlock);
	}
	if(vpAdjacentBlocks.empty())
		return false;

	std::set<CBuilderBlock *> Group = pController->FindConnectedGroup(vpAdjacentBlocks[0]);
	for(CBuilderBlock *pBlock : vpAdjacentBlocks)
	{
		if(Group.find(pBlock) == Group.end())
			return false;
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(pWheel != this && !pWheel->IsMarkedForDestroy() && length_squared(pWheel->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
		if(CBuilderSuspension *pSuspension = dynamic_cast<CBuilderSuspension *>(pEnt))
		{
			if(!pSuspension->IsMarkedForDestroy() && length_squared(pSuspension->GetAttachPos() - GridPos) < 24.0f * 24.0f)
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

void CBuilderWheel::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	if(CanPlaceAt(GridPos))
		m_Pos = GridPos;
}
