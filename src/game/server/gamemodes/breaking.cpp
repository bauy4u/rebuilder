/* Breaking game mode implementation */
#include "breaking.h"

#include <engine/server.h>
#include <engine/shared/config.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/version.h>
#include "../entities/builder_block.h"
#include <game/mapitems.h>
#include <engine/shared/protocolglue.h>

#define BREAKING_TYPE_NAME "Breaking"
#define BREAKING_TEST_TYPE_NAME "TestBreaking"

// All 64 team bits set = every team sees this door initially
static constexpr unsigned long long ALL_TEAMS_MASK = ~0ULL;

CGameControllerBreaking::CGameControllerBreaking(class CGameContext *pGameServer) :
	CGameControllerBuilder(pGameServer)
{
	m_pGameType = g_Config.m_SvTestingCommands ? BREAKING_TEST_TYPE_NAME : BREAKING_TYPE_NAME;
	m_bInitialized = false;
	m_TeamDemolishCounts.clear();
	m_TeamDemolishedPositions.clear();
	dbg_msg("breaking", "Breaking game mode initialized");
}

void CGameControllerBreaking::OnPlayerConnect(class CPlayer *pPlayer)
{
	CGameControllerBuilder::OnPlayerConnect(pPlayer);
}

void CGameControllerBreaking::OnCharacterSpawn(class CCharacter *pChr)
{
	CGameControllerBuilder::OnCharacterSpawn(pChr);
}

// --- Auto-Generation ---

void CGameControllerBreaking::AutoGenerateBreakingBlocks()
{
	int Width = GameServer()->Collision()->GetWidth();
	int Height = GameServer()->Collision()->GetHeight();
	int Count = 0;

	for(int y = 0; y < Height; y++)
	{
		for(int x = 0; x < Width; x++)
		{
			int Index = y * Width + x;
			int TileIdx = GameServer()->Collision()->GetTileIndex(Index);

			if(TileIdx != TILE_FREEZE && TileIdx != TILE_DFREEZE && TileIdx != TILE_LFREEZE)
				continue;

			vec2 BlockPos = vec2(x * 32.0f + 16.0f, y * 32.0f + 16.0f);

			CBuilderBlock *pBlock = new CBuilderBlock(
				&GameServer()->m_World, BlockPos, SERVER_DEMO_CLIENT, 0);
			pBlock->SetState(CPreviewableEntity::STATE_PLACED);
			RegisterBlock(pBlock);

			if(pBlock->HasCollision())
			{
				CreateDoorForBlock(pBlock);
				// Override door TeamMask: all teams initially see this door
				GameServer()->Collision()->SetDoorCollisionAt(
					BlockPos.x, BlockPos.y, TILE_STOPA,
					pBlock->GetBlockType() == 2 ? 1 : 0, 0, ALL_TEAMS_MASK);
			}

			MarkBlockGroupDirty(pBlock);
			Count++;
		}
	}
	SetBlockGroupsDirty();
	dbg_msg("breaking", "Auto-generated %d NOHOOK blocks from freeze tiles", Count);
}

// --- Tick ---

void CGameControllerBreaking::Tick()
{
	if(!m_bInitialized)
	{
		AutoGenerateBreakingBlocks();
		m_bInitialized = true;
	}

	CGameControllerBuilder::Tick();

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(GameServer()->m_apPlayers[i])
		{
			int TeamId = GameServer()->GetDDRaceTeam(i);
			GameServer()->m_apPlayers[i]->m_Score = GetTeamDemolishCount(TeamId);
		}
	}

	ReleaseNonTeamHooks();
}

// --- Snap: integer score instead of time ---

void CGameControllerBreaking::Snap(int SnappingClient)
{
	CNetObj_GameInfo *pGameInfoObj = Server()->SnapNewItem<CNetObj_GameInfo>(0);
	if(pGameInfoObj)
	{
		pGameInfoObj->m_GameFlags = GameFlags_ClampToSix(m_GameFlags);
		pGameInfoObj->m_GameStateFlags = 0;
		if(m_GameOverTick != -1)
			pGameInfoObj->m_GameStateFlags |= GAMESTATEFLAG_GAMEOVER;
		if(m_SuddenDeath)
			pGameInfoObj->m_GameStateFlags |= GAMESTATEFLAG_SUDDENDEATH;
		if(GameServer()->m_World.m_Paused)
			pGameInfoObj->m_GameStateFlags |= GAMESTATEFLAG_PAUSED;
		pGameInfoObj->m_RoundStartTick = m_RoundStartTick;
		pGameInfoObj->m_WarmupTimer = m_Warmup;
		pGameInfoObj->m_RoundNum = 0;
		pGameInfoObj->m_RoundCurrent = m_RoundCount + 1;

		CCharacter *pChr;
		CPlayer *pPlayer = SnappingClient != SERVER_DEMO_CLIENT ? GameServer()->m_apPlayers[SnappingClient] : nullptr;
		CPlayer *pPlayer2;
		if(pPlayer && (pPlayer->m_TimerType == CPlayer::TIMERTYPE_GAMETIMER || pPlayer->m_TimerType == CPlayer::TIMERTYPE_GAMETIMER_AND_BROADCAST) && pPlayer->GetClientVersion() >= VERSION_DDNET_GAMETICK)
		{
			if((pPlayer->GetTeam() == TEAM_SPECTATORS || pPlayer->IsPaused()) && pPlayer->SpectatorId() != SPEC_FREEVIEW && (pPlayer2 = GameServer()->m_apPlayers[pPlayer->SpectatorId()]))
			{
				if((pChr = pPlayer2->GetCharacter()) && pChr->m_DDRaceState == ERaceState::STARTED)
				{
					pGameInfoObj->m_WarmupTimer = -pChr->m_StartTime;
					pGameInfoObj->m_GameStateFlags |= GAMESTATEFLAG_RACETIME;
				}
			}
			else if((pChr = pPlayer->GetCharacter()) && pChr->m_DDRaceState == ERaceState::STARTED)
			{
				pGameInfoObj->m_WarmupTimer = -pChr->m_StartTime;
				pGameInfoObj->m_GameStateFlags |= GAMESTATEFLAG_RACETIME;
			}
		}
	}

	CNetObj_GameInfoEx *pGameInfoEx = Server()->SnapNewItem<CNetObj_GameInfoEx>(0);
	if(pGameInfoEx)
	{
		pGameInfoEx->m_Flags =
			GAMEINFOFLAG_GAMETYPE_RACE |
			GAMEINFOFLAG_GAMETYPE_DDRACE |
			GAMEINFOFLAG_GAMETYPE_DDNET |
			GAMEINFOFLAG_UNLIMITED_AMMO |
			GAMEINFOFLAG_RACE_RECORD_MESSAGE |
			GAMEINFOFLAG_ALLOW_EYE_WHEEL |
			GAMEINFOFLAG_ALLOW_HOOK_COLL |
			GAMEINFOFLAG_BUG_DDRACE_GHOST |
			GAMEINFOFLAG_BUG_DDRACE_INPUT |
			GAMEINFOFLAG_PREDICT_DDRACE |
			GAMEINFOFLAG_PREDICT_DDRACE_TILES |
			GAMEINFOFLAG_ENTITIES_DDNET |
			GAMEINFOFLAG_ENTITIES_DDRACE |
			GAMEINFOFLAG_ENTITIES_RACE |
			GAMEINFOFLAG_RACE;

		pGameInfoEx->m_Flags2 = GAMEINFOFLAG2_HUD_DDRACE | GAMEINFOFLAG2_DDRACE_TEAM;
		if(g_Config.m_SvNoWeakHook)
			pGameInfoEx->m_Flags2 |= GAMEINFOFLAG2_NO_WEAK_HOOK;
		pGameInfoEx->m_Version = GAMEINFO_CURVERSION;
	}

	GameServer()->SnapSwitchers(SnappingClient);
}

// --- Team Isolation: Snap visibility ---

bool CGameControllerBreaking::IsBlockVisibleToSnap(int SnappingClient, vec2 Pos, int BlockOwnerId)
{
	if(BlockOwnerId >= 0)
		return IsBlockVisibleTo(BlockOwnerId, SnappingClient);

	// Server-owned block: check if this team has demolished it
	int TeamId = GameServer()->GetDDRaceTeam(SnappingClient);
	if(TeamId <= 0)
		return true;

	uint64_t Key = PosToGridKey(Pos);
	auto It = m_TeamDemolishedPositions.find(TeamId);
	if(It != m_TeamDemolishedPositions.end() && It->second.count(Key) > 0)
		return false;

	return true;
}

// --- Placement Restriction ---

bool CGameControllerBreaking::CanPlaceBlockAt(vec2 Pos, int ClientId) const
{
	int gx = (int)Pos.x / 32;
	int gy = (int)Pos.y / 32;
	int Index = gy * GameServer()->Collision()->GetWidth() + gx;
	int TileIdx = GameServer()->Collision()->GetTileIndex(Index);
	return (TileIdx == TILE_FREEZE || TileIdx == TILE_DFREEZE || TileIdx == TILE_LFREEZE);
}

// --- Demolish: core logic ---

void CGameControllerBreaking::OnBuilderBlockDemolished(int ClientId, vec2 Pos)
{
	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	uint64_t Key = PosToGridKey(Pos);

	// 1. Record the demolish for scoring and snap filtering
	m_TeamDemolishedPositions[TeamId].insert(Key);
	RecordTeamDemolish(TeamId);

	// 2. Update door collision: remove this team's bit from the mask
	int gx = (int)Pos.x / 32;
	int gy = (int)Pos.y / 32;
	int MapIndex = gy * GameServer()->Collision()->GetWidth() + gx;

	CDoorTile DoorTile;
	GameServer()->Collision()->GetDoorTile(MapIndex, &DoorTile);
	if(DoorTile.m_Index == TILE_STOPA)
	{
		unsigned long long Mask = DoorTile.m_TeamMask;
		Mask &= ~(1ULL << TeamId);
		if(Mask == 0)
		{
			// No teams left — clear the collision entirely
			GameServer()->Collision()->SetDoorCollisionAt(Pos.x, Pos.y, TILE_AIR, 0, 0);
		}
		else
		{
			GameServer()->Collision()->SetDoorCollisionAt(
				Pos.x, Pos.y, TILE_STOPA, DoorTile.m_Flags, DoorTile.m_Number, Mask);
		}
	}

	// 3. Release hooks grabbing the door for this team
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(pChar->Core()->m_HookState == HOOK_GRABBED &&
		   distance(pChar->Core()->m_HookPos, Pos) < 24.0f)
		{
			int CharTeam = pChar->Team();
			if(CharTeam == TeamId)
				pChar->ReleaseHook();
		}
	}

	// 4. Call parent for neighbor marking and preview recreation
	CGameControllerBuilder::OnBuilderBlockDemolished(ClientId, Pos);
}

bool CGameControllerBreaking::CanDemolishBlockAt(vec2 Pos, int ClientId)
{
	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	if(TeamId <= 0)
		return true;

	uint64_t Key = PosToGridKey(Pos);
	auto It = m_TeamDemolishedPositions.find(TeamId);
	if(It != m_TeamDemolishedPositions.end() && It->second.count(Key) > 0)
		return false;
	return true;
}

// --- Fill (gun placement): restore demolished block ---

void CGameControllerBreaking::OnBuilderBlockPlaced(int ClientId, vec2 Pos)
{
	CGameControllerBuilder::OnBuilderBlockPlaced(ClientId, Pos);

	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	uint64_t Key = PosToGridKey(Pos);

	// Remove from demolished set so the block is visible to this team again
	auto It = m_TeamDemolishedPositions.find(TeamId);
	if(It != m_TeamDemolishedPositions.end())
		It->second.erase(Key);

	// Restore door collision for this team
	int gx = (int)Pos.x / 32;
	int gy = (int)Pos.y / 32;
	int MapIndex = gy * GameServer()->Collision()->GetWidth() + gx;

	CDoorTile DoorTile;
	GameServer()->Collision()->GetDoorTile(MapIndex, &DoorTile);

	if(DoorTile.m_Index == TILE_STOPA)
	{
		// Door exists: add this team's bit back
		unsigned long long Mask = DoorTile.m_TeamMask;
		Mask |= (1ULL << TeamId);
		GameServer()->Collision()->SetDoorCollisionAt(
			Pos.x, Pos.y, TILE_STOPA, DoorTile.m_Flags, DoorTile.m_Number, Mask);
	}
	else if(DoorTile.m_Index == 0)
	{
		// Door was fully cleared (all teams demolished). Recreate it for this team.
		GameServer()->Collision()->SetDoorCollisionAt(
			Pos.x, Pos.y, TILE_STOPA, 1, 0, (1ULL << TeamId));
	}
}

void CGameControllerBreaking::RecordTeamDemolish(int TeamId)
{
	m_TeamDemolishCounts[TeamId]++;
}

// --- Hook Isolation ---

void CGameControllerBreaking::ReleaseNonTeamHooks()
{
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive())
			continue;
		if(pChar->Core()->m_HookState != HOOK_GRABBED)
			continue;

		int CharTeam = pChar->Team();
		vec2 HookPos = pChar->Core()->m_HookPos;
		int gx = (int)HookPos.x / 32;
		int gy = (int)HookPos.y / 32;
		int MapIndex = gy * GameServer()->Collision()->GetWidth() + gx;

		CDoorTile DoorTile;
		GameServer()->Collision()->GetDoorTile(MapIndex, &DoorTile);
		if(DoorTile.m_Index == TILE_STOPA && DoorTile.m_TeamMask != 0)
		{
			if(!(DoorTile.m_TeamMask & (1ULL << CharTeam)))
				pChar->ReleaseHook();
		}
	}
}

// --- Start / Finish ---

void CGameControllerBreaking::HandleCharacterTiles(CCharacter *pChr, int MapIndex)
{
	CPlayer *pPlayer = pChr->GetPlayer();
	const int ClientId = pPlayer->GetCid();

	ERaceState OldState = pChr->m_DDRaceState;
	CGameControllerDDRace::HandleCharacterTiles(pChr, MapIndex);

	if(OldState != ERaceState::STARTED && pChr->m_DDRaceState == ERaceState::STARTED)
	{
		int TeamId = GameServer()->GetDDRaceTeam(ClientId);
		m_TeamDemolishCounts[TeamId] = 0;
		m_TeamDemolishedPositions[TeamId].clear();

		// Reset all door masks for this team on race restart
		// (This is heavy; for now we just clear tracking and doors stay)
	}
}

// --- Finish Message ---

void CGameControllerBreaking::GetFinishMessage(int ClientId, float Time, char *pBuf, int BufSize)
{
	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	int DemoCount = GetTeamDemolishCount(TeamId);
	str_format(pBuf, BufSize, "%s以拆除%d个方块的成绩通关了地图！",
		GameServer()->Server()->ClientName(ClientId), DemoCount);
}

int CGameControllerBreaking::GetTeamDemolishCount(int TeamId) const
{
	auto It = m_TeamDemolishCounts.find(TeamId);
	return (It != m_TeamDemolishCounts.end()) ? It->second : 0;
}
