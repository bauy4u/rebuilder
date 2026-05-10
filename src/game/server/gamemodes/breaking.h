#ifndef GAME_SERVER_GAMEMODES_BREAKING_H
#define GAME_SERVER_GAMEMODES_BREAKING_H

#include "builder.h"
#include <set>
#include <unordered_map>

class CGameControllerBreaking : public CGameControllerBuilder
{
private:
	// 每个位置：bit T=1 表示队伍 T 在此位置有方块存在
	std::unordered_map<uint64_t, uint64_t> m_PosBlockMask;

	// 原始冻结格位置（限制手枪只能在冻结格放置）
	std::set<uint64_t> m_OriginalFreezePositions;

	// 每队累计拆除数（计分）
	int m_aTeamDemolishCount[NUM_DDRACE_TEAMS];

	struct STeamRenderCache
	{
		bool m_Dirty = false;
		std::unordered_map<CBuilderBlock *, std::vector<std::pair<vec2, vec2>>> m_Outlines;
		std::set<CBuilderBlock *> m_IndividualBlocks;
	};

	STeamRenderCache m_aTeamRenderCache[NUM_DDRACE_TEAMS];
	int m_TeamRenderUpdateCursor;
	bool m_aPlayerBuildToolsEnabled[MAX_CLIENTS];

	// 首次 Tick 标记
	bool m_bInitialized;

	// 所有队伍掩码（包含team 0；team 0只能看到/碰到，不能编辑）
	static constexpr uint64_t ALL_TEAMS_MASK = 0xFFFFFFFFFFFFFFFFULL;
	static constexpr int MAX_TEAM_RENDER_REBUILDS_PER_TICK = 2;

	void InitializeBlocks();
	bool IsOriginalFreezePosition(vec2 Pos) const;
	bool IsActiveRaceTeam(int Team) const;
	bool CanTeamEditBlocks(int Team) const;
	bool IsBlockActiveForTeam(CBuilderBlock *pBlock, int Team) const;
	uint64_t GetBlockMask(vec2 Pos) const;
	void SetBlockMask(vec2 Pos, uint64_t Mask);
	void SyncDoorCollisionAt(vec2 Pos, uint64_t Mask);
	void ResetTeamRunState(int Team);
	void MarkTeamRenderDirty(int Team);
	void ClearTeamRenderCaches();
	void UpdateTeamRenderCaches();
	void RebuildTeamRenderCache(int Team);
	bool IsStartTileTouched(class CCharacter *pChr, int MapIndex) const;

public:
	CGameControllerBreaking(class CGameContext *pGameServer);
	~CGameControllerBreaking();

	void Tick() override;
	void Snap(int SnappingClient) override;
	void OnReset() override;
	void HandleCharacterTiles(class CCharacter *pChr, int MapIndex) override;

	bool IsBlockVisibleTo(int BlockOwnerId, int SnappingClient) override;
	bool IsBlockVisibleToSnap(int SnappingClient, vec2 Pos, int BlockOwnerId) override;
	bool ShouldSkipEntityClipForBlockSnap(CBuilderBlock *pBlock, int SnappingClient) override;
	bool GetBlockRenderForSnap(CBuilderBlock *pBlock, int SnappingClient, std::vector<std::pair<vec2, vec2>> &OutEdges, bool &OutDrawIndividual) override;
	bool CanPlaceBlockAt(vec2 Pos, int ClientId) const override;
	bool CanOverrideExistingBlock(vec2 GridPos, int ClientId) override;
	bool ShouldDestroyBlockOnDemolish() override { return false; }
	bool CanDemolishBlockAt(vec2 Pos, int ClientId) override;
	bool AreBuildToolsEnabled(int ClientId) const override;
	bool AllowBlockSelection(int ClientId) const override { return false; }
	bool OnWeaponFire(class CCharacter *pChr, int Weapon, vec2 Direction, vec2 ProjStartPos) override { return false; }
	void HandlePlayerBroadcast(int ClientId) override;
	void HandleF4Input(int ClientId);
	bool OnBuilderBlockPlaced(int ClientId, vec2 Pos, class CBuilderBlock *pBlock) override;
	void OnBuilderBlockDemolished(int ClientId, vec2 Pos) override;
	void OnPlayerDisconnect(class CPlayer *pPlayer, const char *pReason) override;
	void GetFinishMessage(int ClientId, float Time, char *pBuf, int BufSize) override;
};

#endif // GAME_SERVER_GAMEMODES_BREAKING_H
