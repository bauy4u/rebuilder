#include "physical_tool_selector.h"

#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

#include <cmath>

CPhysicalToolSelector::CPhysicalToolSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(64.0f, 64.0f)),
	m_IsHovered(false),
	m_LastFireState(false),
	m_Tool(Tool),
	m_BasePos(Pos),
	m_RotationAngle(0.0f)
{
	if(m_Tool < 0 || m_Tool >= NUM_PHYSICALTOOLS)
		m_Tool = PHYSICALTOOL_WINCH;
	m_ProximityRadius = 32.0f;
	SetShowToAllClients(false);
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	m_LastFireState = pChr && (pChr->GetCore().m_Input.m_Fire & 1);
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

vec2 CPhysicalToolSelector::RotateLocal(vec2 Local) const
{
	const float C = cosf(m_RotationAngle);
	const float S = sinf(m_RotationAngle);
	return vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C);
}

void CPhysicalToolSelector::Tick()
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	const float t = Server()->Tick() / (float)Server()->TickSpeed();
	m_Pos = m_BasePos + vec2(0.0f, sinf(t * 4.0f) * 6.0f);
	m_RotationAngle = 0.0f;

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
	if(m_Tool == PHYSICALTOOL_SEAT)
		DrawSeatIcon(SnappingClient);
	else if(m_Tool == PHYSICALTOOL_THRUSTER)
		DrawThrusterIcon(SnappingClient);
	else if(m_Tool == PHYSICALTOOL_WHEEL)
		DrawWheelIcon(SnappingClient);
	else if(m_Tool == PHYSICALTOOL_HINGE)
		DrawHingeIcon(SnappingClient);
	else if(m_Tool == PHYSICALTOOL_SLIDER)
		DrawSliderIcon(SnappingClient);
	else if(m_Tool == PHYSICALTOOL_WEIGHT)
		DrawWeightIcon(SnappingClient);
	else if(m_Tool == PHYSICALTOOL_ROTOR)
		DrawRotorIcon(SnappingClient);
	else
		DrawWinchIcon(SnappingClient);
}

void CPhysicalToolSelector::DrawWinchIcon(int SnappingClient)
{
	EnsureLaserIds(6);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xD0D0D0;
	const float Time = Server()->Tick() / (float)Server()->TickSpeed();
	const float TwoPi = 6.28318530718f;

	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], m_Pos, m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	for(int i = 0; i < 5; i++)
	{
		const float Angle = Time * 2.8f + i * TwoPi / 5.0f;
		const vec2 Radial = vec2(cosf(Angle), sinf(Angle));
		const vec2 Tangent = vec2(-Radial.y, Radial.x);
		const vec2 PelletPos = m_Pos + RotateLocal(Radial * 23.0f);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1 + i], PelletPos, PelletPos + RotateLocal(Tangent),
			Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	}
}

void CPhysicalToolSelector::DrawSeatIcon(int SnappingClient)
{
	EnsureLaserIds(2);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0x66CCFF;

	const vec2 SeatJoint = m_Pos + RotateLocal(vec2(-14.0f, 13.0f));
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], SeatJoint, m_Pos + RotateLocal(vec2(18.0f, 13.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1], SeatJoint, m_Pos + RotateLocal(vec2(-25.0f, -18.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
}

void CPhysicalToolSelector::DrawThrusterIcon(int SnappingClient)
{
	EnsureLaserIds(8);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xFFCC66;

	const vec2 LongA = m_Pos + RotateLocal(vec2(-22.0f, -16.0f));
	const vec2 LongB = m_Pos + RotateLocal(vec2(-22.0f, 16.0f));
	const vec2 ShortA = m_Pos + RotateLocal(vec2(18.0f, -8.0f));
	const vec2 ShortB = m_Pos + RotateLocal(vec2(18.0f, 8.0f));
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], LongA, LongB, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1], LongA, ShortA, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[2], LongB, ShortB, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[3], ShortA, ShortB, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);

	const vec2 Corners[] = {LongA, LongB, ShortB, ShortA};
	for(int i = 0; i < 4; i++)
	{
		vec2 CornerDir = Corners[i] - m_Pos;
		if(length_squared(CornerDir) > 0.0001f)
			CornerDir = normalize(CornerDir);
		else
			CornerDir = vec2(1.0f, 0.0f);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4 + i], Corners[i], Corners[i] + CornerDir,
			Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
}

void CPhysicalToolSelector::DrawWheelIcon(int SnappingClient)
{
	EnsureLaserIds(13);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xA6E36A;
	const float Spin = Server()->Tick() * 0.055f;
	constexpr int Segments = 12;
	for(int i = 0; i < Segments; i++)
	{
		const float A = Spin + i * 6.28318530718f / Segments;
		const float B = Spin + (i + 1) * 6.28318530718f / Segments;
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i],
			m_Pos + RotateLocal(vec2(cosf(A), sinf(A)) * 19.0f),
			m_Pos + RotateLocal(vec2(cosf(B), sinf(B)) * 19.0f),
			Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[12], m_Pos, m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
}

void CPhysicalToolSelector::DrawHingeIcon(int SnappingClient)
{
	EnsureLaserIds(9);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xFFD166;

	const vec2 BackOffset(-7.0f, 7.0f);
	const vec2 FrontOffset(7.0f, -7.0f);
	const vec2 aBack[4] = {
		m_Pos + RotateLocal(BackOffset + vec2(-15.0f, -15.0f)),
		m_Pos + RotateLocal(BackOffset + vec2(15.0f, -15.0f)),
		m_Pos + RotateLocal(BackOffset + vec2(15.0f, 15.0f)),
		m_Pos + RotateLocal(BackOffset + vec2(-15.0f, 15.0f))};
	const vec2 aFront[4] = {
		m_Pos + RotateLocal(FrontOffset + vec2(-15.0f, -15.0f)),
		m_Pos + RotateLocal(FrontOffset + vec2(15.0f, -15.0f)),
		m_Pos + RotateLocal(FrontOffset + vec2(15.0f, 15.0f)),
		m_Pos + RotateLocal(FrontOffset + vec2(-15.0f, 15.0f))};
	for(int i = 0; i < 4; i++)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], aBack[i], aBack[(i + 1) % 4], Server()->Tick(), -1, LASERTYPE_RIFLE, 0, 0x607080);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4 + i], aFront[i], aFront[(i + 1) % 4], Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[8], m_Pos, m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, 0xFFFFFF);
}

void CPhysicalToolSelector::DrawSliderIcon(int SnappingClient)
{
	EnsureLaserIds(7);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xBFE9FF;
	const vec2 RailA = m_Pos + RotateLocal(vec2(-27.0f, 0.0f));
	const vec2 RailB = m_Pos + RotateLocal(vec2(27.0f, 0.0f));
	const vec2 CarL = m_Pos + RotateLocal(vec2(-10.0f, -13.0f));
	const vec2 CarR = m_Pos + RotateLocal(vec2(10.0f, -13.0f));
	const vec2 CarLB = m_Pos + RotateLocal(vec2(-10.0f, 13.0f));
	const vec2 CarRB = m_Pos + RotateLocal(vec2(10.0f, 13.0f));

	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], RailA, RailB, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1], RailA + RotateLocal(vec2(0.0f, -7.0f)), RailA + RotateLocal(vec2(0.0f, 7.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[2], RailB + RotateLocal(vec2(0.0f, -7.0f)), RailB + RotateLocal(vec2(0.0f, 7.0f)), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[3], CarL, CarR, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], CarRB, CarLB, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], CarL, CarLB, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], CarR, CarRB, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
}

void CPhysicalToolSelector::DrawWeightIcon(int SnappingClient)
{
	EnsureLaserIds(9);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0x66CCFF;
	const vec2 PlateL = m_Pos + RotateLocal(vec2(-25.0f, 16.0f));
	const vec2 PlateR = m_Pos + RotateLocal(vec2(25.0f, 16.0f));
	const vec2 TopL = m_Pos + RotateLocal(vec2(-17.0f, 5.0f));
	const vec2 TopR = m_Pos + RotateLocal(vec2(17.0f, 5.0f));
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[0], PlateL, PlateR, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[1], TopL, TopR, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[2], PlateL, TopL, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[3], PlateR, TopR, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);

	const vec2 PinBase = m_Pos + RotateLocal(vec2(0.0f, 5.0f));
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + RotateLocal(vec2(0.0f, -21.0f)), PinBase, Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + RotateLocal(vec2(-13.0f, -21.0f)), m_Pos + RotateLocal(vec2(13.0f, -21.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + RotateLocal(vec2(-13.0f, -21.0f)), m_Pos + RotateLocal(vec2(-8.0f, -10.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + RotateLocal(vec2(13.0f, -21.0f)), m_Pos + RotateLocal(vec2(8.0f, -10.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[8], m_Pos + RotateLocal(vec2(-8.0f, -10.0f)), m_Pos + RotateLocal(vec2(8.0f, -10.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
}

void CPhysicalToolSelector::DrawRotorIcon(int SnappingClient)
{
	EnsureLaserIds(12);

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = m_IsHovered ? 0xFFFFFF : 0xBFE9FF;
	const vec2 BackOffset(-7.0f, 7.0f);
	const vec2 FrontOffset(7.0f, -7.0f);
	const vec2 aBack[4] = {
		m_Pos + RotateLocal(BackOffset + vec2(-15.0f, -15.0f)),
		m_Pos + RotateLocal(BackOffset + vec2(15.0f, -15.0f)),
		m_Pos + RotateLocal(BackOffset + vec2(15.0f, 15.0f)),
		m_Pos + RotateLocal(BackOffset + vec2(-15.0f, 15.0f))};
	const vec2 aFront[4] = {
		m_Pos + RotateLocal(FrontOffset + vec2(-15.0f, -15.0f)),
		m_Pos + RotateLocal(FrontOffset + vec2(15.0f, -15.0f)),
		m_Pos + RotateLocal(FrontOffset + vec2(15.0f, 15.0f)),
		m_Pos + RotateLocal(FrontOffset + vec2(-15.0f, 15.0f))};
	for(int i = 0; i < 4; i++)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], aBack[i], aBack[(i + 1) % 4], Server()->Tick(), -1, LASERTYPE_RIFLE, 0, 0x607080);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4 + i], aFront[i], aFront[(i + 1) % 4], Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	}
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[8], m_Pos, m_Pos + RotateLocal(vec2(1.0f, 0.0f)), Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, 0xFFFFFF);
	const float Angle = Server()->Tick() * 0.045f;
	const vec2 Arm(cosf(Angle), sinf(Angle));
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[9], m_Pos, m_Pos + RotateLocal(Arm * 24.0f), Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[10], m_Pos + RotateLocal(vec2(-10.0f, 21.0f)), m_Pos + RotateLocal(vec2(10.0f, 21.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_vLaserIds[11], m_Pos + RotateLocal(vec2(14.0f, 18.0f)), m_Pos + RotateLocal(vec2(18.0f, 14.0f)), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
}
