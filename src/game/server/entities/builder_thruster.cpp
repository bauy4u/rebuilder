#include "builder_thruster.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_seat.h"
#include "builder_wheel.h"
#include "builder_winch.h"
#include "physical_block.h"
#include "projectile.h"

#include <algorithm>
#include <base/math.h>
#include <cmath>
#include <engine/shared/config.h>
#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

static vec2 NormalizeCardinal(vec2 Dir)
{
	if(length_squared(Dir) <= 0.0001f)
		return vec2(-1.0f, 0.0f);
	return normalize(Dir);
}

CBuilderThruster::CBuilderThruster(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, vec2 ThrustDir, bool Preview) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(30.0f, 30.0f)),
	m_pAttachedBlock(nullptr),
	m_LocalPos(0.0f, 0.0f),
	m_ThrustDir(NormalizeCardinal(ThrustDir)),
	m_LocalThrustDir(NormalizeCardinal(ThrustDir)),
	m_ForceScale(1.0f),
	m_SignalStrength(0),
	m_LastEffectTick(0),
	m_NextEffectDelay(2)
{
	m_ProximityRadius = 22.0f;
	SetShowToAllClients(false);
	SetPreviewColor(0xFFCC66);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderThruster::~CBuilderThruster()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		pController->OnBuilderThrusterDestroyed(this);
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderThruster::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

vec2 CBuilderThruster::GetAttachPos() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
		return m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
	return m_Pos;
}

vec2 CBuilderThruster::GetThrustDir() const
{
	if(m_pAttachedBlock && !m_pAttachedBlock->IsMarkedForDestroy())
	{
		const vec2 Base = m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos);
		const vec2 Tip = m_pAttachedBlock->LocalAnchorToWorld(m_LocalPos + m_LocalThrustDir);
		const vec2 Dir = Tip - Base;
		if(length_squared(Dir) > 0.0001f)
			return normalize(Dir);
	}
	return m_ThrustDir;
}

vec2 CBuilderThruster::GetWorldPoint(vec2 LocalOffset) const
{
	const vec2 Dir = GetThrustDir();
	const vec2 Perp = vec2(-Dir.y, Dir.x);
	return GetAttachPos() + Dir * LocalOffset.x + Perp * LocalOffset.y;
}

void CBuilderThruster::AttachToPhysicalBlock(CPhysicalBlock *pBlock)
{
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	const vec2 AttachPos = GetAttachPos();
	const vec2 Dir = GetThrustDir();
	m_pAttachedBlock = pBlock;
	m_LocalPos = pBlock->WorldToLocalAnchor(AttachPos);
	m_LocalThrustDir = pBlock->WorldToLocalAnchor(AttachPos + Dir) - m_LocalPos;
	m_Pos = AttachPos;
}

void CBuilderThruster::DetachFromPhysicalBlock(vec2 AttachPos, vec2 ThrustDir)
{
	m_pAttachedBlock = nullptr;
	m_LocalPos = vec2(0.0f, 0.0f);
	m_Pos = vec2(floor(AttachPos.x / 32.0f) * 32.0f + 16.0f, floor(AttachPos.y / 32.0f) * 32.0f + 16.0f);
	m_ThrustDir = NormalizeCardinal(ThrustDir);
	m_LocalThrustDir = m_ThrustDir;
}

CPhysicalBlock *CBuilderThruster::GetAttachedPhysicalBlock() const
{
	if(!m_pAttachedBlock || m_pAttachedBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pAttachedBlock;
}

bool CBuilderThruster::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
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

void CBuilderThruster::SetForceScale(float Scale)
{
	m_ForceScale = std::clamp(Scale, 0.0f, 2.0f);
}

void CBuilderThruster::SetSignalStrength(int Strength)
{
	m_SignalStrength = std::clamp(Strength, 0, 100);
}

void CBuilderThruster::ApplyDriveThrust(float SignalScale)
{
	CPhysicalBlock *pBlock = GetAttachedPhysicalBlock();
	if(!pBlock || m_ForceScale <= 0.0f || SignalScale <= 0.0f)
		return;
	const vec2 ForceDir = -GetThrustDir();
	pBlock->ApplyThrusterForce(m_LocalPos, ForceDir, m_ForceScale * std::clamp(SignalScale, 0.0f, 1.0f));
	SpawnThrustEffect();
}

void CBuilderThruster::SpawnThrustEffect()
{
	if(Server()->Tick() - m_LastEffectTick < m_NextEffectDelay)
		return;
	static int s_LastEffectTick = -1;
	static int s_EffectsThisTick = 0;
	if(s_LastEffectTick != Server()->Tick())
	{
		s_LastEffectTick = Server()->Tick();
		s_EffectsThisTick = 0;
	}
	const int MaxEffects = std::clamp(g_Config.m_SvBuilderMaxThrusterEffectsPerTick, 0, 64);
	if(s_EffectsThisTick >= MaxEffects)
		return;
	s_EffectsThisTick++;
	m_LastEffectTick = Server()->Tick();
	m_NextEffectDelay = 3 + (int)(random_float() * 4.0f);

	const vec2 Dir = GetThrustDir();
	const vec2 Perp = vec2(-Dir.y, Dir.x);
	const vec2 EmitCenter = GetAttachPos() + Dir * 12.0f;
	const int Particles = 1;
	for(int i = 0; i < Particles; i++)
	{
		const float AlongFace = Particles == 1 ? random_float(-11.0f, 11.0f) : (i == 0 ? random_float(-12.0f, -2.0f) : random_float(2.0f, 12.0f));
		const vec2 EmitPos = EmitCenter + Perp * AlongFace + Dir * random_float(-2.0f, 3.0f);
		new CProjectile(&GameServer()->m_World, WEAPON_HAMMER, -1, EmitPos, Dir, 4, false, false, -1, Dir);
	}
}

void CBuilderThruster::Tick()
{
	if(m_State == STATE_PREVIEW)
	{
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		if(pController && pController->ShouldSuppressPreviewPlacement(m_OwnerId))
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
	{
		m_Pos = GetAttachPos();
		if(m_SignalStrength > 0)
			ApplyDriveThrust(m_SignalStrength / 100.0f);
	}
	else
	{
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		const vec2 Pos = GetAttachPos();
		const int Gx = (int)floor(Pos.x / 32.0f);
		const int Gy = (int)floor(Pos.y / 32.0f);
		const vec2 MountDir = GetMountDir();
		const int MountDx = round_to_int(MountDir.x);
		const int MountDy = round_to_int(MountDir.y);
		CBuilderBlock *pMountBlock = pController ? pController->GetBlockAtGrid(Gx + MountDx, Gy + MountDy) : nullptr;
		if(!pController || !pMountBlock || !pMountBlock->IsPlaced() || pMountBlock->IsMarkedForDestroy() ||
			(pMountBlock->GetBlockType() != 0 && pMountBlock->GetBlockType() != 2) ||
			!pController->IsBlockVisibleTo(pMountBlock->GetOwnerId(), m_OwnerId))
		{
			Reset();
			return;
		}
	}
}

void CBuilderThruster::DrawThruster(int SnappingClient, bool Preview)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	const bool SeatConnected = !Preview && pController && pController->IsThrusterConnectedToSeat(this);
	EnsureLaserIds(SeatConnected ? 9 : 8);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (IsAttachedToPhysicalBlock() ? 0xFFCC66 : 0x808080);

	const vec2 LongA = GetWorldPoint(vec2(12.0f, -13.0f));
	const vec2 LongB = GetWorldPoint(vec2(12.0f, 13.0f));
	const vec2 ShortA = GetWorldPoint(vec2(-12.0f, -7.0f));
	const vec2 ShortB = GetWorldPoint(vec2(-12.0f, 7.0f));
	const int LaserType = PreviewAwareLaserType(Preview, LASERTYPE_RIFLE);

	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], LongA, LongB, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], LongA, ShortA, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[2], LongB, ShortB, Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[3], ShortA, ShortB, Server()->Tick(), -1, LaserType, 0, Color);

	const vec2 Corners[] = {LongA, LongB, ShortB, ShortA};
	for(int i = 0; i < 4; i++)
	{
		vec2 CornerDir = Corners[i] - GetAttachPos();
		if(length_squared(CornerDir) > 0.0001f)
			CornerDir = normalize(CornerDir);
		else
			CornerDir = vec2(1.0f, 0.0f);
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[4 + i], Corners[i], Corners[i] + CornerDir,
			Server()->Tick(), -1, LaserType, 0, Color);
	}
	if(SeatConnected)
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[8], GetAttachPos() + vec2(0.0f, -13.0f), GetAttachPos() + vec2(1.0f, -13.0f), Server()->Tick(), -1, LaserType, 0, 0xFFCC66);
}

void CBuilderThruster::Snap(int SnappingClient)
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
		if(!CanPlaceAt(m_Pos))
			return;
		DrawThruster(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawThruster(SnappingClient, false);
}

void CBuilderThruster::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderThrusterPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderThruster::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos))
		return false;
	if(GameServer()->Collision()->TestBox(GridPos, vec2(24.0f, 24.0f)))
		return false;

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController || pController->GetBlockAtPos(GridPos))
		return false;

	const int Gx = (int)floor(GridPos.x / 32.0f);
	const int Gy = (int)floor(GridPos.y / 32.0f);
	const vec2 MountDir = GetMountDir();
	const int MountDx = round_to_int(MountDir.x);
	const int MountDy = round_to_int(MountDir.y);

	for(int i = 0; i < 4; i++)
	{
		const int Dx = (i == 0) ? 0 : (i == 1) ? 1 : (i == 2) ? 0 : -1;
		const int Dy = (i == 0) ? -1 : (i == 1) ? 0 : (i == 2) ? 1 : 0;
		CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx + Dx, Gy + Dy);
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
			continue;
		const bool Physicalizable = pBlock->GetBlockType() == 0 || pBlock->GetBlockType() == 2;
		if(Dx == MountDx && Dy == MountDy)
		{
			if(!Physicalizable || !pController->IsBlockVisibleTo(pBlock->GetOwnerId(), m_OwnerId))
				return false;
		}
		else if(Physicalizable)
			return false;
	}

	CBuilderBlock *pMountBlock = pController->GetBlockAtGrid(Gx + MountDx, Gy + MountDy);
	if(!pMountBlock || !pMountBlock->IsPlaced() || pMountBlock->IsMarkedForDestroy())
		return false;
	if(pMountBlock->GetBlockType() != 0 && pMountBlock->GetBlockType() != 2)
		return false;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(pWinch && !pWinch->IsMarkedForDestroy() && length_squared(pWinch->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(pSeat && !pSeat->IsMarkedForDestroy() && length_squared(pSeat->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
		if(pThruster && pThruster != this && !pThruster->IsMarkedForDestroy() && length_squared(pThruster->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt);
		if(pHinge && !pHinge->IsMarkedForDestroy() && length_squared(pHinge->GetAnchorPos() - GridPos) < 24.0f * 24.0f)
			return false;
		CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
		if(pWheel && !pWheel->IsMarkedForDestroy() && length_squared(pWheel->GetAttachPos() - GridPos) < 24.0f * 24.0f)
			return false;
	}
	return true;
}

void CBuilderThruster::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	m_Pos = GridPos;
}
