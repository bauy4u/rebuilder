#include "tool_category_selector.h"

#include <cmath>
#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CToolCategorySelector::CToolCategorySelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Category) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(64.0f, 64.0f)),
	m_IsHovered(false),
	m_LastFireState(false),
	m_Category(Category),
	m_BasePos(Pos),
	m_RotationAngle(0.0f)
{
	if(m_Category < 0 || m_Category >= NUM_GRENADETOOL_CATEGORIES)
		m_Category = GRENADETOOL_PHYSICAL;
	m_ProximityRadius = 32.0f;
	SetShowToAllClients(false);
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	m_LastFireState = pChr && (pChr->GetCore().m_Input.m_Fire & 1);
}

CToolCategorySelector::~CToolCategorySelector()
{
	for(int Id : m_vLaserIds)
		Server()->SnapFreeId(Id);
}

void CToolCategorySelector::EnsureLaserIds(int Count)
{
	while((int)m_vLaserIds.size() < Count)
		m_vLaserIds.push_back(Server()->SnapNewId());
	while((int)m_vLaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_vLaserIds.back());
		m_vLaserIds.pop_back();
	}
}

vec2 CToolCategorySelector::RotateLocal(vec2 Local) const
{
	const float C = cosf(m_RotationAngle);
	const float S = sinf(m_RotationAngle);
	return vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C);
}

void CToolCategorySelector::Tick()
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	const float t = Server()->Tick() / (float)Server()->TickSpeed();
	m_Pos = m_BasePos + vec2(0.0f, sinf(t * 4.0f) * 6.0f);
	m_RotationAngle = fmodf(t * 1.7f + m_Category * 0.35f, 6.28318530718f);

	const vec2 MousePos = CalculateMouseWorldPosition(pPlayer->GetCharacter());
	const bool WasHovered = m_IsHovered;
	m_IsHovered = IsMouseOverEntity(MousePos);
	if(WasHovered != m_IsHovered)
	{
		if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
			pController->SendImmediateBroadcast(m_OwnerId);
	}

	const bool CurrentFireState = (pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1);
	if(m_IsHovered && CurrentFireState && !m_LastFireState)
	{
		if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
		{
			pController->OnToolCategorySelected(m_OwnerId, m_Category);
			m_MarkedForDestroy = true;
			return;
		}
	}
	m_LastFireState = CurrentFireState;
}

void CToolCategorySelector::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient) || SnappingClient != m_OwnerId)
		return;
	DrawIcon(SnappingClient);
}

void CToolCategorySelector::DrawIcon(int SnappingClient)
{
	EnsureLaserIds(8);
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : (m_Category == GRENADETOOL_SIGNAL ? 0xBFE9FF : 0xFFD166);
	constexpr float TwoPi = 6.28318530718f;

	if(m_Category == GRENADETOOL_SIGNAL)
	{
		for(int i = 0; i < 6; i++)
		{
			const float A = i * TwoPi / 6.0f;
			const float B = (i + 1) * TwoPi / 6.0f;
			GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], m_Pos + RotateLocal(vec2(cosf(A), sinf(A)) * 20.0f), m_Pos + RotateLocal(vec2(cosf(B), sinf(B)) * 20.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
		}
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-22.0f, 0.0f)), m_Pos + RotateLocal(vec2(22.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	else
	{
		for(int i = 0; i < 6; i++)
		{
			const float A = Server()->Tick() * 0.05f + i * TwoPi / 6.0f;
			GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], m_Pos + RotateLocal(vec2(cosf(A), sinf(A)) * 20.0f), m_Pos + RotateLocal(vec2(cosf(A), sinf(A)) * 23.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		}
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos, m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	}
}
