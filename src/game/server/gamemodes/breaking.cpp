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

static constexpr unsigned long long ALL_TEAMS_MASK = ~0ULL;

CGameControllerBreaking::CGameControllerBreaking(class CGameContext *pGameServer) :
	CGameControllerBuilder(pGameServer)
{
	m_pGameType = g_Config.m_SvTestingCommands ? BREAKING_TEST_TYPE_NAME : BREAKING_TYPE_NAME;
	m_bInitialized = false;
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

			vec2 Pos = vec2(x * 32.0f + 16.0f, y * 32.0f + 16.0f);
			CreateBreakingBlockAt(Pos, ALL_TEAMS_MASK);
			Count++;
		}
	}
	dbg_msg("breaking", "Auto-generated %d NOHOOK blocks from freeze tiles", Count);
}

CBuilderBlock* CGameControllerBreaking::CreateBreakingBlockAt(vec2 Pos, unsigned long long TeamMask)
{
	CBuilderBlock *pBlock = new CBuilderBlock(
		&GameServer()->m_World, Pos, SERVER_DEMO_CLIENT, 0);
	pBlock->SetState(CPreviewableEntity::STATE_PLACED);
	RegisterBlock(pBlock);

	if(pBlock->HasCollision())
	{
		CreateDoorForBlock(pBlock);
		GameServer()->Collision()->SetDoorCollisionAt(
			Pos.x, Pos.y, TILE_STOPA,
			pBlock->GetBlockType() == 2 ? 1 : 0, 0, TeamMask);
	}

	SetActiveTeamMask(Pos, TeamMask);
	MarkBlockGroupDirty(pBlock);
	SetBlockGroupsDirty();
	return pBlock;
}

// --- Tick ---

void CGameControllerBreaking::Tick()
{
	if(!m_bInitialized)
	{
		AutoGenerateBreakingBlocks();
		m_bInitialized = true;
	}

	// Use builder's full Tick: DDRace, block groups, weapon switching, previews, broadcast
	// Freeze check is harmless (no FREEZE-type blocks in Breaking)
	// Selection stage is always NONE (no F3 UI)
	CGameControllerBuilder::Tick();

	// Score override: each player shows their team's demolish count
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

// --- Snap ---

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

// --- Demolish ---
// Builder's demolish flow runs normally (block destroyed, door removed).
// We recreate the block instantly for remaining teams with updated TeamMask.

void CGameControllerBreaking::OnBuilderBlockDemolished(int ClientId, vec2 Pos)
{
	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	uint64_t Key = PosToGridKey(Pos);

	m_TeamDemolishCounts[TeamId]++;
	m_TeamDemolishedPositions[TeamId].insert(Key);

	// Update team mask and recreate block for remaining teams
	unsigned long long Mask = GetActiveTeamMask(Pos);
	Mask &= ~(1ULL << TeamId);
	SetActiveTeamMask(Pos, Mask);
	if(Mask != 0)
		CreateBreakingBlockAt(Pos, Mask);

	// Release hooks for the demolishing team
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(pChar->Core()->m_HookState == HOOK_GRABBED &&
		   distance(pChar->Core()->m_HookPos, Pos) < 24.0f &&
		   pChar->Team() == TeamId)
			pChar->ReleaseHook();
	}

	// Builder's callback: marks neighbors dirty, updates preview, releases hooks
	CGameControllerBuilder::OnBuilderBlockDemolished(ClientId, Pos);
}

bool CGameControllerBreaking::CanDemolishBlockAt(vec2 Pos, int ClientId)
{
	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	if(TeamId <= 0) return true;
	uint64_t Key = PosToGridKey(Pos);
	auto It = m_TeamDemolishedPositions.find(TeamId);
	return (It == m_TeamDemolishedPositions.end() || It->second.count(Key) == 0);
}

// --- Fill (gun placement) ---

void CGameControllerBreaking::OnBuilderBlockPlaced(int ClientId, vec2 Pos)
{
	CGameControllerBuilder::OnBuilderBlockPlaced(ClientId, Pos);

	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	uint64_t Key = PosToGridKey(Pos);
	m_TeamDemolishedPositions[TeamId].erase(Key);

	unsigned long long Mask = GetActiveTeamMask(Pos);
	Mask |= (1ULL << TeamId);
	SetActiveTeamMask(Pos, Mask);

	// Restore door collision for this team
	int gx = (int)Pos.x / 32;
	int gy = (int)Pos.y / 32;
	int MapIndex = gy * GameServer()->Collision()->GetWidth() + gx;
	CDoorTile DoorTile;
	GameServer()->Collision()->GetDoorTile(MapIndex, &DoorTile);

	if(DoorTile.m_Index == TILE_STOPA)
		GameServer()->Collision()->SetDoorCollisionAt(Pos.x, Pos.y, TILE_STOPA, DoorTile.m_Flags, DoorTile.m_Number, Mask);
	else
		GameServer()->Collision()->SetDoorCollisionAt(Pos.x, Pos.y, TILE_STOPA, 1, 0, Mask);
}

// --- Snap visibility ---

bool CGameControllerBreaking::IsBlockVisibleToSnap(int SnappingClient, vec2 Pos, int BlockOwnerId)
{
	if(BlockOwnerId >= 0)
		return IsBlockVisibleTo(BlockOwnerId, SnappingClient);

	int TeamId = GameServer()->GetDDRaceTeam(SnappingClient);
	if(TeamId <= 0) return true;

	uint64_t Key = PosToGridKey(Pos);
	auto It = m_TeamDemolishedPositions.find(TeamId);
	if(It != m_TeamDemolishedPositions.end() && It->second.count(Key) > 0)
		return false;
	return true;
}

// --- Placement restriction ---

bool CGameControllerBreaking::CanPlaceBlockAt(vec2 Pos, int ClientId) const
{
	int gx = (int)Pos.x / 32;
	int gy = (int)Pos.y / 32;
	int Index = gy * GameServer()->Collision()->GetWidth() + gx;
	int TileIdx = GameServer()->Collision()->GetTileIndex(Index);
	return (TileIdx == TILE_FREEZE || TileIdx == TILE_DFREEZE || TileIdx == TILE_LFREEZE);
}

// --- Hook isolation ---

void CGameControllerBreaking::ReleaseNonTeamHooks()
{
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive() || pChar->Core()->m_HookState != HOOK_GRABBED)
			continue;

		int CharTeam = pChar->Team();
		unsigned long long Mask = GetActiveTeamMask(pChar->Core()->m_HookPos);
		if(Mask != ALL_TEAMS_MASK && !(Mask & (1ULL << CharTeam)))
			pChar->ReleaseHook();
	}
}

// --- Team mask helpers ---

unsigned long long CGameControllerBreaking::GetActiveTeamMask(vec2 Pos)
{
	uint64_t Key = PosToGridKey(Pos);
	auto It = m_PosTeamMasks.find(Key);
	return (It != m_PosTeamMasks.end()) ? It->second : ALL_TEAMS_MASK;
}

void CGameControllerBreaking::SetActiveTeamMask(vec2 Pos, unsigned long long Mask)
{
	m_PosTeamMasks[PosToGridKey(Pos)] = Mask;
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
	}
}

void CGameControllerBreaking::GetFinishMessage(int ClientId, float Time, char *pBuf, int BufSize)
{
	int TeamId = GameServer()->GetDDRaceTeam(ClientId);
	str_format(pBuf, BufSize, "%s以拆除%d个方块的成绩通关了地图！",
		GameServer()->Server()->ClientName(ClientId), GetTeamDemolishCount(TeamId));
}

int CGameControllerBreaking::GetTeamDemolishCount(int TeamId) const
{
	auto It = m_TeamDemolishCounts.find(TeamId);
	return (It != m_TeamDemolishCounts.end()) ? It->second : 0;
}
