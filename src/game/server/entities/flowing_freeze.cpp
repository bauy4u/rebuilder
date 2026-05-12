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

CFlowingFreeze::CFlowingFreeze(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Level, vec2 FlowDir) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_FLAG, Pos, 16),
	m_OwnerId(OwnerId),
	m_Level(std::clamp(Level, 0, MAX_FLOW_LEVEL)),
	m_NextFlowTick(0),
	m_FlowDir(length_squared(FlowDir) > 0.0001f ? normalize(FlowDir) : vec2(0.0f, 1.0f))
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
	pController->SpawnFlowingFreeze(m_OwnerId, Gx, Gy, Level, vec2((float)Dx, (float)Dy));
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
	const int Color = 0xFF0000;
	const int Gx = (int)floor(m_Pos.x / 32.0f);
	const int Gy = (int)floor(m_Pos.y / 32.0f);

	auto GetFreeze = [&](int X, int Y) -> CFlowingFreeze * {
		return pController ? pController->GetFlowingFreezeAtGrid(X, Y) : nullptr;
	};
	auto SameOwnerFreeze = [&](int X, int Y) {
		CFlowingFreeze *pFreeze = GetFreeze(X, Y);
		return pFreeze && pFreeze->GetOwnerId() == m_OwnerId;
	};
	auto TopOffset = [&](int X, int Y) {
		CFlowingFreeze *pFreeze = GetFreeze(X, Y);
		const int Level = pFreeze ? pFreeze->GetLevel() : m_Level;
		return -16.0f + (float)Level * 2.5f;
	};
	auto Center = [](int X, int Y) {
		return vec2(X * 32.0f + 16.0f, Y * 32.0f + 16.0f);
	};
	auto TopExposed = [&](int X, int Y) { return SameOwnerFreeze(X, Y) && !SameOwnerFreeze(X, Y - 1); };
	auto BottomExposed = [&](int X, int Y) { return SameOwnerFreeze(X, Y) && !SameOwnerFreeze(X, Y + 1); };
	auto LeftExposed = [&](int X, int Y) { return SameOwnerFreeze(X, Y) && !SameOwnerFreeze(X - 1, Y); };
	auto RightExposed = [&](int X, int Y) { return SameOwnerFreeze(X, Y) && !SameOwnerFreeze(X + 1, Y); };
	auto SnapLine = [&](int LaserId, vec2 From, vec2 To) {
		if(NetworkClippedLine(SnappingClient, From, To))
			return;
		GameServer()->SnapLaserObject(
			CSnapContext(Version, Server()->IsSixup(SnappingClient), SnappingClient),
			LaserId,
			From,
			To,
			Server()->Tick(),
			-1,
			LASERTYPE_FREEZE,
			0,
			Color);
	};

	if(TopExposed(Gx, Gy) && !TopExposed(Gx - 1, Gy))
	{
		int EndX = Gx;
		while(TopExposed(EndX + 1, Gy))
			EndX++;
		const vec2 From = Center(Gx, Gy) + vec2(-16.0f, TopOffset(Gx, Gy));
		const vec2 To = Center(EndX, Gy) + vec2(16.0f, TopOffset(EndX, Gy));
		SnapLine(m_LaserIds[0], From, To);
	}

	if(RightExposed(Gx, Gy) && !RightExposed(Gx, Gy - 1))
	{
		int EndY = Gy;
		while(RightExposed(Gx, EndY + 1))
			EndY++;
		const vec2 From = Center(Gx, Gy) + vec2(16.0f, TopOffset(Gx, Gy));
		const vec2 To = Center(Gx, EndY) + vec2(16.0f, 16.0f);
		SnapLine(m_LaserIds[1], From, To);
	}

	if(BottomExposed(Gx, Gy) && !BottomExposed(Gx - 1, Gy))
	{
		int EndX = Gx;
		while(BottomExposed(EndX + 1, Gy))
			EndX++;
		const vec2 From = Center(Gx, Gy) + vec2(-16.0f, 16.0f);
		const vec2 To = Center(EndX, Gy) + vec2(16.0f, 16.0f);
		SnapLine(m_LaserIds[2], From, To);
	}

	if(LeftExposed(Gx, Gy) && !LeftExposed(Gx, Gy - 1))
	{
		int EndY = Gy;
		while(LeftExposed(Gx, EndY + 1))
			EndY++;
		const vec2 From = Center(Gx, Gy) + vec2(-16.0f, TopOffset(Gx, Gy));
		const vec2 To = Center(Gx, EndY) + vec2(-16.0f, 16.0f);
		SnapLine(m_LaserIds[3], From, To);
	}
}
