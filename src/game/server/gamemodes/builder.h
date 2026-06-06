/* Builder game mode for DDNet */  
#ifndef GAME_SERVER_GAMEMODES_BUILDER_H  
#define GAME_SERVER_GAMEMODES_BUILDER_H  
  
#include "DDRace.h"  
#include "../entities/builder_rope.h"
#include <vector>
#include <set>
#include <utility> 
#include <list>  
#include <algorithm> 
#include <queue>
#include <unordered_map>
#include <string>
class CBuilderBlock;
class CBlockSelector;
class CDoor;
class CFlowingFreeze;
class CBuilderWinch;
class CBuilderSeat;
class CBuilderThruster;
class CBuilderWheel;
class CBuilderHinge;
class CBuilderWire;
class CBuilderSignal;
class CPhysicalBlock;


  

enum ESelectionStage
{
	SELECTSTAGE_NONE = 0,
	SELECTSTAGE_BLOCKTYPE = 1,
	SELECTSTAGE_ANGLE = 2,
	SELECTSTAGE_SPEED = 3,
	SELECTSTAGE_ROPE_STYLE = 4,
	SELECTSTAGE_WINCH_LENGTH = 5,
	SELECTSTAGE_PHYSICAL_TOOL = 6,
	SELECTSTAGE_THRUSTER_DIRECTION = 7,
	SELECTSTAGE_TOOL_CATEGORY = 8,
	SELECTSTAGE_SIGNAL_TOOL = 9,
	SELECTSTAGE_LASER_TOOL = 10,
	SELECTSTAGE_BLUEPRINT_SELECT = 11,
	SELECTSTAGE_BLUEPRINT_READY = 12,
	SELECTSTAGE_BLUEPRINT_PLACE = 13,
	SELECTSTAGE_SLIDER_AXIS = 14,
};

enum EGrenadeToolCategory
{
	GRENADETOOL_PHYSICAL = 0,
	GRENADETOOL_SIGNAL = 1,
	NUM_GRENADETOOL_CATEGORIES,
};

enum EPhysicalTool
{
	PHYSICALTOOL_WINCH = 0,
	PHYSICALTOOL_SEAT = 1,
	PHYSICALTOOL_THRUSTER = 2,
	PHYSICALTOOL_WHEEL = 3,
	PHYSICALTOOL_HINGE = 4,
	PHYSICALTOOL_SLIDER = 5,
	PHYSICALTOOL_WEIGHT = 6,
	// Temporarily hidden from the player menu while rotor behavior is being tuned.
	PHYSICALTOOL_ROTOR = 7,
	NUM_PHYSICALTOOLS_WITH_HIDDEN,
	NUM_PHYSICALTOOLS = PHYSICALTOOL_ROTOR,
};

enum ESignalTool
{
	SIGNALTOOL_PRESSURE = 0,
	SIGNALTOOL_SWITCH = 1,
	SIGNALTOOL_BUTTON = 2,
	SIGNALTOOL_SPLITTER = 3,
	SIGNALTOOL_INVERTER = 4,
	SIGNALTOOL_REPEATER = 5,
	SIGNALTOOL_THRESHOLD = 6,
	SIGNALTOOL_REGULATOR = 7,
	SIGNALTOOL_DISPLAY = 8,
	SIGNALTOOL_CAPACITOR = 9,
	SIGNALTOOL_RESISTOR = 10,
	SIGNALTOOL_PULSE = 11,
	SIGNALTOOL_CLOCK = 12,
	SIGNALTOOL_DISTANCE_SENSOR = 13,
	SIGNALTOOL_VELOCITY_SENSOR = 14,
	SIGNALTOOL_ANGLE_SENSOR = 15,
	SIGNALTOOL_RANDOMIZER = 16,
	SIGNALTOOL_LATCH = 17,
	NUM_SIGNALTOOLS,
};

enum ERopeToolMode
{
	ROPETOOLMODE_ROPE = 0,
	ROPETOOLMODE_WIRE = 1,
	ROPETOOLMODE_SPRING = 2,
	NUM_ROPESTYLES,
};

enum EDrivingSeatMode
{
	DRIVINGSEAT_NONE = 0,
	DRIVINGSEAT_MENU,
	DRIVINGSEAT_WINCH,
	DRIVINGSEAT_THRUSTER,
};

enum EWinchAdjustMode
{
	WINCH_ADJUST_LENGTH = 0,
	WINCH_ADJUST_STIFFNESS = 1,
};

enum ELaserTool
{
	LASERTOOL_ACTIVATE = 0,
	LASERTOOL_MOVE = 1,
	NUM_LASERTOOLS,
};

class CGameControllerBuilder : public CGameControllerDDRace  
{  
protected:  
    // 跟踪每个玩家的当前武器状态  
    int m_aPlayerLastWeapon[MAX_CLIENTS];  
	bool m_aPlayerBuildToolsEnabled[MAX_CLIENTS];
	bool m_aPlayerInBuildMode[MAX_CLIENTS];  
	bool m_aPlayerInSpectatorBuildMode[MAX_CLIENTS];
	bool m_aPlayerSpectatorBuildDebug[MAX_CLIENTS];
	bool m_aPlayerSpectatorBuildPaintMode[MAX_CLIENTS];
    bool m_aPlayerInDemolishMode[MAX_CLIENTS];
	int m_aPlayerSelectionStage[MAX_CLIENTS];
    int m_aPlayerSelectedBlockType[MAX_CLIENTS];  
    vec2 m_aPlayerLockedPosition[MAX_CLIENTS];
    int m_aPlayerSelectionExitTick[MAX_CLIENTS];
	int m_aPlayerBlockCount[MAX_CLIENTS];
	static constexpr int MAX_BLOCKS_PER_PLAYER = 120;
	float m_aPlayerPendingAngle[MAX_CLIENTS];
	int m_aPlayerPendingForce[MAX_CLIENTS];
	int m_aPlayerPrevNextWeapon[MAX_CLIENTS];
	int m_aPlayerPrevPrevWeapon[MAX_CLIENTS];
	int m_aPlayerStageLaserIds[MAX_CLIENTS][3];
	bool m_aPlayerPhysicalDebug[MAX_CLIENTS];
	bool m_aPlayerSuppressPlacementUntilFireRelease[MAX_CLIENTS];
	bool m_aPlayerHasRopeAnchor[MAX_CLIENTS];
	SBuilderRopeAnchor m_aPlayerRopeAnchor[MAX_CLIENTS];
	int m_aPlayerRopeStyle[MAX_CLIENTS];
	CBuilderWinch *m_apPlayerOperatingWinch[MAX_CLIENTS];
	int m_aPlayerWinchAdjustMode[MAX_CLIENTS];
	int m_aPlayerGrenadeToolCategory[MAX_CLIENTS];
	int m_aPlayerLaserTool[MAX_CLIENTS];
	CPhysicalBlock *m_apPlayerMovingPhysicalBlock[MAX_CLIENTS];
	vec2 m_aPlayerMovingBlockOffset[MAX_CLIENTS];
	vec2 m_aPlayerMovingBlockStartPos[MAX_CLIENTS];
	float m_aPlayerMovingBlockAngle[MAX_CLIENTS];
	float m_aPlayerMovingBlockStartAngle[MAX_CLIENTS];
	int m_aPlayerMoveMarkerId[MAX_CLIENTS];
	int m_aPlayerPhysicalTool[MAX_CLIENTS];
	int m_aPlayerSignalTool[MAX_CLIENTS];
	CBuilderSeat *m_apPlayerDrivingSeat[MAX_CLIENTS];
	CBuilderThruster *m_apPlayerOperatingThruster[MAX_CLIENTS];
	int m_aPlayerDrivingSeatMode[MAX_CLIENTS];
	int m_aPlayerDrivingSeatSelectedIndex[MAX_CLIENTS];
	int m_aPlayerDrivingSeatMarkerId[MAX_CLIENTS];
	int m_aPlayerPrevHookInput[MAX_CLIENTS];
	int m_aPlayerPrevSpecBuildPlaceInput[MAX_CLIENTS];
	int m_aPlayerLastSpecBuildPaintTick[MAX_CLIENTS];
	int m_aPlayerPrevJumpInput[MAX_CLIENTS];
	vec2 m_aPlayerThrusterDirection[MAX_CLIENTS];
	vec2 m_aPlayerPendingThrusterDirection[MAX_CLIENTS];
	vec2 m_aPlayerSliderAxis[MAX_CLIENTS];
	vec2 m_aPlayerPendingSliderAxis[MAX_CLIENTS];
	bool m_aPlayerBlueprintHasFirstCorner[MAX_CLIENTS];
	vec2 m_aPlayerBlueprintCornerA[MAX_CLIENTS];
	vec2 m_aPlayerBlueprintCornerB[MAX_CLIENTS];
	vec2 m_aPlayerBlueprintPlaceSize[MAX_CLIENTS];
	int m_aPlayerBlueprintPrevFire[MAX_CLIENTS];
	int m_aPlayerBlueprintPrevHook[MAX_CLIENTS];
	int m_aPlayerBlueprintLaserIds[MAX_CLIENTS][8];
	std::string m_aPlayerBlueprintPlaceName[MAX_CLIENTS];
	

    int m_aPlayerBroadcastTick[MAX_CLIENTS]; 
    const char* GetBlockTypeName(int BlockType);  
    const char* GetBlockTypeDescription(int BlockType);  
    virtual void HandlePlayerBroadcast(int ClientId);  
    bool IsPlayerHoveringBlockSelector(int ClientId);
    int GetHoveredBlockType(int ClientId);
      
    // 预览实体管理  
    std::vector<class CPreviewableEntity*> m_vpPlayerPreviewEntities[MAX_CLIENTS];  
    vec2 m_aPlayerLastPlacePos[MAX_CLIENTS];

    bool m_aPlayerNeedsNewPreview[MAX_CLIENTS];  
    int m_aPlayerLastPlaceTick[MAX_CLIENTS];



    void FindAndMergeOuterEdges(const std::vector<CBuilderBlock*>& Group, std::vector<std::pair<vec2, vec2>>& OutMergedEdges) const;
    CBuilderBlock* FindGroupLeader(const std::vector<CBuilderBlock*>& MergedGroup) const;

    bool m_bBlockGroupsDirty; 

    // 轮廓数据统一管理
    std::unordered_map<CBuilderBlock*, std::vector<std::pair<vec2, vec2>>> m_BlockOutlines;
    std::unordered_map<CBuilderBlock*, std::pair<vec2, vec2>> m_BlockOutlineBounds;
    std::unordered_map<CBuilderBlock*, int> m_BlockRenderStates;

    // 增量更新系统 - GroupId方案
    std::set<CBuilderBlock*> m_DirtyBlocks;
    int m_NextGroupId = 0;
    std::unordered_map<int, std::set<CBuilderBlock*>> m_GroupData; // GroupId -> 组成员
    std::unordered_map<CBuilderBlock*, int> m_BlockGroupId;        // 方块 -> GroupId

    // 门实体管理
    std::unordered_map<CBuilderBlock*, CDoor*> m_BlockDoorMap;
    std::vector<CDoor*> m_OrphanedDoors;

    // 网格空间索引 (Phase 1)
    std::unordered_map<uint64_t, CBuilderBlock*> m_BlockGrid;
	std::unordered_map<uint64_t, CBuilderBlock*> m_HingeBaseBlockGrid;
	std::unordered_map<uint64_t, CBuilderBlock*> m_HingeOverlayBlockGrid;
	std::unordered_map<uint64_t, CBuilderHinge*> m_HingeGrid;
    std::unordered_map<uint64_t, CFlowingFreeze*> m_FlowingFreezeGrid;
	std::unordered_map<CBuilderSeat*, std::vector<CBuilderWinch*>> m_SeatWinchConnections;
	std::unordered_map<CBuilderWinch*, CBuilderSeat*> m_WinchSeatConnection;
	std::unordered_map<CBuilderSeat*, std::vector<CBuilderThruster*>> m_SeatThrusterConnections;
	std::unordered_map<CBuilderThruster*, CBuilderSeat*> m_ThrusterSeatConnection;


    // 分帧处理常量 (Phase 6)
    static constexpr int MAX_DIRTY_BLOCKS_PER_TICK = 2;



public:  
    CGameControllerBuilder(class CGameContext *pGameServer);  
    ~CGameControllerBuilder();  
  
    void OnCharacterSpawn(class CCharacter *pChr) override;  
    void OnPlayerConnect(class CPlayer *pPlayer) override;  
    void OnPlayerDisconnect(class CPlayer *pPlayer, const char *pReason) override;  
    void Tick() override;  
    void Snap(int SnappingClient) override;
      
    // 武器检测方法  
    void CheckWeaponSwitch(class CCharacter *pChr);  
    void EnterBuildMode(int ClientId);  
    void ExitBuildMode(int ClientId);  
    bool IsInBuildMode(int ClientId) const;  
      
    // 预览实体管理方法  
	void CreateBuilderBlockPreview(int ClientId);
	void CreateSpectatorBuilderBlockPreview(int ClientId);
	void CreatePhysicalToolPreview(int ClientId);
	void CreateSignalToolPreview(int ClientId);
	void CreateGrenadeToolPreview(int ClientId);
	void ClearPlayerPreviewEntities(int ClientId);
	void OnPreviewEntityDestroyed(int ClientId, class CPreviewableEntity *pEntity);
	virtual bool AreBuildToolsEnabled(int ClientId) const;
	virtual bool AllowBlockSelection(int ClientId) const { return true; }
	bool IsInSpectatorBuildMode(int ClientId) const;
	void ToggleSpectatorBuildMode(int ClientId);
	bool ToggleSpectatorBuildDebug(int ClientId);
	bool ToggleSpectatorBuildPaintMode(int ClientId);
	bool PlaceSpectatorBuildBlock(int ClientId, bool Notify);
	void TickSpectatorBuildMode(int ClientId);
	bool OnWeaponFire(class CCharacter *pChr, int Weapon, vec2 Direction, vec2 ProjStartPos) override;

	virtual bool OnBuilderBlockPlaced(int ClientId, vec2 Pos, class CBuilderBlock* pBlock);
	virtual bool OnBuilderWinchPlaced(int ClientId, vec2 Pos, CBuilderWinch *pWinch);
	virtual bool OnBuilderSeatPlaced(int ClientId, vec2 Pos, CBuilderSeat *pSeat);
	virtual bool OnBuilderThrusterPlaced(int ClientId, vec2 Pos, CBuilderThruster *pThruster);
	virtual bool OnBuilderWheelPlaced(int ClientId, vec2 Pos, CBuilderWheel *pWheel);
	virtual bool OnBuilderHingePlaced(int ClientId, vec2 Pos, CBuilderHinge *pHinge);
	virtual bool OnBuilderSliderPlaced(int ClientId, vec2 Pos, class CBuilderSlider *pSlider);
	virtual bool OnBuilderSignalPlaced(int ClientId, vec2 Pos, CBuilderSignal *pSignal);
	void OnBuilderSeatDestroyed(CBuilderSeat *pSeat);
	void OnBuilderWinchDestroyed(CBuilderWinch *pWinch);
	void OnBuilderThrusterDestroyed(CBuilderThruster *pThruster);
	void OnBuilderWheelDestroyed(CBuilderWheel *pWheel);
	void OnBuilderHingeDestroyed(CBuilderHinge *pHinge);
	void OnBuilderSliderDestroyed(class CBuilderSlider *pSlider);

    // 拆除模式管理方法  
    void EnterDemolishMode(int ClientId);  
    void ExitDemolishMode(int ClientId);  
    bool IsInDemolishMode(int ClientId) const;  
    void CreateDemolishPreview(int ClientId);
    virtual void OnBuilderBlockDemolished(int ClientId, vec2 Pos);
    void SetBlockGroupsDirty() { m_bBlockGroupsDirty = true; } 

    const std::unordered_map<CBuilderBlock*, std::vector<std::pair<vec2, vec2>>>& GetBlockOutlines() const { return m_BlockOutlines; }  
    void ClearBlockOutline(CBuilderBlock* pBlock);

	virtual bool IsBlockVisibleTo(int BlockOwnerId, int SnappingClient);
	virtual bool IsBlockVisibleToSnap(int SnappingClient, vec2 Pos, int BlockOwnerId) { return IsBlockVisibleTo(BlockOwnerId, SnappingClient); }
	bool ShouldSuppressPreviewPlacement(int ClientId) const;
	virtual bool ShouldSkipEntityClipForBlockSnap(CBuilderBlock *pBlock, int SnappingClient);
	virtual bool GetBlockRenderForSnap(CBuilderBlock *pBlock, int SnappingClient, std::vector<std::pair<vec2, vec2>> &OutEdges, bool &OutDrawIndividual);
	virtual bool CanPlaceBlockAt(vec2 Pos, int ClientId) const { return true; }
	virtual bool CanOverrideExistingBlock(vec2 GridPos, int ClientId) { return false; }
	bool CanPlaceHingeOverlayBlock(vec2 GridPos, int ClientId, int BlockType);
	virtual bool ShouldDestroyBlockOnDemolish() { return true; }
	virtual bool CanDemolishBlockAt(vec2 Pos, int ClientId) { return true; }
    void HandleF3Input(int ClientId);  
	void HandleF4Input(int ClientId);
	bool IsInSelectionMode(int ClientId) const;
    // 方块选择模式管理方法  
    void EnterSelectionMode(int ClientId);  
    void ExitSelectionMode(int ClientId);  
    void CreateBlockSelectionPreview(int ClientId);
	void OnBlockTypeSelected(int ClientId, int BlockType);
	void EnterBlueprintSelectionMode(int ClientId);
	void TickBlueprintTool(int ClientId, class CCharacter *pChr);
	void CancelBlueprintMode(int ClientId, bool Notify);
	void SnapBlueprintTool(int SnappingClient);
	void HandleBlueprintCommand(int ClientId, const char *pArgs);
	bool SaveBlueprintSelection(int ClientId, const char *pName);
	bool LoadBlueprintForPlacement(int ClientId, const char *pName);
	bool PlaceBlueprint(int ClientId, vec2 AnchorPos);
	void SendBlueprintHelp(int ClientId);
	void SendBlueprintList(int ClientId);
	void VoteBlueprint(int ClientId, const char *pName, int Delta);
	void EnterRopeStyleSelectionMode(int ClientId);
	void CreateRopeStyleSelectionPreview(int ClientId);
	void OnRopeStyleSelected(int ClientId, int Style);
	bool IsPlayerHoveringRopeStyleSelector(int ClientId);
	int GetHoveredRopeStyle(int ClientId);
	int GetRopeLaserType(int ClientId) const;
	const char *GetRopeStyleName(int Style) const;
	void EnterLaserToolSelectionMode(int ClientId);
	void CreateLaserToolSelectionPreview(int ClientId);
	void OnLaserToolSelected(int ClientId, int Tool);
	int GetHoveredLaserTool(int ClientId);
	const char *GetLaserToolName(int Tool) const;
	void EnterToolCategorySelectionMode(int ClientId);
	void CreateToolCategorySelectionPreview(int ClientId);
	void OnToolCategorySelected(int ClientId, int Category);
	int GetHoveredToolCategory(int ClientId);
	void EnterPhysicalToolSelectionMode(int ClientId);
	void CreatePhysicalToolSelectionPreview(int ClientId);
	void OnPhysicalToolSelected(int ClientId, int Tool);
	int GetHoveredPhysicalTool(int ClientId);
	const char *GetPhysicalToolName(int ClientId) const;
	void EnterSignalToolSelectionMode(int ClientId);
	void CreateSignalToolSelectionPreview(int ClientId);
	void OnSignalToolSelected(int ClientId, int Tool);
	int GetHoveredSignalTool(int ClientId);
	const char *GetSignalToolName(int Tool) const;

    void SendImmediateBroadcast(int ClientId);

	void ClearPlayerBlocks(int ClientId);
	void ClearPlayerBuildEntities(int ClientId);
	void DecrementPlayerBlockCount(int ClientId) { if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerBlockCount[ClientId] > 0) m_aPlayerBlockCount[ClientId]--; }
	void IncrementPlayerBlockCount(int ClientId) { if(ClientId >= 0 && ClientId < MAX_CLIENTS) m_aPlayerBlockCount[ClientId]++; }
    bool CanPlayerPlaceBlock(int ClientId) const { return GetPlayerBlockCount(ClientId) < MAX_BLOCKS_PER_PLAYER; }
	int GetPlayerBlockCount(int ClientId) const { return (ClientId >= 0 && ClientId < MAX_CLIENTS) ? m_aPlayerBlockCount[ClientId] : 0; }
	bool IsPhysicalDebugEnabled(int ClientId) const { return ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalDebug[ClientId]; }
	bool TogglePhysicalDebug(int ClientId) { if(ClientId < 0 || ClientId >= MAX_CLIENTS) return false; m_aPlayerPhysicalDebug[ClientId] = !m_aPlayerPhysicalDebug[ClientId]; return m_aPlayerPhysicalDebug[ClientId]; }
	void ForceDisableBuildTools(int ClientId);
    int GetPlayerSelectionExitTick(int ClientId) const   
    {   
        if(ClientId < 0 || ClientId >= MAX_CLIENTS) return 0;  
        return m_aPlayerSelectionExitTick[ClientId];   
    }
    
    
    // 增量更新系统方法  
    void UpdateBlockGroups();
    void UpdateBlockGroupsIncremental();  
    void MarkBlockGroupDirty(CBuilderBlock* pBlock);  
    void InvalidateBlockGroup(CBuilderBlock* pBlock);  
    std::set<CBuilderBlock*> FindConnectedGroup(CBuilderBlock* pStartBlock);  
    void ApplyGroupRenderState(const std::set<CBuilderBlock*>& Group);
    void StoreBlockOutline(CBuilderBlock *pLeader, const std::vector<std::pair<vec2, vec2>> &Edges);
    bool IsOutlineBoundsClipped(CBuilderBlock *pLeader, int SnappingClient);
    CBuilderBlock *IntersectActivatableBlock(int ClientId, vec2 From, vec2 To);
    bool ActivatePhysicalBlock(int ClientId, CBuilderBlock *pBlock, int *pActivatedBlocks = nullptr);
	bool ActivateFreezeFlow(int ClientId, CBuilderBlock *pBlock, int *pActivatedBlocks = nullptr);
	class CPhysicalBlock *IntersectPhysicalBlock(int ClientId, vec2 From, vec2 To, vec2 *pOutHit = nullptr);
	bool CanMovePhysicalBlock(int ClientId, class CPhysicalBlock *pBlock, bool Notify);
	class CPhysicalBlock *GetHoveredPhysicalBlock(int ClientId, class CCharacter *pChr, vec2 *pOutMousePos = nullptr);
	void TickLaserMoveTool(int ClientId, class CCharacter *pChr);
	bool HandleLaserMoveToolFire(class CCharacter *pChr);
	void CancelMovingPhysicalBlock(int ClientId, bool Notify);
	void SnapLaserMoveMarker(int SnappingClient);
	bool TryDephysicalizeBlock(int ClientId, class CPhysicalBlock *pBlock, int *pRestoredBlocks = nullptr);
	bool FindDephysicalizeRestoreCells(int ClientId, class CPhysicalBlock *pBlock, vec2 *pOutAnchor, std::vector<vec2> *pvOutCells);
	bool CanRestorePhysicalShapeAt(int ClientId, class CPhysicalBlock *pBlock, vec2 AnchorPos, std::vector<vec2> *pvOutCells);
	vec2 SnapToBuilderGrid(vec2 Pos) const;
    bool IntersectSegmentBox(vec2 From, vec2 To, vec2 Center, vec2 Size, float *pOutFraction) const;
	bool GetRopeAimTarget(int ClientId, SBuilderRopeAnchor *pAnchor, char *pLabel, int LabelSize);
	bool GetRopeAimTargetFromCharacter(class CCharacter *pChr, SBuilderRopeAnchor *pAnchor, char *pLabel, int LabelSize);
	bool GetWireAimTargetFromCharacter(class CCharacter *pChr, SBuilderRopeAnchor *pAnchor, char *pLabel, int LabelSize);
	bool HandleRopeToolFire(class CCharacter *pChr, vec2 Direction, vec2 ProjStartPos);
	bool HandleWireToolFire(class CCharacter *pChr, vec2 Direction, vec2 ProjStartPos);
	bool HandleRopeHammerFire(class CCharacter *pChr, vec2 Direction, vec2 ProjStartPos);
	bool HandlePhysicalToolFire(class CCharacter *pChr, vec2 Direction, vec2 ProjStartPos);
	int CountBuilderRopes(int OwnerId = -1) const;
	bool CanCreateBuilderRope(int ClientId, bool Notify);
	int CountPhysicalGroups(int OwnerId = -1) const;
	bool CanCreatePhysicalGroup(int ClientId, bool Notify);
	CBuilderWinch *FindUsableWinchNear(int ClientId, vec2 Pos);
	void AttachNearbyWinchesToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	CBuilderSeat *FindUsableSeatNear(int ClientId, vec2 Pos, bool RequireAttached = true);
	void AttachNearbySeatsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	void AttachNearbyThrustersToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	void AttachNearbyWheelsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	void AttachNearbyHingesToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	void AttachNearbySlidersToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	void AttachNearbySignalsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	void RefreshBuilderBlockAnchorsToPhysicalBlock(const std::set<CBuilderBlock *> &Group, class CPhysicalBlock *pPhysicalBlock);
	bool ConnectSeatToWinch(int ClientId, CBuilderSeat *pSeat, CBuilderWinch *pWinch);
	bool ConnectSeatToThruster(int ClientId, CBuilderSeat *pSeat, CBuilderThruster *pThruster);
	void RemoveSeatConnections(CBuilderSeat *pSeat);
	void RemoveWinchSeatConnection(CBuilderWinch *pWinch);
	void RemoveThrusterSeatConnection(CBuilderThruster *pThruster);
	std::vector<CBuilderWinch *> *PruneSeatWinchConnections(CBuilderSeat *pSeat, int ClientId);
	const std::vector<CBuilderWinch *> *GetSeatWinchConnections(CBuilderSeat *pSeat) const;
	std::vector<CBuilderThruster *> *PruneSeatThrusterConnections(CBuilderSeat *pSeat, int ClientId);
	const std::vector<CBuilderThruster *> *GetSeatThrusterConnections(CBuilderSeat *pSeat) const;
	bool IsWinchConnectedToSeat(CBuilderWinch *pWinch) const { return m_WinchSeatConnection.find(pWinch) != m_WinchSeatConnection.end(); }
	bool IsThrusterConnectedToSeat(CBuilderThruster *pThruster) const { return m_ThrusterSeatConnection.find(pThruster) != m_ThrusterSeatConnection.end(); }
	CBuilderSeat *GetDrivingSeatForWinch(CBuilderWinch *pWinch) const;
	CBuilderSeat *GetDrivingSeatForThruster(CBuilderThruster *pThruster) const;
	void UpdateSignalNetwork();
	bool IsWeightPlateBlock(CBuilderBlock *pBlock) const;
	int CalculateWeightPlateSignal(CBuilderBlock *pStart);
	bool AreWinchesSuiteGrouped(CBuilderWinch *pA, CBuilderWinch *pB);
	bool AreThrustersSuiteGrouped(CBuilderThruster *pA, CBuilderThruster *pB);
	void BuildSeatWinchGroups(CBuilderSeat *pSeat, int ClientId, std::vector<std::vector<CBuilderWinch *>> &OutGroups);
	void BuildSeatThrusterGroups(CBuilderSeat *pSeat, int ClientId, std::vector<std::vector<CBuilderThruster *>> &OutGroups);
	bool ShouldShowBuilderWire(int SnappingClient, int OwnerId);
	void EnterDrivingSeat(int ClientId, CBuilderSeat *pSeat);
	void LeaveDrivingSeat(int ClientId, bool MovePlayerOut = true);
	void TickDrivingSeat(int ClientId, class CCharacter *pChr);
	bool IsDrivingSeatActive(int ClientId) const { return ClientId >= 0 && ClientId < MAX_CLIENTS && m_apPlayerDrivingSeat[ClientId] != nullptr; }
	bool HandleDrivingSeatFire(int ClientId);
	bool GetDrivingSeatSelectedSuitePos(int ClientId, vec2 *pOutPos);
	void SnapDrivingSeatSelectedSuiteMarker(int SnappingClient);
    // 新增：门实体管理方法
    void CreateDoorForBlock(CBuilderBlock* pBlock);
    void RemoveDoorForBlock(CBuilderBlock* pBlock);
    void CleanupOrphanedDoors();
    CDoor* GetDoorForBlock(CBuilderBlock* pBlock);

    // 网格空间索引方法 (Phase 1)
	void RegisterBlock(CBuilderBlock* pBlock);
	void UnregisterBlock(CBuilderBlock* pBlock);
    CBuilderBlock* GetBlockAtGrid(int gx, int gy);
	CBuilderBlock* GetBlockAtGridForType(int gx, int gy, int BlockType);
    CBuilderBlock* GetBlockAtPos(vec2 Pos);
	CBuilderBlock* GetHingeBaseBlockAtGrid(int gx, int gy);
	CBuilderBlock* GetHingeOverlayBlockAtGrid(int gx, int gy);
	CBuilderHinge* GetHingeAtGrid(int gx, int gy);
	bool IsBlockHiddenByHingeOverlay(CBuilderBlock *pBlock) const;
	bool IsPhysicalizedHingeAt(vec2 Pos) const;
	void RegisterHinge(CBuilderHinge *pHinge, CBuilderBlock *pBaseBlock);
	void UnregisterHinge(CBuilderHinge *pHinge);
	bool DemolishTopHingeLayer(int ClientId, vec2 Pos);
    void RegisterFlowingFreeze(CFlowingFreeze *pFreeze);
    void UnregisterFlowingFreeze(CFlowingFreeze *pFreeze);
    CFlowingFreeze *GetFlowingFreezeAtGrid(int gx, int gy);
    bool CanFlowingFreezeOccupyGrid(int gx, int gy);
    bool SpawnFlowingFreeze(int OwnerId, int gx, int gy, int Level, vec2 FlowDir = vec2(0.0f, 1.0f));
    void ClearPlayerFlowingFreeze(int ClientId);
    static uint64_t GridKey(int gx, int gy) { return ((uint64_t)(unsigned int)gx << 32) | (unsigned int)gy; }
    static uint64_t PosToGridKey(vec2 Pos) { return GridKey((int)Pos.x / 32, (int)Pos.y / 32); }

    bool IsBlockValid(CBuilderBlock* pBlock);

    bool m_aPlayerRemainBlocks[MAX_CLIENTS];
    
};  
  
#endif // GAME_SERVER_GAMEMODES_BUILDER_H
