#include "builder_slider.h"

#include "builder_block.h"
#include "builder_hinge.h"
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

static bool SliderFiniteVec(vec2 Pos)
{
	return std::isfinite(Pos.x) && std::isfinite(Pos.y);
}

static vec2 SliderGridCenter(vec2 Pos)
{
	if(!SliderFiniteVec(Pos))
		return vec2(16.0f, 16.0f);
	return vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderSlider::CBuilderSlider(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview, vec2 Axis) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(34.0f, 34.0f)),
	m_pAttachedBlock(nullptr),
	m_LocalPos(0.0f, 0.0f),
	m_Axis(length_squared(Axis) > 0.0001f ? normalize(Axis) : vec2(1.0f, 0.0f))
{
	m_ProximityRadius = 24.0f;
	SetShowToAllClients(false);
	SetPreviewColor(0xBFE9FF);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = SliderGridCenter(Pos);
}

CBuilderSlider::~CBuilderSlider()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		pController->OnBuilderSliderDestroyed(this);
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderSlider::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

vec2 CBuilderSlider::GetAttachPos() const
{
	return m_Pos;
}

void CBuilderSlider::AttachToPhysicalBlock(CPhysicalBlock *pBlock)
{
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	const vec2 AttachPos = GetAttachPos();
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(AttachPos);
	m_Pos = AttachPos;
}

void CBuilderSlider::DetachFromPhysicalBlock(vec2 AttachPos)
{
	m_pAttachedBlock = nullptr;
	m_LocalPos = vec2(0.0f, 0.0f);
	if(SliderFiniteVec(AttachPos))
		m_Pos = SliderGridCenter(AttachPos);
}

CPhysicalBlock *CBuilderSlider::GetAttachedPhysicalBlock() const
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pAttachedBlock;
}

bool CBuilderSlider::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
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

void CBuilderSlider::Tick()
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
	{
		Reset();
		return;
	}
	if(m_pAttachedBlock)
	{
		m_Pos = m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	const vec2 Pos = GetAttachPos();
	const int Gx = (int)floor(Pos.x / 32.0f);
	const int Gy = (int)floor(Pos.y / 32.0f);
	const int aDx[] = {0, 1, 0, -1};
	const int aDy[] = {-1, 0, 1, 0};
	bool Mounted = false;
	for(int i = 0; pController && i < 4; i++)
	{
		CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx + aDx[i], Gy + aDy[i]);
		if(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() &&
			(pBlock->GetBlockType() == 0 || pBlock->GetBlockType() == 2) &&
			pController->IsBlockVisibleTo(pBlock->GetOwnerId(), m_OwnerId))
		{
			Mounted = true;
			break;
		}
	}
	if(!Mounted)
		Reset();
}

void CBuilderSlider::DrawSlider(int SnappingClient, bool Preview)
{
	EnsureLaserIds(7);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (IsAttachedToPhysicalBlock() ? 0xBFE9FF : 0x808080);
	const int LaserType = PreviewAwareLaserType(Preview, LASERTYPE_RIFLE);
	const vec2 Pos = GetAttachPos();
	const vec2 Axis = length_squared(m_Axis) > 0.0001f ? normalize(m_Axis) : vec2(1.0f, 0.0f);
	const vec2 Normal(-Axis.y, Axis.x);
	const vec2 RailA = Pos - Axis * 26.0f;
	const vec2 RailB = Pos + Axis * 26.0f;
	const vec2 CarA = Pos - Normal * 12.0f;
	const vec2 CarB = Pos + Normal * 12.0f;

	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], RailA, RailB, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], RailA - Normal * 5.0f, RailA + Normal * 5.0f, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[2], RailB - Normal * 5.0f, RailB + Normal * 5.0f, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[3], CarA, CarB, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[4], Pos - Axis * 9.0f, Pos + Axis * 9.0f, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[5], Pos - Axis * 9.0f - Normal * 9.0f, Pos - Axis * 9.0f + Normal * 9.0f, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[6], Pos + Axis * 9.0f - Normal * 9.0f, Pos + Axis * 9.0f + Normal * 9.0f, Server()->Tick(), -1, LaserType, 0, Color);
}

void CBuilderSlider::Snap(int SnappingClient)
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
		if(!CanPlaceAt(m_Pos))
			return;
		DrawSlider(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawSlider(SnappingClient, false);
}

void CBuilderSlider::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderSliderPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderSlider::CanPlaceAt(vec2 Pos)
{
	if(!SliderFiniteVec(Pos))
		return false;
	const vec2 GridPos = SliderGridCenter(Pos);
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
		if(CBuilderSlider *pSlider = dynamic_cast<CBuilderSlider *>(pEnt))
		{
			if(pSlider != this && !pSlider->IsMarkedForDestroy() && length_squared(pSlider->GetAttachPos() - GridPos) < 24.0f * 24.0f)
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
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(!pHinge->IsMarkedForDestroy() && length_squared(pHinge->GetAnchorPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
	}
	return true;
}

void CBuilderSlider::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	if(!SliderFiniteVec(MousePos))
		return;
	const vec2 GridPos = SliderGridCenter(MousePos);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	m_Pos = GridPos;
}
