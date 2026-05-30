#include "builder_signal.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_seat.h"
#include "builder_thruster.h"
#include "builder_wheel.h"
#include "builder_winch.h"

#include <algorithm>
#include <cmath>
#include <game/generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

CBuilderSignal::CBuilderSignal(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool, bool Preview) :
	CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(30.0f, 30.0f)),
	m_Tool(Tool),
	m_InputStrength(0),
	m_OutputStrength(0),
	m_StoredStrength(0),
	m_LastInputStrength(0),
	m_LastStateCommitTick(-1),
	m_Toggled(false),
	m_PulseUntilTick(0)
{
	if(m_Tool < 0 || m_Tool >= NUM_SIGNALTOOLS)
		m_Tool = SIGNALTOOL_PRESSURE;
	m_ProximityRadius = 20.0f;
	SetShowToAllClients(false);
	SetPreviewColor(0xBFE9FF);
	if(!Preview)
		SetState(STATE_PLACED);
	m_Pos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

CBuilderSignal::~CBuilderSignal()
{
	for(int Id : m_vLaserIds)
		Server()->SnapFreeId(Id);
}

void CBuilderSignal::EnsureLaserIds(int Count)
{
	while((int)m_vLaserIds.size() < Count)
		m_vLaserIds.push_back(Server()->SnapNewId());
	while((int)m_vLaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_vLaserIds.back());
		m_vLaserIds.pop_back();
	}
}

bool CBuilderSignal::CanSignalInput() const
{
	return m_Tool == SIGNALTOOL_SPLITTER || m_Tool == SIGNALTOOL_INVERTER ||
		m_Tool == SIGNALTOOL_REPEATER || m_Tool == SIGNALTOOL_THRESHOLD ||
		m_Tool == SIGNALTOOL_REGULATOR || m_Tool == SIGNALTOOL_DISPLAY ||
		m_Tool == SIGNALTOOL_CAPACITOR || m_Tool == SIGNALTOOL_RESISTOR ||
		m_Tool == SIGNALTOOL_PULSE;
}

bool CBuilderSignal::CanSignalOutput() const
{
	return true;
}

bool CBuilderSignal::IsSignalSource() const
{
	return m_Tool == SIGNALTOOL_PRESSURE || m_Tool == SIGNALTOOL_SWITCH ||
		m_Tool == SIGNALTOOL_BUTTON || m_Tool == SIGNALTOOL_CLOCK;
}

void CBuilderSignal::SetSignalInput(int Strength)
{
	m_InputStrength = maximum(m_InputStrength, std::clamp(Strength, 0, 100));
}

int CBuilderSignal::GetAdjacentThreshold()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return 50;

	const int Gx = (int)floor(m_Pos.x / 32.0f);
	const int Gy = (int)floor(m_Pos.y / 32.0f);
	int Threshold = 50;
	for(int i = 0; i < 4; i++)
	{
		const int Dx = i == 0 ? 1 : i == 1 ? -1 : 0;
		const int Dy = i == 2 ? 1 : i == 3 ? -1 : 0;
		CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx + Dx, Gy + Dy);
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
			continue;
		if(pBlock->GetBlockType() == 1)
			Threshold = maximum(Threshold, 90);
		else if(pBlock->GetBlockType() == 2)
			Threshold = maximum(Threshold, 75);
		else if(pBlock->GetBlockType() == 0)
			Threshold = minimum(Threshold, 25);
	}
	return Threshold;
}

bool CBuilderSignal::HasAdjacentFullStrengthSource()
{
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
		if(!pSignal || pSignal == this || pSignal->IsMarkedForDestroy() || !pSignal->IsPlaced() ||
			!pSignal->CanSignalOutput() || pSignal->GetSignalTool() == SIGNALTOOL_REGULATOR)
			continue;
		pSignal->RefreshSignalOutput();
		if(pSignal->GetSignalOutputStrength() < 100)
			continue;
		const vec2 Delta = pSignal->GetAttachPos() - m_Pos;
		const bool Horizontal = absolute(absolute(Delta.x) - 32.0f) <= 2.0f && absolute(Delta.y) <= 2.0f;
		const bool Vertical = absolute(absolute(Delta.y) - 32.0f) <= 2.0f && absolute(Delta.x) <= 2.0f;
		if(Horizontal || Vertical)
			return true;
	}
	return false;
}

void CBuilderSignal::RefreshSignalOutput()
{
	bool PressureActive = false;
	if(m_Tool == SIGNALTOOL_PRESSURE)
	{
		for(CCharacter *pChr = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
			pChr; pChr = (CCharacter *)pChr->TypeNext())
		{
			if(!pChr->IsAlive())
				continue;
			const vec2 Pos = pChr->GetPos();
			if(absolute(Pos.x - m_Pos.x) <= 16.0f && absolute(Pos.y - m_Pos.y) <= 28.0f)
			{
				PressureActive = true;
				break;
			}
		}
	}

	if(m_Tool == SIGNALTOOL_PRESSURE)
		m_OutputStrength = PressureActive ? 100 : 0;
	else if(m_Tool == SIGNALTOOL_SWITCH)
		m_OutputStrength = m_Toggled ? 100 : 0;
	else if(m_Tool == SIGNALTOOL_BUTTON)
		m_OutputStrength = Server()->Tick() < m_PulseUntilTick ? 100 : 0;
	else if(m_Tool == SIGNALTOOL_CLOCK)
	{
		const int HalfPeriod = maximum(1, Server()->TickSpeed() / 2);
		m_OutputStrength = ((Server()->Tick() / HalfPeriod) % 2) == 0 ? 100 : 0;
	}
	else if(m_Tool == SIGNALTOOL_INVERTER)
		m_OutputStrength = 100 - std::clamp(m_InputStrength, 0, 100);
	else if(m_Tool == SIGNALTOOL_REPEATER)
		m_OutputStrength = m_InputStrength > 0 ? 100 : 0;
	else if(m_Tool == SIGNALTOOL_THRESHOLD)
		m_OutputStrength = m_InputStrength >= GetAdjacentThreshold() ? 100 : 0;
	else if(m_Tool == SIGNALTOOL_REGULATOR)
		m_OutputStrength = m_InputStrength > 0 ? m_InputStrength : (HasAdjacentFullStrengthSource() ? 100 : 0);
	else if(m_Tool == SIGNALTOOL_DISPLAY)
		m_OutputStrength = m_InputStrength;
	else if(m_Tool == SIGNALTOOL_CAPACITOR)
		m_OutputStrength = m_StoredStrength;
	else if(m_Tool == SIGNALTOOL_RESISTOR)
		m_OutputStrength = (std::clamp(m_InputStrength, 0, 100) + 1) / 2;
	else if(m_Tool == SIGNALTOOL_PULSE)
		m_OutputStrength = Server()->Tick() < m_PulseUntilTick ? m_StoredStrength : 0;
	else
		m_OutputStrength = m_InputStrength;
}

void CBuilderSignal::CommitSignalState()
{
	if((m_Tool != SIGNALTOOL_CAPACITOR && m_Tool != SIGNALTOOL_PULSE) || m_LastStateCommitTick == Server()->Tick())
		return;
	m_LastStateCommitTick = Server()->Tick();
	if(m_Tool == SIGNALTOOL_CAPACITOR)
	{
		const int Target = m_InputStrength > 0 ? m_InputStrength : 0;
		const int Step = m_InputStrength > 0 ? 2 : 1;
		if(m_StoredStrength < Target)
			m_StoredStrength = minimum(Target, m_StoredStrength + Step);
		else if(m_StoredStrength > Target)
			m_StoredStrength = maximum(Target, m_StoredStrength - Step);
		m_StoredStrength = std::clamp(m_StoredStrength, 0, 100);
		m_OutputStrength = m_StoredStrength;
		return;
	}
	if(m_Tool == SIGNALTOOL_PULSE)
	{
		if(m_InputStrength > 0 && m_LastInputStrength <= 0)
		{
			m_StoredStrength = std::clamp(m_InputStrength, 0, 100);
			m_PulseUntilTick = Server()->Tick() + maximum(2, Server()->TickSpeed() / 5);
		}
		m_LastInputStrength = m_InputStrength;
		m_OutputStrength = Server()->Tick() < m_PulseUntilTick ? m_StoredStrength : 0;
	}
}

bool CBuilderSignal::Trigger(int ClientId)
{
	if(m_Tool == SIGNALTOOL_SWITCH)
	{
		m_Toggled = !m_Toggled;
		RefreshSignalOutput();
		return true;
	}
	if(m_Tool == SIGNALTOOL_BUTTON)
	{
		m_PulseUntilTick = Server()->Tick() + Server()->TickSpeed() / 2;
		RefreshSignalOutput();
		return true;
	}
	return false;
}

bool CBuilderSignal::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
{
	const vec2 Delta = To - From;
	const float LenSq = length_squared(Delta);
	float t = 0.0f;
	if(LenSq > 0.0001f)
		t = std::clamp(dot(m_Pos - From, Delta) / LenSq, 0.0f, 1.0f);
	const vec2 Closest = From + Delta * t;
	if(distance(m_Pos, Closest) > 24.0f)
		return false;
	if(pOutHit)
		*pOutHit = m_Pos;
	return true;
}

void CBuilderSignal::Tick()
{
	if(m_State == STATE_PREVIEW)
	{
		CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
		if(pController && pController->ShouldSuppressPreviewPlacement(m_OwnerId))
			return;
		CPreviewableEntity::Tick();
		return;
	}

	RefreshSignalOutput();
}

void CBuilderSignal::Snap(int SnappingClient)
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
		DrawSignal(SnappingClient, true);
		return;
	}

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	DrawSignal(SnappingClient, false);
}

void CBuilderSignal::DrawSevenSegmentDigit(const CSnapContext &Ctx, int &IdIndex, vec2 Origin, int Digit, int Color)
{
	static const int s_aMasks[10] = {
		0x3F, // 0
		0x06, // 1
		0x5B, // 2
		0x4F, // 3
		0x66, // 4
		0x6D, // 5
		0x7D, // 6
		0x07, // 7
		0x7F, // 8
		0x6F, // 9
	};
	const vec2 aSegments[7][2] = {
		{vec2(5.0f, 0.0f), vec2(25.0f, 0.0f)},
		{vec2(30.0f, 5.0f), vec2(30.0f, 20.0f)},
		{vec2(30.0f, 28.0f), vec2(30.0f, 43.0f)},
		{vec2(5.0f, 48.0f), vec2(25.0f, 48.0f)},
		{vec2(0.0f, 28.0f), vec2(0.0f, 43.0f)},
		{vec2(0.0f, 5.0f), vec2(0.0f, 20.0f)},
		{vec2(5.0f, 24.0f), vec2(25.0f, 24.0f)},
	};

	const int Mask = s_aMasks[std::clamp(Digit, 0, 9)];
	for(int Segment = 0; Segment < 7; Segment++)
	{
		if((Mask & (1 << Segment)) == 0)
			continue;
		const vec2 From = Origin + aSegments[Segment][0];
		const vec2 To = Origin + aSegments[Segment][1];
		for(int Step = 0; Step < 3; Step++)
		{
			const float t = 0.2f + Step * 0.3f;
			const vec2 Pos = From + (To - From) * t;
			CNetObj_Projectile *pProj = Server()->SnapNewItem<CNetObj_Projectile>(m_vLaserIds[IdIndex++]);
			if(!pProj)
				continue;
			pProj->m_X = (int)Pos.x;
			pProj->m_Y = (int)Pos.y;
			pProj->m_VelX = 0;
			pProj->m_VelY = 0;
			pProj->m_StartTick = Server()->Tick();
			pProj->m_Type = WEAPON_HAMMER;
		}
	}
}

void CBuilderSignal::DrawStrengthDisplay(const CSnapContext &Ctx, int StartId, int Color)
{
	(void)Color;
	int IdIndex = StartId;
	const int Value = std::clamp(m_InputStrength, 0, 99);
	const int Tens = (Value / 10) % 10;
	const int Ones = Value % 10;
	const vec2 Base = m_Pos + vec2(-35.0f, -88.0f);
	DrawSevenSegmentDigit(Ctx, IdIndex, Base, Tens, Color);
	DrawSevenSegmentDigit(Ctx, IdIndex, Base + vec2(40.0f, 0.0f), Ones, Color);
}

void CBuilderSignal::DrawSignal(int SnappingClient, bool Preview)
{
	EnsureLaserIds(m_Tool == SIGNALTOOL_DISPLAY ? 48 : 8);
	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const bool Active = m_Tool == SIGNALTOOL_DISPLAY ? m_InputStrength > 0 : m_OutputStrength > 0;
	const int Color = Preview ? 0xFFFFFF : (Active ? 0xBFE9FF : 0x606060);
	const int RifleType = PreviewAwareLaserType(Preview, LASERTYPE_RIFLE);
	const int ShotgunType = PreviewAwareLaserType(Preview, LASERTYPE_SHOTGUN);
	constexpr float TwoPi = 6.28318530718f;
	for(int i = 0; i < 4; i++)
	{
		const float A = i * TwoPi / 4.0f + 0.78539816f;
		const float B = (i + 1) * TwoPi / 4.0f + 0.78539816f;
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[i], m_Pos + vec2(cosf(A), sinf(A)) * 18.0f, m_Pos + vec2(cosf(B), sinf(B)) * 18.0f, Server()->Tick(), -1, RifleType, 0, Color);
	}
	if(m_Tool == SIGNALTOOL_PRESSURE)
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-13.0f, 0.0f), m_Pos + vec2(13.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	else if(m_Tool == SIGNALTOOL_SWITCH)
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-10.0f, 10.0f), m_Pos + vec2(10.0f, -10.0f), Server()->Tick(), -1, ShotgunType, 0, Color);
	else if(m_Tool == SIGNALTOOL_BUTTON)
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos, m_Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	else if(m_Tool == SIGNALTOOL_INVERTER)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-12.0f, 0.0f), m_Pos + vec2(0.0f, -12.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(0.0f, -12.0f), m_Pos + vec2(12.0f, 0.0f), Server()->Tick(), -1, RifleType, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_REPEATER)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-13.0f, -5.0f), m_Pos + vec2(13.0f, -5.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(-13.0f, 5.0f), m_Pos + vec2(13.0f, 5.0f), Server()->Tick(), -1, RifleType, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_THRESHOLD)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-12.0f, 8.0f), m_Pos + vec2(0.0f, -8.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(0.0f, -8.0f), m_Pos + vec2(12.0f, 8.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + vec2(-10.0f, 8.0f), m_Pos + vec2(10.0f, 8.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_REGULATOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-11.0f, -8.0f), m_Pos + vec2(11.0f, -8.0f), Server()->Tick(), -1, ShotgunType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(-11.0f, 8.0f), m_Pos + vec2(11.0f, 8.0f), Server()->Tick(), -1, ShotgunType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + vec2(-8.0f, -11.0f), m_Pos + vec2(-8.0f, 11.0f), Server()->Tick(), -1, ShotgunType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + vec2(8.0f, -11.0f), m_Pos + vec2(8.0f, 11.0f), Server()->Tick(), -1, ShotgunType, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_DISPLAY)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-15.0f, -11.0f), m_Pos + vec2(15.0f, -11.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(-15.0f, 11.0f), m_Pos + vec2(15.0f, 11.0f), Server()->Tick(), -1, RifleType, 0, Color);
		DrawStrengthDisplay(Ctx, 6, Color);
	}
	else if(m_Tool == SIGNALTOOL_CAPACITOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-12.0f, -10.0f), m_Pos + vec2(-12.0f, 10.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(12.0f, -10.0f), m_Pos + vec2(12.0f, 10.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + vec2(-5.0f, 0.0f), m_Pos + vec2(5.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_RESISTOR)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-13.0f, 0.0f), m_Pos + vec2(-6.0f, -7.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(-6.0f, -7.0f), m_Pos + vec2(0.0f, 7.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + vec2(0.0f, 7.0f), m_Pos + vec2(6.0f, -7.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + vec2(6.0f, -7.0f), m_Pos + vec2(13.0f, 0.0f), Server()->Tick(), -1, RifleType, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_PULSE)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-13.0f, 8.0f), m_Pos + vec2(-5.0f, 8.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos + vec2(-5.0f, 8.0f), m_Pos + vec2(-5.0f, -8.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + vec2(-5.0f, -8.0f), m_Pos + vec2(7.0f, -8.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[7], m_Pos + vec2(7.0f, -8.0f), m_Pos + vec2(7.0f, 8.0f), Server()->Tick(), -1, RifleType, 0, Color);
	}
	else if(m_Tool == SIGNALTOOL_CLOCK)
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos, m_Pos + vec2(0.0f, -11.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos, m_Pos + vec2(10.0f, 4.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos + vec2(-1.0f, 0.0f), m_Pos + vec2(1.0f, 0.0f), Server()->Tick(), -1, LASERTYPE_FREEZE, 0, Color);
	}
	else
	{
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[4], m_Pos + vec2(-13.0f, 0.0f), m_Pos + vec2(13.0f, 0.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[5], m_Pos, m_Pos + vec2(0.0f, -13.0f), Server()->Tick(), -1, RifleType, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_vLaserIds[6], m_Pos, m_Pos + vec2(0.0f, 13.0f), Server()->Tick(), -1, RifleType, 0, Color);
	}
}

void CBuilderSignal::OnPlaced()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->OnBuilderSignalPlaced(m_OwnerId, m_Pos, this);
}

bool CBuilderSignal::CanPlaceAt(vec2 Pos)
{
	const vec2 GridPos = vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
	if(GameLayerClipped(GridPos))
		return false;
	if(GameServer()->Collision()->TestBox(GridPos, vec2(24.0f, 24.0f)))
		return false;

	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController || pController->GetBlockAtPos(GridPos))
		return false;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
		if(pSignal && pSignal != this && !pSignal->IsMarkedForDestroy() && distance(pSignal->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(pWinch && !pWinch->IsMarkedForDestroy() && distance(pWinch->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(pSeat && !pSeat->IsMarkedForDestroy() && distance(pSeat->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
		if(pThruster && !pThruster->IsMarkedForDestroy() && distance(pThruster->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
		if(pWheel && !pWheel->IsMarkedForDestroy() && distance(pWheel->GetAttachPos(), GridPos) < 24.0f)
			return false;
		CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt);
		if(pHinge && !pHinge->IsMarkedForDestroy() && distance(pHinge->GetAnchorPos(), GridPos) < 24.0f)
			return false;
	}
	return true;
}

void CBuilderSignal::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;
	const vec2 GridPos = vec2(floor(MousePos.x / 32.0f) * 32.0f + 16.0f, floor(MousePos.y / 32.0f) * 32.0f + 16.0f);
	if(distance(m_Pos, GridPos) < 8.0f)
		return;
	m_Pos = GridPos;
}
