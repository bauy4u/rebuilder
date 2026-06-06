#include "laser_tool_selector.h"

#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

#include <cmath>

CLaserToolSelector::CLaserToolSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(64.0f, 64.0f)),
	m_IsHovered(false),
	m_LastFireState(false),
	m_Tool(Tool),
	m_BasePos(Pos),
	m_RotationAngle(0.0f)
{
	if(m_Tool < 0 || m_Tool >= NUM_LASERTOOLS)
		m_Tool = LASERTOOL_ACTIVATE;
	m_ProximityRadius = 32.0f;
	SetShowToAllClients(false);

	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	m_LastFireState = pChr && (pChr->GetCore().m_Input.m_Fire & 1);
}

CLaserToolSelector::~CLaserToolSelector()
{
	for(int Id : m_vLaserIds)
		Server()->SnapFreeId(Id);
}

void CLaserToolSelector::EnsureLaserIds(int Count)
{
	while((int)m_vLaserIds.size() < Count)
		m_vLaserIds.push_back(Server()->SnapNewId());
	while((int)m_vLaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_vLaserIds.back());
		m_vLaserIds.pop_back();
	}
}

vec2 CLaserToolSelector::RotateLocal(vec2 Local) const
{
	const float C = cosf(m_RotationAngle);
	const float S = sinf(m_RotationAngle);
	return vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C);
}

void CLaserToolSelector::Tick()
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	const float Time = Server()->Tick() / (float)Server()->TickSpeed();
	m_Pos = m_BasePos + vec2(0.0f, sinf(Time * 4.0f) * 6.0f);
	m_RotationAngle = m_Tool == LASERTOOL_MOVE ? sinf(Time * 2.0f) * 0.18f : 0.0f;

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
			pController->OnLaserToolSelected(m_OwnerId, m_Tool);
			m_MarkedForDestroy = true;
			return;
		}
	}
	m_LastFireState = CurrentFireState;
}

void CLaserToolSelector::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient) || SnappingClient != m_OwnerId)
		return;
	if(m_Tool == LASERTOOL_MOVE)
		DrawMoveIcon(SnappingClient);
	else
		DrawActivateIcon(SnappingClient);
}

void CLaserToolSelector::DrawActivateIcon(int SnappingClient)
{
	EnsureLaserIds(5);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xFFF060;
	const vec2 A = m_Pos + vec2(-18.0f, -19.0f);
	const vec2 B = m_Pos + vec2(6.0f, -5.0f);
	const vec2 C = m_Pos + vec2(-3.0f, -5.0f);
	const vec2 D = m_Pos + vec2(18.0f, 19.0f);

	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], A, B, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1], B, C, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[2], C, D, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[3], m_Pos + vec2(-25.0f, 23.0f), m_Pos + vec2(25.0f, 23.0f), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos, m_Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
}

void CLaserToolSelector::DrawMoveIcon(int SnappingClient)
{
	EnsureLaserIds(9);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0x66CCFF;
	const vec2 Center = m_Pos;
	const vec2 aDirs[4] = {vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(-1.0f, 0.0f), vec2(0.0f, -1.0f)};

	for(int i = 0; i < 4; i++)
	{
		const vec2 Dir = RotateLocal(aDirs[i]);
		const vec2 Perp(-Dir.y, Dir.x);
		const vec2 End = Center + Dir * 25.0f;
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], Center, End, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4 + i], End, End - Dir * 8.0f + Perp * 5.0f, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[8], Center, Center + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
}
