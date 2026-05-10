#include "flowing_freeze.h"

#include "character.h"

#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

#include <algorithm>
#include <cmath>

static constexpr int FLOW_INTERVAL_TICKS = 20;
static constexpr int MAX_FLOW_LEVEL = 6;

CFlowingFreeze::CFlowingFreeze(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Level) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_FLAG, Pos, 16),
	m_OwnerId(OwnerId),
	m_Level(std::clamp(Level, 0, MAX_FLOW_LEVEL)),
	m_NextFlowTick(0)
{
	for(int i = 0; i < 4; i++)
		m_LaserIds[i] = Server()->SnapNewId();
	m_NextFlowTick = Server()->Tick() + FLOW_INTERVAL_TICKS;
	GameWorld()->InsertEntity(this);
}

CFlowingFreeze::~CFlowingFreeze()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController)
		pController->UnregisterFlowingFreeze(this);

	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CFlowingFreeze::TryFlowTo(int Dx, int Dy, int Level)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return;

	const int Gx = (int)floor(m_Pos.x / 32.0f) + Dx;
	const int Gy = (int)floor(m_Pos.y / 32.0f) + Dy;
	pController->SpawnFlowingFreeze(m_OwnerId, Gx, Gy, Level);
}

void CFlowingFreeze::Flow()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return;

	const int Gx = (int)floor(m_Pos.x / 32.0f);
	const int Gy = (int)floor(m_Pos.y / 32.0f);
	if(pController->CanFlowingFreezeOccupyGrid(Gx, Gy + 1))
	{
		TryFlowTo(0, 1, 0);
		return;
	}
	if(pController->GetFlowingFreezeAtGrid(Gx, Gy + 1))
		return;

	if(m_Level >= MAX_FLOW_LEVEL)
		return;

	TryFlowTo(-1, 0, m_Level + 1);
	TryFlowTo(1, 0, m_Level + 1);
}

void CFlowingFreeze::FreezeCharacters()
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);

	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive() || !pChar->GetPlayer())
			continue;
		if(pController && !pController->IsBlockVisibleTo(m_OwnerId, pChar->GetPlayer()->GetCid()))
			continue;
		if(distance(pChar->GetPos(), m_Pos) < 22.0f)
			pChar->Freeze(3);
	}
}

void CFlowingFreeze::Tick()
{
	FreezeCharacters();

	if(Server()->Tick() < m_NextFlowTick)
		return;
	m_NextFlowTick = Server()->Tick() + FLOW_INTERVAL_TICKS;
	Flow();
}

void CFlowingFreeze::Snap(int SnappingClient)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;
	if(NetworkClipped(SnappingClient))
		return;

	const int Version = GameServer()->GetClientVersion(SnappingClient);
	const vec2 Half(16.0f, 16.0f);
	const vec2 Corners[4] = {
		m_Pos + vec2(-Half.x, -Half.y),
		m_Pos + vec2(Half.x, -Half.y),
		m_Pos + vec2(Half.x, Half.y),
		m_Pos + vec2(-Half.x, Half.y)};
	const int Color = 0xFF0000;
	const int Gx = (int)floor(m_Pos.x / 32.0f);
	const int Gy = (int)floor(m_Pos.y / 32.0f);
	const int Dx[4] = {0, 1, 0, -1};
	const int Dy[4] = {-1, 0, 1, 0};

	for(int i = 0; i < 4; i++)
	{
		CFlowingFreeze *pNeighbor = pController ? pController->GetFlowingFreezeAtGrid(Gx + Dx[i], Gy + Dy[i]) : nullptr;
		if(pNeighbor && pNeighbor->GetOwnerId() == m_OwnerId)
			continue;
		const int Next = (i + 1) % 4;
		if(NetworkClippedLine(SnappingClient, Corners[i], Corners[Next]))
			continue;
		GameServer()->SnapLaserObject(
			CSnapContext(Version, Server()->IsSixup(SnappingClient), SnappingClient),
			m_LaserIds[i],
			Corners[i],
			Corners[Next],
			Server()->Tick(),
			-1,
			LASERTYPE_FREEZE,
			0,
			Color);
	}
}
