/* Builder game mode implementation */  
#include "builder.h"  
  
#include <engine/server.h>  
#include <engine/shared/config.h>  
#include <game/server/entities/character.h>  
#include <game/server/entity.h>
#include <game/server/gamecontext.h>  
#include <game/server/player.h>  
#include <game/generated/server_data.h>
#include <game/version.h>  
#include "../entities/builder_block.h"  
#include "../entities/builder_rope.h"
#include "../entities/builder_seat.h"
#include "../entities/builder_suspension.h"
#include "../entities/builder_thruster.h"
#include "../entities/builder_wheel.h"
#include "../entities/builder_winch.h"
#include "../entities/demolish_preview.h"
#include "../entities/flowing_freeze.h"
#include "../entities/physical_tool_selector.h"
#include "../entities/physical_block.h"
#include "../entities/rope_style_selector.h"
#include <game/mapitems.h>
#include "../entities/block_selector.h"
#include <engine/shared/protocolglue.h>
#include <algorithm>
#include <vector>
#include <queue> 
#include <cmath>
  
#define GAME_TYPE_NAME "Builder"  
#define TEST_TYPE_NAME "TestBuilder"  

static vec2 ClosestCardinalDirection(vec2 Target)
{
	if(length_squared(Target) <= 0.0001f)
		return vec2(-1.0f, 0.0f);
	if(absolute(Target.x) >= absolute(Target.y))
		return vec2(Target.x >= 0.0f ? 1.0f : -1.0f, 0.0f);
	return vec2(0.0f, Target.y >= 0.0f ? 1.0f : -1.0f);
}

static const char *CardinalDirectionName(vec2 Dir)
{
	if(Dir.x < -0.5f)
		return "左";
	if(Dir.x > 0.5f)
		return "右";
	if(Dir.y < -0.5f)
		return "上";
	if(Dir.y > 0.5f)
		return "下";
	return "左";
}
  
static void ConRemain(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	pController->m_aPlayerRemainBlocks[ClientId] = !pController->m_aPlayerRemainBlocks[ClientId];
	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "Block remain: %s",
		pController->m_aPlayerRemainBlocks[ClientId] ? "ON" : "OFF");
	pGameServer->SendChatTarget(ClientId, aBuf);
}

static void ConPhysDebug(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	const bool Enabled = pController->TogglePhysicalDebug(ClientId);
	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "Physical debug: %s",
		Enabled ? "ON" : "OFF");
	pGameServer->SendChatTarget(ClientId, aBuf);
}

CGameControllerBuilder::CGameControllerBuilder(class CGameContext *pGameServer) :  
    CGameControllerDDRace(pGameServer)  
{  
    // 设置游戏类型名称  
    m_pGameType = g_Config.m_SvTestingCommands ? TEST_TYPE_NAME : GAME_TYPE_NAME;  
    m_GameFlags = protocol7::GAMEFLAG_RACE; 
    m_bBlockGroupsDirty = true;
    m_DirtyBlocks.clear();
    m_NextGroupId = 0;
    m_GroupData.clear();
    m_BlockGroupId.clear();
    m_BlockDoorMap.clear();
    m_BlockOutlineBounds.clear();
    m_OrphanedDoors.clear();
    m_BlockGrid.clear();
    m_FlowingFreezeGrid.clear();

      
    // 初始化玩家状态数组  
    for(int i = 0; i < MAX_CLIENTS; i++)  
    {  
        m_aPlayerLastWeapon[i] = WEAPON_GUN;  
        m_aPlayerInBuildMode[i] = false;  
        m_vpPlayerPreviewEntities[i].clear();  
        m_aPlayerLastPlacePos[i] = vec2(0, 0);
        m_aPlayerInDemolishMode[i] = false;  
		m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
        m_aPlayerSelectedBlockType[i] = 0; // 默认方块类型  
        m_aPlayerLockedPosition[i] = vec2(0, 0);  
        m_aPlayerBroadcastTick[i] = 0;  
        m_aPlayerSelectionExitTick[i] = 0;
		m_aPlayerBlockCount[i] = 0;
		m_aPlayerRemainBlocks[i] = false;
		m_aPlayerPendingAngle[i] = 0.0f;
		m_aPlayerPendingForce[i] = 128;
		m_aPlayerPrevNextWeapon[i] = 0;
		m_aPlayerPrevPrevWeapon[i] = 0;
		m_aPlayerPhysicalDebug[i] = false;
		m_aPlayerSuppressPlacementUntilFireRelease[i] = false;
		m_aPlayerHasRopeAnchor[i] = false;
		m_aPlayerRopeAnchor[i] = SBuilderRopeAnchor();
		m_aPlayerRopeStyle[i] = ROPESTYLE_FREEZE;
		m_apPlayerOperatingWinch[i] = nullptr;
		m_aPlayerPhysicalTool[i] = PHYSICALTOOL_WINCH;
		m_apPlayerDrivingSeat[i] = nullptr;
		m_apPlayerOperatingThruster[i] = nullptr;
		m_aPlayerDrivingSeatMode[i] = DRIVINGSEAT_NONE;
		m_aPlayerDrivingSeatSelectedIndex[i] = 0;
		m_aPlayerPrevHookInput[i] = 0;
		m_aPlayerPrevJumpInput[i] = 0;
		m_aPlayerThrusterDirection[i] = vec2(-1.0f, 0.0f);
		m_aPlayerPendingThrusterDirection[i] = vec2(-1.0f, 0.0f);
		for(int j = 0; j < 3; j++) m_aPlayerStageLaserIds[i][j] = -1;

    }  

      
    // 调试输出  
    dbg_msg("builder", "Builder game mode initialized");

	// 注册/remain命令
	GameServer()->Console()->Register("remain", "", CFGFLAG_CHAT, ConRemain, GameServer(), "Keep your blocks after disconnect");  
	GameServer()->Console()->Register("physdebug", "", CFGFLAG_CHAT, ConPhysDebug, GameServer(), "Toggle physical block debug rendering");  
}  
  
CGameControllerBuilder::~CGameControllerBuilder()  
{  
    // 清理所有门实体映射  
    for(auto& pair : m_BlockDoorMap)  
    {  
        if(pair.second)  
        {  
            pair.second->m_pOwner = nullptr;  
            pair.second->Reset();  
        }  
    }  
    m_BlockDoorMap.clear();
    m_OrphanedDoors.clear();
    m_BlockGrid.clear();
    m_FlowingFreezeGrid.clear();
    m_SeatWinchConnections.clear();
    m_WinchSeatConnection.clear();
    m_SeatThrusterConnections.clear();
    m_ThrusterSeatConnection.clear();
    m_WheelSuspensionConnection.clear();
    m_SuspensionWheelConnection.clear();
}
  
void CGameControllerBuilder::OnCharacterSpawn(class CCharacter *pChr)  
{  
    // 调用父类方法  
    CGameControllerDDRace::OnCharacterSpawn(pChr);  
      
    if(pChr && pChr->GetPlayer())  
    {  
        int ClientId = pChr->GetPlayer()->GetCid();  
        pChr->GiveWeapon(WEAPON_LASER);
        pChr->GiveWeapon(WEAPON_SHOTGUN);
        pChr->GiveWeapon(WEAPON_GRENADE);
          
        // 重置玩家状态  
        m_aPlayerLastWeapon[ClientId] = WEAPON_GUN;  
        m_aPlayerInBuildMode[ClientId] = true;  
        m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
        m_aPlayerHasRopeAnchor[ClientId] = false;
        m_apPlayerOperatingWinch[ClientId] = nullptr;
        m_aPlayerPhysicalTool[ClientId] = PHYSICALTOOL_WINCH;
        m_apPlayerOperatingThruster[ClientId] = nullptr;
        LeaveDrivingSeat(ClientId, false);
        m_aPlayerPrevHookInput[ClientId] = 0;
        m_aPlayerPrevJumpInput[ClientId] = 0;
        m_aPlayerPendingThrusterDirection[ClientId] = m_aPlayerThrusterDirection[ClientId];
	    m_aPlayerBroadcastTick[ClientId] = 0;  
        m_aPlayerSelectionExitTick[ClientId] = 0;
          
        // 调试输出  
        dbg_msg("builder", "Player %d spawned in Builder mode", ClientId);  
    }  
}  
  
void CGameControllerBuilder::OnPlayerConnect(class CPlayer *pPlayer)  
{  
    // 调用父类方法  
    CGameControllerDDRace::OnPlayerConnect(pPlayer);  
      
    int ClientId = pPlayer->GetCid();  
      
    // 初始化新连接玩家的状态  
    m_aPlayerLastWeapon[ClientId] = WEAPON_GUN;  
    m_aPlayerInBuildMode[ClientId] = true;  
    m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
    m_aPlayerSelectedBlockType[ClientId] = 0;
	m_aPlayerBlockCount[ClientId] = 0;
    m_aPlayerBroadcastTick[ClientId] = 0;  
    m_aPlayerSelectionExitTick[ClientId] = 0;
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
    m_aPlayerHasRopeAnchor[ClientId] = false;
    m_aPlayerRopeAnchor[ClientId] = SBuilderRopeAnchor();
    m_aPlayerRopeStyle[ClientId] = ROPESTYLE_FREEZE;
    m_apPlayerOperatingWinch[ClientId] = nullptr;
    m_aPlayerPhysicalTool[ClientId] = PHYSICALTOOL_WINCH;
    m_apPlayerDrivingSeat[ClientId] = nullptr;
    m_apPlayerOperatingThruster[ClientId] = nullptr;
    m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_NONE;
    m_aPlayerDrivingSeatSelectedIndex[ClientId] = 0;
    m_aPlayerPrevHookInput[ClientId] = 0;
    m_aPlayerPrevJumpInput[ClientId] = 0;
    m_aPlayerThrusterDirection[ClientId] = vec2(-1.0f, 0.0f);
    m_aPlayerPendingThrusterDirection[ClientId] = vec2(-1.0f, 0.0f);
      
    // 发送欢迎消息   
}  
  
void CGameControllerBuilder::OnPlayerDisconnect(class CPlayer *pPlayer, const char *pReason)  
{  
    // 调用父类方法  
    CGameControllerDDRace::OnPlayerDisconnect(pPlayer, pReason);  
      
    int ClientId = pPlayer->GetCid();  
      
    // 清理断开连接玩家的状态和预览实体  
    ClearPlayerPreviewEntities(ClientId);  
    m_aPlayerLastWeapon[ClientId] = WEAPON_GUN;  
    m_aPlayerInBuildMode[ClientId] = false;  
    m_aPlayerInDemolishMode[ClientId] = false;
    m_aPlayerHasRopeAnchor[ClientId] = false;
    m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
    m_apPlayerOperatingWinch[ClientId] = nullptr;
    m_apPlayerOperatingThruster[ClientId] = nullptr;
    LeaveDrivingSeat(ClientId, false);
    m_aPlayerBroadcastTick[ClientId] = 0;
    m_aPlayerSelectionExitTick[ClientId] = 0;
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;

	// 玩家未使用/remain则自动清除其所放置的方块
	if(!m_aPlayerRemainBlocks[ClientId])
	{
		ClearPlayerBlocks(ClientId);
		ClearPlayerFlowingFreeze(ClientId);
	}
}   
  
void CGameControllerBuilder::Tick()  
{  
    // 调用父类Tick  
    CGameControllerDDRace::Tick();

    if(m_bBlockGroupsDirty)
    {
        // 先重置标记，UpdateBlockGroupsIncremental会在未处理完时重新设置
        m_bBlockGroupsDirty = false;
        UpdateBlockGroupsIncremental();
    }

    // 集中处理冰冻方块：遍历角色一次，查网格附近冰冻方块 (Phase 7)
    for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
	    pChar; pChar = (CCharacter *)pChar->TypeNext())
    {
	    if(!pChar->IsAlive())
		    continue;
	    vec2 CharPos = pChar->GetPos();
	    int gx = (int)CharPos.x / 32;
	    int gy = (int)CharPos.y / 32;
	    // 检查3x3网格范围内的功能方块。按角色查附近格子，比每个方块遍历角色稳定得多。
	    for(int dx = -1; dx <= 1; dx++)
	    {
		    for(int dy = -1; dy <= 1; dy++)
		    {
			    CBuilderBlock *pBlock = GetBlockAtGrid(gx + dx, gy + dy);
			    if(!pBlock || !pBlock->IsPlaced())
				    continue;
			    const int BlockType = pBlock->GetBlockType();
			    if(BlockType != 1 && BlockType != 3)
				    continue;

			    int CharOwner = pChar->GetPlayer() ? pChar->GetPlayer()->GetCid() : -1;
			    if(pBlock->GetOwnerId() >= 0 && CharOwner >= 0 && !IsBlockVisibleTo(pBlock->GetOwnerId(), CharOwner))
				    continue;

			    if(BlockType == 1)
			    {
				    float Dist = distance(CharPos, pBlock->GetPos());
				    if(Dist < 22.0f)
					    pChar->Freeze(3);
			    }
			    else if(BlockType == 3)
			    {
				    float Dist = distance(CharPos, pBlock->GetPos());
				    if(Dist < 28.0f)
					    pChar->AddVelocity(direction(pBlock->GetAngle()) * (pBlock->GetForce() / 50.0f));
			    }
		    }
	    }
    }

    // 检查所有玩家的武器切换  
    for(int i = 0; i < MAX_CLIENTS; i++)  
    {  
        CPlayer *pPlayer = GameServer()->m_apPlayers[i];  
        if(!pPlayer)  
            continue;  
              
        CCharacter *pChr = pPlayer->GetCharacter();  
        if(!pChr)  
            continue;  
        if(!AreBuildToolsEnabled(i))
        {
        	if(IsDrivingSeatActive(i))
        		LeaveDrivingSeat(i);
        	ForceDisableBuildTools(i);
        	m_aPlayerLastWeapon[i] = pChr->GetActiveWeapon();
        	continue;
        }
        if(IsDrivingSeatActive(i))
        {
        	TickDrivingSeat(i, pChr);
        	HandlePlayerBroadcast(i);
        	continue;
        }
        int Stage = m_aPlayerSelectionStage[i];
        if(Stage != SELECTSTAGE_NONE)
        {
        	pChr->SetPosition(m_aPlayerLockedPosition[i]);
        	pChr->SetVelocity(vec2(0, 0));
            if(pChr->GetActiveWeapon() != m_aPlayerLastWeapon[i])
                pChr->SetActiveWeapon(m_aPlayerLastWeapon[i]);
        
        	if(Stage == SELECTSTAGE_ANGLE)
        	{
        		vec2 MouseTarget = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
        		float Angle = atan2(MouseTarget.y, MouseTarget.x);
        		m_aPlayerPendingAngle[i] = Angle;
        		if((pChr->GetCore().m_Input.m_Fire & 1) &&
        		   Server()->Tick() - m_aPlayerSelectionExitTick[i] > Server()->TickSpeed() / 3)
        		{
        			m_aPlayerSelectionStage[i] = SELECTSTAGE_SPEED;
        			m_aPlayerSelectionExitTick[i] = Server()->Tick();
        			SendImmediateBroadcast(i);
        		}
        	}
        	else if(Stage == SELECTSTAGE_SPEED)
        	{
        		int NextWheel = (int)(unsigned char)pChr->GetCore().m_Input.m_NextWeapon;
        		int PrevWheel = (int)(unsigned char)pChr->GetCore().m_Input.m_PrevWeapon;
        		int LastNext = m_aPlayerPrevNextWeapon[i];
        		int LastPrev = m_aPlayerPrevPrevWeapon[i];
        		int NextPresses = (NextWheel - LastNext + 256) % 256;
        		if(NextPresses > 0 && NextPresses < 128)
        		{
        			m_aPlayerPendingForce[i] = minimum(m_aPlayerPendingForce[i] + NextPresses * 5, 255);
        			SendImmediateBroadcast(i);
        		}
        		int PrevPresses = (PrevWheel - LastPrev + 256) % 256;
        		if(PrevPresses > 0 && PrevPresses < 128)
        		{
        			m_aPlayerPendingForce[i] = maximum(m_aPlayerPendingForce[i] - PrevPresses * 5, 0);
        			SendImmediateBroadcast(i);
        		}
        		m_aPlayerPrevNextWeapon[i] = NextWheel;
        		m_aPlayerPrevPrevWeapon[i] = PrevWheel;
        		if((pChr->GetCore().m_Input.m_Fire & 1) &&
        		   Server()->Tick() - m_aPlayerSelectionExitTick[i] > Server()->TickSpeed() / 3)
        		{
        			m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
        			m_aPlayerSelectedBlockType[i] = 3;
                    m_aPlayerSuppressPlacementUntilFireRelease[i] = true;
        			ClearPlayerPreviewEntities(i);
        			if(IsInBuildMode(i))
        				CreateBuilderBlockPreview(i);
        			SendImmediateBroadcast(i);
        		}
        	}
		else if(Stage == SELECTSTAGE_WINCH_LENGTH)
		{
			CBuilderWinch *pWinch = m_apPlayerOperatingWinch[i];
			CBuilderRope *pRope = pWinch ? pWinch->GetRope() : nullptr;
			if(!pWinch || pWinch->IsMarkedForDestroy() || !pRope)
			{
				m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
				m_apPlayerOperatingWinch[i] = nullptr;
				SendImmediateBroadcast(i);
			}
			else
			{
				int NextWheel = (int)(unsigned char)pChr->GetCore().m_Input.m_NextWeapon;
				int PrevWheel = (int)(unsigned char)pChr->GetCore().m_Input.m_PrevWeapon;
				int NextPresses = (NextWheel - m_aPlayerPrevNextWeapon[i] + 256) % 256;
				int PrevPresses = (PrevWheel - m_aPlayerPrevPrevWeapon[i] + 256) % 256;
				float NewScale = pRope->GetRestScale();
				if(NextPresses > 0 && NextPresses < 128)
					NewScale += NextPresses * 0.05f;
				if(PrevPresses > 0 && PrevPresses < 128)
					NewScale -= PrevPresses * 0.05f;
				if(NewScale != pRope->GetRestScale())
				{
					pRope->SetRestScale(NewScale);
					SendImmediateBroadcast(i);
				}
				m_aPlayerPrevNextWeapon[i] = NextWheel;
				m_aPlayerPrevPrevWeapon[i] = PrevWheel;
				if((pChr->GetCore().m_Input.m_Fire & 1) &&
					Server()->Tick() - m_aPlayerSelectionExitTick[i] > Server()->TickSpeed() / 4)
				{
					m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
					m_apPlayerOperatingWinch[i] = nullptr;
					m_aPlayerSuppressPlacementUntilFireRelease[i] = true;
					SendImmediateBroadcast(i);
				}
			}
		}
		else if(Stage == SELECTSTAGE_PHYSICAL_TOOL)
		{
			// Tool selectors handle hover/click themselves while this stage locks movement.
		}
		else if(Stage == SELECTSTAGE_THRUSTER_DIRECTION)
		{
			vec2 MouseTarget = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
			vec2 NewDir = ClosestCardinalDirection(MouseTarget);
			if(NewDir != m_aPlayerPendingThrusterDirection[i])
			{
				m_aPlayerPendingThrusterDirection[i] = NewDir;
				SendImmediateBroadcast(i);
			}
			if((pChr->GetCore().m_Input.m_Fire & 1) &&
				Server()->Tick() - m_aPlayerSelectionExitTick[i] > Server()->TickSpeed() / 3)
			{
				m_aPlayerThrusterDirection[i] = m_aPlayerPendingThrusterDirection[i];
				m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
				m_aPlayerSuppressPlacementUntilFireRelease[i] = true;
				ClearPlayerPreviewEntities(i);
				CreatePhysicalToolPreview(i);
				SendImmediateBroadcast(i);
			}
		}
        }
        else if(m_aPlayerSuppressPlacementUntilFireRelease[i] && !(pChr->GetCore().m_Input.m_Fire & 1))
        {
            m_aPlayerSuppressPlacementUntilFireRelease[i] = false;
        }
              
        // 选择阶段阻止武器切换
        if(Stage == SELECTSTAGE_NONE)
        	CheckWeaponSwitch(pChr);
          
        // 处理延迟创建预览实体  
        if(m_aPlayerNeedsNewPreview[i] &&   
           Server()->Tick() - m_aPlayerLastPlaceTick[i] > Server()->TickSpeed() / 10) // 0.1秒延迟  
        {  
            m_aPlayerNeedsNewPreview[i] = false;  
            if(IsInBuildMode(i))  
            {  
                CreateBuilderBlockPreview(i);  
            } 
            else if(IsInDemolishMode(i))  
            {  
                CreateDemolishPreview(i);  
            }  
            else if(pChr->GetActiveWeapon() == WEAPON_GRENADE)
            {
                CreatePhysicalToolPreview(i);
            }
        }  
        HandlePlayerBroadcast(i);
    }  

}
  
void CGameControllerBuilder::CheckWeaponSwitch(class CCharacter *pChr)  
{  
    if(!pChr || !pChr->GetPlayer())  
        return;  
          
    int ClientId = pChr->GetPlayer()->GetCid();  
    int CurrentWeapon = pChr->GetActiveWeapon();  
      
    // 检查武器是否发生变化  
    if(CurrentWeapon != m_aPlayerLastWeapon[ClientId])  
    {  
        // 武器切换到枪械 - 进入建造模式  
        if(CurrentWeapon == WEAPON_GUN && !IsInBuildMode(ClientId))  
        {  
            // 如果在拆除模式，先退出  
            if(IsInDemolishMode(ClientId))  
                ExitDemolishMode(ClientId);  
            EnterBuildMode(ClientId);  
        }  
        // 武器切换到锤子 - 进入拆除模式  
        else if(CurrentWeapon == WEAPON_HAMMER && !IsInDemolishMode(ClientId))  
        {  
            // 如果在建造模式，先退出  
            if(IsInBuildMode(ClientId))  
                ExitBuildMode(ClientId);  
            ClearPlayerPreviewEntities(ClientId);
            EnterDemolishMode(ClientId);  
        }  
        else if(CurrentWeapon == WEAPON_GRENADE)
        {
            if(IsInBuildMode(ClientId))
                ExitBuildMode(ClientId);
            if(IsInDemolishMode(ClientId))
                ExitDemolishMode(ClientId);
            CreatePhysicalToolPreview(ClientId);
        }
        // 武器从枪械切换到其他武器 - 退出建造模式  
        else if(m_aPlayerLastWeapon[ClientId] == WEAPON_GUN && IsInBuildMode(ClientId))  
        {  
            ExitBuildMode(ClientId);  
        }  
        // 武器从锤子切换到其他武器 - 退出拆除模式  
        else if(m_aPlayerLastWeapon[ClientId] == WEAPON_HAMMER && IsInDemolishMode(ClientId))  
        {  
            ExitDemolishMode(ClientId);  
        }  
        else if(m_aPlayerLastWeapon[ClientId] == WEAPON_GRENADE && CurrentWeapon != WEAPON_GRENADE)
        {
            ClearPlayerPreviewEntities(ClientId);
        }
          
        // 更新记录的武器状态  
        m_aPlayerLastWeapon[ClientId] = CurrentWeapon;  
    }  
}
  
void CGameControllerBuilder::EnterBuildMode(int ClientId)  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return;  
    if(!AreBuildToolsEnabled(ClientId))
        return;
          
    m_aPlayerInBuildMode[ClientId] = true;  
      
    // 创建Builder方块预览  
    CreateBuilderBlockPreview(ClientId);  
      
    // 发送建造模式提示  
    m_aPlayerBroadcastTick[ClientId] = 0; // 重置计时器强制立即更新  
    HandlePlayerBroadcast(ClientId);  
      
    // 调试输出  
    dbg_msg("builder", "Player %d entered build mode", ClientId);  
} 
  
void CGameControllerBuilder::ExitBuildMode(int ClientId)    
{    
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)    
        return;    
            
    m_aPlayerInBuildMode[ClientId] = false;    
      
    // 如果玩家在选择模式，也要退出选择模式  
    if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE)  
    {  
        ExitSelectionMode(ClientId);  
    }  
        
    // 清理预览实体    
    ClearPlayerPreviewEntities(ClientId);    
        
    // 发送退出建造模式提示    
    m_aPlayerBroadcastTick[ClientId] = 0; // 重置计时器强制立即更新  
    HandlePlayerBroadcast(ClientId);  
        
    // 调试输出    
    dbg_msg("builder", "Player %d exited build mode", ClientId);    
}

bool CGameControllerBuilder::IsInBuildMode(int ClientId) const  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return false;  
          
    return m_aPlayerInBuildMode[ClientId];  
}

void CGameControllerBuilder::CreateBuilderBlockPreview(int ClientId)  
{  
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];  
    if(!pPlayer || !pPlayer->GetCharacter())  
        return;  
      
    ClearPlayerPreviewEntities(ClientId);  
      
    vec2 StartPos = (m_aPlayerLastPlacePos[ClientId].x != 0 || m_aPlayerLastPlacePos[ClientId].y != 0)   
                    ? m_aPlayerLastPlacePos[ClientId]   
                    : pPlayer->GetCharacter()->GetPos();  
      
    // 使用玩家选中的方块类型  
    int SelectedBlockType = m_aPlayerSelectedBlockType[ClientId];  
    CBuilderBlock *pBlock = new CBuilderBlock(&GameServer()->m_World, StartPos, ClientId, SelectedBlockType);  

    // SPEEDUP方块设置角度和力度
    if(SelectedBlockType == 3)
    {
    	pBlock->SetAngle(m_aPlayerPendingAngle[ClientId]);
    	pBlock->SetForce(m_aPlayerPendingForce[ClientId]);
    }
      
    m_vpPlayerPreviewEntities[ClientId].push_back(pBlock);  
}

void CGameControllerBuilder::CreatePhysicalToolPreview(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE)
		return;

	ClearPlayerPreviewEntities(ClientId);

	if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_WINCH)
	{
		CBuilderWinch *pWinch = new CBuilderWinch(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pWinch);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_SEAT)
	{
		CBuilderSeat *pSeat = new CBuilderSeat(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSeat);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_THRUSTER)
	{
		CBuilderThruster *pThruster = new CBuilderThruster(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, m_aPlayerThrusterDirection[ClientId], true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pThruster);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_WHEEL)
	{
		CBuilderWheel *pWheel = new CBuilderWheel(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pWheel);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_SUSPENSION)
	{
		CBuilderSuspension *pSuspension = new CBuilderSuspension(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSuspension);
	}
}
  
void CGameControllerBuilder::ClearPlayerPreviewEntities(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	// 安全地销毁所有预览状态的实体
	for(auto it = m_vpPlayerPreviewEntities[ClientId].begin();
		it != m_vpPlayerPreviewEntities[ClientId].end();)
	{
		CPreviewableEntity *pEntity = *it;

		// 添加多重安全检查
		if(pEntity &&
			!pEntity->IsMarkedForDestroy() &&
			pEntity->IsPreview())
		{
			pEntity->CancelPreview();
			it = m_vpPlayerPreviewEntities[ClientId].erase(it);
		}
		else
		{
			// 如果实体已经无效，直接从列表移除
			it = m_vpPlayerPreviewEntities[ClientId].erase(it);
		}
	}
}
  
void CGameControllerBuilder::OnPreviewEntityDestroyed(int ClientId, CPreviewableEntity *pEntity)  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return;  
          
    // 从预览实体列表中移除  
    auto &playerEntities = m_vpPlayerPreviewEntities[ClientId];  
    playerEntities.erase(  
        std::remove(playerEntities.begin(), playerEntities.end(), pEntity),  
        playerEntities.end()  
    );  
}

bool CGameControllerBuilder::OnWeaponFire(CCharacter *pChr, int Weapon, vec2 Direction, vec2 ProjStartPos)
{
	if(!pChr || !pChr->GetPlayer())
		return false;
	const int ClientId = pChr->GetPlayer()->GetCid();
	if(IsDrivingSeatActive(ClientId))
	{
		if(Weapon == WEAPON_GRENADE)
			return HandleDrivingSeatFire(ClientId);
		return true;
	}
	if(Weapon == WEAPON_SHOTGUN)
		return HandleRopeToolFire(pChr, Direction, ProjStartPos);
	if(Weapon == WEAPON_HAMMER && HandleRopeHammerFire(pChr, Direction, ProjStartPos))
		return true;
	if(Weapon == WEAPON_GRENADE)
		return HandlePhysicalToolFire(pChr, Direction, ProjStartPos);
	if(Weapon != WEAPON_LASER)
		return false;

	const float LaserReach = pChr->Tuning()->m_LaserReach;
	vec2 To = ProjStartPos + Direction * LaserReach;

	vec2 CollisionPos;
	vec2 BeforeCollisionPos;
	if(GameServer()->Collision()->IntersectLineTeleWeapon(ProjStartPos, To, &CollisionPos, &BeforeCollisionPos))
		To = BeforeCollisionPos;

	CBuilderBlock *pBlock = IntersectActivatableBlock(ClientId, ProjStartPos, To);
	int ActivatedBlocks = 0;
	const int ActivatableBlockType = pBlock ? pBlock->GetBlockType() : -1;
	const vec2 ActivatableBlockPos = pBlock ? pBlock->GetPos() : vec2(0.0f, 0.0f);
	if(pBlock && (ActivatableBlockType == 0 || ActivatableBlockType == 2) && ActivatePhysicalBlock(ClientId, pBlock, &ActivatedBlocks))
	{
		const char *pBlockName = GetBlockTypeName(ActivatableBlockType);
		GameServer()->CreateHammerHit(ActivatableBlockPos, pChr->TeamMask());
		char aBuf[96];
		str_format(aBuf, sizeof(aBuf), "已活化%s方块组: %d块", pBlockName, ActivatedBlocks);
		GameServer()->SendChatTarget(ClientId, aBuf);
	}
	else if(pBlock && ActivatableBlockType == 1 && ActivateFreezeFlow(ClientId, pBlock, &ActivatedBlocks))
	{
		GameServer()->CreateHammerHit(ActivatableBlockPos, pChr->TeamMask());
		char aBuf[96];
		str_format(aBuf, sizeof(aBuf), "已活化FREEZE流体: %d格", ActivatedBlocks);
		GameServer()->SendChatTarget(ClientId, aBuf);
	}

	GameServer()->CreateSound(pChr->GetPos(), SOUND_LASER_FIRE, pChr->TeamMask());
	return true;
}

bool CGameControllerBuilder::GetRopeAimTarget(int ClientId, SBuilderRopeAnchor *pAnchor, char *pLabel, int LabelSize)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return false;
	return GetRopeAimTargetFromCharacter(pPlayer->GetCharacter(), pAnchor, pLabel, LabelSize);
}

bool CGameControllerBuilder::GetRopeAimTargetFromCharacter(CCharacter *pChr, SBuilderRopeAnchor *pAnchor, char *pLabel, int LabelSize)
{
	if(!pChr || !pChr->GetPlayer())
		return false;

	vec2 Direction = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
	if(length_squared(Direction) <= 0.0001f)
		Direction = vec2(1.0f, 0.0f);
	else
		Direction = normalize(Direction);

	const int ClientId = pChr->GetPlayer()->GetCid();
	const float Reach = pChr->Tuning()->m_LaserReach;
	const vec2 From = pChr->GetPos() + Direction * pChr->GetProximityRadius() * 0.75f;
	const vec2 To = From + Direction * Reach;

	bool Found = false;
	float BestDist = Reach + 1.0f;
	SBuilderRopeAnchor BestAnchor;
	char aBestLabel[32] = "";

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(pSeat && !pSeat->IsMarkedForDestroy() && pSeat->IsPlaced() && IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId))
		{
			vec2 Hit;
			if(pSeat->IntersectSegment(From, To, &Hit))
			{
				vec2 CollisionPos;
				vec2 BeforeCollisionPos;
				if(!(GameServer()->Collision()->IntersectLine(From, Hit, &CollisionPos, &BeforeCollisionPos) &&
					distance(From, CollisionPos) + 4.0f < distance(From, Hit)))
				{
					const float Dist = distance(From, Hit);
					if(Dist < BestDist)
					{
						BestDist = Dist;
						BestAnchor = SBuilderRopeAnchor();
						BestAnchor.m_Type = ERopeAnchorType::DRIVING_SEAT;
						BestAnchor.m_Pos = Hit;
						BestAnchor.m_pSeat = pSeat;
						BestAnchor.m_BlockOwner = pSeat->GetOwnerId();
						str_copy(aBestLabel, "驾驶座");
						Found = true;
					}
				}
			}
		}
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(pWinch && !pWinch->IsMarkedForDestroy() && IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
		{
			vec2 Hit;
			if(pWinch->IntersectSegment(From, To, &Hit))
			{
				vec2 CollisionPos;
				vec2 BeforeCollisionPos;
				if(!(GameServer()->Collision()->IntersectLine(From, Hit, &CollisionPos, &BeforeCollisionPos) &&
					distance(From, CollisionPos) + 4.0f < distance(From, Hit)))
				{
					const float Dist = distance(From, Hit);
					if(Dist < BestDist)
					{
						BestDist = Dist;
						BestAnchor = SBuilderRopeAnchor();
						BestAnchor.m_Type = ERopeAnchorType::WINCH;
						BestAnchor.m_Pos = Hit;
						BestAnchor.m_pWinch = pWinch;
						BestAnchor.m_BlockOwner = pWinch->GetOwnerId();
						str_copy(aBestLabel, "铰轮");
						Found = true;
					}
				}
			}
		}

	}
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
		if(pThruster && !pThruster->IsMarkedForDestroy() && pThruster->IsPlaced() && IsBlockVisibleTo(pThruster->GetOwnerId(), ClientId))
		{
			vec2 Hit;
			if(pThruster->IntersectSegment(From, To, &Hit))
			{
				vec2 CollisionPos;
				vec2 BeforeCollisionPos;
				if(!(GameServer()->Collision()->IntersectLine(From, Hit, &CollisionPos, &BeforeCollisionPos) &&
					distance(From, CollisionPos) + 4.0f < distance(From, Hit)))
				{
					const float Dist = distance(From, Hit);
					if(Dist < BestDist)
					{
						BestDist = Dist;
						BestAnchor = SBuilderRopeAnchor();
						BestAnchor.m_Type = ERopeAnchorType::THRUSTER;
						BestAnchor.m_Pos = Hit;
						BestAnchor.m_pThruster = pThruster;
						BestAnchor.m_BlockOwner = pThruster->GetOwnerId();
						str_copy(aBestLabel, "推进器");
						Found = true;
					}
				}
			}
		}
	}
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
		if(pWheel && !pWheel->IsMarkedForDestroy() && pWheel->IsPlaced() && IsBlockVisibleTo(pWheel->GetOwnerId(), ClientId))
		{
			vec2 Hit;
			if(pWheel->IntersectSegment(From, To, &Hit))
			{
				vec2 CollisionPos;
				vec2 BeforeCollisionPos;
				if(!(GameServer()->Collision()->IntersectLine(From, Hit, &CollisionPos, &BeforeCollisionPos) &&
					distance(From, CollisionPos) + 4.0f < distance(From, Hit)))
				{
					const float Dist = distance(From, Hit);
					if(Dist < BestDist)
					{
						BestDist = Dist;
						BestAnchor = SBuilderRopeAnchor();
						BestAnchor.m_Type = ERopeAnchorType::WHEEL;
						BestAnchor.m_Pos = Hit;
						BestAnchor.m_pWheel = pWheel;
						BestAnchor.m_BlockOwner = pWheel->GetOwnerId();
						str_copy(aBestLabel, "车轮");
						Found = true;
					}
				}
			}
		}
	}
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSuspension *pSuspension = dynamic_cast<CBuilderSuspension *>(pEnt);
		if(pSuspension && !pSuspension->IsMarkedForDestroy() && pSuspension->IsPlaced() && IsBlockVisibleTo(pSuspension->GetOwnerId(), ClientId))
		{
			vec2 Hit;
			if(pSuspension->IntersectSegment(From, To, &Hit))
			{
				vec2 CollisionPos;
				vec2 BeforeCollisionPos;
				if(!(GameServer()->Collision()->IntersectLine(From, Hit, &CollisionPos, &BeforeCollisionPos) &&
					distance(From, CollisionPos) + 4.0f < distance(From, Hit)))
				{
					const float Dist = distance(From, Hit);
					if(Dist < BestDist)
					{
						BestDist = Dist;
						BestAnchor = SBuilderRopeAnchor();
						BestAnchor.m_Type = ERopeAnchorType::SUSPENSION;
						BestAnchor.m_Pos = Hit;
						BestAnchor.m_pSuspension = pSuspension;
						BestAnchor.m_BlockOwner = pSuspension->GetOwnerId();
						str_copy(aBestLabel, "避震器");
						Found = true;
					}
				}
			}
		}
	}
	if(Found)
	{
		if(pAnchor)
			*pAnchor = BestAnchor;
		if(pLabel && LabelSize > 0)
			str_copy(pLabel, aBestLabel, LabelSize);
		return true;
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
			continue;
		if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			continue;
		vec2 Hit;
		if(!pBlock->IntersectRopeSegment(From, To, &Hit))
			continue;
		const float Dist = distance(From, Hit);
		if(Dist >= BestDist)
			continue;
		BestDist = Dist;
		BestAnchor = SBuilderRopeAnchor();
		BestAnchor.m_Type = ERopeAnchorType::PHYSICAL_BLOCK;
		BestAnchor.m_Pos = Hit;
		BestAnchor.m_pBlock = pBlock;
		BestAnchor.m_LocalPos = pBlock->WorldToLocalAnchor(Hit);
		BestAnchor.m_BlockOwner = pBlock->GetOwnerId();
		BestAnchor.m_BlockType = pBlock->GetBlockType();
		str_copy(aBestLabel, pBlock->GetBlockType() == 2 ? "phyHOOK" : "phyNOHOOK");
		Found = true;
	}

	for(auto &Pair : m_BlockGrid)
	{
		CBuilderBlock *pBlock = Pair.second;
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || !pBlock->HasCollision())
			continue;
		if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			continue;

		float Fraction = 0.0f;
		if(!IntersectSegmentBox(From, To, pBlock->GetPos(), vec2(32.0f, 32.0f), &Fraction))
			continue;
		const float Dist = distance(From, To) * Fraction;
		if(Dist >= BestDist)
			continue;

		const vec2 Hit = From + (To - From) * Fraction;
		BestDist = Dist;
		BestAnchor = SBuilderRopeAnchor();
		BestAnchor.m_Type = ERopeAnchorType::BUILDER_BLOCK;
		BestAnchor.m_Pos = Hit;
		BestAnchor.m_pBuilderBlock = pBlock;
		BestAnchor.m_BlockOwner = pBlock->GetOwnerId();
		BestAnchor.m_BlockType = pBlock->GetBlockType();
		str_copy(aBestLabel, GetBlockTypeName(pBlock->GetBlockType()));
		Found = true;
	}

	vec2 CollisionPos;
	vec2 BeforeCollisionPos;
	if(GameServer()->Collision()->IntersectLine(From, To, &CollisionPos, &BeforeCollisionPos))
	{
		const float Dist = distance(From, CollisionPos);
		if(Dist < BestDist)
		{
			BestDist = Dist;
			BestAnchor = SBuilderRopeAnchor();
			BestAnchor.m_Type = ERopeAnchorType::GROUND;
			BestAnchor.m_Pos = BeforeCollisionPos;
			str_copy(aBestLabel, "地面");
			Found = true;
		}
	}

	if(!Found)
		return false;
	if(pAnchor)
		*pAnchor = BestAnchor;
	if(pLabel && LabelSize > 0)
		str_copy(pLabel, aBestLabel, LabelSize);
	return true;
}

bool CGameControllerBuilder::HandleRopeToolFire(CCharacter *pChr, vec2 Direction, vec2 ProjStartPos)
{
	const int ClientId = pChr->GetPlayer()->GetCid();
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE || m_aPlayerSuppressPlacementUntilFireRelease[ClientId])
		return true;

	SBuilderRopeAnchor Anchor;
	char aLabel[32];
	if(!GetRopeAimTargetFromCharacter(pChr, &Anchor, aLabel, sizeof(aLabel)))
	{
		GameServer()->SendChatTarget(ClientId, "绳索工具未命中可连接目标");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		return true;
	}

	if(!m_aPlayerHasRopeAnchor[ClientId])
	{
		m_aPlayerRopeAnchor[ClientId] = Anchor;
		m_aPlayerHasRopeAnchor[ClientId] = true;
		char aBuf[96];
		str_format(aBuf, sizeof(aBuf), "绳索A端已连接到[%s]", aLabel);
		GameServer()->SendChatTarget(ClientId, aBuf);
		GameServer()->CreateHammerHit(Anchor.m_Pos, pChr->TeamMask());
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	vec2 PosA;
	vec2 PosB;
	SBuilderRopeAnchor AnchorA = m_aPlayerRopeAnchor[ClientId];
	const bool ValidA = CBuilderRope::GetAnchorWorldPos(AnchorA, &PosA);
	const bool ValidB = CBuilderRope::GetAnchorWorldPos(Anchor, &PosB);
	if(!ValidA || !ValidB || distance(PosA, PosB) < 16.0f)
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		GameServer()->SendChatTarget(ClientId, "绳索A端失效，已取消");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	const bool AnchorAIsSeat = AnchorA.m_Type == ERopeAnchorType::DRIVING_SEAT;
	const bool AnchorBIsSeat = Anchor.m_Type == ERopeAnchorType::DRIVING_SEAT;
	if(AnchorAIsSeat || AnchorBIsSeat)
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		CBuilderSeat *pSeat = AnchorAIsSeat ? AnchorA.m_pSeat : Anchor.m_pSeat;
		SBuilderRopeAnchor SuiteAnchor = AnchorAIsSeat ? Anchor : AnchorA;
		if(AnchorAIsSeat && AnchorBIsSeat)
		{
			GameServer()->SendChatTarget(ClientId, "驾驶座不能连接驾驶座");
		}
		else if(SuiteAnchor.m_Type == ERopeAnchorType::WINCH && SuiteAnchor.m_pWinch)
		{
			if(ConnectSeatToWinch(ClientId, pSeat, SuiteAnchor.m_pWinch))
			{
				GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
				GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
				GameServer()->SendChatTarget(ClientId, "驾驶座已连接铰轮");
			}
		}
		else if(SuiteAnchor.m_Type == ERopeAnchorType::THRUSTER && SuiteAnchor.m_pThruster)
		{
			if(ConnectSeatToThruster(ClientId, pSeat, SuiteAnchor.m_pThruster))
			{
				GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
				GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
				GameServer()->SendChatTarget(ClientId, "驾驶座已连接推进器");
			}
		}
		else
		{
			GameServer()->SendChatTarget(ClientId, "驾驶座只能连接物理套件");
		}
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}
	const bool AnchorAIsWheel = AnchorA.m_Type == ERopeAnchorType::WHEEL;
	const bool AnchorBIsWheel = Anchor.m_Type == ERopeAnchorType::WHEEL;
	const bool AnchorAIsSuspension = AnchorA.m_Type == ERopeAnchorType::SUSPENSION;
	const bool AnchorBIsSuspension = Anchor.m_Type == ERopeAnchorType::SUSPENSION;
	if(AnchorAIsWheel || AnchorBIsWheel || AnchorAIsSuspension || AnchorBIsSuspension)
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		CBuilderWheel *pWheel = AnchorAIsWheel ? AnchorA.m_pWheel : AnchorBIsWheel ? Anchor.m_pWheel : nullptr;
		CBuilderSuspension *pSuspension = AnchorAIsSuspension ? AnchorA.m_pSuspension : AnchorBIsSuspension ? Anchor.m_pSuspension : nullptr;
		if(pWheel && pSuspension)
		{
			if(ConnectWheelToSuspension(ClientId, pWheel, pSuspension))
			{
				GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
				GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
				GameServer()->SendChatTarget(ClientId, "车轮已连接避震器");
			}
		}
		else
		{
			GameServer()->SendChatTarget(ClientId, "车轮只能连接避震器");
		}
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}
	if(AnchorA.m_Type == ERopeAnchorType::THRUSTER || Anchor.m_Type == ERopeAnchorType::THRUSTER)
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		GameServer()->SendChatTarget(ClientId, "推进器只能连接驾驶座");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	if((AnchorA.m_Type == ERopeAnchorType::WINCH && AnchorA.m_pWinch && !AnchorA.m_pWinch->CanBindRope()) ||
		(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch && !Anchor.m_pWinch->CanBindRope()))
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		GameServer()->SendChatTarget(ClientId, "该铰轮已有物理绳索，不能再接普通绳索");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	if(WouldRopeStartEmbedded(AnchorA, Anchor))
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		GameServer()->SendChatTarget(ClientId, "绳索生成位置被地面/方块阻挡，已断开");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	new CBuilderRope(&GameServer()->m_World, ClientId, AnchorA, Anchor);
	m_aPlayerHasRopeAnchor[ClientId] = false;
	GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
	GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
	GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
	GameServer()->SendChatTarget(ClientId, "绳索已连接");
	SendImmediateBroadcast(ClientId);
	return true;
}

bool CGameControllerBuilder::HandleRopeHammerFire(CCharacter *pChr, vec2 Direction, vec2 ProjStartPos)
{
	if(!pChr || !pChr->GetPlayer())
		return false;

	const int ClientId = pChr->GetPlayer()->GetCid();
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE)
		return false;

	const vec2 From = ProjStartPos;
	const vec2 To = ProjStartPos + Direction * 160.0f;
	CBuilderRope *pBestRope = nullptr;
	vec2 BestHit = vec2(0.0f, 0.0f);
	float BestDist = 1000000.0f;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(!pRope || pRope->IsMarkedForDestroy())
			continue;
		if(pRope->GetOwnerId() >= 0 && !IsBlockVisibleTo(pRope->GetOwnerId(), ClientId))
			continue;

		vec2 Hit;
		if(!pRope->IntersectSegment(From, To, &Hit))
			continue;
		const float Dist = distance(From, Hit);
		if(Dist >= BestDist)
			continue;
		BestDist = Dist;
		BestHit = Hit;
		pBestRope = pRope;
	}

	if(!pBestRope)
		return false;

	pBestRope->Reset();
	GameServer()->CreateHammerHit(BestHit, pChr->TeamMask());
	GameServer()->CreateSound(pChr->GetPos(), SOUND_HAMMER_FIRE, pChr->TeamMask());
	GameServer()->SendChatTarget(ClientId, "已拆除绳索");
	return true;
}

bool CGameControllerBuilder::HandlePhysicalToolFire(CCharacter *pChr, vec2 Direction, vec2 ProjStartPos)
{
	if(!pChr || !pChr->GetPlayer())
		return false;
	const int ClientId = pChr->GetPlayer()->GetCid();
	if(m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_WINCH_LENGTH)
		return true;
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE || m_aPlayerSuppressPlacementUntilFireRelease[ClientId])
		return true;

	if(CBuilderSeat *pSeat = FindUsableSeatNear(ClientId, pChr->GetPos()))
	{
		EnterDrivingSeat(ClientId, pSeat);
		return true;
	}

	if(CBuilderWinch *pWinch = FindUsableWinchNear(ClientId, pChr->GetPos()))
	{
		ClearPlayerPreviewEntities(ClientId);
		m_apPlayerOperatingWinch[ClientId] = pWinch;
		m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_WINCH_LENGTH;
		m_aPlayerLockedPosition[ClientId] = pChr->GetPos();
		m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
		m_aPlayerPrevNextWeapon[ClientId] = (int)(unsigned char)pChr->GetCore().m_Input.m_NextWeapon;
		m_aPlayerPrevPrevWeapon[ClientId] = (int)(unsigned char)pChr->GetCore().m_Input.m_PrevWeapon;
		SendImmediateBroadcast(ClientId);
		return true;
	}

	return true;
}

bool CGameControllerBuilder::WouldRopeStartEmbedded(const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB)
{
	vec2 PosA;
	vec2 PosB;
	if(!CBuilderRope::GetAnchorWorldPos(AnchorA, &PosA) || !CBuilderRope::GetAnchorWorldPos(AnchorB, &PosB))
		return true;

	const vec2 Delta = PosB - PosA;
	const float Len = length(Delta);
	if(Len < 1.0f)
		return true;

	const int Samples = std::max(2, std::min(192, (int)(Len / 12.0f)));
	const float EndpointMargin = std::min(0.45f, 12.0f / Len);
	for(int i = 1; i < Samples; i++)
	{
		const float t = (float)i / (float)Samples;
		if(t <= EndpointMargin || t >= 1.0f - EndpointMargin)
			continue;

		const vec2 Pos = PosA + Delta * t;
		if(GameServer()->Collision()->CheckPoint(Pos))
			return true;

		const int Gx = (int)floor(Pos.x / 32.0f);
		const int Gy = (int)floor(Pos.y / 32.0f);
		CBuilderBlock *pBlock = GetBlockAtGrid(Gx, Gy);
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || !pBlock->HasCollision())
			continue;
		if(AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && AnchorA.m_pBuilderBlock == pBlock)
			continue;
		if(AnchorB.m_Type == ERopeAnchorType::BUILDER_BLOCK && AnchorB.m_pBuilderBlock == pBlock)
			continue;
		return true;
	}

	return false;
}

CBuilderWinch *CGameControllerBuilder::FindUsableWinchNear(int ClientId, vec2 Pos)
{
	CBuilderWinch *pBest = nullptr;
	float BestDist = 96.0f;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(!pWinch || pWinch->IsMarkedForDestroy() || !pWinch->HasUsableRope())
			continue;
		if(!IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
			continue;
		const float Dist = distance(Pos, pWinch->GetAttachPos());
		if(Dist >= BestDist)
			continue;
		BestDist = Dist;
		pBest = pWinch;
	}
	return pBest;
}

void CGameControllerBuilder::AttachNearbyWinchesToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(!pWinch || pWinch->IsMarkedForDestroy() || pWinch->IsAttachedToPhysicalBlock())
			continue;
		if(pWinch->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(distance(pWinch->GetAttachPos(), pGroupBlock->GetPos()) <= 48.0f)
			{
				pWinch->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

CBuilderSeat *CGameControllerBuilder::FindUsableSeatNear(int ClientId, vec2 Pos, bool RequireAttached)
{
	CBuilderSeat *pBest = nullptr;
	float BestDistSq = 72.0f * 72.0f;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(!pSeat || pSeat->IsMarkedForDestroy() || !pSeat->IsPlaced())
			continue;
		if(RequireAttached && !pSeat->IsAttachedToPhysicalBlock())
			continue;
		if(pSeat->IsOccupied())
			continue;
		if(!IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId))
			continue;
		const float DistSq = length_squared(Pos - pSeat->GetSeatPos());
		if(DistSq >= BestDistSq)
			continue;
		BestDistSq = DistSq;
		pBest = pSeat;
	}
	return pBest;
}

void CGameControllerBuilder::AttachNearbySeatsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
		if(!pSeat || pSeat->IsMarkedForDestroy() || pSeat->IsAttachedToPhysicalBlock())
			continue;
		if(pSeat->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(length_squared(pSeat->GetAttachPos() - pGroupBlock->GetPos()) <= 48.0f * 48.0f)
			{
				pSeat->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

void CGameControllerBuilder::AttachNearbyThrustersToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
		if(!pThruster || pThruster->IsMarkedForDestroy() || pThruster->IsAttachedToPhysicalBlock())
			continue;
		if(pThruster->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pThruster->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(length_squared(pThruster->GetAttachPos() - pGroupBlock->GetPos()) <= 48.0f * 48.0f)
			{
				pThruster->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

void CGameControllerBuilder::AttachNearbyWheelsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
		if(!pWheel || pWheel->IsMarkedForDestroy() || pWheel->IsAttachedToPhysicalBlock())
			continue;
		if(pWheel->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pWheel->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(length_squared(pWheel->GetAttachPos() - pGroupBlock->GetPos()) <= 48.0f * 48.0f)
			{
				pWheel->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

void CGameControllerBuilder::AttachNearbySuspensionsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSuspension *pSuspension = dynamic_cast<CBuilderSuspension *>(pEnt);
		if(!pSuspension || pSuspension->IsMarkedForDestroy() || pSuspension->IsAttachedToPhysicalBlock())
			continue;
		if(pSuspension->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pSuspension->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(length_squared(pSuspension->GetAttachPos() - pGroupBlock->GetPos()) <= 48.0f * 48.0f)
			{
				pSuspension->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

bool CGameControllerBuilder::ConnectSeatToWinch(int ClientId, CBuilderSeat *pSeat, CBuilderWinch *pWinch)
{
	if(!pSeat || !pWinch || pSeat->IsMarkedForDestroy() || pWinch->IsMarkedForDestroy())
		return false;
	if(!IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId) || !IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
		return false;
	auto ExistingConnection = m_WinchSeatConnection.find(pWinch);
	if(ExistingConnection != m_WinchSeatConnection.end() && ExistingConnection->second != pSeat)
	{
		GameServer()->SendChatTarget(ClientId, "该物理套件已连接其他驾驶座");
		return false;
	}

	std::vector<CBuilderWinch *> &vWinches = m_SeatWinchConnections[pSeat];
	if(std::find(vWinches.begin(), vWinches.end(), pWinch) == vWinches.end())
		vWinches.push_back(pWinch);
	m_WinchSeatConnection[pWinch] = pSeat;
	return true;
}

bool CGameControllerBuilder::ConnectSeatToThruster(int ClientId, CBuilderSeat *pSeat, CBuilderThruster *pThruster)
{
	if(!pSeat || !pThruster || pSeat->IsMarkedForDestroy() || pThruster->IsMarkedForDestroy())
		return false;
	if(!IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId) || !IsBlockVisibleTo(pThruster->GetOwnerId(), ClientId))
		return false;
	auto ExistingConnection = m_ThrusterSeatConnection.find(pThruster);
	if(ExistingConnection != m_ThrusterSeatConnection.end() && ExistingConnection->second != pSeat)
	{
		GameServer()->SendChatTarget(ClientId, "该物理套件已连接其他驾驶座");
		return false;
	}

	std::vector<CBuilderThruster *> &vThrusters = m_SeatThrusterConnections[pSeat];
	if(std::find(vThrusters.begin(), vThrusters.end(), pThruster) == vThrusters.end())
		vThrusters.push_back(pThruster);
	m_ThrusterSeatConnection[pThruster] = pSeat;
	return true;
}

bool CGameControllerBuilder::ConnectWheelToSuspension(int ClientId, CBuilderWheel *pWheel, CBuilderSuspension *pSuspension)
{
	if(!pWheel || !pSuspension || pWheel->IsMarkedForDestroy() || pSuspension->IsMarkedForDestroy())
		return false;
	if(!IsBlockVisibleTo(pWheel->GetOwnerId(), ClientId) || !IsBlockVisibleTo(pSuspension->GetOwnerId(), ClientId))
		return false;
	auto WheelIt = m_WheelSuspensionConnection.find(pWheel);
	if(WheelIt != m_WheelSuspensionConnection.end() && WheelIt->second != pSuspension)
	{
		GameServer()->SendChatTarget(ClientId, "该车轮已连接其他避震器");
		return false;
	}
	auto SuspensionIt = m_SuspensionWheelConnection.find(pSuspension);
	if(SuspensionIt != m_SuspensionWheelConnection.end() && SuspensionIt->second != pWheel)
	{
		GameServer()->SendChatTarget(ClientId, "该避震器已连接其他车轮");
		return false;
	}
	m_WheelSuspensionConnection[pWheel] = pSuspension;
	m_SuspensionWheelConnection[pSuspension] = pWheel;
	return true;
}

std::vector<CBuilderWinch *> *CGameControllerBuilder::PruneSeatWinchConnections(CBuilderSeat *pSeat, int ClientId)
{
	auto It = m_SeatWinchConnections.find(pSeat);
	if(It == m_SeatWinchConnections.end())
		return nullptr;

	auto &vWinches = It->second;
	for(auto WinchIt = vWinches.begin(); WinchIt != vWinches.end();)
	{
		CBuilderWinch *pWinch = *WinchIt;
		if(!pWinch || pWinch->IsMarkedForDestroy() || !IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
		{
			if(pWinch)
			{
				auto ConnIt = m_WinchSeatConnection.find(pWinch);
				if(ConnIt != m_WinchSeatConnection.end() && ConnIt->second == pSeat)
					m_WinchSeatConnection.erase(ConnIt);
			}
			WinchIt = vWinches.erase(WinchIt);
		}
		else
			++WinchIt;
	}

	if(vWinches.empty())
	{
		m_SeatWinchConnections.erase(It);
		return nullptr;
	}
	return &vWinches;
}

const std::vector<CBuilderWinch *> *CGameControllerBuilder::GetSeatWinchConnections(CBuilderSeat *pSeat) const
{
	auto It = m_SeatWinchConnections.find(pSeat);
	return It != m_SeatWinchConnections.end() ? &It->second : nullptr;
}

std::vector<CBuilderThruster *> *CGameControllerBuilder::PruneSeatThrusterConnections(CBuilderSeat *pSeat, int ClientId)
{
	auto It = m_SeatThrusterConnections.find(pSeat);
	if(It == m_SeatThrusterConnections.end())
		return nullptr;

	auto &vThrusters = It->second;
	for(auto ThrusterIt = vThrusters.begin(); ThrusterIt != vThrusters.end();)
	{
		CBuilderThruster *pThruster = *ThrusterIt;
		if(!pThruster || pThruster->IsMarkedForDestroy() || !IsBlockVisibleTo(pThruster->GetOwnerId(), ClientId))
		{
			if(pThruster)
			{
				auto ConnIt = m_ThrusterSeatConnection.find(pThruster);
				if(ConnIt != m_ThrusterSeatConnection.end() && ConnIt->second == pSeat)
					m_ThrusterSeatConnection.erase(ConnIt);
			}
			ThrusterIt = vThrusters.erase(ThrusterIt);
		}
		else
			++ThrusterIt;
	}

	if(vThrusters.empty())
	{
		m_SeatThrusterConnections.erase(It);
		return nullptr;
	}
	return &vThrusters;
}

const std::vector<CBuilderThruster *> *CGameControllerBuilder::GetSeatThrusterConnections(CBuilderSeat *pSeat) const
{
	auto It = m_SeatThrusterConnections.find(pSeat);
	return It != m_SeatThrusterConnections.end() ? &It->second : nullptr;
}

void CGameControllerBuilder::RemoveSeatConnections(CBuilderSeat *pSeat)
{
	if(!pSeat)
		return;
	auto It = m_SeatWinchConnections.find(pSeat);
	if(It != m_SeatWinchConnections.end())
	{
		for(CBuilderWinch *pWinch : It->second)
		{
			auto Wit = m_WinchSeatConnection.find(pWinch);
			if(Wit != m_WinchSeatConnection.end() && Wit->second == pSeat)
				m_WinchSeatConnection.erase(Wit);
		}
		m_SeatWinchConnections.erase(It);
	}
	auto ThrusterIt = m_SeatThrusterConnections.find(pSeat);
	if(ThrusterIt != m_SeatThrusterConnections.end())
	{
		for(CBuilderThruster *pThruster : ThrusterIt->second)
		{
			auto Tit = m_ThrusterSeatConnection.find(pThruster);
			if(Tit != m_ThrusterSeatConnection.end() && Tit->second == pSeat)
				m_ThrusterSeatConnection.erase(Tit);
		}
		m_SeatThrusterConnections.erase(ThrusterIt);
	}
}

void CGameControllerBuilder::RemoveWinchSeatConnection(CBuilderWinch *pWinch)
{
	if(!pWinch)
		return;
	auto Wit = m_WinchSeatConnection.find(pWinch);
	if(Wit == m_WinchSeatConnection.end())
		return;
	CBuilderSeat *pSeat = Wit->second;
	m_WinchSeatConnection.erase(Wit);
	auto Sit = m_SeatWinchConnections.find(pSeat);
	if(Sit != m_SeatWinchConnections.end())
	{
		auto &vWinches = Sit->second;
		vWinches.erase(std::remove(vWinches.begin(), vWinches.end(), pWinch), vWinches.end());
		if(vWinches.empty())
			m_SeatWinchConnections.erase(Sit);
	}
}

CBuilderSeat *CGameControllerBuilder::GetDrivingSeatForThruster(CBuilderThruster *pThruster) const
{
	auto It = m_ThrusterSeatConnection.find(pThruster);
	return It != m_ThrusterSeatConnection.end() ? It->second : nullptr;
}

void CGameControllerBuilder::RemoveThrusterSeatConnection(CBuilderThruster *pThruster)
{
	if(!pThruster)
		return;
	auto Tit = m_ThrusterSeatConnection.find(pThruster);
	if(Tit == m_ThrusterSeatConnection.end())
		return;
	CBuilderSeat *pSeat = Tit->second;
	m_ThrusterSeatConnection.erase(Tit);
	auto Sit = m_SeatThrusterConnections.find(pSeat);
	if(Sit != m_SeatThrusterConnections.end())
	{
		auto &vThrusters = Sit->second;
		vThrusters.erase(std::remove(vThrusters.begin(), vThrusters.end(), pThruster), vThrusters.end());
		if(vThrusters.empty())
			m_SeatThrusterConnections.erase(Sit);
	}
}

void CGameControllerBuilder::RemoveWheelSuspensionConnection(CBuilderWheel *pWheel)
{
	if(!pWheel)
		return;
	auto Wit = m_WheelSuspensionConnection.find(pWheel);
	if(Wit == m_WheelSuspensionConnection.end())
		return;
	CBuilderSuspension *pSuspension = Wit->second;
	m_WheelSuspensionConnection.erase(Wit);
	auto Sit = m_SuspensionWheelConnection.find(pSuspension);
	if(Sit != m_SuspensionWheelConnection.end() && Sit->second == pWheel)
		m_SuspensionWheelConnection.erase(Sit);
}

void CGameControllerBuilder::RemoveSuspensionWheelConnection(CBuilderSuspension *pSuspension)
{
	if(!pSuspension)
		return;
	auto Sit = m_SuspensionWheelConnection.find(pSuspension);
	if(Sit == m_SuspensionWheelConnection.end())
		return;
	CBuilderWheel *pWheel = Sit->second;
	m_SuspensionWheelConnection.erase(Sit);
	auto Wit = m_WheelSuspensionConnection.find(pWheel);
	if(Wit != m_WheelSuspensionConnection.end() && Wit->second == pSuspension)
		m_WheelSuspensionConnection.erase(Wit);
}

CBuilderSeat *CGameControllerBuilder::GetDrivingSeatForWinch(CBuilderWinch *pWinch) const
{
	auto It = m_WinchSeatConnection.find(pWinch);
	return It != m_WinchSeatConnection.end() ? It->second : nullptr;
}

void CGameControllerBuilder::EnterDrivingSeat(int ClientId, CBuilderSeat *pSeat)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pSeat || pSeat->IsMarkedForDestroy() || pSeat->IsOccupied() || !pSeat->IsAttachedToPhysicalBlock())
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	if(!pChr)
		return;

	ClearPlayerPreviewEntities(ClientId);
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
	m_apPlayerOperatingWinch[ClientId] = nullptr;
	m_apPlayerOperatingThruster[ClientId] = nullptr;
	m_apPlayerDrivingSeat[ClientId] = pSeat;
	m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
	m_aPlayerDrivingSeatSelectedIndex[ClientId] = 0;
	m_aPlayerPrevNextWeapon[ClientId] = (int)(unsigned char)pChr->GetCore().m_Input.m_NextWeapon;
	m_aPlayerPrevPrevWeapon[ClientId] = (int)(unsigned char)pChr->GetCore().m_Input.m_PrevWeapon;
	int IgnoredNext = 0;
	int IgnoredPrev = 0;
	pChr->ConsumeWeaponWheelInput(&IgnoredNext, &IgnoredPrev);
	m_aPlayerPrevHookInput[ClientId] = pChr->GetCore().m_Input.m_Hook;
	m_aPlayerPrevJumpInput[ClientId] = pChr->GetCore().m_Input.m_Jump;
	pSeat->SetDriverId(ClientId);
	pChr->ReleaseHook();
	pChr->SetPosition(pSeat->GetSeatPos());
	pChr->SetVelocity(vec2(0.0f, 0.0f));
	SendImmediateBroadcast(ClientId);
	GameServer()->SendChatTarget(ClientId, "已进入驾驶座，跳跃脱离");
}

void CGameControllerBuilder::LeaveDrivingSeat(int ClientId, bool MovePlayerOut)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CBuilderSeat *pSeat = m_apPlayerDrivingSeat[ClientId];
	if(pSeat && pSeat->GetDriverId() == ClientId)
		pSeat->ClearDriverId();
	m_apPlayerDrivingSeat[ClientId] = nullptr;
	m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_NONE;
	m_aPlayerDrivingSeatSelectedIndex[ClientId] = 0;
	m_apPlayerOperatingWinch[ClientId] = nullptr;
	m_apPlayerOperatingThruster[ClientId] = nullptr;
	if(MovePlayerOut && pSeat)
	{
		CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
		CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
		if(pChr)
		{
			pChr->SetPosition(pSeat->GetSeatPos() + vec2(0.0f, -32.0f));
			pChr->SetVelocity(vec2(0.0f, -2.0f));
			pChr->ReleaseHook();
		}
	}
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::TickDrivingSeat(int ClientId, CCharacter *pChr)
{
	CBuilderSeat *pSeat = m_apPlayerDrivingSeat[ClientId];
	if(!pSeat || pSeat->IsMarkedForDestroy() || pSeat->GetDriverId() != ClientId || !pSeat->IsAttachedToPhysicalBlock())
	{
		LeaveDrivingSeat(ClientId, false);
		return;
	}

	const int Jump = pChr->GetCore().m_Input.m_Jump;
	const int Hook = pChr->GetCore().m_Input.m_Hook;
	if(Jump && !m_aPlayerPrevJumpInput[ClientId])
	{
		m_aPlayerPrevJumpInput[ClientId] = Jump;
		LeaveDrivingSeat(ClientId);
		return;
	}

	pChr->ReleaseHook();
	pChr->SetPosition(pSeat->GetSeatPos());
	pChr->SetVelocity(vec2(0.0f, 0.0f));
	if(pChr->GetActiveWeapon() != WEAPON_GRENADE)
		pChr->SetActiveWeapon(WEAPON_GRENADE);
	m_aPlayerLastWeapon[ClientId] = WEAPON_GRENADE;

	std::vector<CBuilderWinch *> *pvWinches = PruneSeatWinchConnections(pSeat, ClientId);
	const int WinchCount = pvWinches ? (int)pvWinches->size() : 0;
	std::vector<CBuilderThruster *> *pvThrusters = PruneSeatThrusterConnections(pSeat, ClientId);
	const int ThrusterCount = pvThrusters ? (int)pvThrusters->size() : 0;
	const int TotalSuites = WinchCount + ThrusterCount;

	if(TotalSuites == 0)
	{
		m_aPlayerDrivingSeatSelectedIndex[ClientId] = 0;
		m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
	}
	else if(m_aPlayerDrivingSeatSelectedIndex[ClientId] >= TotalSuites)
	{
		m_aPlayerDrivingSeatSelectedIndex[ClientId] = TotalSuites - 1;
	}

	if(Hook && !m_aPlayerPrevHookInput[ClientId] && m_aPlayerDrivingSeatMode[ClientId] != DRIVINGSEAT_MENU)
	{
		m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
		m_apPlayerOperatingWinch[ClientId] = nullptr;
		m_apPlayerOperatingThruster[ClientId] = nullptr;
		SendImmediateBroadcast(ClientId);
	}

	const int MoveDir = pChr->GetInputDirection();
	if(pvThrusters && MoveDir != 0)
	{
		for(CBuilderThruster *pThruster : *pvThrusters)
		{
			if(!pThruster)
				continue;
			const vec2 ThrustDir = pThruster->GetThrustDir();
			if((MoveDir > 0 && ThrustDir.x < -0.5f) || (MoveDir < 0 && ThrustDir.x > 0.5f))
				pThruster->ApplyDriveThrust();
		}
	}

	int NextPresses = 0;
	int PrevPresses = 0;
	pChr->ConsumeWeaponWheelInput(&NextPresses, &PrevPresses);

	if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_MENU && TotalSuites > 0)
	{
		int Delta = 0;
		if(NextPresses > 0 && NextPresses < 128)
			Delta += NextPresses;
		if(PrevPresses > 0 && PrevPresses < 128)
			Delta -= PrevPresses;
		if(Delta != 0)
		{
			m_aPlayerDrivingSeatSelectedIndex[ClientId] = (m_aPlayerDrivingSeatSelectedIndex[ClientId] + Delta) % TotalSuites;
			if(m_aPlayerDrivingSeatSelectedIndex[ClientId] < 0)
				m_aPlayerDrivingSeatSelectedIndex[ClientId] += TotalSuites;
			SendImmediateBroadcast(ClientId);
		}
	}
	else if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_WINCH)
	{
		CBuilderWinch *pWinch = m_apPlayerOperatingWinch[ClientId];
		CBuilderRope *pRope = pWinch ? pWinch->GetRope() : nullptr;
		if(!pWinch || pWinch->IsMarkedForDestroy() || !pRope)
		{
			m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
			m_apPlayerOperatingWinch[ClientId] = nullptr;
			SendImmediateBroadcast(ClientId);
		}
		else
		{
			float NewScale = pRope->GetRestScale();
			if(NextPresses > 0 && NextPresses < 128)
				NewScale += NextPresses * 0.05f;
			if(PrevPresses > 0 && PrevPresses < 128)
				NewScale -= PrevPresses * 0.05f;
			if(NewScale != pRope->GetRestScale())
			{
				pRope->SetRestScale(NewScale);
				SendImmediateBroadcast(ClientId);
			}
		}
	}
	else if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_THRUSTER)
	{
		CBuilderThruster *pThruster = m_apPlayerOperatingThruster[ClientId];
		if(!pThruster || pThruster->IsMarkedForDestroy())
		{
			m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
			m_apPlayerOperatingThruster[ClientId] = nullptr;
			SendImmediateBroadcast(ClientId);
		}
		else
		{
			float NewScale = pThruster->GetForceScale();
			if(NextPresses > 0 && NextPresses < 128)
				NewScale += NextPresses * 0.05f;
			if(PrevPresses > 0 && PrevPresses < 128)
				NewScale -= PrevPresses * 0.05f;
			if(NewScale != pThruster->GetForceScale())
			{
				pThruster->SetForceScale(NewScale);
				SendImmediateBroadcast(ClientId);
			}
		}
	}

	m_aPlayerPrevHookInput[ClientId] = Hook;
	m_aPlayerPrevJumpInput[ClientId] = Jump;
}

bool CGameControllerBuilder::HandleDrivingSeatFire(int ClientId)
{
	CBuilderSeat *pSeat = m_apPlayerDrivingSeat[ClientId];
	if(!pSeat || pSeat->IsMarkedForDestroy() || m_aPlayerDrivingSeatMode[ClientId] != DRIVINGSEAT_MENU)
		return true;
	std::vector<CBuilderWinch *> *pvWinches = PruneSeatWinchConnections(pSeat, ClientId);
	std::vector<CBuilderThruster *> *pvThrusters = PruneSeatThrusterConnections(pSeat, ClientId);
	const int WinchCount = pvWinches ? (int)pvWinches->size() : 0;
	const int ThrusterCount = pvThrusters ? (int)pvThrusters->size() : 0;
	if(WinchCount + ThrusterCount <= 0)
	{
		GameServer()->SendChatTarget(ClientId, "驾驶座没有连接可控套件");
		return true;
	}
	int Index = std::clamp(m_aPlayerDrivingSeatSelectedIndex[ClientId], 0, WinchCount + ThrusterCount - 1);
	if(Index < WinchCount)
	{
		CBuilderWinch *pWinch = (*pvWinches)[Index];
		if(!pWinch || pWinch->IsMarkedForDestroy() || !pWinch->GetRope())
		{
			GameServer()->SendChatTarget(ClientId, "该铰轮没有可操作绳索");
			return true;
		}
		m_apPlayerOperatingWinch[ClientId] = pWinch;
		m_apPlayerOperatingThruster[ClientId] = nullptr;
		m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_WINCH;
		SendImmediateBroadcast(ClientId);
		return true;
	}
	CBuilderThruster *pThruster = (*pvThrusters)[Index - WinchCount];
	if(!pThruster || pThruster->IsMarkedForDestroy())
	{
		GameServer()->SendChatTarget(ClientId, "该推进器不可操作");
		return true;
	}
	m_apPlayerOperatingWinch[ClientId] = nullptr;
	m_apPlayerOperatingThruster[ClientId] = pThruster;
	m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_THRUSTER;
	SendImmediateBroadcast(ClientId);
	return true;
}

CBuilderBlock *CGameControllerBuilder::IntersectActivatableBlock(int ClientId, vec2 From, vec2 To)
{
	CBuilderBlock *pBestBlock = nullptr;
	float BestFraction = 2.0f;

	for(auto &Pair : m_BlockGrid)
	{
		CBuilderBlock *pBlock = Pair.second;
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
			continue;
		if(pBlock->GetBlockType() != 0 && pBlock->GetBlockType() != 1 && pBlock->GetBlockType() != 2)
			continue;
		if(!IsBlockVisibleToSnap(ClientId, pBlock->GetPos(), pBlock->GetOwnerId()))
			continue;

		float Fraction = 0.0f;
		if(IntersectSegmentBox(From, To, pBlock->GetPos(), vec2(32.0f, 32.0f), &Fraction) && Fraction < BestFraction)
		{
			BestFraction = Fraction;
			pBestBlock = pBlock;
		}
	}

	return pBestBlock;
}

bool CGameControllerBuilder::ActivatePhysicalBlock(int ClientId, CBuilderBlock *pBlock, int *pActivatedBlocks)
{
	if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || (pBlock->GetBlockType() != 0 && pBlock->GetBlockType() != 2))
		return false;

	const int BlockType = pBlock->GetBlockType();
	std::set<CBuilderBlock *> Group = FindConnectedGroup(pBlock);
	for(CBuilderBlock *pGroupBlock : Group)
	{
		if(!pGroupBlock || pGroupBlock->GetBlockType() != BlockType || !IsBlockVisibleToSnap(ClientId, pGroupBlock->GetPos(), pGroupBlock->GetOwnerId()))
			return false;
	}

	const vec2 Pos = pBlock->GetPos();
	const int OwnerId = pBlock->GetOwnerId();
	std::vector<vec2> vLocalCells;
	vLocalCells.reserve(Group.size());
	for(CBuilderBlock *pGroupBlock : Group)
		vLocalCells.push_back(pGroupBlock->GetPos() - Pos);
	CPhysicalBlock *pPhysicalBlock = new CPhysicalBlock(&GameServer()->m_World, Pos, OwnerId, pBlock->GetBlockType(), vLocalCells);
	AttachNearbyWinchesToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbySeatsToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbyThrustersToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbyWheelsToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbySuspensionsToPhysicalBlock(ClientId, Group, pPhysicalBlock);

	static const int dx[] = {0, 1, 0, -1};
	static const int dy[] = {-1, 0, 1, 0};
	std::set<CBuilderBlock *> DirtyNeighbors;
	for(CBuilderBlock *pGroupBlock : Group)
	{
		const int gx = (int)pGroupBlock->GetPos().x / 32;
		const int gy = (int)pGroupBlock->GetPos().y / 32;
		for(int i = 0; i < 4; i++)
		{
			CBuilderBlock *pNeighbor = GetBlockAtGrid(gx + dx[i], gy + dy[i]);
			if(pNeighbor && Group.find(pNeighbor) == Group.end() && pNeighbor->IsPlaced() && !pNeighbor->IsMarkedForDestroy())
				DirtyNeighbors.insert(pNeighbor);
		}
	}

	for(CBuilderBlock *pGroupBlock : Group)
	{
		RemoveDoorForBlock(pGroupBlock);
		ClearBlockOutline(pGroupBlock);
		UnregisterBlock(pGroupBlock);
		pGroupBlock->Reset();
	}
	for(CBuilderBlock *pNeighbor : DirtyNeighbors)
		MarkBlockGroupDirty(pNeighbor);
	SetBlockGroupsDirty();
	if(pActivatedBlocks)
		*pActivatedBlocks = (int)Group.size();

	dbg_msg("builder", "Player %d activated physical block group (%d blocks) at %.1f %.1f", ClientId, (int)Group.size(), Pos.x, Pos.y);
	return true;
}

bool CGameControllerBuilder::ActivateFreezeFlow(int ClientId, CBuilderBlock *pBlock, int *pActivatedBlocks)
{
	if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || pBlock->GetBlockType() != 1)
		return false;
	if(!IsBlockVisibleToSnap(ClientId, pBlock->GetPos(), pBlock->GetOwnerId()))
		return false;

	const int OwnerId = pBlock->GetOwnerId();
	std::set<CBuilderBlock *> Group;
	std::queue<CBuilderBlock *> SearchQueue;
	Group.insert(pBlock);
	SearchQueue.push(pBlock);

	static const int dx[] = {0, 1, 0, -1};
	static const int dy[] = {-1, 0, 1, 0};
	while(!SearchQueue.empty())
	{
		CBuilderBlock *pCurrent = SearchQueue.front();
		SearchQueue.pop();
		const int Gx = (int)floor(pCurrent->GetPos().x / 32.0f);
		const int Gy = (int)floor(pCurrent->GetPos().y / 32.0f);
		for(int i = 0; i < 4; i++)
		{
			CBuilderBlock *pNeighbor = GetBlockAtGrid(Gx + dx[i], Gy + dy[i]);
			if(!pNeighbor || Group.find(pNeighbor) != Group.end())
				continue;
			if(!pNeighbor->IsPlaced() || pNeighbor->IsMarkedForDestroy() || pNeighbor->GetBlockType() != 1)
				continue;
			if(pNeighbor->GetOwnerId() != OwnerId || !IsBlockVisibleToSnap(ClientId, pNeighbor->GetPos(), pNeighbor->GetOwnerId()))
				continue;
			Group.insert(pNeighbor);
			SearchQueue.push(pNeighbor);
		}
	}

	std::set<CBuilderBlock *> DirtyNeighbors;
	std::vector<std::pair<int, int>> vFlowCells;
	vFlowCells.reserve(Group.size());
	for(CBuilderBlock *pGroupBlock : Group)
	{
		const int Gx = (int)floor(pGroupBlock->GetPos().x / 32.0f);
		const int Gy = (int)floor(pGroupBlock->GetPos().y / 32.0f);
		vFlowCells.push_back({Gx, Gy});
		for(int i = 0; i < 4; i++)
		{
			CBuilderBlock *pNeighbor = GetBlockAtGrid(Gx + dx[i], Gy + dy[i]);
			if(pNeighbor && Group.find(pNeighbor) == Group.end() && pNeighbor->IsPlaced() && !pNeighbor->IsMarkedForDestroy())
				DirtyNeighbors.insert(pNeighbor);
		}
	}

	for(CBuilderBlock *pGroupBlock : Group)
	{
		ClearBlockOutline(pGroupBlock);
		UnregisterBlock(pGroupBlock);
		pGroupBlock->Reset();
	}
	for(CBuilderBlock *pNeighbor : DirtyNeighbors)
		MarkBlockGroupDirty(pNeighbor);
	SetBlockGroupsDirty();

	int Spawned = 0;
	for(const auto &Cell : vFlowCells)
	{
		if(SpawnFlowingFreeze(OwnerId, Cell.first, Cell.second, 0))
			Spawned++;
	}
	if(pActivatedBlocks)
		*pActivatedBlocks = Spawned;

	dbg_msg("builder", "Player %d activated flowing freeze group (%d cells)", ClientId, Spawned);
	return Spawned > 0;
}

bool CGameControllerBuilder::IntersectSegmentBox(vec2 From, vec2 To, vec2 Center, vec2 Size, float *pOutFraction) const
{
	const vec2 Min = Center - Size * 0.5f;
	const vec2 Max = Center + Size * 0.5f;
	const vec2 Delta = To - From;
	float TMin = 0.0f;
	float TMax = 1.0f;

	auto ClipAxis = [&](float Start, float Dir, float AxisMin, float AxisMax) {
		if(absolute(Dir) < 0.0001f)
			return Start >= AxisMin && Start <= AxisMax;

		float Ood = 1.0f / Dir;
		float T1 = (AxisMin - Start) * Ood;
		float T2 = (AxisMax - Start) * Ood;
		if(T1 > T2)
			std::swap(T1, T2);

		TMin = maximum(TMin, T1);
		TMax = minimum(TMax, T2);
		return TMin <= TMax;
	};

	if(!ClipAxis(From.x, Delta.x, Min.x, Max.x) || !ClipAxis(From.y, Delta.y, Min.y, Max.y))
		return false;

	if(pOutFraction)
		*pOutFraction = TMin;
	return true;
}

bool CGameControllerBuilder::OnBuilderBlockPlaced(int ClientId, vec2 Pos, CBuilderBlock* pNewBlock)
{
    dbg_msg("builder", "OnBuilderBlockPlaced called for client %d at %f,%f", ClientId, Pos.x, Pos.y);

	IncrementPlayerBlockCount(ClientId);
    if(pNewBlock && pNewBlock->HasCollision())
    {
        CreateDoorForBlock(pNewBlock);
    }

	    // 标记新方块及其邻居为脏方块（SPEEDUP箭头不参与合并）
	    if(pNewBlock && pNewBlock->GetBlockType() != 3)
	    {
	        MarkBlockGroupDirty(pNewBlock);
	        AdjacentResult Adj = pNewBlock->FindAdjacentBlocksFast();
	        for(int i = 0; i < Adj.Count; i++)
	            MarkBlockGroupDirty(Adj.Blocks[i]);
	        m_bBlockGroupsDirty = true;
	    }

    m_aPlayerLastPlacePos[ClientId] = Pos;

    // 简单地清空预览列表
    m_vpPlayerPreviewEntities[ClientId].clear();

    // 立即创建新的预览实体，移除延迟机制
    if(IsInBuildMode(ClientId))
    {
        CreateBuilderBlockPreview(ClientId);
    }

    return true;
}

bool CGameControllerBuilder::OnBuilderWinchPlaced(int ClientId, vec2 Pos, CBuilderWinch *pWinch)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pWinch)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pWinch), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);
	GameServer()->SendChatTarget(ClientId, "已放置铰轮");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderSeatPlaced(int ClientId, vec2 Pos, CBuilderSeat *pSeat)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pSeat)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pSeat), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);
	GameServer()->SendChatTarget(ClientId, "已放置驾驶座");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderThrusterPlaced(int ClientId, vec2 Pos, CBuilderThruster *pThruster)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pThruster)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pThruster), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);
	GameServer()->SendChatTarget(ClientId, "已放置推进器");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderWheelPlaced(int ClientId, vec2 Pos, CBuilderWheel *pWheel)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pWheel)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pWheel), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);
	GameServer()->SendChatTarget(ClientId, "已放置车轮");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderSuspensionPlaced(int ClientId, vec2 Pos, CBuilderSuspension *pSuspension)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pSuspension)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pSuspension), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);
	GameServer()->SendChatTarget(ClientId, "已放置避震器");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

void CGameControllerBuilder::OnBuilderSeatDestroyed(CBuilderSeat *pSeat)
{
	if(!pSeat)
		return;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_apPlayerDrivingSeat[i] == pSeat)
			LeaveDrivingSeat(i, false);
	}
	RemoveSeatConnections(pSeat);
}

void CGameControllerBuilder::OnBuilderWinchDestroyed(CBuilderWinch *pWinch)
{
	if(!pWinch)
		return;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_apPlayerOperatingWinch[i] == pWinch)
		{
			m_apPlayerOperatingWinch[i] = nullptr;
			if(m_aPlayerDrivingSeatMode[i] == DRIVINGSEAT_WINCH)
				m_aPlayerDrivingSeatMode[i] = DRIVINGSEAT_MENU;
		}
	}
	RemoveWinchSeatConnection(pWinch);
}

void CGameControllerBuilder::OnBuilderThrusterDestroyed(CBuilderThruster *pThruster)
{
	if(!pThruster)
		return;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_apPlayerOperatingThruster[i] == pThruster)
		{
			m_apPlayerOperatingThruster[i] = nullptr;
			if(m_aPlayerDrivingSeatMode[i] == DRIVINGSEAT_THRUSTER)
				m_aPlayerDrivingSeatMode[i] = DRIVINGSEAT_MENU;
		}
	}
	RemoveThrusterSeatConnection(pThruster);
}

void CGameControllerBuilder::OnBuilderWheelDestroyed(CBuilderWheel *pWheel)
{
	if(!pWheel)
		return;
	RemoveWheelSuspensionConnection(pWheel);
}

void CGameControllerBuilder::OnBuilderSuspensionDestroyed(CBuilderSuspension *pSuspension)
{
	if(!pSuspension)
		return;
	RemoveSuspensionWheelConnection(pSuspension);
}

// +++ ADD: 实现 FindGroupLeader (直接从 builder_block.cpp 移动过来) +++
CBuilderBlock* CGameControllerBuilder::FindGroupLeader(const std::vector<CBuilderBlock*>& MergedGroup) const
{
    CBuilderBlock* Leader = nullptr;
    vec2 MinPos(999999, 999999);

    for(CBuilderBlock* pBlock : MergedGroup)
    {
        vec2 BlockPos = pBlock->GetPos();
        // 选择位置最小的方块作为组长（左上角优先）
        if(BlockPos.y < MinPos.y || (BlockPos.y == MinPos.y && BlockPos.x < MinPos.x))
        {
            MinPos = BlockPos;
            Leader = pBlock;
        }
    }
    return Leader;
}

// +++ ADD: 实现全新的、核心的合并组更新逻辑 +++
void CGameControllerBuilder::UpdateBlockGroups()    
{    
    // 清理所有轮廓数据
    m_BlockOutlines.clear();
    m_BlockOutlineBounds.clear();
    m_BlockRenderStates.clear();
    m_GroupData.clear();
    m_BlockGroupId.clear();  
      
    // 1. 收集所有已放置且未标记销毁的方块实体    
    std::vector<CBuilderBlock*> AllBlocks;    
    for(CBuilderBlock *pBlock = (CBuilderBlock *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pBlock; pBlock = (CBuilderBlock *)pBlock->TypeNext())    
    {    
        // 确保它是一个真正的 CBuilderBlock，已经被玩家放置，且未标记为销毁    
        if(pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy())    
        {    
            // 额外检查：确保对象指针有效  
            if(pBlock != nullptr)  
            {  
                AllBlocks.push_back(pBlock);    
            }  
        }    
    }    
  
    // 2. 使用一个集合来跟踪已经处理过的方块，避免重复计算    
    std::set<CBuilderBlock*> VisitedBlocks;    
  
    // 3. 遍历所有方块，寻找未被访问过的方块作为新"岛屿"的起点    
    for(CBuilderBlock* pStartBlock : AllBlocks)    
    {    
        // 如果这个方块已经被之前的某个组包含了，就跳过它    
        if(VisitedBlocks.count(pStartBlock))    
            continue;    
  
        // 4. 从起点开始，使用广度优先搜索(BFS)来找到所有相连的方块（一个完整的"岛屿"）    
        std::vector<CBuilderBlock*> CurrentGroup;    
        std::queue<CBuilderBlock*> SearchQueue;    
  
        // 初始化搜索    
        SearchQueue.push(pStartBlock);    
        VisitedBlocks.insert(pStartBlock);    
  
        while(!SearchQueue.empty())    
        {    
            CBuilderBlock* pCurrent = SearchQueue.front();    
            SearchQueue.pop();    
            CurrentGroup.push_back(pCurrent);    
  
            // 查找当前方块的所有邻居
            AdjacentResult Adj = pCurrent->FindAdjacentBlocksFast();
            for(int i = 0; i < Adj.Count; i++)
            {
                CBuilderBlock* pNeighbor = Adj.Blocks[i];
                // 如果邻居还没有被访问过，就将它加入队列和已访问集合
                if(VisitedBlocks.find(pNeighbor) == VisitedBlocks.end())
                {
                    VisitedBlocks.insert(pNeighbor);
                    SearchQueue.push(pNeighbor);
                }
            }    
        }    
  
        // 5. BFS结束，`CurrentGroup` 现在包含了一个完整的连接组件。
        // 分配GroupId并缓存
        int gid = m_NextGroupId++;
        std::set<CBuilderBlock*> GroupSet(CurrentGroup.begin(), CurrentGroup.end());
        m_GroupData[gid] = GroupSet;
        for(CBuilderBlock* pMember : CurrentGroup)
            m_BlockGroupId[pMember] = gid;

        if(CurrentGroup.size() == 1)    
        {    
            // 情况A：这个组只有一个方块，它是孤立的。    
            // 将其状态设置为独立渲染。  
            if(CurrentGroup[0] && CurrentGroup[0]->IsPlaced() && !CurrentGroup[0]->IsMarkedForDestroy())  
            {  
                m_BlockRenderStates[CurrentGroup[0]] = CBuilderBlock::RENDER_INDIVIDUAL;  
                CurrentGroup[0]->SetStateIndividual();    
            }  
        }    
        else    
        {    
            // 情况B：这个组有多个方块，需要合并渲染。    
                
            // 调用新的、更智能的边合并函数来计算出干净、连续的轮廓线。    
            std::vector<std::pair<vec2, vec2>> MergedOuterEdges;    
            FindAndMergeOuterEdges(CurrentGroup, MergedOuterEdges);  
  
            // 添加调试信息  

  
            // 从组中选举一个"组长"，它将负责绘制整个轮廓。    
            CBuilderBlock* pLeader = FindGroupLeader(CurrentGroup);    
            if(pLeader && pLeader->IsPlaced() && !pLeader->IsMarkedForDestroy())
            {
                bool isLeaderValid = IsBlockValid(pLeader);

                if(isLeaderValid && !MergedOuterEdges.empty())
                {  
                    // 将轮廓数据存储在控制器中，而不是方块对象中  
                    StoreBlockOutline(pLeader, MergedOuterEdges);
                    m_BlockRenderStates[pLeader] = CBuilderBlock::RENDER_AS_LEADER;  
                      
                    // 设置渲染状态并预分配LaserIds
                    pLeader->SetStateAsLeader(MergedOuterEdges);
                      

                }  
                else if(isLeaderValid)  
                {  
                    // 如果没有轮廓数据，设置为独立渲染  
                    m_BlockRenderStates[pLeader] = CBuilderBlock::RENDER_INDIVIDUAL;  
                    pLeader->SetStateIndividual();  
 
                }  
            }  
  
            // 将组里所有其他的方块都设置为"成员"状态，这样它们就不会自己渲染了。    
            for(CBuilderBlock* pMember : CurrentGroup)    
            {    
                if(pMember != pLeader && pMember && !pMember->IsMarkedForDestroy())
                {
                    if(pMember->IsPlaced() && IsBlockValid(pMember))
                    {
                        m_BlockRenderStates[pMember] = CBuilderBlock::RENDER_AS_MEMBER;
                        pMember->SetStateAsMember();
                    }
                }    
            }    
        }    
    }    
}

void CGameControllerBuilder::FindAndMergeOuterEdges(const std::vector<CBuilderBlock*>& Group, std::vector<std::pair<vec2, vec2>>& OutMergedEdges) const
{
    OutMergedEdges.clear();
    if(Group.empty())
        return;

    // 坐标转整数key（坐标都是16的倍数）
    auto PointKey = [](vec2 p) -> uint64_t {
        int32_t ix = (int32_t)(p.x * 2.0f); // *2避免精度丢失
        int32_t iy = (int32_t)(p.y * 2.0f);
        return ((uint64_t)(uint32_t)ix << 32) | (uint32_t)iy;
    };
    // 无方向边key：始终小key在前
    auto EdgeKey = [&](vec2 a, vec2 b) -> std::pair<uint64_t, uint64_t> {
        uint64_t ka = PointKey(a), kb = PointKey(b);
        return ka < kb ? std::make_pair(ka, kb) : std::make_pair(kb, ka);
    };

    // --- 步骤 1+2: 收集边并用哈希计数，count==1为外边 ---
    struct EdgeKeyHash {
        size_t operator()(const std::pair<uint64_t, uint64_t>& k) const {
            return std::hash<uint64_t>()(k.first) ^ (std::hash<uint64_t>()(k.second) * 2654435761ULL);
        }
    };
    // 存储边数据: edge_key -> {vec2 a, vec2 b, count}
    struct EdgeData { vec2 a, b; int count; };
    std::unordered_map<std::pair<uint64_t,uint64_t>, EdgeData, EdgeKeyHash> EdgeMap;

    for(const auto* pBlock : Group)
    {
        vec2 Pos = pBlock->GetPos();
        vec2 Corners[4] = {
            Pos + vec2(-16.0f, -16.0f),
            Pos + vec2( 16.0f, -16.0f),
            Pos + vec2( 16.0f,  16.0f),
            Pos + vec2(-16.0f,  16.0f)
        };
        for(int i = 0; i < 4; ++i)
        {
            vec2 a = Corners[i], b = Corners[(i + 1) % 4];
            auto ek = EdgeKey(a, b);
            auto it = EdgeMap.find(ek);
            if(it == EdgeMap.end())
                EdgeMap[ek] = {a, b, 1};
            else
                it->second.count++;
        }
    }

    // 收集外边（count==1）
    std::vector<std::pair<vec2, vec2>> OuterEdges;
    OuterEdges.reserve(EdgeMap.size());
    for(auto& kv : EdgeMap)
    {
        if(kv.second.count == 1)
            OuterEdges.push_back({kv.second.a, kv.second.b});
    }

    if(OuterEdges.empty()) return;

    // --- 步骤 3: 用端点邻接表做 O(1) 路径拼接 ---
    // 邻接表: point_key -> list of edge indices
    std::unordered_multimap<uint64_t, int> Adjacency;
    std::vector<bool> Used(OuterEdges.size(), false);
    for(int i = 0; i < (int)OuterEdges.size(); i++)
    {
        Adjacency.insert({PointKey(OuterEdges[i].first), i});
        Adjacency.insert({PointKey(OuterEdges[i].second), i});
    }

    for(int startIdx = 0; startIdx < (int)OuterEdges.size(); startIdx++)
    {
        if(Used[startIdx]) continue;
        Used[startIdx] = true;

        std::list<vec2> Path;
        Path.push_back(OuterEdges[startIdx].first);
        Path.push_back(OuterEdges[startIdx].second);

        // 向后扩展
        bool Extended = true;
        while(Extended)
        {
            Extended = false;
            uint64_t backKey = PointKey(Path.back());
            auto range = Adjacency.equal_range(backKey);
            for(auto it = range.first; it != range.second; ++it)
            {
                int idx = it->second;
                if(Used[idx]) continue;
                Used[idx] = true;
                Extended = true;
                uint64_t pk1 = PointKey(OuterEdges[idx].first);
                if(pk1 == backKey)
                    Path.push_back(OuterEdges[idx].second);
                else
                    Path.push_back(OuterEdges[idx].first);
                break;
            }
        }
        // 向前扩展
        Extended = true;
        while(Extended)
        {
            Extended = false;
            uint64_t frontKey = PointKey(Path.front());
            auto range = Adjacency.equal_range(frontKey);
            for(auto it = range.first; it != range.second; ++it)
            {
                int idx = it->second;
                if(Used[idx]) continue;
                Used[idx] = true;
                Extended = true;
                uint64_t pk1 = PointKey(OuterEdges[idx].first);
                if(pk1 == frontKey)
                    Path.push_front(OuterEdges[idx].second);
                else
                    Path.push_front(OuterEdges[idx].first);
                break;
            }
        }
        
        // --- 步骤 4: 绝对健壮的路径简化 (这部分逻辑也是正确的) ---
        if(Path.size() <= 2)
        {
            if(Path.size() == 2) OutMergedEdges.push_back({Path.front(), Path.back()});
            continue;
        }

        bool Simplified = true;
        while(Simplified)
        {
            Simplified = false;
            if(Path.size() < 3) break;
            
            auto It = std::next(Path.begin());
            while(It != Path.end() && std::next(It) != Path.end())
            {
                vec2 P = *std::prev(It);
                vec2 C = *It;
                vec2 N = *std::next(It);

                // 使用向量叉乘的思路判断共线性，对浮点数更稳定
                vec2 V1 = C - P;
                vec2 V2 = N - C;
                if(fabs(V1.x * V2.y - V1.y * V2.x) < 0.1) // 叉乘结果接近0则共线
                {
                    It = Path.erase(It);
                    Simplified = true;
                }
                else
                {
                    ++It;
                }
            }
        }

        for(auto It = Path.begin(); std::next(It) != Path.end(); ++It)
        {
            OutMergedEdges.push_back({*It, *std::next(It)});
        }
    }
}

void CGameControllerBuilder::EnterDemolishMode(int ClientId)  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return;  
    if(!AreBuildToolsEnabled(ClientId))
        return;
          
    m_aPlayerInDemolishMode[ClientId] = true;  
      
    // 创建拆除预览  
    CreateDemolishPreview(ClientId);  
      
    // 发送拆除模式提示  
    m_aPlayerBroadcastTick[ClientId] = 0; // 重置计时器强制立即更新  
    HandlePlayerBroadcast(ClientId);  
      
    // 调试输出  
    dbg_msg("builder", "Player %d entered demolish mode", ClientId);  
}  
  
void CGameControllerBuilder::ExitDemolishMode(int ClientId)  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return;  
          
    m_aPlayerInDemolishMode[ClientId] = false;  
      
    // 清理预览实体  
    ClearPlayerPreviewEntities(ClientId);  
      
    // 发送退出拆除模式提示  
    m_aPlayerBroadcastTick[ClientId] = 0; // 重置计时器强制立即更新  
    HandlePlayerBroadcast(ClientId);  
      
    // 调试输出  
    dbg_msg("builder", "Player %d exited demolish mode", ClientId);  
}  
  
bool CGameControllerBuilder::IsInDemolishMode(int ClientId) const  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return false;  
          
    return m_aPlayerInDemolishMode[ClientId];  
}  
  
void CGameControllerBuilder::CreateDemolishPreview(int ClientId)    
{    
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];    
    if(!pPlayer || !pPlayer->GetCharacter())    
        return;    
        
    ClearPlayerPreviewEntities(ClientId);    
        
    // 使用和建造模式相同的逻辑  
    vec2 StartPos = (m_aPlayerLastPlacePos[ClientId].x != 0 || m_aPlayerLastPlacePos[ClientId].y != 0)     
                    ? m_aPlayerLastPlacePos[ClientId]     
                    : pPlayer->GetCharacter()->GetPos();    
        
    CDemolishPreview *pDemolishPreview = new CDemolishPreview(&GameServer()->m_World, StartPos, ClientId);    
    m_vpPlayerPreviewEntities[ClientId].push_back(pDemolishPreview);    
}

void CGameControllerBuilder::ClearBlockOutline(CBuilderBlock* pBlock)  
{  
    if(pBlock)  
    {  
        m_BlockOutlines.erase(pBlock);  
        m_BlockOutlineBounds.erase(pBlock);
        m_BlockRenderStates.erase(pBlock);  
    }  
}

void CGameControllerBuilder::StoreBlockOutline(CBuilderBlock *pLeader, const std::vector<std::pair<vec2, vec2>> &Edges)
{
	if(!pLeader || Edges.empty())
		return;

	m_BlockOutlines[pLeader] = Edges;

	vec2 Min = Edges[0].first;
	vec2 Max = Edges[0].first;
	auto Expand = [&](vec2 Pos) {
		Min.x = minimum(Min.x, Pos.x);
		Min.y = minimum(Min.y, Pos.y);
		Max.x = maximum(Max.x, Pos.x);
		Max.y = maximum(Max.y, Pos.y);
	};
	for(const auto &Edge : Edges)
	{
		Expand(Edge.first);
		Expand(Edge.second);
	}
	m_BlockOutlineBounds[pLeader] = {Min, Max};
}

bool CGameControllerBuilder::IsOutlineBoundsClipped(CBuilderBlock *pLeader, int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return false;
	if(SnappingClient < 0 || SnappingClient >= MAX_CLIENTS)
		return true;

	auto BoundsIt = m_BlockOutlineBounds.find(pLeader);
	if(BoundsIt == m_BlockOutlineBounds.end())
		return true;

	CPlayer *pPlayer = GameServer()->m_apPlayers[SnappingClient];
	if(!pPlayer || pPlayer->m_ShowAll)
		return false;

	const vec2 Min = BoundsIt->second.first;
	const vec2 Max = BoundsIt->second.second;
	const vec2 View = pPlayer->m_ViewPos;
	const vec2 Distance = pPlayer->m_ShowDistance + vec2(64.0f, 64.0f);

	return Max.x < View.x - Distance.x ||
		Min.x > View.x + Distance.x ||
		Max.y < View.y - Distance.y ||
		Min.y > View.y + Distance.y;
}

void CGameControllerBuilder::OnBuilderBlockDemolished(int ClientId, vec2 Pos)
{
    dbg_msg("builder", "OnBuilderBlockDemolished called for client %d at %f,%f", ClientId, Pos.x, Pos.y);

    // 通过网格索引 O(1) 标记拆除位置邻居为脏方块
    int gx = (int)Pos.x / 32;
    int gy = (int)Pos.y / 32;
    static const int dx[] = {0, 1, 0, -1};
    static const int dy[] = {-1, 0, 1, 0};
    for(int i = 0; i < 4; i++)
    {
        CBuilderBlock* pNeighbor = GetBlockAtGrid(gx + dx[i], gy + dy[i]);
        if(pNeighbor && pNeighbor->IsPlaced() && !pNeighbor->IsMarkedForDestroy())
            MarkBlockGroupDirty(pNeighbor);
    }  
          
    // 标记方块组合需要更新      
    m_bBlockGroupsDirty = true;      
          
    // 记录拆除位置      
    m_aPlayerLastPlacePos[ClientId] = Pos;      
          
    // 简单地清空预览列表      
    m_vpPlayerPreviewEntities[ClientId].clear();      
          
    // 立即创建新的预览实体，和建造模式一样      
    if(IsInDemolishMode(ClientId))      
    {      
		CreateDemolishPreview(ClientId);
	    }

	    // 拆除HOOK方块后释放钩在此处的玩家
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
void CGameControllerBuilder::HandleF3Input(int ClientId)
{
    if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE)
    {
        ExitSelectionMode(ClientId);
        return;
    }

    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
    CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
    if(pChr && pChr->GetActiveWeapon() == WEAPON_SHOTGUN)
    {
        EnterRopeStyleSelectionMode(ClientId);
        return;
    }
    if(pChr && pChr->GetActiveWeapon() == WEAPON_GRENADE)
    {
        EnterPhysicalToolSelectionMode(ClientId);
        return;
    }

    if(!AllowBlockSelection(ClientId))
        return;
    EnterSelectionMode(ClientId);
} 
  
bool CGameControllerBuilder::IsInSelectionMode(int ClientId) const  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return false;  
    return m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE;  
}

bool CGameControllerBuilder::ShouldSuppressPreviewPlacement(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE || m_aPlayerSuppressPlacementUntilFireRelease[ClientId];
}

void CGameControllerBuilder::EnterSelectionMode(int ClientId)  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return;  
      
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];  
    if(!pPlayer || !pPlayer->GetCharacter())  
        return;  
      
    m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_BLOCKTYPE;  
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
      
    // 记录玩家当前位置，用于位置锁定  
    m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();  
      
    // 清理现有的预览实体  
    ClearPlayerPreviewEntities(ClientId);  
      
    // 创建方块选择预览  
    CreateBlockSelectionPreview(ClientId);  
      
    // 发送进入选择模式提示   
      
    // 调试输出  
    dbg_msg("builder", "Player %d entered selection mode at %f,%f",   
            ClientId, m_aPlayerLockedPosition[ClientId].x, m_aPlayerLockedPosition[ClientId].y);  
}  
  
void CGameControllerBuilder::ExitSelectionMode(int ClientId)  
{  
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)  
        return;  

	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;  
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_apPlayerOperatingWinch[ClientId] = nullptr;
	m_apPlayerOperatingThruster[ClientId] = nullptr;
      
    // 清理选择预览实体  
    ClearPlayerPreviewEntities(ClientId);  
      
    // 如果仍在建造模式，重新创建建造预览  
    if(IsInBuildMode(ClientId))  
    {  
        CreateBuilderBlockPreview(ClientId);  
          
        // 为新创建的预览实体设置冷却  

    }  
    else
    {
        CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
        if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE)
            CreatePhysicalToolPreview(ClientId);
    }
      
    // 发送退出选择模式提示  
    m_aPlayerBroadcastTick[ClientId] = 0;  
    HandlePlayerBroadcast(ClientId);  
      
    dbg_msg("builder", "Player %d exited selection mode", ClientId);  
}

void CGameControllerBuilder::EnterPhysicalToolSelectionMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_PHYSICAL_TOOL;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	ClearPlayerPreviewEntities(ClientId);
	CreatePhysicalToolSelectionPreview(ClientId);
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::CreatePhysicalToolSelectionPreview(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	ClearPlayerPreviewEntities(ClientId);

	const vec2 PlayerPos = m_aPlayerLockedPosition[ClientId];
	const float Radius = 170.0f;
	const float StartAngle = -105.0f;
	for(int Tool = 0; Tool < NUM_PHYSICALTOOLS; Tool++)
	{
		const float Angle = (StartAngle + Tool * 30.0f) * pi / 180.0f;
		const vec2 SelectorPos = PlayerPos + vec2(cos(Angle) * Radius, sin(Angle) * Radius);
		CPhysicalToolSelector *pSelector = new CPhysicalToolSelector(&GameServer()->m_World, SelectorPos, ClientId, Tool);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSelector);
	}
}

void CGameControllerBuilder::OnPhysicalToolSelected(int ClientId, int Tool)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(Tool < 0 || Tool >= NUM_PHYSICALTOOLS)
		Tool = PHYSICALTOOL_WINCH;

	m_aPlayerPhysicalTool[ClientId] = Tool;
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	if(Tool == PHYSICALTOOL_THRUSTER)
	{
		m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_THRUSTER_DIRECTION;
		m_aPlayerPendingThrusterDirection[ClientId] = m_aPlayerThrusterDirection[ClientId];
		ClearPlayerPreviewEntities(ClientId);
		SendImmediateBroadcast(ClientId);
		return;
	}
	ExitSelectionMode(ClientId);
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;
}

int CGameControllerBuilder::GetHoveredPhysicalTool(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		CPhysicalToolSelector *pSelector = dynamic_cast<CPhysicalToolSelector *>(pEntity);
		if(pSelector && pSelector->IsHovered())
			return pSelector->GetTool();
	}
	return -1;
}

const char *CGameControllerBuilder::GetPhysicalToolName(int ClientId) const
{
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_WINCH)
		return "铰轮";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_SEAT)
		return "驾驶座";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_THRUSTER)
		return "推进器";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_WHEEL)
		return "车轮";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_SUSPENSION)
		return "避震器";
	return "铰轮";
}

void CGameControllerBuilder::CreateBlockSelectionPreview(int ClientId)    
{    
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];    
    if(!pPlayer || !pPlayer->GetCharacter())    
        return;    
        
    // 清理现有预览实体    
    ClearPlayerPreviewEntities(ClientId);    
        
    vec2 PlayerPos = m_aPlayerLockedPosition[ClientId];  
    float Radius = 200.0f; // 圆弧半径  
    int NumBlocks = CBlockSelector::GetNumBlockTypes(); // 动态获取方块类型数量  
      
    // 计算起始角度，使圆弧在玩家上方居中  
    float StartAngle = -90.0f - (NumBlocks - 1) * 15.0f;  
      
    for(int blockType = 0; blockType < NumBlocks; blockType++)    
    {    
        float Angle = StartAngle + blockType * 30.0f; // 每个方块相隔30度  
        float AngleRad = Angle * pi / 180.0f;  
          
        vec2 SelectorPos = PlayerPos + vec2(  
            cos(AngleRad) * Radius,  
            sin(AngleRad) * Radius  
        );  
            
        CBlockSelector *pSelector = new CBlockSelector(&GameServer()->m_World, SelectorPos, ClientId, blockType);    
        m_vpPlayerPreviewEntities[ClientId].push_back(pSelector);    
    }    
        
    dbg_msg("builder", "Created %d block selectors in arc formation for player %d", NumBlocks, ClientId);    
}

void CGameControllerBuilder::EnterRopeStyleSelectionMode(int ClientId)
{
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)
        return;

    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
    if(!pPlayer || !pPlayer->GetCharacter())
        return;

    m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_ROPE_STYLE;
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
    m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
    ClearPlayerPreviewEntities(ClientId);
    CreateRopeStyleSelectionPreview(ClientId);
    SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::CreateRopeStyleSelectionPreview(int ClientId)
{
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
    if(!pPlayer || !pPlayer->GetCharacter())
        return;

    ClearPlayerPreviewEntities(ClientId);

    const vec2 PlayerPos = m_aPlayerLockedPosition[ClientId];
    const float Radius = 180.0f;
    const float StartAngle = -120.0f;
    for(int Style = 0; Style < NUM_ROPESTYLES; Style++)
    {
        const float Angle = (StartAngle + Style * 30.0f) * pi / 180.0f;
        const vec2 SelectorPos = PlayerPos + vec2(cos(Angle) * Radius, sin(Angle) * Radius);
        CRopeStyleSelector *pSelector = new CRopeStyleSelector(&GameServer()->m_World, SelectorPos, ClientId, Style);
        m_vpPlayerPreviewEntities[ClientId].push_back(pSelector);
    }
}

void CGameControllerBuilder::OnRopeStyleSelected(int ClientId, int Style)
{
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)
        return;
    if(Style < 0 || Style >= NUM_ROPESTYLES)
        Style = ROPESTYLE_FREEZE;

    m_aPlayerRopeStyle[ClientId] = Style;
    m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
    ExitSelectionMode(ClientId);
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;
}

void CGameControllerBuilder::OnBlockTypeSelected(int ClientId, int BlockType)    
{    
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)    
        return;    
            
    // 设置玩家选中的方块类型    
    m_aPlayerSelectedBlockType[ClientId] = BlockType;    
        
    // 设置全局冷却时间，防止立即放置  
    m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();  
        
    // 退出选择模式    

    // SPEEDUP方块进入角度选择
    if(BlockType == 3)
    {
    	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_ANGLE;
    	ClearPlayerPreviewEntities(ClientId);
    	SendImmediateBroadcast(ClientId);
    	return;
    }
    ExitSelectionMode(ClientId);    
        
    dbg_msg("builder", "Player %d selected block type %d with global cooldown", ClientId, BlockType);    
}

const char* CGameControllerBuilder::GetBlockTypeName(int BlockType)  
{  
    const BlockTypeConfig* config = CBuilderBlock::GetBlockTypeConfig(BlockType);  
    if(config)  
        return config->name;  
    return "UNKNOWN";  
} 
  
const char* CGameControllerBuilder::GetBlockTypeDescription(int BlockType)  
{  
    const BlockTypeConfig* config = CBuilderBlock::GetBlockTypeConfig(BlockType);  
    if(config)  
        return config->description;  
    return "未知方块类型";  
}

const char *CGameControllerBuilder::GetRopeStyleName(int Style) const
{
    if(Style == ROPESTYLE_DOOR)
        return "门";
    if(Style == ROPESTYLE_SHOTGUN)
        return "SHOTGUN激光";
    return "雪花";
}

int CGameControllerBuilder::GetRopeLaserType(int ClientId) const
{
    int Style = ROPESTYLE_FREEZE;
    if(ClientId >= 0 && ClientId < MAX_CLIENTS)
        Style = m_aPlayerRopeStyle[ClientId];
    if(Style == ROPESTYLE_DOOR)
        return LASERTYPE_DOOR;
    if(Style == ROPESTYLE_SHOTGUN)
        return LASERTYPE_SHOTGUN;
    return LASERTYPE_FREEZE;
}

void CGameControllerBuilder::HandlePlayerBroadcast(int ClientId)  
{  
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];  
    if(!pPlayer || !pPlayer->GetCharacter())  
        return;  
  
    // 检查是否到了发送广播的时间（每秒一次）  
    if(Server()->Tick() - m_aPlayerBroadcastTick[ClientId] >= Server()->TickSpeed())  
    {  
        m_aPlayerBroadcastTick[ClientId] = Server()->Tick();

        int iStage = m_aPlayerSelectionStage[ClientId];
        if(IsDrivingSeatActive(ClientId))
        {
            CBuilderSeat *pSeat = m_apPlayerDrivingSeat[ClientId];
            const std::vector<CBuilderWinch *> *pvWinches = GetSeatWinchConnections(pSeat);
            const std::vector<CBuilderThruster *> *pvThrusters = GetSeatThrusterConnections(pSeat);
            if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_WINCH)
            {
                CBuilderWinch *pWinch = m_apPlayerOperatingWinch[ClientId];
                CBuilderRope *pRope = pWinch ? pWinch->GetRope() : nullptr;
                float Scale = pRope ? pRope->GetRestScale() : 1.0f;
                const int Steps = 18;
                const int Filled = std::clamp((int)(Scale / 2.0f * Steps + 0.5f), 0, Steps);
                char aBar[32];
                for(int i = 0; i < Steps; i++)
                    aBar[i] = i < Filled ? 'I' : ' ';
                aBar[Steps] = '\0';
                char aBuf[128];
                str_format(aBuf, sizeof(aBuf), "驾驶座->铰轮  操作绳长:%.0f%% 短[%s]长  右键返回 跳跃离座",
                    Scale * 100.0f, aBar);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_THRUSTER)
            {
                CBuilderThruster *pThruster = m_apPlayerOperatingThruster[ClientId];
                const float Scale = pThruster ? pThruster->GetForceScale() : 1.0f;
                const int Steps = 18;
                const int Filled = std::clamp((int)(Scale / 2.0f * Steps + 0.5f), 0, Steps);
                char aBar[32];
                for(int i = 0; i < Steps; i++)
                    aBar[i] = i < Filled ? 'I' : ' ';
                aBar[Steps] = '\0';
                char aBuf[128];
                str_format(aBuf, sizeof(aBuf), "驾驶座->推进器  推力:%.0f%% 小[%s]大  右键返回 跳跃离座",
                    Scale * 100.0f, aBar);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else if((!pvWinches || pvWinches->empty()) && (!pvThrusters || pvThrusters->empty()))
            {
                GameServer()->SendBroadcast("驾驶座:未连接可控套件  跳跃离座", ClientId);
            }
            else
            {
                char aBuf[256];
                int Offset = 0;
                Offset += str_format(aBuf + Offset, sizeof(aBuf) - Offset, "驾驶座套件菜单  滚轮选择 左键操作 跳跃离座\n");
                const int WinchCount = pvWinches ? (int)pvWinches->size() : 0;
                const int ThrusterCount = pvThrusters ? (int)pvThrusters->size() : 0;
                for(int i = 0; i < WinchCount && Offset < (int)sizeof(aBuf); i++)
                {
                    const bool Selected = i == m_aPlayerDrivingSeatSelectedIndex[ClientId];
                    Offset += str_format(aBuf + Offset, sizeof(aBuf) - Offset, "%s铰轮%d%s%s",
                        Selected ? ">" : "", i + 1, Selected ? "<" : "", i + 1 < WinchCount + ThrusterCount ? "\n" : "");
                }
                for(int i = 0; i < ThrusterCount && Offset < (int)sizeof(aBuf); i++)
                {
                    const int MenuIndex = WinchCount + i;
                    const bool Selected = MenuIndex == m_aPlayerDrivingSeatSelectedIndex[ClientId];
                    Offset += str_format(aBuf + Offset, sizeof(aBuf) - Offset, "%s推进器%d%s%s",
                        Selected ? ">" : "", i + 1, Selected ? "<" : "", MenuIndex + 1 < WinchCount + ThrusterCount ? "\n" : "");
                }
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
        }
        else if(iStage == SELECTSTAGE_ANGLE)
        {
        	char aAngleBuf[64];
		str_format(aAngleBuf, sizeof(aAngleBuf), "选择角度:%d度  左键确认", (int)(m_aPlayerPendingAngle[ClientId] * 180.0f / pi + 360.0f) % 360);
        	GameServer()->SendBroadcast(aAngleBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_SPEED)
        {
        	char aSpeedBuf[64];
        	str_format(aSpeedBuf, sizeof(aSpeedBuf), "选择速度: %d/255  滚轮调节 左键确认", m_aPlayerPendingForce[ClientId]);
        	GameServer()->SendBroadcast(aSpeedBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_WINCH_LENGTH)
        {
            CBuilderWinch *pWinch = m_apPlayerOperatingWinch[ClientId];
            CBuilderRope *pRope = pWinch ? pWinch->GetRope() : nullptr;
            float Scale = pRope ? pRope->GetRestScale() : 1.0f;
            const int Steps = 18;
            const int Filled = std::clamp((int)(Scale / 2.0f * Steps + 0.5f), 0, Steps);
            char aBar[32];
            for(int i = 0; i < Steps; i++)
                aBar[i] = i < Filled ? 'I' : ' ';
            aBar[Steps] = '\0';
            char aBuf[96];
            str_format(aBuf, sizeof(aBuf), "操作绳长:%.0f%% 短[%s]长  左键确认", Scale * 100.0f, aBar);
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_PHYSICAL_TOOL)
        {
            const int HoveredTool = GetHoveredPhysicalTool(ClientId);
            char aBuf[96];
            if(HoveredTool >= 0)
                str_format(aBuf, sizeof(aBuf), "物理工具:%s",
                    HoveredTool == PHYSICALTOOL_WINCH ? "铰轮" :
                    HoveredTool == PHYSICALTOOL_SEAT ? "驾驶座" :
                    HoveredTool == PHYSICALTOOL_THRUSTER ? "推进器" :
                    HoveredTool == PHYSICALTOOL_WHEEL ? "车轮" : "避震器");
            else
                str_format(aBuf, sizeof(aBuf), "物理工具:%s  左键选择", GetPhysicalToolName(ClientId));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_THRUSTER_DIRECTION)
        {
            char aBuf[96];
            str_format(aBuf, sizeof(aBuf), "选择推进面:%s  左键确认", CardinalDirectionName(m_aPlayerPendingThrusterDirection[ClientId]));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_ROPE_STYLE)
        {
            if(IsPlayerHoveringRopeStyleSelector(ClientId))
            {
                const int HoveredStyle = GetHoveredRopeStyle(ClientId);
                char aBuf[96];
                str_format(aBuf, sizeof(aBuf), "绳索外观:%s", GetRopeStyleName(HoveredStyle));
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else
            {
                GameServer()->SendBroadcast("绳索外观:左键选择 雪花 / 门 / SHOTGUN激光", ClientId);
            }
        }
	        else if(IsInSelectionMode(ClientId))
            // 检查鼠标是否悬停在方块选择器上  
            if(IsPlayerHoveringBlockSelector(ClientId))  
            {  
                int hoveredBlockType = GetHoveredBlockType(ClientId);  
                if(hoveredBlockType >= 0)  
                {  
                    const char *pBlockName = GetBlockTypeName(hoveredBlockType);  
                    const char *pBlockDesc = GetBlockTypeDescription(hoveredBlockType);  
                    char aBuf[256];  
                    str_format(aBuf, sizeof(aBuf), "%s:%s", pBlockName, pBlockDesc);  
                    GameServer()->SendBroadcast(aBuf, ClientId);  
                }  
            }
  
            else  
            {  
                // 显示选择提示  
                GameServer()->SendBroadcast("使用准心左键选择目标方块", ClientId);  
        }   
          
        // 根据玩家当前模式发送相应的广播消息  
        else if(pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_LASER)
        {
            GameServer()->SendBroadcast("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n活化模式:激光命中NOHOOK/HOOK方块组使其物理化", ClientId);
        }
        else if(pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_SHOTGUN)
        {
            char aTarget[32] = "无目标";
            SBuilderRopeAnchor TargetAnchor;
            GetRopeAimTarget(ClientId, &TargetAnchor, aTarget, sizeof(aTarget));
            char aBuf[256];
            str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n绳索工具:向[%s]发射绳索%s端 | 外观:%s F3切换",
                aTarget, m_aPlayerHasRopeAnchor[ClientId] ? "B" : "A", GetRopeStyleName(m_aPlayerRopeStyle[ClientId]));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE)
        {
            if(CBuilderSeat *pSeat = FindUsableSeatNear(ClientId, pPlayer->GetCharacter()->GetPos()))
            {
                (void)pSeat;
                GameServer()->SendBroadcast("靠近驾驶座:左键进入驾驶座", ClientId);
            }
            else if(CBuilderWinch *pWinch = FindUsableWinchNear(ClientId, pPlayer->GetCharacter()->GetPos()))
            {
                CBuilderRope *pRope = pWinch->GetRope();
                char aBuf[128];
                str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n靠近铰轮:左键调节绳长 %.0f%%", (pRope ? pRope->GetRestScale() : 1.0f) * 100.0f);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else
            {
                char aBuf[128];
                str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n物理套件:当前物理工具为%s F3切换", GetPhysicalToolName(ClientId));
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
        }
        else if(IsInDemolishMode(ClientId))  
        {  
            GameServer()->SendBroadcast("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n拆除模式:准心选中方块,左键开火拆除", ClientId);  
        }  
        else if(IsInBuildMode(ClientId))  
        {  
            // 使用动态方块名称  
            const char *pBlockName = GetBlockTypeName(m_aPlayerSelectedBlockType[ClientId]);  
            char aBuf[256];  
			str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n放置模式:当前为%s | 方块数:%d/%d  F3切换", pBlockName, m_aPlayerBlockCount[ClientId], MAX_BLOCKS_PER_PLAYER);
            GameServer()->SendBroadcast(aBuf, ClientId);  
        }  

    }  
}

int CGameControllerBuilder::GetHoveredBlockType(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;

	// 遍历玩家的预览实体，查找悬停的方块选择器
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		// 添加安全检查
		if(pEntity && !pEntity->IsMarkedForDestroy())
		{
			CBlockSelector *pSelector = dynamic_cast<CBlockSelector *>(pEntity);
			if(pSelector && pSelector->IsHovered())
			{
				return pSelector->GetBlockType();
			}
		}
	}
	return -1;
}

int CGameControllerBuilder::GetHoveredRopeStyle(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;

	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		CRopeStyleSelector *pSelector = dynamic_cast<CRopeStyleSelector *>(pEntity);
		if(pSelector && pSelector->IsHovered())
			return pSelector->GetStyle();
	}
	return -1;
}

bool CGameControllerBuilder::IsPlayerHoveringRopeStyleSelector(int ClientId)
{
	return GetHoveredRopeStyle(ClientId) >= 0;
}

bool CGameControllerBuilder::IsPlayerHoveringBlockSelector(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	// 遍历玩家的预览实体，查找方块选择器
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		// 添加安全检查
		if(pEntity && !pEntity->IsMarkedForDestroy())
		{
			CBlockSelector *pSelector = dynamic_cast<CBlockSelector *>(pEntity);
			if(pSelector && pSelector->IsHovered())
			{
				return true;
			}
		}
	}
	return false;
}

void CGameControllerBuilder::SendImmediateBroadcast(int ClientId)  
{  
    // 强制触发广播更新  
    int originalTick = m_aPlayerBroadcastTick[ClientId];  
    m_aPlayerBroadcastTick[ClientId] = 0;  
    HandlePlayerBroadcast(ClientId);  
    m_aPlayerBroadcastTick[ClientId] = Server()->Tick();  
}

void CGameControllerBuilder::UpdateBlockGroupsIncremental()
{
	if(m_DirtyBlocks.empty())
		return;


	// 首先清理所有无效的脏方块  
	auto it = m_DirtyBlocks.begin();
	while(it != m_DirtyBlocks.end())
	{
		CBuilderBlock *pDirtyBlock = *it;
		if(!IsBlockValid(pDirtyBlock) || pDirtyBlock->IsMarkedForDestroy())
		{
			it = m_DirtyBlocks.erase(it);
		}
		else
		{
			++it;
		}
	}  
	  
	// 如果清理后没有有效的脏方块，直接返回  
	if(m_DirtyBlocks.empty())  
		return;  

	// 收集所有受影响的组并失效
    std::set<int> InvalidatedGroups;
    for(CBuilderBlock *pDirtyBlock : m_DirtyBlocks)
    {
        if(!IsBlockValid(pDirtyBlock) || pDirtyBlock->IsMarkedForDestroy())
            continue;

        // 失效自身所在的组
        auto it2 = m_BlockGroupId.find(pDirtyBlock);
        if(it2 != m_BlockGroupId.end() && InvalidatedGroups.find(it2->second) == InvalidatedGroups.end())
        {
            InvalidatedGroups.insert(it2->second);
            InvalidateBlockGroup(pDirtyBlock);
        }

        // 失效邻居所在的组
        AdjacentResult Adj = pDirtyBlock->FindAdjacentBlocksFast();
        for(int i = 0; i < Adj.Count; i++)
        {
            CBuilderBlock *pNeighbor = Adj.Blocks[i];
            auto nit = m_BlockGroupId.find(pNeighbor);
            if(nit != m_BlockGroupId.end() && InvalidatedGroups.find(nit->second) == InvalidatedGroups.end())
            {
                InvalidatedGroups.insert(nit->second);
                InvalidateBlockGroup(pNeighbor);
            }
        }
	}  
  
    // 重新计算所有受影响的方块（分帧处理，每tick最多处理MAX_DIRTY_BLOCKS_PER_TICK个）
    std::set<CBuilderBlock*> ProcessedBlocks;
    int ProcessedCount = 0;

    for(auto dit = m_DirtyBlocks.begin(); dit != m_DirtyBlocks.end();)
    {
        if(ProcessedCount >= MAX_DIRTY_BLOCKS_PER_TICK)
            break;

        CBuilderBlock* pDirtyBlock = *dit;

        if(ProcessedBlocks.count(pDirtyBlock))
        {
            dit = m_DirtyBlocks.erase(dit);
            continue;
        }

        // 验证方块仍然存在（O(1)网格查找）
        if(!IsBlockValid(pDirtyBlock) || !pDirtyBlock->IsPlaced() || pDirtyBlock->IsMarkedForDestroy())
        {
            dit = m_DirtyBlocks.erase(dit);
            continue;
        }

        // 找到新的连接组
        std::set<CBuilderBlock*> NewGroup = FindConnectedGroup(pDirtyBlock);

        // 更新GroupId缓存
        int gid = m_NextGroupId++;
        m_GroupData[gid] = NewGroup;
        for(CBuilderBlock* pMember : NewGroup)
        {
            m_BlockGroupId[pMember] = gid;
            ProcessedBlocks.insert(pMember);
        }

        // 应用渲染状态
        ApplyGroupRenderState(NewGroup);

        dit = m_DirtyBlocks.erase(dit);
        ProcessedCount++;
    }

    // 从剩余脏方块中移除已处理的
    for(CBuilderBlock* pProcessed : ProcessedBlocks)
        m_DirtyBlocks.erase(pProcessed);

    // 只在全部处理完后才重置dirty标志
    if(!m_DirtyBlocks.empty())
        m_bBlockGroupsDirty = true;
}

void CGameControllerBuilder::MarkBlockGroupDirty(CBuilderBlock* pBlock)  
{  
    if(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy())  
    {  
        m_DirtyBlocks.insert(pBlock);  
    }  
}

void CGameControllerBuilder::InvalidateBlockGroup(CBuilderBlock *pBlock)
{
	auto it = m_BlockGroupId.find(pBlock);
	if(it == m_BlockGroupId.end())
		return;
	int gid = it->second;
	auto git = m_GroupData.find(gid);
	if(git != m_GroupData.end())
	{
		for(auto *p : git->second)
			m_BlockGroupId.erase(p);
		m_GroupData.erase(git);
	}
}

std::set<CBuilderBlock*> CGameControllerBuilder::FindConnectedGroup(CBuilderBlock* pStartBlock)  
{  
    std::set<CBuilderBlock*> Group;  
    std::queue<CBuilderBlock*> SearchQueue;  
      
    SearchQueue.push(pStartBlock);  
    Group.insert(pStartBlock);  
      
    while(!SearchQueue.empty())  
    {  
        CBuilderBlock* pCurrent = SearchQueue.front();  
        SearchQueue.pop();  
          
        AdjacentResult Adj = pCurrent->FindAdjacentBlocksFast();
        for(int i = 0; i < Adj.Count; i++)
        {
            CBuilderBlock* pNeighbor = Adj.Blocks[i];
            if(Group.find(pNeighbor) == Group.end() &&
               pNeighbor->IsPlaced() &&
               !pNeighbor->IsMarkedForDestroy())
            {
                Group.insert(pNeighbor);
                SearchQueue.push(pNeighbor);
            }
        }  
    }  
      
    return Group;  
}

void CGameControllerBuilder::ApplyGroupRenderState(const std::set<CBuilderBlock*>& Group)  
{  
    for(CBuilderBlock *pBlock : Group)
    {
        ClearBlockOutline(pBlock);
    }

    if(Group.size() == 1)  
    {  
        CBuilderBlock* pBlock = *Group.begin();  
        m_BlockRenderStates[pBlock] = CBuilderBlock::RENDER_INDIVIDUAL;  
        pBlock->SetStateIndividual();  
    }  
    else  
    {  
        // 转换为vector以使用现有的FindGroupLeader函数  
        std::vector<CBuilderBlock*> GroupVector(Group.begin(), Group.end());  
          
        std::vector<std::pair<vec2, vec2>> MergedOuterEdges;  
        FindAndMergeOuterEdges(GroupVector, MergedOuterEdges);  
          
        CBuilderBlock* pLeader = FindGroupLeader(GroupVector);  
        if(pLeader && !MergedOuterEdges.empty())  
        {  
            StoreBlockOutline(pLeader, MergedOuterEdges);
            m_BlockRenderStates[pLeader] = CBuilderBlock::RENDER_AS_LEADER;  
            pLeader->SetStateAsLeader(MergedOuterEdges);  
              
            for(CBuilderBlock* pMember : Group)  
            {  
                if(pMember != pLeader)  
                {  
                    m_BlockRenderStates[pMember] = CBuilderBlock::RENDER_AS_MEMBER;  
                    pMember->SetStateAsMember();  
                }  
            }  
        }  
    }  

}

void CGameControllerBuilder::Snap(int SnappingClient)  
{  
    // 复制父类的基本游戏信息创建逻辑  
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
    }  
  
    // 创建自定义的GameInfoEx，移除ALLOW_ZOOM标志  
    CNetObj_GameInfoEx *pGameInfoEx = Server()->SnapNewItem<CNetObj_GameInfoEx>(0);  
    if(pGameInfoEx)  
    {  
        pGameInfoEx->m_Flags =  
            GAMEINFOFLAG_TIMESCORE |  
            GAMEINFOFLAG_GAMETYPE_RACE |  
            GAMEINFOFLAG_GAMETYPE_DDRACE |  
            GAMEINFOFLAG_GAMETYPE_DDNET |  
            GAMEINFOFLAG_UNLIMITED_AMMO |  
            GAMEINFOFLAG_RACE_RECORD_MESSAGE |  
            GAMEINFOFLAG_ALLOW_EYE_WHEEL |  
            GAMEINFOFLAG_ALLOW_HOOK_COLL |  
            // 注意：这里移除了 GAMEINFOFLAG_ALLOW_ZOOM  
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
  
    // 调用其他必要的快照函数  
    GameServer()->SnapSwitchers(SnappingClient);  
	// 角度/速度选择阶段渲染预览箭头
	int SnapStage = m_aPlayerSelectionStage[SnappingClient];
	if(SnapStage == SELECTSTAGE_ANGLE || SnapStage == SELECTSTAGE_SPEED || SnapStage == SELECTSTAGE_THRUSTER_DIRECTION)
	{
		// 分配激光ID
		for(int k = 0; k < 3; k++)
			if(m_aPlayerStageLaserIds[SnappingClient][k] < 0)
				m_aPlayerStageLaserIds[SnappingClient][k] = Server()->SnapNewId();

		// 箭头居中于角色上方，避免被角色遮挡
		vec2 Center = m_aPlayerLockedPosition[SnappingClient] + vec2(0, -48);
		float ArrowAngle = m_aPlayerPendingAngle[SnappingClient];
		vec2 Dir = SnapStage == SELECTSTAGE_THRUSTER_DIRECTION ? m_aPlayerPendingThrusterDirection[SnappingClient] : direction(ArrowAngle);
		vec2 Perp = vec2(-Dir.y, Dir.x);

		// 角度预览箭头(同比例放大，避开角色)
		vec2 Vertex = Center + Dir * 24.0f;
		vec2 LeftWing = Center + Perp * 19.0f;
		vec2 RightWing = Center - Perp * 19.0f;
		vec2 Back = Center - Dir * 30.0f;

		int Ver = GameServer()->GetClientVersion(SnappingClient);
		bool Sixup = Server()->IsSixup(SnappingClient);
		CSnapContext Ctx(Ver, Sixup, SnappingClient);

		int Color = SnapStage == SELECTSTAGE_THRUSTER_DIRECTION ? 0xFFCC66 : (SnapStage == SELECTSTAGE_ANGLE) ? 0xFFFF00 : 0xFF8800;
		GameServer()->SnapLaserObject(Ctx, m_aPlayerStageLaserIds[SnappingClient][0],
			Vertex, LeftWing, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_aPlayerStageLaserIds[SnappingClient][1],
			Vertex, RightWing, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
		GameServer()->SnapLaserObject(Ctx, m_aPlayerStageLaserIds[SnappingClient][2],
			Vertex, Back, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	}
	else
	{
		// 释放角度预览激光ID
		for(int k = 0; k < 3; k++)
		{
			if(m_aPlayerStageLaserIds[SnappingClient][k] >= 0)
			{
				Server()->SnapFreeId(m_aPlayerStageLaserIds[SnappingClient][k]);
				m_aPlayerStageLaserIds[SnappingClient][k] = -1;
			}
		}
	}
}

void CGameControllerBuilder::CreateDoorForBlock(CBuilderBlock* pBlock)  
{  
    if(!pBlock || !pBlock->HasCollision())  
        return;  
          
    // 检查是否已经存在门实体  
    if(m_BlockDoorMap.find(pBlock) != m_BlockDoorMap.end())  
        return;  
          
    // 创建门实体  
    CDoor* pDoor = new CDoor(&GameServer()->m_World, pBlock->GetPos(), 0.0f, 2, 0, pBlock->GetBlockType() == 2);
      
    // 建立双向关联  
    m_BlockDoorMap[pBlock] = pDoor;  
    pDoor->m_pOwner = pBlock;  
      
    dbg_msg("builder", "Created door entity for block at %f,%f", pBlock->GetPos().x, pBlock->GetPos().y);  
}  
  
void CGameControllerBuilder::RemoveDoorForBlock(CBuilderBlock* pBlock)  
{  
    if(!pBlock)  
        return;  
          
    auto it = m_BlockDoorMap.find(pBlock);  
    if(it != m_BlockDoorMap.end())  
    {  
        CDoor* pDoor = it->second;  
        if(pDoor)  
        {  
            // 清理门实体设置的碰撞数据  
            for(int i = 0; i < pDoor->m_Length - 1; i++)  
            {  
                vec2 CurrentPos = pBlock->GetPos() + pDoor->m_Direction * i;  
                GameServer()->Collision()->SetDoorCollisionAt(CurrentPos.x, CurrentPos.y, TILE_AIR, 0, 0);  
            }  
              
            // 清空拥有者引用  
            pDoor->m_pOwner = nullptr;  
            // 标记为销毁  
            pDoor->Reset();  
              
            dbg_msg("builder", "Removed door entity and collision for block at %f,%f", pBlock->GetPos().x, pBlock->GetPos().y);  
        }  
          
        // 从映射中移除  
        m_BlockDoorMap.erase(it);  
    }  
}
  
CDoor* CGameControllerBuilder::GetDoorForBlock(CBuilderBlock* pBlock)  
{  
    if(!pBlock)  
        return nullptr;  
          
    auto it = m_BlockDoorMap.find(pBlock);  
    return (it != m_BlockDoorMap.end()) ? it->second : nullptr;  
}  
  

void CGameControllerBuilder::ClearPlayerBlocks(int ClientId)
{
	std::vector<CBuilderBlock*> vpBlocks;
	for(auto& Pair : m_BlockGrid)
	{
		CBuilderBlock* pBlock = Pair.second;
		if(pBlock && pBlock->GetOwnerId() == ClientId && pBlock->IsPlaced())
			vpBlocks.push_back(pBlock);
	}
	for(CBuilderBlock* pBlock : vpBlocks)
	{
		RemoveDoorForBlock(pBlock);
		ClearBlockOutline(pBlock);
		pBlock->Reset();
	}
	if(!vpBlocks.empty())
	{
		SetBlockGroupsDirty();
		dbg_msg("builder", "Cleared %zu blocks from player %d", vpBlocks.size(), ClientId);
	}
}

bool CGameControllerBuilder::IsBlockVisibleTo(int BlockOwnerId, int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT || BlockOwnerId == SERVER_DEMO_CLIENT || BlockOwnerId == SnappingClient)
		return true;
	int OwnerTeam = Teams().m_Core.Team(BlockOwnerId);
	int SnapTeam = Teams().m_Core.Team(SnappingClient);
	if(SnapTeam == TEAM_SUPER)
		return true;
	return OwnerTeam == SnapTeam;
}

void CGameControllerBuilder::ForceDisableBuildTools(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	m_aPlayerInBuildMode[ClientId] = false;
	m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerBroadcastTick[ClientId] = Server()->Tick();
	LeaveDrivingSeat(ClientId);
	ClearPlayerPreviewEntities(ClientId);
}

bool CGameControllerBuilder::ShouldSkipEntityClipForBlockSnap(CBuilderBlock *pBlock, int SnappingClient)
{
	if(!pBlock)
		return false;
	return m_BlockOutlines.find(pBlock) != m_BlockOutlines.end() &&
		!IsOutlineBoundsClipped(pBlock, SnappingClient);
}

bool CGameControllerBuilder::GetBlockRenderForSnap(CBuilderBlock *pBlock, int SnappingClient, std::vector<std::pair<vec2, vec2>> &OutEdges, bool &OutDrawIndividual)
{
	OutEdges.clear();
	OutDrawIndividual = false;

	auto it = m_BlockOutlines.find(pBlock);
	if(it == m_BlockOutlines.end() || it->second.empty())
		return false;

	if(IsOutlineBoundsClipped(pBlock, SnappingClient))
		return true;

	OutEdges.reserve(it->second.size() < 64 ? it->second.size() : 64);
	for(const auto &Edge : it->second)
	{
		if(!NetworkClippedLine(GameServer(), SnappingClient, Edge.first, Edge.second))
			OutEdges.push_back(Edge);
	}
	return true;
}

void CGameControllerBuilder::CleanupOrphanedDoors()  
{  
    // 遍历所有门实体，查找孤立的门  
    for(CDoor *pDoor = (CDoor *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_LASER);   
        pDoor; pDoor = (CDoor *)pDoor->TypeNext())  
    {  
        if(!pDoor->m_pOwner)  
        {  
            pDoor->Reset();  
            dbg_msg("builder", "Cleaned up orphaned door entity");  
        }  
    }
}

// === 网格空间索引方法 (Phase 1) ===

void CGameControllerBuilder::RegisterBlock(CBuilderBlock* pBlock)
{
	if(!pBlock) return;
	uint64_t Key = PosToGridKey(pBlock->GetPos());
	m_BlockGrid[Key] = pBlock;
}

void CGameControllerBuilder::UnregisterBlock(CBuilderBlock* pBlock)
{
	if(!pBlock) return;
	uint64_t Key = PosToGridKey(pBlock->GetPos());
	auto it = m_BlockGrid.find(Key);
	if(it != m_BlockGrid.end() && it->second == pBlock)
		m_BlockGrid.erase(it);
}

CBuilderBlock* CGameControllerBuilder::GetBlockAtGrid(int gx, int gy)
{
	auto it = m_BlockGrid.find(GridKey(gx, gy));
	if(it != m_BlockGrid.end())
		return it->second;
	return nullptr;
}

CBuilderBlock* CGameControllerBuilder::GetBlockAtPos(vec2 Pos)
{
	return GetBlockAtGrid((int)Pos.x / 32, (int)Pos.y / 32);
}

bool CGameControllerBuilder::IsBlockValid(CBuilderBlock* pBlock)
{
	if(!pBlock) return false;
	uint64_t Key = PosToGridKey(pBlock->GetPos());
	auto it = m_BlockGrid.find(Key);
	return it != m_BlockGrid.end() && it->second == pBlock;
}

void CGameControllerBuilder::RegisterFlowingFreeze(CFlowingFreeze *pFreeze)
{
	if(!pFreeze)
		return;
	m_FlowingFreezeGrid[PosToGridKey(pFreeze->GetPos())] = pFreeze;
}

void CGameControllerBuilder::UnregisterFlowingFreeze(CFlowingFreeze *pFreeze)
{
	if(!pFreeze)
		return;
	const uint64_t Key = PosToGridKey(pFreeze->GetPos());
	auto it = m_FlowingFreezeGrid.find(Key);
	if(it != m_FlowingFreezeGrid.end() && it->second == pFreeze)
		m_FlowingFreezeGrid.erase(it);
}

CFlowingFreeze *CGameControllerBuilder::GetFlowingFreezeAtGrid(int gx, int gy)
{
	auto it = m_FlowingFreezeGrid.find(GridKey(gx, gy));
	if(it != m_FlowingFreezeGrid.end())
		return it->second;
	return nullptr;
}

bool CGameControllerBuilder::CanFlowingFreezeOccupyGrid(int gx, int gy)
{
	const vec2 Pos(gx * 32.0f + 16.0f, gy * 32.0f + 16.0f);
	if(gx < -200 || gx > GameServer()->Collision()->GetWidth() + 200 ||
		gy < -200 || gy > GameServer()->Collision()->GetHeight() + 200)
		return false;
	if(GetFlowingFreezeAtGrid(gx, gy))
		return false;
	if(GetBlockAtGrid(gx, gy))
		return false;
	if(GameServer()->Collision()->TestBox(Pos, vec2(28.0f, 28.0f)))
		return false;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(pBlock && pBlock->BlocksFlowAtGrid(gx, gy))
			return false;
	}
	return true;
}

bool CGameControllerBuilder::SpawnFlowingFreeze(int OwnerId, int gx, int gy, int Level, vec2 FlowDir)
{
	if(!CanFlowingFreezeOccupyGrid(gx, gy))
		return false;

	CFlowingFreeze *pFreeze = new CFlowingFreeze(&GameServer()->m_World, vec2(gx * 32.0f + 16.0f, gy * 32.0f + 16.0f), OwnerId, Level, FlowDir);
	RegisterFlowingFreeze(pFreeze);
	return true;
}

void CGameControllerBuilder::ClearPlayerFlowingFreeze(int ClientId)
{
	std::vector<CFlowingFreeze *> vpFreeze;
	for(auto &Pair : m_FlowingFreezeGrid)
	{
		CFlowingFreeze *pFreeze = Pair.second;
		if(pFreeze && pFreeze->GetOwnerId() == ClientId)
			vpFreeze.push_back(pFreeze);
	}
	for(CFlowingFreeze *pFreeze : vpFreeze)
		pFreeze->Reset();
}
