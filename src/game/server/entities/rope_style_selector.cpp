#include "rope_style_selector.h"

#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CRopeStyleSelector::CRopeStyleSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Style) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(56, 56)),
	m_RotationAngle(0.0f),
	m_Scale(1.0f),
	m_IsHovered(false),
	m_LastFireState(false),
	m_Style(Style)
{
	if(m_Style < 0 || m_Style >= NUM_ROPESTYLES)
		m_Style = ROPETOOLMODE_ROPE;
	SetShowToAllClients(false);
	SetPreviewColor(GetColor());
	m_ProximityRadius = 28.0f;
}

CRopeStyleSelector::~CRopeStyleSelector()
{
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

int CRopeStyleSelector::GetLaserType() const
{
	if(m_Style == ROPETOOLMODE_SPRING)
		return LASERTYPE_SHOTGUN;
	return LASERTYPE_FREEZE;
}

int CRopeStyleSelector::GetColor() const
{
	if(m_Style == ROPETOOLMODE_WIRE)
		return 0x00FFFF;
	if(m_Style == ROPETOOLMODE_SPRING)
		return 0xFFD166;
	return 0xBFE9FF;
}

void CRopeStyleSelector::Tick()
{
	m_RotationAngle += 0.045f;
	if(m_RotationAngle > 2.0f * pi)
		m_RotationAngle -= 2.0f * pi;

	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	vec2 MousePos = CalculateMouseWorldPosition(pPlayer->GetCharacter());
	const bool WasHovered = m_IsHovered;
	m_IsHovered = IsMouseOverEntity(MousePos);
	if(WasHovered != m_IsHovered)
	{
		if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
			pController->SendImmediateBroadcast(m_OwnerId);
	}

	if(m_IsHovered)
	{
		m_Scale = minimum(m_Scale + 0.03f, 1.45f);
		const bool CurrentFireState = (pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1);
		if(CurrentFireState && !m_LastFireState)
		{
			if(CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController))
			{
				pController->OnRopeStyleSelected(m_OwnerId, m_Style);
				m_MarkedForDestroy = true;
				return;
			}
		}
		m_LastFireState = CurrentFireState;
	}
	else
	{
		m_Scale = maximum(m_Scale - 0.02f, 1.0f);
		m_LastFireState = (pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1);
	}
}

void CRopeStyleSelector::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient) || SnappingClient != m_OwnerId)
		return;
	DrawPreview(SnappingClient);
}

void CRopeStyleSelector::DrawPreview(int SnappingClient)
{
	while(m_LaserIds.size() < 8)
		m_LaserIds.push_back(Server()->SnapNewId());

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const bool Sixup = Server()->IsSixup(SnappingClient);
	const CSnapContext Ctx(Ver, Sixup, SnappingClient);
	const int LaserType = GetLaserType();
	const int Color = m_IsHovered ? 0xFFFFFF : GetColor();
	const float Radius = 18.0f * m_Scale;

	for(int i = 0; i < 6; i++)
	{
		const float Angle = m_RotationAngle + i * (2.0f * pi / 6.0f);
		const vec2 Pos = m_Pos + direction(Angle) * Radius;
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[i], Pos, Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LaserType, 0, Color);
	}

	const vec2 Left = m_Pos + vec2(-22.0f * m_Scale, 24.0f * m_Scale);
	const vec2 Right = m_Pos + vec2(22.0f * m_Scale, 24.0f * m_Scale);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[6], Left, Right, Server()->Tick(), -1, LaserType, 0, Color);
	const vec2 CenterEnd = m_Style == ROPETOOLMODE_SPRING ? m_Pos + vec2(0.0f, 18.0f * m_Scale) : m_Pos + vec2(1.0f, 0.0f);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[7], m_Pos, CenterEnd, Server()->Tick(), -1, LaserType, 0, Color);
}
