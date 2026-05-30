#include "builder_hinge.h"

#include "builder_block.h"
#include "builder_seat.h"
#include "builder_thruster.h"
#include "builder_wheel.h"
#include "builder_winch.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

CBuilderHinge::CBuilderHinge(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview, bool Controlled) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(30.0f, 30.0f)),
	m_pBlockA(nullptr),
	m_pBlockB(nullptr),
	m_pBaseBlock(nullptr),
	m_pOverlayBlock(nullptr),
	m_LocalAnchorA(0.0f, 0.0f),
	m_LocalAnchorB(0.0f, 0.0f),
	m_Controlled(Controlled),
	m_SignalStrength(0)
{
	m_ProximityRadius = 22.0f;
	SetShowToAllClients(false);
	SetPreviewColor(m_Controlled ? 0xBFE9FF : 0xFFD166);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderHinge::~CBuilderHinge()
{
	if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
	{
		pController->OnBuilderHingeDestroyed(this);
		pController->UnregisterHinge(this);
	}
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderHinge::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

CPhysicalBlock *CBuilderHinge::GetBlockA() const
{
	if(!m_pBlockA || m_pBlockA->IsMarkedForDestroy())
		return nullptr;
	return m_pBlockA;
}

CPhysicalBlock *CBuilderHinge::GetBlockB() const
{
	if(!m_pBlockB || m_pBlockB->IsMarkedForDestroy())
		return nullptr;
	return m_pBlockB;
}

vec2 CBuilderHinge::GetAnchorPos() const
{
	CPhysicalBlock *pBlockA = GetBlockA();
	CPhysicalBlock *pBlockB = GetBlockB();
	if(pBlockA && pBlockB)
		return (pBlockA->LocalAnchorToWorld(m_LocalAnchorA) + pBlockB->LocalAnchorToWorld(m_LocalAnchorB)) * 0.5f;
	return m_Pos;
}

CBuilderBlock *CBuilderHinge::GetBaseBlock() const
{
	if(!m_pBaseBlock || m_pBaseBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pBaseBlock;
}

CBuilderBlock *CBuilderHinge::GetOverlayBlock() const
{
	if(!m_pOverlayBlock || m_pOverlayBlock->IsMarkedForDestroy())
		return nullptr;
	return m_pOverlayBlock;
}

bool CBuilderHinge::GroupTouchesHinge(const std::set<CBuilderBlock *> &Group) const
{
	for(CBuilderBlock *pBlock : Group)
	{
		if(pBlock && !pBlock->IsMarkedForDestroy() && length_squared(pBlock->GetPos() - m_Pos) <= 48.0f * 48.0f)
			return true;
	}
	return false;
}

bool CBuilderHinge::TryAttachToPhysicalBlock(CPhysicalBlock *pBlock, const std::set<CBuilderBlock *> &Group)
{
	if(!pBlock || pBlock->IsMarkedForDestroy() || !GroupTouchesHinge(Group))
		return false;
	if(IsAttachedToPhysicalBlock(pBlock))
		return true;

	if(GetBaseBlock() && Group.find(GetBaseBlock()) != Group.end() && !GetBlockA())
	{
		m_pBlockA = pBlock;
		m_LocalAnchorA = pBlock->WorldToLocalAnchor(m_Pos);
		return true;
	}
	if(GetOverlayBlock() && Group.find(GetOverlayBlock()) != Group.end() && !GetBlockB())
	{
		m_pBlockB = pBlock;
		m_LocalAnchorB = pBlock->WorldToLocalAnchor(m_Pos);
		return true;
	}
	return false;
}

void CBuilderHinge::SetSignalStrength(int Strength)
{
	m_SignalStrength = std::clamp(Strength, 0, 100);
}

float CBuilderHinge::GetTargetAngle() const
{
	return (float)m_SignalStrength / 100.0f * 6.28318530718f;
}

bool CBuilderHinge::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
{
	const vec2 Pos = GetAnchorPos();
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

bool CBuilderHinge::DetachFromPhysicalBlock(CPhysicalBlock *pBlock, CBuilderBlock *pRestoredBlock)
{
	if(!pBlock)
		return false;
	bool Detached = false;
	if(GetBlockA() == pBlock)
	{
		m_pBlockA = nullptr;
		m_LocalAnchorA = vec2(0.0f, 0.0f);
		if(pRestoredBlock)
		{
			m_pBaseBlock = pRestoredBlock;
			m_Pos = pRestoredBlock->GetPos();
		}
		Detached = true;
	}
	if(GetBlockB() == pBlock)
	{
		m_pBlockB = nullptr;
		m_LocalAnchorB = vec2(0.0f, 0.0f);
		if(pRestoredBlock)
		{
			m_pOverlayBlock = pRestoredBlock;
			m_Pos = pRestoredBlock->GetPos();
		}
		Detached = true;
	}
	return Detached;
}

void CBuilderHinge::Tick()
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

	if(m_pBlockA && m_pBlockA->IsMarkedForDestroy())
		m_pBlockA = nullptr;
	if(m_pBlockB && m_pBlockB->IsMarkedForDestroy())
		m_pBlockB = nullptr;
	if(!GetBaseBlock() && !GetOverlayBlock() && !GetBlockA() && !GetBlockB())
	{
		Reset();
		return;
	}
	if(GetBlockA() && !GetBlockB() && !GetOverlayBlock())
	{
		Reset();
		return;
	}
	if(GetBlockB() && !GetBlockA() && !GetBaseBlock())
	{
		Reset();
		return;
	}
	if(GetBlockA() && GetBlockB())
		m_Pos = GetAnchorPos();
}

void CBuilderHinge::DrawHinge(int SnappingClient, bool Preview)
{
	EnsureLaserIds(m_Controlled ? 3 : 1);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Preview ? 0xFFFFFF : (IsReadyForJoint() ? (m_Controlled ? 0xBFE9FF : 0x66D9EF) : (m_Controlled ? 0x88CFFF : 0xFFD166));
	const vec2 Pos = GetAnchorPos();
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], Pos, Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, PreviewAwareLaserType(Preview, LASERTYPE_SHOTGUN), 0, Color);
	if(m_Controlled)
	{
		const float Angle = Preview ? Server()->Tick() * 0.05f : GetTargetAngle();
		const vec2 Arm(cosf(Angle), sinf(Angle));
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], Pos, Pos + Arm * 18.0f, Server()->Tick(), -1, PreviewAwareLaserType(Preview, LASERTYPE_RIFLE), 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[2], Pos + vec2(-8.0f, 11.0f), Pos + vec2(8.0f, 11.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
}

void CBuilderHinge::Snap(int SnappingClient)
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
		DrawHinge(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawHinge(SnappingClient, false);
}

void CBuilderHinge::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
	{
		const int Gx = (int)floor(m_Pos.x / 32.0f);
		const int Gy = (int)floor(m_Pos.y / 32.0f);
		CBuilderBlock *pBaseBlock = pController->GetBlockAtGrid(Gx, Gy);
		pController->RegisterHinge(this, pBaseBlock);
		pController->OnBuilderHingePlaced(m_OwnerId, m_Pos, this);
	}
}

bool CBuilderHinge::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos))
		return false;

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return false;

	const int Gx = (int)floor(GridPos.x / 32.0f);
	const int Gy = (int)floor(GridPos.y / 32.0f);
	if(pController->GetHingeAtGrid(Gx, Gy))
		return false;

	CBuilderBlock *pBaseBlock = pController->GetBlockAtGrid(Gx, Gy);
	if(!pBaseBlock || !pBaseBlock->IsPlaced() || pBaseBlock->IsMarkedForDestroy())
		return false;
	if(pBaseBlock->GetBlockType() != 0 && pBaseBlock->GetBlockType() != 2)
		return false;
	if(!pController->IsBlockVisibleTo(pBaseBlock->GetOwnerId(), m_OwnerId))
		return false;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(pHinge != this && !pHinge->IsMarkedForDestroy() && length_squared(pHinge->GetAnchorPos() - GridPos) < 24.0f * 24.0f)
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
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(!pWheel->IsMarkedForDestroy() && length_squared(pWheel->GetAttachPos() - GridPos) < 24.0f * 24.0f)
				return false;
		}
	}

	return true;
}

void CBuilderHinge::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	m_Pos = GridPos;
}
