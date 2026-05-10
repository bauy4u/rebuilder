#include "breaking.h"

#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocolglue.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/team_state.h>
#include <game/version.h>
#include <game/mapitems.h>
#include "../entities/builder_block.h"
#include "../entities/demolish_preview.h"

#define GAME_TYPE_NAME "Breaking"
#define TEST_TYPE_NAME "TestBreaking"

CGameControllerBreaking::CGameControllerBreaking(class CGameContext *pGameServer) :
	CGameControllerBuilder(pGameServer)
{
	m_pGameType = g_Config.m_SvTestingCommands ? TEST_TYPE_NAME : GAME_TYPE_NAME;
	m_GameFlags = protocol7::GAMEFLAG_RACE;
	m_bInitialized = false;
	m_TeamRenderUpdateCursor = TEAM_FLOCK + 1;

	for(int i = 0; i < NUM_DDRACE_TEAMS; i++)
		m_aTeamDemolishCount[i] = 0;
	for(int i = 0; i < MAX_CLIENTS; i++)
		m_aPlayerBuildToolsEnabled[i] = true;

	m_PosBlockMask.clear();
	m_OriginalFreezePositions.clear();

	dbg_msg("breaking", "Breaking game mode initialized");
}

CGameControllerBreaking::~CGameControllerBreaking()
{
}

static bool IsFreezeTile(int Tile)
{
	return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
}

void CGameControllerBreaking::InitializeBlocks()
{
	CCollision *pCollision = GameServer()->Collision();
	int Width = pCollision->GetWidth();
	int Height = pCollision->GetHeight();

	for(int y = 0; y < Height; y++)
	{
		for(int x = 0; x < Width; x++)
		{
			int Index = y * Width + x;
			// GetTileIndex 读游戏层原始瓦片(Game layer)
			// GetFrontTileIndex 读前景层原始瓦片(Front layer)
			int GameTile = pCollision->GetTileIndex(Index);
			int FrontTile = pCollision->GetFrontTileIndex(Index);
			if(!IsFreezeTile(GameTile) && !IsFreezeTile(FrontTile))
				continue;

			vec2 Pos(x * 32 + 16, y * 32 + 16);
			uint64_t Key = PosToGridKey(Pos);

			m_OriginalFreezePositions.insert(Key);
			m_PosBlockMask[Key] = ALL_TEAMS_MASK;

			CBuilderBlock *pBlock = new CBuilderBlock(&GameServer()->m_World, Pos, SERVER_DEMO_CLIENT, 0);
			pBlock->SetState(CPreviewableEntity::STATE_PLACED);
			pBlock->SetStateIndividual();
			RegisterBlock(pBlock);
			if(pBlock->HasCollision())
			{
				CreateDoorForBlock(pBlock);
				SyncDoorCollisionAt(Pos, ALL_TEAMS_MASK);
			}
		}
	}

	SetBlockGroupsDirty();
	m_bInitialized = true;
	dbg_msg("breaking", "Initialized %zu freeze positions", m_OriginalFreezePositions.size());
}

void CGameControllerBreaking::Tick()
{
	// 延迟初始化：等待热身结束后再生成方块，避免被 StartRound→ResetGame 清除
	if(!m_bInitialized && !m_Warmup)
		InitializeBlocks();

	CGameControllerBuilder::Tick();
	UpdateTeamRenderCaches();

	// 更新每个玩家的 Score 为其队伍的拆除数（用于计分板显示）
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		CPlayer *pPlayer = GameServer()->m_apPlayers[i];
		if(!pPlayer)
			continue;
		int Team = Teams().m_Core.Team(i);
		if(IsActiveRaceTeam(Team))
			pPlayer->m_Score = -m_aTeamDemolishCount[Team];
	}
}

void CGameControllerBreaking::OnReset()
{
	// 回合重置后需要重新生成方块
	m_bInitialized = false;
	m_PosBlockMask.clear();
	m_OriginalFreezePositions.clear();
	ClearTeamRenderCaches();
	for(int i = 0; i < NUM_DDRACE_TEAMS; i++)
		m_aTeamDemolishCount[i] = 0;
	CGameControllerBuilder::OnReset();
}

void CGameControllerBreaking::Snap(int SnappingClient)
{
	// 基于 Builder 的 Snap，但移除 GAMEINFOFLAG_TIMESCORE 以显示整数拆除数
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
			// 注意：移除了 GAMEINFOFLAG_TIMESCORE
			GAMEINFOFLAG_GAMETYPE_RACE |
			GAMEINFOFLAG_GAMETYPE_DDRACE |
			GAMEINFOFLAG_GAMETYPE_DDNET |
			GAMEINFOFLAG_UNLIMITED_AMMO |
			GAMEINFOFLAG_RACE_RECORD_MESSAGE |
			GAMEINFOFLAG_ALLOW_EYE_WHEEL |
			GAMEINFOFLAG_ALLOW_HOOK_COLL |
			GAMEINFOFLAG_ALLOW_ZOOM |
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

void CGameControllerBreaking::HandleCharacterTiles(CCharacter *pChr, int MapIndex)
{
	if(!pChr || !pChr->GetPlayer())
		return;

	const int ClientId = pChr->GetPlayer()->GetCid();
	const int Team = Teams().m_Core.Team(ClientId);
	const bool WasStarted = IsActiveRaceTeam(Team) &&
		(Teams().GetTeamState(Team) == ETeamState::STARTED || pChr->m_DDRaceState == ERaceState::STARTED);
	if(IsStartTileTouched(pChr, MapIndex) && pChr->m_DDRaceState != ERaceState::CHEATED)
	{
		if(!IsActiveRaceTeam(Team) || Teams().Count(Team) < 2 || Teams().TeamFlock(Team))
		{
			GameServer()->SendStartWarning(ClientId, "Breaking mode requires a team with at least 2 tees to start");
			pChr->Die(ClientId, WEAPON_WORLD);
			return;
		}
	}

	CGameControllerBuilder::HandleCharacterTiles(pChr, MapIndex);

	if(!WasStarted && IsActiveRaceTeam(Team) &&
		(Teams().GetTeamState(Team) == ETeamState::STARTED || pChr->m_DDRaceState == ERaceState::STARTED))
		ResetTeamRunState(Team);
}

// --- 队伍隔离核心：检查方块对指定客户端是否可见 ---

bool CGameControllerBreaking::IsBlockVisibleTo(int BlockOwnerId, int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return true;

	int SnapTeam = Teams().m_Core.Team(SnappingClient);
	if(SnapTeam == TEAM_SUPER)
		return true;

	if(SnapTeam == TEAM_FLOCK)
		return true;

	// 自建方块（owner 是普通玩家）：沿用父类队伍匹配逻辑
	if(BlockOwnerId >= 0 && BlockOwnerId != SERVER_DEMO_CLIENT)
	{
		if(BlockOwnerId == SnappingClient)
			return true;
		int OwnerTeam = Teams().m_Core.Team(BlockOwnerId);
		return OwnerTeam == SnapTeam;
	}

	// 系统方块（owner=SERVER_DEMO_CLIENT）：走掩码逻辑，只有未拆除队伍可见
	if(SnapTeam <= TEAM_FLOCK || SnapTeam >= TEAM_SUPER)
		return false;
	return true; // 具体掩码检查在 IsBlockVisibleToSnap 中
}

bool CGameControllerBreaking::IsBlockVisibleToSnap(int SnappingClient, vec2 Pos, int BlockOwnerId)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return true;

	int SnapTeam = Teams().m_Core.Team(SnappingClient);
	if(SnapTeam == TEAM_SUPER)
		return true;

	if(SnapTeam < TEAM_FLOCK || SnapTeam >= TEAM_SUPER)
		return false;

	if(IsOriginalFreezePosition(Pos))
		return (GetBlockMask(Pos) & (1ULL << SnapTeam)) != 0;

	if(BlockOwnerId >= 0 && BlockOwnerId != SERVER_DEMO_CLIENT)
	{
		if(BlockOwnerId == SnappingClient)
			return true;
		int OwnerTeam = Teams().m_Core.Team(BlockOwnerId);
		return OwnerTeam == SnapTeam;
	}

	return false;
}

bool CGameControllerBreaking::ShouldSkipEntityClipForBlockSnap(CBuilderBlock *pBlock, int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT || !pBlock)
		return false;

	const int Team = Teams().m_Core.Team(SnappingClient);
	if(!IsActiveRaceTeam(Team) || m_aTeamRenderCache[Team].m_Dirty)
		return false;

	return m_aTeamRenderCache[Team].m_Outlines.find(pBlock) != m_aTeamRenderCache[Team].m_Outlines.end();
}

bool CGameControllerBreaking::GetBlockRenderForSnap(CBuilderBlock *pBlock, int SnappingClient, std::vector<std::pair<vec2, vec2>> &OutEdges, bool &OutDrawIndividual)
{
	OutEdges.clear();
	OutDrawIndividual = false;

	if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
		return true;

	if(!IsBlockVisibleToSnap(SnappingClient, pBlock->GetPos(), pBlock->GetOwnerId()))
		return true;

	if(SnappingClient == SERVER_DEMO_CLIENT)
		return false;

	const int Team = Teams().m_Core.Team(SnappingClient);
	if(!IsActiveRaceTeam(Team))
		return false;

	// SPEEDUP keeps its own arrow rendering and does not participate in outline merging.
	if(pBlock->GetBlockType() == 3)
		return false;

	if(m_aTeamRenderCache[Team].m_Dirty)
		return true;

	if(m_aTeamRenderCache[Team].m_IndividualBlocks.count(pBlock))
	{
		OutDrawIndividual = true;
		return true;
	}

	auto it = m_aTeamRenderCache[Team].m_Outlines.find(pBlock);
	if(it != m_aTeamRenderCache[Team].m_Outlines.end())
	{
		OutEdges = it->second;
		return true;
	}

	return true;
}

// --- 建造限制 ---

bool CGameControllerBreaking::CanPlaceBlockAt(vec2 Pos, int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	int Team = const_cast<CGameControllerBreaking *>(this)->Teams().m_Core.Team(ClientId);
	if(!CanTeamEditBlocks(Team))
		return false;

	return IsOriginalFreezePosition(Pos);
}

bool CGameControllerBreaking::CanOverrideExistingBlock(vec2 GridPos, int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	int Team = Teams().m_Core.Team(ClientId);
	if(!CanTeamEditBlocks(Team))
		return false;

	// 查掩码：本队 bit=0 表示已拆除，可以填回
	return (GetBlockMask(GridPos) & (1ULL << Team)) == 0;
}

// --- 拆除限制 ---

bool CGameControllerBreaking::CanDemolishBlockAt(vec2 Pos, int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	int Team = Teams().m_Core.Team(ClientId);
	if(!CanTeamEditBlocks(Team))
		return false;

	// 查掩码：本队 bit=1 才可拆除
	return (GetBlockMask(Pos) & (1ULL << Team)) != 0;
}

bool CGameControllerBreaking::AreBuildToolsEnabled(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return m_aPlayerBuildToolsEnabled[ClientId];
}

void CGameControllerBreaking::HandlePlayerBroadcast(int ClientId)
{
	if(!AreBuildToolsEnabled(ClientId))
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	if(Server()->Tick() - m_aPlayerBroadcastTick[ClientId] < Server()->TickSpeed())
		return;

	m_aPlayerBroadcastTick[ClientId] = Server()->Tick();

	if(IsInDemolishMode(ClientId))
	{
		GameServer()->SendBroadcast("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n拆除模式:准心选中方块,左键开火拆除 | F4关闭建造工具", ClientId);
	}
	else if(IsInBuildMode(ClientId))
	{
		GameServer()->SendBroadcast("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n放置模式:NOHOOK | F4关闭建造工具", ClientId);
	}
}

void CGameControllerBreaking::HandleF4Input(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	m_aPlayerBuildToolsEnabled[ClientId] = !m_aPlayerBuildToolsEnabled[ClientId];

	if(!m_aPlayerBuildToolsEnabled[ClientId])
	{
		ForceDisableBuildTools(ClientId);
		GameServer()->SendBroadcast("", ClientId);
		GameServer()->SendChatTarget(ClientId, "Breaking建造工具已关闭，手枪和锤子恢复原功能");
		return;
	}

	GameServer()->SendChatTarget(ClientId, "Breaking建造工具已开启");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	if(!pChr)
		return;

	m_aPlayerLastWeapon[ClientId] = -1;
	if(pChr->GetActiveWeapon() == WEAPON_GUN)
		EnterBuildMode(ClientId);
	else if(pChr->GetActiveWeapon() == WEAPON_HAMMER)
		EnterDemolishMode(ClientId);
	else
		SendImmediateBroadcast(ClientId);
}

// --- 建造/填回回调 ---

bool CGameControllerBreaking::OnBuilderBlockPlaced(int ClientId, vec2 Pos, CBuilderBlock *pNewBlock)
{
	uint64_t Key = PosToGridKey(Pos);
	int Team = Teams().m_Core.Team(ClientId);

	if(!CanTeamEditBlocks(Team) || !IsOriginalFreezePosition(Pos))
	{
		if(pNewBlock)
			pNewBlock->Reset();
		return false;
	}

	if(pNewBlock && pNewBlock->GetBlockType() != 0)
	{
		pNewBlock->Reset();
		m_aPlayerSelectedBlockType[ClientId] = 0;
		m_vpPlayerPreviewEntities[ClientId].clear();
		if(IsInBuildMode(ClientId))
			CreateBuilderBlockPreview(ClientId);
		GameServer()->SendBroadcast("Breaking模式只能填回NOHOOK方块", ClientId);
		return false;
	}

	// 检查是否已存在方块实体（尚未 RegisterBlock，故 GetBlockAtPos 返回旧方块）
	CBuilderBlock *pExisting = GetBlockAtPos(Pos);

	if(pExisting && pExisting->IsPlaced() && !pExisting->IsMarkedForDestroy() && pExisting != pNewBlock)
	{
		// 重新启用：已有方块实体（其他队伍仍持有），只需设置本队掩码位
		m_PosBlockMask[Key] = GetBlockMask(Pos) | (1ULL << Team);
		SyncDoorCollisionAt(Pos, m_PosBlockMask[Key]);
		MarkTeamRenderDirty(Team);

		m_aPlayerLastPlacePos[ClientId] = Pos;
		m_vpPlayerPreviewEntities[ClientId].clear();
		if(IsInBuildMode(ClientId))
			CreateBuilderBlockPreview(ClientId);

		dbg_msg("breaking", "Player %d re-enabled block at %f,%f for team %d", ClientId, Pos.x, Pos.y, Team);
		return false; // 不注册新方块实体
	}

	// 全新方块（方块实体在之前已被完全销毁，或从未存在）
	m_PosBlockMask[Key] = (1ULL << Team);

	// 调用父类完成门创建、组管理等
	bool Result = CGameControllerBuilder::OnBuilderBlockPlaced(ClientId, Pos, pNewBlock);
	if(Result)
	{
		SyncDoorCollisionAt(Pos, m_PosBlockMask[Key]);
		MarkTeamRenderDirty(Team);
	}

	dbg_msg("breaking", "Player %d placed new block at %f,%f for team %d", ClientId, Pos.x, Pos.y, Team);
	return Result;
}

// --- 拆除回调 ---

void CGameControllerBreaking::OnBuilderBlockDemolished(int ClientId, vec2 Pos)
{
	int Team = Teams().m_Core.Team(ClientId);
	if(!CanTeamEditBlocks(Team))
		return;

	uint64_t Key = PosToGridKey(Pos);

	// 清除本队掩码位
	auto it = m_PosBlockMask.find(Key);
	if(it != m_PosBlockMask.end())
	{
		it->second &= ~(1ULL << Team);
		m_aTeamDemolishCount[Team]++;
		MarkTeamRenderDirty(Team);

		dbg_msg("breaking", "Team %d demolished block at %f,%f, count=%d, mask=%llu",
			Team, Pos.x, Pos.y, m_aTeamDemolishCount[Team], (unsigned long long)it->second);

		// 所有队伍都拆了 → 真正销毁方块实体
		if(it->second == 0)
		{
			CBuilderBlock *pBlock = GetBlockAtPos(Pos);
			if(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy())
			{
				RemoveDoorForBlock(pBlock);
				ClearBlockOutline(pBlock);
				pBlock->Reset();
			}
			m_PosBlockMask.erase(it);
		}
		else
		{
			SyncDoorCollisionAt(Pos, it->second);
		}
	}

	// 标记邻居为脏方块
	int gx = (int)Pos.x / 32;
	int gy = (int)Pos.y / 32;
	static const int dx[] = {0, 1, 0, -1};
	static const int dy[] = {-1, 0, 1, 0};
	for(int i = 0; i < 4; i++)
	{
		CBuilderBlock *pNeighbor = GetBlockAtGrid(gx + dx[i], gy + dy[i]);
		if(pNeighbor && pNeighbor->IsPlaced() && !pNeighbor->IsMarkedForDestroy())
			MarkBlockGroupDirty(pNeighbor);
	}
	SetBlockGroupsDirty();

	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_vpPlayerPreviewEntities[ClientId].clear();

	if(IsInDemolishMode(ClientId))
		CreateDemolishPreview(ClientId);

	// 释放钩在此处的玩家
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(pChar->Core()->m_HookState == HOOK_GRABBED &&
		   distance(pChar->Core()->m_HookPos, Pos) < 24.0f)
		{
			pChar->ReleaseHook();
		}
	}
}

// --- 玩家断开 ---

void CGameControllerBreaking::OnPlayerDisconnect(class CPlayer *pPlayer, const char *pReason)
{
	int ClientId = pPlayer->GetCid();
	ClearPlayerPreviewEntities(ClientId);

	m_aPlayerLastWeapon[ClientId] = WEAPON_GUN;
	m_aPlayerInBuildMode[ClientId] = false;
	m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
	m_aPlayerBroadcastTick[ClientId] = 0;
	m_aPlayerSelectionExitTick[ClientId] = 0;
	m_aPlayerBuildToolsEnabled[ClientId] = true;

	CGameControllerDDRace::OnPlayerDisconnect(pPlayer, pReason);
}

// --- 通关消息 ---

void CGameControllerBreaking::GetFinishMessage(int ClientId, float Time, char *pBuf, int BufSize)
{
	int Team = Teams().m_Core.Team(ClientId);
	int Count = IsActiveRaceTeam(Team) ? m_aTeamDemolishCount[Team] : 0;
	str_format(pBuf, BufSize, "%s以拆除%d个方块的成绩通关了地图！",
		GameServer()->Server()->ClientName(ClientId), Count);
}

bool CGameControllerBreaking::IsOriginalFreezePosition(vec2 Pos) const
{
	return m_OriginalFreezePositions.find(PosToGridKey(Pos)) != m_OriginalFreezePositions.end();
}

bool CGameControllerBreaking::IsActiveRaceTeam(int Team) const
{
	return Team > TEAM_FLOCK && Team < TEAM_SUPER;
}

bool CGameControllerBreaking::CanTeamEditBlocks(int Team) const
{
	CGameTeams &TeamsRef = const_cast<CGameControllerBreaking *>(this)->Teams();
	return IsActiveRaceTeam(Team) &&
		TeamsRef.Count(Team) >= 2 &&
		!TeamsRef.TeamFlock(Team) &&
		TeamsRef.GetTeamState(Team) == ETeamState::STARTED;
}

bool CGameControllerBreaking::IsBlockActiveForTeam(CBuilderBlock *pBlock, int Team) const
{
	if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
		return false;
	if(!IsActiveRaceTeam(Team))
		return false;

	if(IsOriginalFreezePosition(pBlock->GetPos()))
		return (GetBlockMask(pBlock->GetPos()) & (1ULL << Team)) != 0;

	int OwnerId = pBlock->GetOwnerId();
	if(OwnerId >= 0 && OwnerId < MAX_CLIENTS)
	{
		CGameTeams &TeamsRef = const_cast<CGameControllerBreaking *>(this)->Teams();
		return TeamsRef.m_Core.Team(OwnerId) == Team;
	}

	return false;
}

uint64_t CGameControllerBreaking::GetBlockMask(vec2 Pos) const
{
	auto it = m_PosBlockMask.find(PosToGridKey(Pos));
	return it != m_PosBlockMask.end() ? it->second : 0;
}

void CGameControllerBreaking::SetBlockMask(vec2 Pos, uint64_t Mask)
{
	uint64_t Key = PosToGridKey(Pos);
	if(Mask)
		m_PosBlockMask[Key] = Mask;
	else
		m_PosBlockMask.erase(Key);
	SyncDoorCollisionAt(Pos, Mask);
}

void CGameControllerBreaking::SyncDoorCollisionAt(vec2 Pos, uint64_t Mask)
{
	if(Mask)
		GameServer()->Collision()->SetDoorCollisionAt(Pos.x, Pos.y, TILE_STOPA, 0, 0, Mask);
	else
		GameServer()->Collision()->SetDoorCollisionAt(Pos.x, Pos.y, TILE_AIR, 0, 0);
}

void CGameControllerBreaking::MarkTeamRenderDirty(int Team)
{
	if(!IsActiveRaceTeam(Team))
		return;
	m_aTeamRenderCache[Team].m_Dirty = true;
}

void CGameControllerBreaking::ClearTeamRenderCaches()
{
	for(auto &Cache : m_aTeamRenderCache)
	{
		Cache.m_Dirty = false;
		Cache.m_Outlines.clear();
		Cache.m_IndividualBlocks.clear();
	}
	m_TeamRenderUpdateCursor = TEAM_FLOCK + 1;
}

void CGameControllerBreaking::UpdateTeamRenderCaches()
{
	int Rebuilt = 0;
	for(int Checked = 0; Checked < NUM_DDRACE_TEAMS && Rebuilt < MAX_TEAM_RENDER_REBUILDS_PER_TICK; Checked++)
	{
		int Team = m_TeamRenderUpdateCursor++;
		if(m_TeamRenderUpdateCursor >= TEAM_SUPER)
			m_TeamRenderUpdateCursor = TEAM_FLOCK + 1;

		if(!IsActiveRaceTeam(Team) || !m_aTeamRenderCache[Team].m_Dirty)
			continue;

		RebuildTeamRenderCache(Team);
		m_aTeamRenderCache[Team].m_Dirty = false;
		Rebuilt++;
	}
}

void CGameControllerBreaking::RebuildTeamRenderCache(int Team)
{
	STeamRenderCache &Cache = m_aTeamRenderCache[Team];
	Cache.m_Outlines.clear();
	Cache.m_IndividualBlocks.clear();

	std::set<CBuilderBlock *> Visited;

	for(const auto &Pair : m_BlockGrid)
	{
		CBuilderBlock *pStartBlock = Pair.second;
		if(!IsBlockActiveForTeam(pStartBlock, Team) || pStartBlock->GetBlockType() == 3 || Visited.count(pStartBlock))
			continue;

		std::set<CBuilderBlock *> Group;
		std::queue<CBuilderBlock *> SearchQueue;
		const int BlockType = pStartBlock->GetBlockType();

		auto TryAddBlock = [&](CBuilderBlock *pCandidate) {
			if(!pCandidate || pCandidate->GetBlockType() != BlockType || pCandidate->GetBlockType() == 3)
				return;
			if(!IsBlockActiveForTeam(pCandidate, Team))
				return;
			if(Visited.insert(pCandidate).second)
			{
				Group.insert(pCandidate);
				SearchQueue.push(pCandidate);
			}
		};

		TryAddBlock(pStartBlock);
		while(!SearchQueue.empty())
		{
			CBuilderBlock *pCurrent = SearchQueue.front();
			SearchQueue.pop();

			int gx = pCurrent->ConvertToGridX(pCurrent->GetPos().x);
			int gy = pCurrent->ConvertToGridY(pCurrent->GetPos().y);
			static const int dx[] = {0, 1, 0, -1};
			static const int dy[] = {-1, 0, 1, 0};
			for(int i = 0; i < 4; i++)
				TryAddBlock(GetBlockAtGrid(gx + dx[i], gy + dy[i]));
		}

		if(Group.empty())
			continue;

		if(Group.size() == 1)
		{
			Cache.m_IndividualBlocks.insert(*Group.begin());
			continue;
		}

		std::vector<CBuilderBlock *> GroupVector(Group.begin(), Group.end());
		CBuilderBlock *pLeader = FindGroupLeader(GroupVector);
		if(!pLeader)
			continue;

		std::vector<std::pair<vec2, vec2>> Edges;
		FindAndMergeOuterEdges(GroupVector, Edges);
		if(Edges.empty())
			Cache.m_IndividualBlocks.insert(pLeader);
		else
			Cache.m_Outlines[pLeader] = std::move(Edges);
	}
}

void CGameControllerBreaking::ResetTeamRunState(int Team)
{
	if(!IsActiveRaceTeam(Team))
		return;

	m_aTeamDemolishCount[Team] = 0;
	const uint64_t TeamBit = 1ULL << Team;

	for(uint64_t Key : m_OriginalFreezePositions)
	{
		int gx = (int)(unsigned int)(Key >> 32);
		int gy = (int)(unsigned int)Key;
		vec2 Pos(gx * 32.0f + 16.0f, gy * 32.0f + 16.0f);

		CBuilderBlock *pBlock = GetBlockAtPos(Pos);
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
		{
			pBlock = new CBuilderBlock(&GameServer()->m_World, Pos, SERVER_DEMO_CLIENT, 0);
			pBlock->SetState(CPreviewableEntity::STATE_PLACED);
			pBlock->SetStateIndividual();
			RegisterBlock(pBlock);
			if(pBlock->HasCollision())
				CreateDoorForBlock(pBlock);
		}

		uint64_t Mask = GetBlockMask(Pos) | TeamBit;
		SetBlockMask(Pos, Mask);
		MarkBlockGroupDirty(pBlock);
	}

	SetBlockGroupsDirty();
	MarkTeamRenderDirty(Team);
	dbg_msg("breaking", "Reset run state for team %d", Team);
}

bool CGameControllerBreaking::IsStartTileTouched(CCharacter *pChr, int MapIndex) const
{
	int TileIndex = GameServer()->Collision()->GetTileIndex(MapIndex);
	int TileFIndex = GameServer()->Collision()->GetFrontTileIndex(MapIndex);

	int S1 = GameServer()->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x + pChr->GetProximityRadius() / 3.f, pChr->GetPos().y - pChr->GetProximityRadius() / 3.f));
	int S2 = GameServer()->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x + pChr->GetProximityRadius() / 3.f, pChr->GetPos().y + pChr->GetProximityRadius() / 3.f));
	int S3 = GameServer()->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x - pChr->GetProximityRadius() / 3.f, pChr->GetPos().y - pChr->GetProximityRadius() / 3.f));
	int S4 = GameServer()->Collision()->GetPureMapIndex(vec2(pChr->GetPos().x - pChr->GetProximityRadius() / 3.f, pChr->GetPos().y + pChr->GetProximityRadius() / 3.f));

	return TileIndex == TILE_START || TileFIndex == TILE_START ||
		GameServer()->Collision()->GetTileIndex(S1) == TILE_START ||
		GameServer()->Collision()->GetTileIndex(S2) == TILE_START ||
		GameServer()->Collision()->GetTileIndex(S3) == TILE_START ||
		GameServer()->Collision()->GetTileIndex(S4) == TILE_START ||
		GameServer()->Collision()->GetFrontTileIndex(S1) == TILE_START ||
		GameServer()->Collision()->GetFrontTileIndex(S2) == TILE_START ||
		GameServer()->Collision()->GetFrontTileIndex(S3) == TILE_START ||
		GameServer()->Collision()->GetFrontTileIndex(S4) == TILE_START;
}
