#include "builder_seat.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_thruster.h"
#include "builder_wheel.h"
#include "builder_winch.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CBuilderSeat::CBuilderSeat(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(30.0f, 30.0f)),
	m_pAttachedBlock(nullptr),
	m_LocalPos(0.0f, 0.0f),
	m_DriverId(-1)
{
	m_ProximityRadius = 22.0f;
	SetShowToAllClients(false);
	SetPreviewColor(0x66CCFF);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderSeat::~CBuilderSeat()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		pController->OnBuilderSeatDestroyed(this);
}

bool CBuilderSeat::FindMountDirection(vec2 *pOutDir)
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
		CBuilderBlock *pBlock = pController ? pController->GetBlockAtGrid(Gx + aDx[i], Gy + aDy[i]) : nullptr;
		if(pBlock && !pBlock->IsMarkedForDestroy() && pBlock->IsPlaced() &&
			(pBlock->GetBlockType() == 0 || pBlock->GetBlockType() == 2) &&
			pController->IsBlockVisibleTo(pBlock->GetOwnerId(), m_OwnerId))
		{
			if(pOutDir)
				*pOutDir = aDirs[i];
			return true;
		}
	}
	return false;
}

vec2 CBuilderSeat::GetAttachPos() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
		return m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
	return m_Pos;
}

void CBuilderSeat::AttachToPhysicalBlock(CPhysicalBlock *pBlock)
{
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	const vec2 AttachPos = GetAttachPos();
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(AttachPos);
	m_Pos = AttachPos;
}

void CBuilderSeat::DetachFromPhysicalBlock(vec2 AttachPos)
{
	m_pAttachedBlock = nullptr;
	m_LocalPos = vec2(0.0f, 0.0f);
	m_Pos = vec2(floor(AttachPos.x / 32.0f) * 32.0f + 16.0f, floor(AttachPos.y / 32.0f) * 32.0f + 16.0f);
}

CPhysicalBlock *CBuilderSeat::GetAttachedPhysicalBlock() const
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pAttachedBlock;
}

float CBuilderSeat::GetSeatAngle() const
{
	CPhysicalBlock *pBlock = GetAttachedPhysicalBlock();
	return pBlock ? pBlock->GetAngle() : 0.0f;
}

bool CBuilderSeat::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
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

void CBuilderSeat::Tick()
{
	if(m_State == STATE_PREVIEW)
	{
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		if(pController && pController->ShouldSuppressPreviewPlacement(m_OwnerId))
			return;
		CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
		if(pController && pPlayer && pPlayer->GetCharacter() && pController->FindUsableSeatNear(m_OwnerId, pPlayer->GetCharacter()->GetPos()))
			return;
		CPreviewableEntity::Tick();
		return;
	}

	if(m_pAttachedBlock && m_pAttachedBlock->IsMarkedForDestroy())
	{
		Reset();
		return;
	}
	if(m_pAttachedBlock)
		m_Pos = GetAttachPos();
	else if(!FindMountDirection(nullptr))
	{
		Reset();
		return;
	}
}

void CBuilderSeat::DrawSeat(int SnappingClient, bool Preview)
{
	const vec2 Pos = GetAttachPos();
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (IsAttachedToPhysicalBlock() ? 0x66CCFF : 0x808080);
	const float Angle = Preview ? 0.0f : GetSeatAngle();
	auto Rot = [Angle](vec2 Local) {
		const float C = cosf(Angle);
		const float S = sinf(Angle);
		return vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C);
	};
	const vec2 SeatJoint = Pos + Rot(vec2(-10.0f, 9.0f));
	const vec2 SeatFront = Pos + Rot(vec2(13.0f, 9.0f));
	const vec2 BackTop = Pos + Rot(vec2(-18.0f, -14.0f));
	const int LaserType = PreviewAwareLaserType(Preview, LASERTYPE_RIFLE);

	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], SeatJoint, SeatFront,
		Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], SeatJoint, BackTop,
		Server()->Tick(), -1, LaserType, 0, Color);
}

void CBuilderSeat::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient))
		return;
	if(m_State == STATE_PREVIEW)
	{
		if(SnappingClient != m_OwnerId)
			return;
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		if(pController && pController->ShouldSuppressPreviewPlacement(m_OwnerId))
			return;
		CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
		if(pController && pPlayer && pPlayer->GetCharacter() && pController->FindUsableSeatNear(m_OwnerId, pPlayer->GetCharacter()->GetPos()))
			return;
		if(!CanPlaceAt(m_Pos))
			return;
		DrawSeat(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawSeat(SnappingClient, false);
}

void CBuilderSeat::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderSeatPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderSeat::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos))
		return false;
	if(GameServer()->Collision()->TestBox(GridPos, vec2(24.0f, 24.0f)))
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
		if(pBlock->GetBlockType() == 0 || pBlock->GetBlockType() == 2)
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

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(pWinch && !pWinch->IsMarkedForDestroy() && length_squared(pWinch->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(pSeat && pSeat != this && !pSeat->IsMarkedForDestroy() && length_squared(pSeat->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt);
		if(pHinge && !pHinge->IsMarkedForDestroy() && length_squared(pHinge->GetAnchorPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
		if(pThruster && !pThruster->IsMarkedForDestroy() && length_squared(pThruster->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
		if(pWheel && !pWheel->IsMarkedForDestroy() && length_squared(pWheel->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
	}
	return true;
}

void CBuilderSeat::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	m_Pos = GridPos;
}
