#include "signal_tool_selector.h"

#include <cmath>
#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CSignalToolSelector::CSignalToolSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(60.0f, 60.0f)),
	m_IsHovered(false),
	m_LastFireState(false),
	m_Tool(Tool),
	m_BasePos(Pos),
	m_RotationAngle(0.0f)
{
	if(m_Tool < 0 || m_Tool >= NUM_SIGNALTOOLS)
		m_Tool = SIGNALTOOL_PRESSURE;
	m_ProximityRadius = 30.0f;
	SetShowToAllClients(false);
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	m_LastFireState = pChr && (pChr->GetCore().m_Input.m_Fire & 1);
}

CSignalToolSelector::~CSignalToolSelector()
{
	for(int Id : m_vLaserIds)
		Server()->SnapFreeId(Id);
}

void CSignalToolSelector::EnsureLaserIds(int Count)
{
	while((int)m_vLaserIds.size() < Count)
		m_vLaserIds.push_back(Server()->SnapNewId());
	while((int)m_vLaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_vLaserIds.back());
		m_vLaserIds.pop_back();
	}
}

vec2 CSignalToolSelector::RotateLocal(vec2 Local) const
{
	const float C = cosf(m_RotationAngle);
	const float S = sinf(m_RotationAngle);
	return vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C);
}

void CSignalToolSelector::Tick()
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	const float t = Server()->Tick() / (float)Server()->TickSpeed();
	m_Pos = m_BasePos + vec2(0.0f, sinf(t * 4.0f) * 6.0f);
	m_RotationAngle = fmodf(t * 1.7f + m_Tool * 0.35f, 6.28318530718f);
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
			pController->OnSignalToolSelected(m_OwnerId, m_Tool);
			m_MarkedForDestroy = true;
			return;
		}
	}
	m_LastFireState = CurrentFireState;
}

void CSignalToolSelector::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient) || SnappingClient != m_OwnerId)
		return;
	DrawIcon(SnappingClient);
}

void CSignalToolSelector::DrawIcon(int SnappingClient)
{
	EnsureLaserIds(8);
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xBFE9FF;
	constexpr float TwoPi = 6.28318530718f;
	for(int i = 0; i < 4; i++)
	{
		const float A = i * TwoPi / 4.0f + 0.78539816f;
		const float B = (i + 1) * TwoPi / 4.0f + 0.78539816f;
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], m_Pos + RotateLocal(vec2(cosf(A), sinf(A)) * 18.0f), m_Pos + RotateLocal(vec2(cosf(B), sinf(B)) * 18.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	if(m_Tool == SIGNALTOOL_PRESSURE)
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-13.0f, 0.0f)), m_Pos + RotateLocal(vec2(13.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	else if(m_Tool == SIGNALTOOL_SWITCH)
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-10.0f, 10.0f)), m_Pos + RotateLocal(vec2(10.0f, -10.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	else if(m_Tool == SIGNALTOOL_BUTTON)
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos, m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	else if(m_Tool == SIGNALTOOL_INVERTER)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, 0.0f)), m_Pos + RotateLocal(vec2(0.0f, -12.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(0.0f, -12.0f)), m_Pos + RotateLocal(vec2(12.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_REPEATER)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-13.0f, -5.0f)), m_Pos + RotateLocal(vec2(13.0f, -5.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-13.0f, 5.0f)), m_Pos + RotateLocal(vec2(13.0f, 5.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_THRESHOLD)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, 8.0f)), m_Pos + RotateLocal(vec2(0.0f, -8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(0.0f, -8.0f)), m_Pos + RotateLocal(vec2(12.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-10.0f, 8.0f)), m_Pos + RotateLocal(vec2(10.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_REGULATOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-11.0f, -8.0f)), m_Pos + RotateLocal(vec2(11.0f, -8.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-11.0f, 8.0f)), m_Pos + RotateLocal(vec2(11.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-8.0f, -11.0f)), m_Pos + RotateLocal(vec2(-8.0f, 11.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(8.0f, -11.0f)), m_Pos + RotateLocal(vec2(8.0f, 11.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_DISPLAY)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-13.0f, -8.0f)), m_Pos + RotateLocal(vec2(13.0f, -8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-13.0f, 8.0f)), m_Pos + RotateLocal(vec2(13.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-7.0f, 0.0f)), m_Pos + RotateLocal(vec2(-6.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(7.0f, 0.0f)), m_Pos + RotateLocal(vec2(8.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_CAPACITOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, -10.0f)), m_Pos + RotateLocal(vec2(-12.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(12.0f, -10.0f)), m_Pos + RotateLocal(vec2(12.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-5.0f, 0.0f)), m_Pos + RotateLocal(vec2(5.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_RESISTOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-13.0f, 0.0f)), m_Pos + RotateLocal(vec2(-6.0f, -7.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-6.0f, -7.0f)), m_Pos + RotateLocal(vec2(0.0f, 7.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(0.0f, 7.0f)), m_Pos + RotateLocal(vec2(6.0f, -7.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(6.0f, -7.0f)), m_Pos + RotateLocal(vec2(13.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_PULSE)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-13.0f, 8.0f)), m_Pos + RotateLocal(vec2(-5.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-5.0f, 8.0f)), m_Pos + RotateLocal(vec2(-5.0f, -8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-5.0f, -8.0f)), m_Pos + RotateLocal(vec2(7.0f, -8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(7.0f, -8.0f)), m_Pos + RotateLocal(vec2(7.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_CLOCK)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos, m_Pos + RotateLocal(vec2(0.0f, -11.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos, m_Pos + RotateLocal(vec2(10.0f, 4.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-1.0f, 0.0f)), m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_DISTANCE_SENSOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, 10.0f)), m_Pos + RotateLocal(vec2(12.0f, -10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-4.0f, 10.0f)), m_Pos + RotateLocal(vec2(12.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(12.0f, -10.0f)), m_Pos + RotateLocal(vec2(12.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_VELOCITY_SENSOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-14.0f, 8.0f)), m_Pos + RotateLocal(vec2(4.0f, 8.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(4.0f, 8.0f)), m_Pos + RotateLocal(vec2(-2.0f, 2.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(4.0f, 8.0f)), m_Pos + RotateLocal(vec2(-2.0f, 14.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(-10.0f, -8.0f)), m_Pos + RotateLocal(vec2(12.0f, -8.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_ANGLE_SENSOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, 10.0f)), m_Pos, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos, m_Pos + RotateLocal(vec2(12.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos, m_Pos + RotateLocal(vec2(0.0f, -13.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_RANDOMIZER)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, -9.0f)), m_Pos + RotateLocal(vec2(-2.0f, 1.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-2.0f, 1.0f)), m_Pos + RotateLocal(vec2(-12.0f, 11.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(4.0f, -11.0f)), m_Pos + RotateLocal(vec2(12.0f, -3.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(4.0f, 9.0f)), m_Pos + RotateLocal(vec2(12.0f, 1.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_LATCH)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-12.0f, -10.0f)), m_Pos + RotateLocal(vec2(-12.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-12.0f, -10.0f)), m_Pos + RotateLocal(vec2(4.0f, -10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(4.0f, -10.0f)), m_Pos + RotateLocal(vec2(4.0f, 10.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(4.0f, 0.0f)), m_Pos + RotateLocal(vec2(13.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(-13.0f, 0.0f)), m_Pos + RotateLocal(vec2(13.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos, m_Pos + RotateLocal(vec2(0.0f, -13.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos, m_Pos + RotateLocal(vec2(0.0f, 13.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
}
