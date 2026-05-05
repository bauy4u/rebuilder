/* Breaking game mode for DDNet */
#ifndef GAME_SERVER_GAMEMODES_BREAKING_H
#define GAME_SERVER_GAMEMODES_BREAKING_H

#include "builder.h"
#include <unordered_map>
#include <set>

class CGameControllerBreaking : public CGameControllerBuilder
{
private:
	bool m_bInitialized;
	std::unordered_map<int, int> m_TeamDemolishCounts;
	std::unordered_map<int, std::set<uint64_t>> m_TeamDemolishedPositions;

	void AutoGenerateBreakingBlocks();
	void RecordTeamDemolish(int TeamId);
	void ReleaseNonTeamHooks();

public:
	CGameControllerBreaking(class CGameContext *pGameServer);

	void Tick() override;
	void Snap(int SnappingClient) override;
	void OnCharacterSpawn(class CCharacter *pChr) override;
	void OnPlayerConnect(class CPlayer *pPlayer) override;
	void HandleCharacterTiles(class CCharacter *pChr, int MapIndex) override;
	void OnBuilderBlockPlaced(int ClientId, vec2 Pos) override;
	void OnBuilderBlockDemolished(int ClientId, vec2 Pos) override;
	void GetFinishMessage(int ClientId, float Time, char *pBuf, int BufSize) override;

	bool CanPlaceBlockAt(vec2 Pos, int ClientId) const override;
	bool ShouldDestroyBlockOnDemolish() override { return false; }
	bool CanDemolishBlockAt(vec2 Pos, int ClientId) override;
	bool IsBlockVisibleToSnap(int SnappingClient, vec2 Pos, int BlockOwnerId) override;

	int GetTeamDemolishCount(int TeamId) const;
};

#endif // GAME_SERVER_GAMEMODES_BREAKING_H
