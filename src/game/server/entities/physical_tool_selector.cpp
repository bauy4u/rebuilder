#include "physical_tool_selector.h"

#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CPhysicalToolSelector::CPhysicalToolSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(64.0f, 64.0f)),
	m_IsHovered(false),
	m_LastFireState(false),
	m_Tool(Tool)
{
	if(m_Tool < 0 || m_Tool >= NUM_PHYSICALTOOLS)
		m_Tool = PHYSICALTOOL_WINCH;
	m_ProximityRadius = 32.0f;
	SetShowToAllClients(false);
}

CPhysicalToolSelector::~CPhysicalToolSelector()
{
	for(int Id : m_vLaserIds)
		Server()->SnapFreeId(Id);
}

void CPhysicalToolSelector::EnsureLaserIds(int Count)
{
	while((int)m_vLaserIds.size() < Count)
		m_vLaserIds.push_back(Server()->SnapNewId());
	while((int)m_vLaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_vLaserIds.back());
		m_vLaserIds.pop_back();
	}
}

void CPhysicalToolSelector::Tick()
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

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
			pController->OnPhysicalToolSelected(m_OwnerId, m_Tool);
			m_MarkedForDestroy = true;
			return;
		}
	}
	m_LastFireState = CurrentFireState;
}

void CPhysicalToolSelector::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient) || SnappingClient != m_OwnerId)
		return;
	DrawWinchIcon(SnappingClient);
}

void CPhysicalToolSelector::DrawWinchIcon(int SnappingClient)
{
	EnsureLaserIds(3);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xD0D0D0;

	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], m_Pos, m_Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_DOOR, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1], m_Pos, m_Pos + vec2(0.0f, 18.0f), Server()->Tick(), -1, LASERTYPE_DOOR, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[2], m_Pos + vec2(-24.0f, 28.0f), m_Pos + vec2(24.0f, 28.0f), Server()->Tick(), -1, LASERTYPE_DOOR, 0, Color);
}
