#include "builder_winch.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_rope.h"
#include "builder_seat.h"
#include "builder_thruster.h"
#include "builder_wheel.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CBuilderWinch::CBuilderWinch(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(28.0f, 28.0f)),
	m_pAttachedBlock(nullptr),
	m_pRope(nullptr),
	m_LocalPos(0.0f, 0.0f),
	m_SignalStrength(0)
{
	m_ProximityRadius = 20.0f;
	SetShowToAllClients(false);
	if(!Preview)
		SetState(STATE_PLACED);
}

CBuilderWinch::~CBuilderWinch()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		pController->OnBuilderWinchDestroyed(this);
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

bool CBuilderWinch::FindMountDirection(vec2 *pOutDir)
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
		if(pBlock && !pBlock->IsMarkedForDestroy() && pBlock->IsPlaced() && pController->IsBlockVisibleTo(pBlock->GetOwnerId(), m_OwnerId))
		{
			if(pOutDir)
				*pOutDir = aDirs[i];
			return true;
		}
		if(GameServer()->Collision()->TestBox(Pos + aDirs[i] * 32.0f, vec2(28.0f, 28.0f)))
		{
			if(pOutDir)
				*pOutDir = aDirs[i];
			return true;
		}
	}
	return false;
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
	const vec2 AttachPos = GetAttachPos();
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(AttachPos);
	m_Pos = AttachPos;
}

void CBuilderWinch::DetachFromPhysicalBlock(vec2 AttachPos)
{
	m_pAttachedBlock = nullptr;
	m_LocalPos = vec2(0.0f, 0.0f);
	m_Pos = vec2(floor(AttachPos.x / 32.0f) * 32.0f + 16.0f, floor(AttachPos.y / 32.0f) * 32.0f + 16.0f);
}

CPhysicalBlock *CBuilderWinch::GetAttachedPhysicalBlock() const
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pAttachedBlock;
}

bool CBuilderWinch::ApplyRopeForce(vec2 Force)
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return false;
	m_pAttachedBlock->ApplyRopeForce(m_LocalPos, Force);
	return true;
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

void CBuilderWinch::SetSignalStrength(int Strength)
{
	m_SignalStrength = std::clamp(Strength, 0, 100);
}

void CBuilderWinch::ApplySignalControl()
{
	CBuilderRope *pRope = GetRope();
	if(!pRope)
		return;
	const float TargetScale = 2.0f - (m_SignalStrength / 100.0f) * 1.98f;
	const float CurrentScale = pRope->GetRestScale();
	const float Step = 0.035f;
	const float Delta = std::clamp(TargetScale - CurrentScale, -Step, Step);
	pRope->SetRestScale(CurrentScale + Delta);
}

void CBuilderWinch::Tick()
{
	if(m_State == STATE_PREVIEW)
	{
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		if(pController && pController->ShouldSuppressPreviewPlacement(m_OwnerId))
			return;
		CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
		if(pController && pPlayer && pPlayer->GetCharacter() && pController->FindUsableWinchNear(m_OwnerId, pPlayer->GetCharacter()->GetPos()))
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
	if(m_pRope && m_pRope->IsMarkedForDestroy())
		m_pRope = nullptr;
	if(m_SignalStrength > 0)
		ApplySignalControl();
}

void CBuilderWinch::DrawWinch(int SnappingClient, bool Preview)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	const bool SeatConnected = !Preview && pController && pController->IsWinchConnectedToSeat(this);
	EnsureLaserIds(SeatConnected ? 3 : 2);
	const vec2 Pos = GetAttachPos();
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (HasUsableRope() ? 0x66CCFF : 0xD0D0D0);
	const int LaserType = PreviewAwareLaserType(Preview, LASERTYPE_RIFLE);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], Pos, Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LaserType, 0, Color);

	vec2 MountDir;
	if(FindMountDirection(&MountDir))
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], Pos, Pos + MountDir * 15.0f, Server()->Tick(), -1, LaserType, 0, Color);
	if(SeatConnected)
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[2], Pos + vec2(0.0f, -13.0f), Pos + vec2(1.0f, -13.0f), Server()->Tick(), -1, LaserType, 0, 0x66CCFF);
}

void CBuilderWinch::Snap(int SnappingClient)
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
		if(pController && pPlayer && pPlayer->GetCharacter() && pController->FindUsableWinchNear(m_OwnerId, pPlayer->GetCharacter()->GetPos()))
			return;
		if(!CanPlaceAt(m_Pos))
			return;
		DrawWinch(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawWinch(SnappingClient, false);
}

void CBuilderWinch::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderWinchPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderWinch::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos))
		return false;
	if(GameServer()->Collision()->TestBox(GridPos, vec2(24.0f, 24.0f)))
		return false;

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && pController->GetBlockAtPos(GridPos))
		return false;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(pSeat && !pSeat->IsMarkedForDestroy() && distance(pSeat->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(pWinch && pWinch != this && !pWinch->IsMarkedForDestroy() && pWinch->GetOwnerId() == m_OwnerId && distance(pWinch->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt);
		if(pHinge && !pHinge->IsMarkedForDestroy() && distance(pHinge->GetAnchorPos(), GridPos) < 24.0f)
			return false;
		CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
		if(pThruster && !pThruster->IsMarkedForDestroy() && distance(pThruster->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
		if(pWheel && !pWheel->IsMarkedForDestroy() && distance(pWheel->GetAttachPos(), GridPos) < 24.0f)
			return false;
	}
	return true;
}

void CBuilderWinch::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	m_Pos = GridPos;
}
