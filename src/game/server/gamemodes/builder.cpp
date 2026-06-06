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
#include "../entities/builder_hinge.h"
#include "../entities/builder_rope.h"
#include "../entities/builder_seat.h"
#include "../entities/builder_signal.h"
#include "../entities/builder_slider.h"
#include "../entities/builder_thruster.h"
#include "../entities/builder_wire.h"
#include "../entities/builder_wheel.h"
#include "../entities/builder_winch.h"
#include "../entities/demolish_preview.h"
#include "../entities/flowing_freeze.h"
#include "../entities/laser_tool_selector.h"
#include "../entities/physical_tool_selector.h"
#include "../entities/signal_tool_selector.h"
#include "../entities/tool_category_selector.h"
#include "../entities/physical_block.h"
#include "../entities/rope_style_selector.h"
#include <game/mapitems.h>
#include "../entities/block_selector.h"
#include <engine/shared/protocolglue.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <queue> 
#include <cmath>
  
#define GAME_TYPE_NAME "Builder"  
#define TEST_TYPE_NAME "TestBuilder"  

static constexpr int BLOCK_SELECTOR_BLUEPRINT = 4;
static constexpr int BLUEPRINT_MAX_WIDTH_CELLS = 40;
static constexpr int BLUEPRINT_MAX_HEIGHT_CELLS = 30;
static constexpr const char *BLUEPRINT_DIR = "builder_blueprints";

struct SBlueprintBlock
{
	int m_Dx = 0;
	int m_Dy = 0;
	int m_Type = 0;
	float m_Angle = 0.0f;
	int m_Force = 0;
};

struct SBlueprintRope
{
	float m_Ax = 0.0f;
	float m_Ay = 0.0f;
	float m_Bx = 0.0f;
	float m_By = 0.0f;
	float m_Scale = 1.0f;
	int m_Mode = ROPETOOLMODE_ROPE;
	float m_Stiffness = 0.25f;
};

enum EBlueprintSuiteType
{
	BLUEPRINT_SUITE_WINCH = 0,
	BLUEPRINT_SUITE_SEAT = 1,
	BLUEPRINT_SUITE_THRUSTER = 2,
	BLUEPRINT_SUITE_WHEEL = 3,
	BLUEPRINT_SUITE_HINGE = 4,
	BLUEPRINT_SUITE_SIGNAL = 5,
	BLUEPRINT_SUITE_SLIDER = 6,
};

struct SBlueprintSuite
{
	int m_Id = 0;
	int m_Type = 0;
	int m_Dx = 0;
	int m_Dy = 0;
	float m_DirX = -1.0f;
	float m_DirY = 0.0f;
	float m_Value = 0.0f;
	int m_Extra = 0;
};

enum EBlueprintAnchorKind
{
	BLUEPRINT_ANCHOR_NONE = 0,
	BLUEPRINT_ANCHOR_SUITE = 1,
	BLUEPRINT_ANCHOR_BLOCK = 2,
	BLUEPRINT_ANCHOR_GROUND = 3,
};

struct SBlueprintAnchor
{
	int m_Kind = BLUEPRINT_ANCHOR_NONE;
	int m_Id = -1;
	int m_Dx = 0;
	int m_Dy = 0;
	float m_OffX = 0.0f;
	float m_OffY = 0.0f;
};

struct SBlueprintWire
{
	int m_Type = BUILDERWIRE_CONTROL;
	SBlueprintAnchor m_A;
	SBlueprintAnchor m_B;
};

struct SBlueprintData
{
	std::string m_Name;
	int m_Score = 0;
	int m_Width = 0;
	int m_Height = 0;
	std::vector<SBlueprintBlock> m_vBlocks;
	std::vector<SBlueprintRope> m_vRopes;
	std::vector<SBlueprintSuite> m_vSuites;
	std::vector<SBlueprintWire> m_vWires;
	std::unordered_map<std::string, int> m_Votes;
};

static std::string TrimCopy(const std::string &Text)
{
	const size_t Start = Text.find_first_not_of(" \t\r\n");
	if(Start == std::string::npos)
		return "";
	const size_t End = Text.find_last_not_of(" \t\r\n");
	return Text.substr(Start, End - Start + 1);
}

static int CountUtf8Chars(const std::string &Text)
{
	int Count = 0;
	for(unsigned char c : Text)
	{
		if((c & 0xC0) != 0x80)
			Count++;
	}
	return Count;
}

static int Utf8DisplayWidth(const std::string &Text)
{
	int Width = 0;
	for(size_t i = 0; i < Text.size();)
	{
		const unsigned char c = (unsigned char)Text[i];
		if(c < 0x80)
		{
			Width += 1;
			i++;
		}
		else
		{
			Width += 2;
			i++;
			while(i < Text.size() && (((unsigned char)Text[i] & 0xC0) == 0x80))
				i++;
		}
	}
	return Width;
}

static bool BlueprintNameOk(const std::string &Name)
{
	if(Name.empty() || CountUtf8Chars(Name) > 7)
		return false;
	for(unsigned char c : Name)
	{
		if(c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
			return false;
	}
	return true;
}

static std::string BlueprintFileStem(const std::string &Name)
{
	static const char aHex[] = "0123456789ABCDEF";
	std::string Out;
	for(unsigned char c : Name)
	{
		if(std::isalnum(c) || c == '_' || c == '-')
			Out.push_back((char)c);
		else
		{
			Out.push_back('_');
			Out.push_back(aHex[(c >> 4) & 15]);
			Out.push_back(aHex[c & 15]);
		}
	}
	return Out.empty() ? "bp" : Out;
}

static std::filesystem::path BlueprintPathForName(const std::string &Name)
{
	return std::filesystem::path(BLUEPRINT_DIR) / (BlueprintFileStem(Name) + ".bp");
}

static bool ReadBlueprintAnchor(std::istringstream &In, SBlueprintAnchor &Anchor)
{
	return (In >> Anchor.m_Kind >> Anchor.m_Id >> Anchor.m_Dx >> Anchor.m_Dy >> Anchor.m_OffX >> Anchor.m_OffY) ? true : false;
}

static void WriteBlueprintAnchor(std::ostream &Out, const SBlueprintAnchor &Anchor)
{
	Out << Anchor.m_Kind << " " << Anchor.m_Id << " " << Anchor.m_Dx << " " << Anchor.m_Dy << " " << Anchor.m_OffX << " " << Anchor.m_OffY;
}

static bool LoadBlueprintFile(const std::filesystem::path &Path, SBlueprintData *pOut)
{
	if(!pOut)
		return false;
	std::ifstream File(Path);
	if(!File)
		return false;
	SBlueprintData Data;
	std::string Line;
	if(!std::getline(File, Line) || TrimCopy(Line) != "BP1")
		return false;
	while(std::getline(File, Line))
	{
		if(Line.rfind("name ", 0) == 0)
			Data.m_Name = Line.substr(5);
		else if(Line.rfind("score ", 0) == 0)
			Data.m_Score = std::atoi(Line.c_str() + 6);
		else if(Line.rfind("size ", 0) == 0)
		{
			std::istringstream In(Line.substr(5));
			In >> Data.m_Width >> Data.m_Height;
		}
		else if(Line.rfind("block ", 0) == 0)
		{
			SBlueprintBlock Block;
			std::istringstream In(Line.substr(6));
			if(In >> Block.m_Dx >> Block.m_Dy >> Block.m_Type >> Block.m_Angle >> Block.m_Force)
				Data.m_vBlocks.push_back(Block);
		}
		else if(Line.rfind("rope ", 0) == 0)
		{
			SBlueprintRope Rope;
			std::istringstream In(Line.substr(5));
			if(In >> Rope.m_Ax >> Rope.m_Ay >> Rope.m_Bx >> Rope.m_By >> Rope.m_Scale)
			{
				if(!(In >> Rope.m_Mode))
					Rope.m_Mode = ROPETOOLMODE_ROPE;
				if(!(In >> Rope.m_Stiffness))
					Rope.m_Stiffness = 0.25f;
				Data.m_vRopes.push_back(Rope);
			}
		}
		else if(Line.rfind("suite ", 0) == 0)
		{
			SBlueprintSuite Suite;
			std::istringstream In(Line.substr(6));
			if(In >> Suite.m_Id >> Suite.m_Type >> Suite.m_Dx >> Suite.m_Dy >> Suite.m_DirX >> Suite.m_DirY >> Suite.m_Value >> Suite.m_Extra)
				Data.m_vSuites.push_back(Suite);
		}
		else if(Line.rfind("wire ", 0) == 0)
		{
			SBlueprintWire Wire;
			std::istringstream In(Line.substr(5));
			if((In >> Wire.m_Type) && ReadBlueprintAnchor(In, Wire.m_A) && ReadBlueprintAnchor(In, Wire.m_B))
				Data.m_vWires.push_back(Wire);
		}
		else if(Line.rfind("vote ", 0) == 0)
		{
			std::string Voter;
			int Vote = 0;
			std::istringstream In(Line.substr(5));
			if(In >> Voter >> Vote && (Vote == -1 || Vote == 1))
				Data.m_Votes[Voter] = Vote;
		}
	}
	if(Data.m_Name.empty() || Data.m_Width <= 0 || Data.m_Height <= 0)
		return false;
	*pOut = Data;
	return true;
}

static bool WriteBlueprintFile(const std::filesystem::path &Path, const SBlueprintData &Data)
{
	std::filesystem::create_directories(Path.parent_path());
	std::ofstream File(Path, std::ios::trunc);
	if(!File)
		return false;
	File << "BP1\n";
	File << "name " << Data.m_Name << "\n";
	File << "score " << Data.m_Score << "\n";
	File << "size " << Data.m_Width << " " << Data.m_Height << "\n";
	for(const SBlueprintBlock &Block : Data.m_vBlocks)
		File << "block " << Block.m_Dx << " " << Block.m_Dy << " " << Block.m_Type << " " << Block.m_Angle << " " << Block.m_Force << "\n";
	for(const SBlueprintRope &Rope : Data.m_vRopes)
		File << "rope " << Rope.m_Ax << " " << Rope.m_Ay << " " << Rope.m_Bx << " " << Rope.m_By << " " << Rope.m_Scale << " " << Rope.m_Mode << " " << Rope.m_Stiffness << "\n";
	for(const SBlueprintSuite &Suite : Data.m_vSuites)
		File << "suite " << Suite.m_Id << " " << Suite.m_Type << " " << Suite.m_Dx << " " << Suite.m_Dy << " " << Suite.m_DirX << " " << Suite.m_DirY << " " << Suite.m_Value << " " << Suite.m_Extra << "\n";
	for(const SBlueprintWire &Wire : Data.m_vWires)
	{
		File << "wire " << Wire.m_Type << " ";
		WriteBlueprintAnchor(File, Wire.m_A);
		File << " ";
		WriteBlueprintAnchor(File, Wire.m_B);
		File << "\n";
	}
	for(const auto &Vote : Data.m_Votes)
		File << "vote " << Vote.first << " " << Vote.second << "\n";
	return true;
}

static bool IsBlueprintPointInside(vec2 Pos, vec2 MinPos, vec2 MaxPos)
{
	return Pos.x >= MinPos.x && Pos.x <= MaxPos.x && Pos.y >= MinPos.y && Pos.y <= MaxPos.y;
}

static int BlueprintCellOffset(float Value, float Base)
{
	return (int)((Value - Base) / 32.0f + 0.5f);
}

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

static vec2 ClosestSliderAxis(vec2 Target)
{
	if(length_squared(Target) <= 0.0001f)
		return vec2(1.0f, 0.0f);
	return absolute(Target.y) > absolute(Target.x) ? vec2(0.0f, 1.0f) : vec2(1.0f, 0.0f);
}

static const char *SliderAxisName(vec2 Axis)
{
	return absolute(Axis.y) > absolute(Axis.x) ? "上下" : "左右";
}

static bool BuilderFiniteVec(vec2 Value)
{
	return std::isfinite(Value.x) && std::isfinite(Value.y);
}

static float DistancePointSegment(vec2 Point, vec2 From, vec2 To, vec2 *pClosest = nullptr)
{
	const vec2 Delta = To - From;
	const float LenSq = length_squared(Delta);
	float t = 0.0f;
	if(LenSq > 0.0001f)
		t = std::clamp(dot(Point - From, Delta) / LenSq, 0.0f, 1.0f);
	const vec2 Closest = From + Delta * t;
	if(pClosest)
		*pClosest = Closest;
	return distance(Point, Closest);
}

static CBuilderRope *FirstUsableRopeInGroup(const std::vector<CBuilderWinch *> &vGroup)
{
	for(CBuilderWinch *pWinch : vGroup)
	{
		if(pWinch && !pWinch->IsMarkedForDestroy() && pWinch->GetRope())
			return pWinch->GetRope();
	}
	return nullptr;
}

static float GetWinchGroupRestScale(const std::vector<CBuilderWinch *> &vGroup)
{
	CBuilderRope *pRope = FirstUsableRopeInGroup(vGroup);
	return pRope ? pRope->GetRestScale() : 1.0f;
}

static void SetWinchGroupRestScale(const std::vector<CBuilderWinch *> &vGroup, float Scale)
{
	for(CBuilderWinch *pWinch : vGroup)
	{
		CBuilderRope *pRope = pWinch && !pWinch->IsMarkedForDestroy() ? pWinch->GetRope() : nullptr;
		if(pRope)
			pRope->SetRestScale(Scale);
	}
}

static bool WinchGroupHasSpring(const std::vector<CBuilderWinch *> &vGroup)
{
	for(CBuilderWinch *pWinch : vGroup)
	{
		CBuilderRope *pRope = pWinch && !pWinch->IsMarkedForDestroy() ? pWinch->GetRope() : nullptr;
		if(pRope && pRope->IsSpring())
			return true;
	}
	return false;
}

static float GetWinchGroupSpringStiffness(const std::vector<CBuilderWinch *> &vGroup)
{
	for(CBuilderWinch *pWinch : vGroup)
	{
		CBuilderRope *pRope = pWinch && !pWinch->IsMarkedForDestroy() ? pWinch->GetRope() : nullptr;
		if(pRope && pRope->IsSpring())
			return pRope->GetSpringStiffness();
	}
	return 0.25f;
}

static void SetWinchGroupSpringStiffness(const std::vector<CBuilderWinch *> &vGroup, float Stiffness)
{
	for(CBuilderWinch *pWinch : vGroup)
	{
		CBuilderRope *pRope = pWinch && !pWinch->IsMarkedForDestroy() ? pWinch->GetRope() : nullptr;
		if(pRope && pRope->IsSpring())
			pRope->SetSpringStiffness(Stiffness);
	}
}

static float GetThrusterGroupForceScale(const std::vector<CBuilderThruster *> &vGroup)
{
	for(CBuilderThruster *pThruster : vGroup)
	{
		if(pThruster && !pThruster->IsMarkedForDestroy())
			return pThruster->GetForceScale();
	}
	return 1.0f;
}

static void SetThrusterGroupForceScale(const std::vector<CBuilderThruster *> &vGroup, float Scale)
{
	for(CBuilderThruster *pThruster : vGroup)
	{
		if(pThruster && !pThruster->IsMarkedForDestroy())
			pThruster->SetForceScale(Scale);
	}
}

static bool GetWinchGroupCenter(const std::vector<CBuilderWinch *> &vGroup, vec2 *pOutPos)
{
	vec2 Sum = vec2(0.0f, 0.0f);
	int Count = 0;
	for(CBuilderWinch *pWinch : vGroup)
	{
		if(!pWinch || pWinch->IsMarkedForDestroy())
			continue;
		Sum += pWinch->GetAttachPos();
		Count++;
	}
	if(Count <= 0)
		return false;
	*pOutPos = Sum / (float)Count;
	return true;
}

static bool GetThrusterGroupCenter(const std::vector<CBuilderThruster *> &vGroup, vec2 *pOutPos)
{
	vec2 Sum = vec2(0.0f, 0.0f);
	int Count = 0;
	for(CBuilderThruster *pThruster : vGroup)
	{
		if(!pThruster || pThruster->IsMarkedForDestroy())
			continue;
		Sum += pThruster->GetAttachPos();
		Count++;
	}
	if(Count <= 0)
		return false;
	*pOutPos = Sum / (float)Count;
	return true;
}

template<typename T>
static bool GroupContains(const std::vector<T *> &vGroup, T *pNeedle)
{
	return std::find(vGroup.begin(), vGroup.end(), pNeedle) != vGroup.end();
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

static void ConSpecBuild(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	pController->ToggleSpectatorBuildMode(ClientId);
}

static void ConSpecPlace(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	pController->PlaceSpectatorBuildBlock(ClientId, true);
}

static void ConSpecPaint(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	const bool Enabled = pController->ToggleSpectatorBuildPaintMode(ClientId);
	pGameServer->SendChatTarget(ClientId, Enabled ? "旁观建造刷子已开启" : "旁观建造刷子已关闭");
}

static void ConSpecDebug(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	const bool Enabled = pController->ToggleSpectatorBuildDebug(ClientId);
	pGameServer->SendChatTarget(ClientId, Enabled ? "旁观建造调试已开启" : "旁观建造调试已关闭");
}

static void ConBlueprint(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pGameServer = (CGameContext *)pUserData;
	const int ClientId = pResult->m_ClientId;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CGameControllerBuilder *pController = (CGameControllerBuilder *)pGameServer->m_pController;
	if(!pController)
		return;
	pController->HandleBlueprintCommand(ClientId, pResult->NumArguments() > 0 ? pResult->GetString(0) : "");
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
    m_HingeBaseBlockGrid.clear();
    m_HingeOverlayBlockGrid.clear();
    m_HingeGrid.clear();
    m_FlowingFreezeGrid.clear();

      
    // 初始化玩家状态数组  
    for(int i = 0; i < MAX_CLIENTS; i++)  
    {  
        m_aPlayerLastWeapon[i] = WEAPON_GUN;  
		m_aPlayerBuildToolsEnabled[i] = true;
		m_aPlayerInBuildMode[i] = false;  
		m_aPlayerInSpectatorBuildMode[i] = false;
		m_aPlayerSpectatorBuildDebug[i] = false;
		m_aPlayerSpectatorBuildPaintMode[i] = false;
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
		m_aPlayerRopeStyle[i] = ROPETOOLMODE_ROPE;
		m_apPlayerOperatingWinch[i] = nullptr;
		m_aPlayerWinchAdjustMode[i] = WINCH_ADJUST_LENGTH;
		m_aPlayerGrenadeToolCategory[i] = GRENADETOOL_PHYSICAL;
		m_aPlayerLaserTool[i] = LASERTOOL_ACTIVATE;
		m_apPlayerMovingPhysicalBlock[i] = nullptr;
		m_aPlayerMovingBlockOffset[i] = vec2(0.0f, 0.0f);
		m_aPlayerMovingBlockStartPos[i] = vec2(0.0f, 0.0f);
		m_aPlayerMovingBlockAngle[i] = 0.0f;
		m_aPlayerMovingBlockStartAngle[i] = 0.0f;
		m_aPlayerMoveMarkerId[i] = Server()->SnapNewId();
		m_aPlayerPhysicalTool[i] = PHYSICALTOOL_WINCH;
		m_aPlayerSignalTool[i] = SIGNALTOOL_PRESSURE;
		m_apPlayerDrivingSeat[i] = nullptr;
		m_apPlayerOperatingThruster[i] = nullptr;
		m_aPlayerDrivingSeatMode[i] = DRIVINGSEAT_NONE;
		m_aPlayerDrivingSeatSelectedIndex[i] = 0;
		m_aPlayerDrivingSeatMarkerId[i] = Server()->SnapNewId();
		m_aPlayerPrevHookInput[i] = 0;
		m_aPlayerPrevSpecBuildPlaceInput[i] = 0;
		m_aPlayerLastSpecBuildPaintTick[i] = 0;
		m_aPlayerPrevJumpInput[i] = 0;
		m_aPlayerThrusterDirection[i] = vec2(-1.0f, 0.0f);
		m_aPlayerPendingThrusterDirection[i] = vec2(-1.0f, 0.0f);
		m_aPlayerSliderAxis[i] = vec2(1.0f, 0.0f);
		m_aPlayerPendingSliderAxis[i] = vec2(1.0f, 0.0f);
		m_aPlayerBlueprintHasFirstCorner[i] = false;
		m_aPlayerBlueprintCornerA[i] = vec2(0.0f, 0.0f);
		m_aPlayerBlueprintCornerB[i] = vec2(0.0f, 0.0f);
		m_aPlayerBlueprintPlaceSize[i] = vec2(0.0f, 0.0f);
		m_aPlayerBlueprintPrevFire[i] = 0;
		m_aPlayerBlueprintPrevHook[i] = 0;
		m_aPlayerBlueprintPlaceName[i].clear();
		for(int j = 0; j < 3; j++) m_aPlayerStageLaserIds[i][j] = -1;
		for(int j = 0; j < 8; j++) m_aPlayerBlueprintLaserIds[i][j] = -1;

    }  

      
    // 调试输出  
    dbg_msg("builder", "Builder game mode initialized");

	// 注册/remain命令
	GameServer()->Console()->Register("remain", "", CFGFLAG_CHAT, ConRemain, GameServer(), "Keep your blocks after disconnect");  
	GameServer()->Console()->Register("physdebug", "", CFGFLAG_CHAT, ConPhysDebug, GameServer(), "Toggle physical block debug rendering");  
	GameServer()->Console()->Register("specbuild", "", CFGFLAG_CHAT, ConSpecBuild, GameServer(), "Toggle spectator builder placement mode");
	GameServer()->Console()->Register("sbuild", "", CFGFLAG_CHAT, ConSpecBuild, GameServer(), "Toggle spectator builder placement mode");
	GameServer()->Console()->Register("specplace", "", CFGFLAG_CHAT, ConSpecPlace, GameServer(), "Place the current spectator builder preview");
	GameServer()->Console()->Register("sbplace", "", CFGFLAG_CHAT, ConSpecPlace, GameServer(), "Place the current spectator builder preview");
	GameServer()->Console()->Register("specpaint", "", CFGFLAG_CHAT, ConSpecPaint, GameServer(), "Toggle continuous spectator builder placement");
	GameServer()->Console()->Register("sbpaint", "", CFGFLAG_CHAT, ConSpecPaint, GameServer(), "Toggle continuous spectator builder placement");
	GameServer()->Console()->Register("specdebug", "", CFGFLAG_CHAT, ConSpecDebug, GameServer(), "Toggle spectator builder input debug");
	GameServer()->Console()->Register("bp", "?r[args]", CFGFLAG_CHAT, ConBlueprint, GameServer(), "Builder blueprint commands");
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
    m_HingeBaseBlockGrid.clear();
    m_HingeOverlayBlockGrid.clear();
    m_HingeGrid.clear();
    m_FlowingFreezeGrid.clear();
    m_SeatWinchConnections.clear();
    m_WinchSeatConnection.clear();
    m_SeatThrusterConnections.clear();
    m_ThrusterSeatConnection.clear();
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(m_aPlayerDrivingSeatMarkerId[i] >= 0)
			Server()->SnapFreeId(m_aPlayerDrivingSeatMarkerId[i]);
		m_aPlayerDrivingSeatMarkerId[i] = -1;
		if(m_aPlayerMoveMarkerId[i] >= 0)
			Server()->SnapFreeId(m_aPlayerMoveMarkerId[i]);
		m_aPlayerMoveMarkerId[i] = -1;
		for(int j = 0; j < 8; j++)
		{
			if(m_aPlayerBlueprintLaserIds[i][j] >= 0)
				Server()->SnapFreeId(m_aPlayerBlueprintLaserIds[i][j]);
			m_aPlayerBlueprintLaserIds[i][j] = -1;
		}
	}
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
        m_aPlayerInSpectatorBuildMode[ClientId] = false;
        m_aPlayerSpectatorBuildDebug[ClientId] = false;
        m_aPlayerSpectatorBuildPaintMode[ClientId] = false;
        m_aPlayerInBuildMode[ClientId] = m_aPlayerBuildToolsEnabled[ClientId];  
        m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
        m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
        m_aPlayerHasRopeAnchor[ClientId] = false;
        m_apPlayerOperatingWinch[ClientId] = nullptr;
        m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
        CancelMovingPhysicalBlock(ClientId, false);
        m_aPlayerPhysicalTool[ClientId] = PHYSICALTOOL_WINCH;
        m_apPlayerOperatingThruster[ClientId] = nullptr;
        LeaveDrivingSeat(ClientId, false);
        m_aPlayerPrevHookInput[ClientId] = 0;
        m_aPlayerPrevSpecBuildPlaceInput[ClientId] = 0;
        m_aPlayerLastSpecBuildPaintTick[ClientId] = 0;
        m_aPlayerPrevJumpInput[ClientId] = 0;
        m_aPlayerPendingThrusterDirection[ClientId] = m_aPlayerThrusterDirection[ClientId];
        m_aPlayerPendingSliderAxis[ClientId] = m_aPlayerSliderAxis[ClientId];
        m_aPlayerBlueprintHasFirstCorner[ClientId] = false;
        m_aPlayerBlueprintPrevFire[ClientId] = 0;
        m_aPlayerBlueprintPrevHook[ClientId] = 0;
        m_aPlayerBlueprintPlaceName[ClientId].clear();
        ClearPlayerPreviewEntities(ClientId);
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
    m_aPlayerBuildToolsEnabled[ClientId] = true;
    m_aPlayerInBuildMode[ClientId] = true;  
    m_aPlayerInSpectatorBuildMode[ClientId] = false;
    m_aPlayerSpectatorBuildDebug[ClientId] = false;
    m_aPlayerSpectatorBuildPaintMode[ClientId] = false;
    m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
    m_aPlayerSelectedBlockType[ClientId] = 0;
	m_aPlayerBlockCount[ClientId] = 0;
    m_aPlayerBroadcastTick[ClientId] = 0;  
    m_aPlayerSelectionExitTick[ClientId] = 0;
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
    m_aPlayerHasRopeAnchor[ClientId] = false;
    m_aPlayerRopeAnchor[ClientId] = SBuilderRopeAnchor();
    m_aPlayerRopeStyle[ClientId] = ROPETOOLMODE_ROPE;
    m_apPlayerOperatingWinch[ClientId] = nullptr;
    m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
    m_aPlayerGrenadeToolCategory[ClientId] = GRENADETOOL_PHYSICAL;
    m_aPlayerLaserTool[ClientId] = LASERTOOL_ACTIVATE;
    m_apPlayerMovingPhysicalBlock[ClientId] = nullptr;
    m_aPlayerMovingBlockOffset[ClientId] = vec2(0.0f, 0.0f);
    m_aPlayerMovingBlockStartPos[ClientId] = vec2(0.0f, 0.0f);
    m_aPlayerMovingBlockAngle[ClientId] = 0.0f;
    m_aPlayerMovingBlockStartAngle[ClientId] = 0.0f;
    m_aPlayerPhysicalTool[ClientId] = PHYSICALTOOL_WINCH;
    m_aPlayerSignalTool[ClientId] = SIGNALTOOL_PRESSURE;
    m_apPlayerDrivingSeat[ClientId] = nullptr;
    m_apPlayerOperatingThruster[ClientId] = nullptr;
    m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_NONE;
    m_aPlayerDrivingSeatSelectedIndex[ClientId] = 0;
    m_aPlayerPrevHookInput[ClientId] = 0;
    m_aPlayerPrevSpecBuildPlaceInput[ClientId] = 0;
    m_aPlayerLastSpecBuildPaintTick[ClientId] = 0;
    m_aPlayerPrevJumpInput[ClientId] = 0;
    m_aPlayerThrusterDirection[ClientId] = vec2(-1.0f, 0.0f);
    m_aPlayerPendingThrusterDirection[ClientId] = vec2(-1.0f, 0.0f);
    m_aPlayerSliderAxis[ClientId] = vec2(1.0f, 0.0f);
    m_aPlayerPendingSliderAxis[ClientId] = vec2(1.0f, 0.0f);
    m_aPlayerBlueprintHasFirstCorner[ClientId] = false;
    m_aPlayerBlueprintPrevFire[ClientId] = 0;
    m_aPlayerBlueprintPrevHook[ClientId] = 0;
    m_aPlayerBlueprintPlaceName[ClientId].clear();
      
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
    m_aPlayerBuildToolsEnabled[ClientId] = true;
    m_aPlayerInBuildMode[ClientId] = false;  
    m_aPlayerInSpectatorBuildMode[ClientId] = false;
    m_aPlayerSpectatorBuildDebug[ClientId] = false;
    m_aPlayerSpectatorBuildPaintMode[ClientId] = false;
    m_aPlayerInDemolishMode[ClientId] = false;
    m_aPlayerHasRopeAnchor[ClientId] = false;
    m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
    m_apPlayerOperatingWinch[ClientId] = nullptr;
    m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
    m_apPlayerOperatingThruster[ClientId] = nullptr;
    CancelMovingPhysicalBlock(ClientId, false);
    LeaveDrivingSeat(ClientId, false);
    m_aPlayerBroadcastTick[ClientId] = 0;
    m_aPlayerSelectionExitTick[ClientId] = 0;
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
    m_aPlayerPrevSpecBuildPlaceInput[ClientId] = 0;
    m_aPlayerLastSpecBuildPaintTick[ClientId] = 0;
    m_aPlayerBlueprintHasFirstCorner[ClientId] = false;
    m_aPlayerBlueprintPlaceName[ClientId].clear();

	// 玩家未使用/remain则自动清除其所放置的方块
	if(!m_aPlayerRemainBlocks[ClientId])
	{
		ClearPlayerBlocks(ClientId);
		ClearPlayerBuildEntities(ClientId);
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

	UpdateSignalNetwork();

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

        if(m_aPlayerInSpectatorBuildMode[i])
        {
            TickSpectatorBuildMode(i);
            continue;
        }
              
        CCharacter *pChr = pPlayer->GetCharacter();  
        if(!pChr)  
            continue;  
        if(!AreBuildToolsEnabled(i))
        {
			if(IsDrivingSeatActive(i))
				LeaveDrivingSeat(i);
			ForceDisableBuildTools(i);
			if(pChr->GetActiveWeapon() != m_aPlayerLastWeapon[i] ||
				Server()->Tick() - m_aPlayerBroadcastTick[i] >= Server()->TickSpeed() / 2)
			{
				GameServer()->SendBroadcast("", i);
				m_aPlayerBroadcastTick[i] = Server()->Tick();
			}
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
			const bool BlueprintStage = Stage == SELECTSTAGE_BLUEPRINT_SELECT || Stage == SELECTSTAGE_BLUEPRINT_READY || Stage == SELECTSTAGE_BLUEPRINT_PLACE;
			if(!BlueprintStage)
			{
				pChr->SetPosition(m_aPlayerLockedPosition[i]);
				pChr->SetVelocity(vec2(0, 0));
			}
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
				pChr->ReleaseHook();
				const int Hook = pChr->GetCore().m_Input.m_Hook & 1;
				if(pRope->IsSpring() && Hook && !m_aPlayerPrevHookInput[i])
				{
					m_aPlayerWinchAdjustMode[i] = m_aPlayerWinchAdjustMode[i] == WINCH_ADJUST_STIFFNESS ? WINCH_ADJUST_LENGTH : WINCH_ADJUST_STIFFNESS;
					SendImmediateBroadcast(i);
				}
				if(!pRope->IsSpring())
					m_aPlayerWinchAdjustMode[i] = WINCH_ADJUST_LENGTH;

				int NextWheel = (int)(unsigned char)pChr->GetCore().m_Input.m_NextWeapon;
				int PrevWheel = (int)(unsigned char)pChr->GetCore().m_Input.m_PrevWeapon;
				int NextPresses = (NextWheel - m_aPlayerPrevNextWeapon[i] + 256) % 256;
				int PrevPresses = (PrevWheel - m_aPlayerPrevPrevWeapon[i] + 256) % 256;
				if(m_aPlayerWinchAdjustMode[i] == WINCH_ADJUST_STIFFNESS && pRope->IsSpring())
				{
					float NewStiffness = pRope->GetSpringStiffness();
					if(NextPresses > 0 && NextPresses < 128)
						NewStiffness += NextPresses * 0.05f;
					if(PrevPresses > 0 && PrevPresses < 128)
						NewStiffness -= PrevPresses * 0.05f;
					NewStiffness = std::clamp(NewStiffness, 0.0f, 1.0f);
					if(NewStiffness != pRope->GetSpringStiffness())
					{
						pRope->SetSpringStiffness(NewStiffness);
						SendImmediateBroadcast(i);
					}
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
						SendImmediateBroadcast(i);
					}
				}
				m_aPlayerPrevNextWeapon[i] = NextWheel;
				m_aPlayerPrevPrevWeapon[i] = PrevWheel;
				m_aPlayerPrevHookInput[i] = Hook;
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
		else if(Stage == SELECTSTAGE_LASER_TOOL)
		{
			// Laser tool selectors handle hover/click themselves while this stage locks movement.
		}
		else if(Stage == SELECTSTAGE_THRUSTER_DIRECTION)
		{
			pChr->ReleaseHook();
			const int Hook = pChr->GetCore().m_Input.m_Hook & 1;
			if(Hook && !m_aPlayerPrevHookInput[i])
			{
				m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
				m_aPlayerSuppressPlacementUntilFireRelease[i] = true;
				ClearPlayerPreviewEntities(i);
				CreatePhysicalToolPreview(i);
				m_aPlayerPrevHookInput[i] = Hook;
				SendImmediateBroadcast(i);
				continue;
			}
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
			m_aPlayerPrevHookInput[i] = Hook;
		}
		else if(Stage == SELECTSTAGE_SLIDER_AXIS)
		{
			pChr->ReleaseHook();
			const int Hook = pChr->GetCore().m_Input.m_Hook & 1;
			if(Hook && !m_aPlayerPrevHookInput[i])
			{
				m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
				m_aPlayerSuppressPlacementUntilFireRelease[i] = true;
				ClearPlayerPreviewEntities(i);
				CreatePhysicalToolPreview(i);
				m_aPlayerPrevHookInput[i] = Hook;
				SendImmediateBroadcast(i);
				continue;
			}
			vec2 MouseTarget = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
			vec2 NewAxis = ClosestSliderAxis(MouseTarget);
			if(NewAxis != m_aPlayerPendingSliderAxis[i])
			{
				m_aPlayerPendingSliderAxis[i] = NewAxis;
				SendImmediateBroadcast(i);
			}
			if((pChr->GetCore().m_Input.m_Fire & 1) &&
				Server()->Tick() - m_aPlayerSelectionExitTick[i] > Server()->TickSpeed() / 3)
			{
				m_aPlayerSliderAxis[i] = m_aPlayerPendingSliderAxis[i];
				m_aPlayerSelectionStage[i] = SELECTSTAGE_NONE;
				m_aPlayerSuppressPlacementUntilFireRelease[i] = true;
				ClearPlayerPreviewEntities(i);
				CreatePhysicalToolPreview(i);
				SendImmediateBroadcast(i);
			}
			m_aPlayerPrevHookInput[i] = Hook;
		}
		else if(Stage == SELECTSTAGE_BLUEPRINT_SELECT || Stage == SELECTSTAGE_BLUEPRINT_READY || Stage == SELECTSTAGE_BLUEPRINT_PLACE)
		{
			TickBlueprintTool(i, pChr);
		}
        }
        else if(m_aPlayerSuppressPlacementUntilFireRelease[i] && !(pChr->GetCore().m_Input.m_Fire & 1))
        {
            m_aPlayerSuppressPlacementUntilFireRelease[i] = false;
        }

		if(Stage == SELECTSTAGE_NONE && m_apPlayerMovingPhysicalBlock[i])
		{
			if(pChr->GetActiveWeapon() != WEAPON_LASER)
				pChr->SetActiveWeapon(WEAPON_LASER);
			m_aPlayerLastWeapon[i] = WEAPON_LASER;
			TickLaserMoveTool(i, pChr);
		}
		else if(Stage == SELECTSTAGE_NONE && pChr->GetActiveWeapon() == WEAPON_LASER && m_aPlayerLaserTool[i] == LASERTOOL_MOVE)
		{
			TickLaserMoveTool(i, pChr);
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
                CreateGrenadeToolPreview(i);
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
	if(m_apPlayerMovingPhysicalBlock[ClientId])
	{
		if(CurrentWeapon != WEAPON_LASER)
			pChr->SetActiveWeapon(WEAPON_LASER);
		m_aPlayerLastWeapon[ClientId] = WEAPON_LASER;
		return;
	}
      
    // 检查武器是否发生变化  
    if(CurrentWeapon != m_aPlayerLastWeapon[ClientId])  
    {  
		if(CurrentWeapon != WEAPON_LASER)
			CancelMovingPhysicalBlock(ClientId, true);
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
            CreateGrenadeToolPreview(ClientId);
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
        SendImmediateBroadcast(ClientId);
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

bool CGameControllerBuilder::IsInSpectatorBuildMode(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return m_aPlayerInSpectatorBuildMode[ClientId];
}

void CGameControllerBuilder::ToggleSpectatorBuildMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	if(m_aPlayerInSpectatorBuildMode[ClientId])
	{
		m_aPlayerInSpectatorBuildMode[ClientId] = false;
		m_aPlayerSpectatorBuildPaintMode[ClientId] = false;
		m_aPlayerPrevSpecBuildPlaceInput[ClientId] = 0;
		ClearPlayerPreviewEntities(ClientId);
		GameServer()->SendBroadcast("", ClientId);
		GameServer()->SendChatTarget(ClientId, "旁观建造已关闭");
		return;
	}

	if(!AreBuildToolsEnabled(ClientId))
	{
		GameServer()->SendChatTarget(ClientId, "建筑套件已关闭，先按F4开启");
		return;
	}

	m_aPlayerInSpectatorBuildMode[ClientId] = true;
	m_aPlayerInBuildMode[ClientId] = false;
	m_aPlayerInSpectatorBuildMode[ClientId] = false;
	m_aPlayerSpectatorBuildPaintMode[ClientId] = false;
	m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerHasRopeAnchor[ClientId] = false;
	m_aPlayerRopeAnchor[ClientId] = SBuilderRopeAnchor();
	m_aPlayerPrevSpecBuildPlaceInput[ClientId] = 0;
	m_aPlayerLastSpecBuildPaintTick[ClientId] = 0;
	LeaveDrivingSeat(ClientId, false);

	if(pPlayer->GetTeam() != TEAM_SPECTATORS)
		pPlayer->SetTeam(TEAM_SPECTATORS, false);
	pPlayer->SetSpectatorId(SPEC_FREEVIEW);

	ClearPlayerPreviewEntities(ClientId);
	CreateSpectatorBuilderBlockPreview(ClientId);
	GameServer()->SendChatTarget(ClientId, "旁观建造已开启：移动视角预览，/specplace放置，/specpaint刷子，/specbuild退出");
}

bool CGameControllerBuilder::ToggleSpectatorBuildDebug(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	m_aPlayerSpectatorBuildDebug[ClientId] = !m_aPlayerSpectatorBuildDebug[ClientId];
	return m_aPlayerSpectatorBuildDebug[ClientId];
}

bool CGameControllerBuilder::ToggleSpectatorBuildPaintMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(!m_aPlayerInSpectatorBuildMode[ClientId])
	{
		ToggleSpectatorBuildMode(ClientId);
		if(!m_aPlayerInSpectatorBuildMode[ClientId])
			return false;
	}
	m_aPlayerSpectatorBuildPaintMode[ClientId] = !m_aPlayerSpectatorBuildPaintMode[ClientId];
	m_aPlayerLastSpecBuildPaintTick[ClientId] = 0;
	return m_aPlayerSpectatorBuildPaintMode[ClientId];
}

bool CGameControllerBuilder::PlaceSpectatorBuildBlock(int ClientId, bool Notify)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(!m_aPlayerInSpectatorBuildMode[ClientId])
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "先使用 /specbuild 进入旁观建造");
		return false;
	}

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !AreBuildToolsEnabled(ClientId))
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "旁观建造不可用");
		return false;
	}

	CBuilderBlock *pPreviewBlock = nullptr;
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPreview())
			continue;
		pPreviewBlock = static_cast<CBuilderBlock *>(pEntity);
		break;
	}
	if(!pPreviewBlock)
	{
		CreateSpectatorBuilderBlockPreview(ClientId);
		for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
		{
			if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPreview())
				continue;
			pPreviewBlock = static_cast<CBuilderBlock *>(pEntity);
			break;
		}
	}

	if(!pPreviewBlock)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "没有可放置的预览实体");
		return false;
	}

	pPreviewBlock->OnPreviewUpdate(pPlayer->m_ViewPos);
	if(!pPreviewBlock->CanPlaceAt(pPreviewBlock->GetPos()))
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "当前位置不可放置");
		return false;
	}

	pPreviewBlock->ConfirmPlacement();
	return true;
}

void CGameControllerBuilder::TickSpectatorBuildMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !AreBuildToolsEnabled(ClientId))
	{
		m_aPlayerSpectatorBuildPaintMode[ClientId] = false;
		m_aPlayerInSpectatorBuildMode[ClientId] = false;
		ClearPlayerPreviewEntities(ClientId);
		return;
	}

	if(pPlayer->GetTeam() != TEAM_SPECTATORS)
	{
		pPlayer->SetTeam(TEAM_SPECTATORS, false);
		pPlayer->SetSpectatorId(SPEC_FREEVIEW);
	}
	else if(pPlayer->SpectatorId() != SPEC_FREEVIEW)
		pPlayer->SetSpectatorId(SPEC_FREEVIEW);

	CBuilderBlock *pPreviewBlock = nullptr;
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPreview())
			continue;
		pPreviewBlock = static_cast<CBuilderBlock *>(pEntity);
		break;
	}

	if(!pPreviewBlock)
	{
		CreateSpectatorBuilderBlockPreview(ClientId);
		return;
	}

	pPreviewBlock->OnPreviewUpdate(pPlayer->m_ViewPos);

	const bool HasDirectInput = GameServer()->HasLastPlayerDirectInput(ClientId);
	const CNetObj_PlayerInput DirectInput = HasDirectInput ? GameServer()->GetLastPlayerDirectInput(ClientId) : CNetObj_PlayerInput();
	const CNetObj_PlayerInput PredictedInput = GameServer()->GetLastPlayerInput(ClientId);
	const CNetObj_PlayerInput Input = HasDirectInput ? DirectInput : PredictedInput;
	const int PlaceInput = Input.m_Fire & 1;
	m_aPlayerPrevSpecBuildPlaceInput[ClientId] = PlaceInput;

	if(m_aPlayerSpectatorBuildPaintMode[ClientId] &&
		Server()->Tick() - m_aPlayerLastSpecBuildPaintTick[ClientId] >= maximum(1, Server()->TickSpeed() / 12))
	{
		PlaceSpectatorBuildBlock(ClientId, false);
		m_aPlayerLastSpecBuildPaintTick[ClientId] = Server()->Tick();
		return;
	}

	if(m_aPlayerSpectatorBuildDebug[ClientId] && Server()->Tick() - m_aPlayerBroadcastTick[ClientId] >= Server()->TickSpeed() / 2)
	{
		const bool CanPlace = pPreviewBlock->CanPlaceAt(pPreviewBlock->GetPos());
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "spec dbg d:%d h:%d/%d f:%d/%d p:%d prev:%d paint:%d flags:%d/%d can:%d pos:%.0f %.0f view:%.0f %.0f",
			HasDirectInput ? 1 : 0,
			DirectInput.m_Hook, PredictedInput.m_Hook,
			DirectInput.m_Fire, PredictedInput.m_Fire,
			PlaceInput, m_aPlayerPrevSpecBuildPlaceInput[ClientId], m_aPlayerSpectatorBuildPaintMode[ClientId] ? 1 : 0,
			DirectInput.m_PlayerFlags, PredictedInput.m_PlayerFlags,
			CanPlace ? 1 : 0,
			pPreviewBlock->GetPos().x, pPreviewBlock->GetPos().y,
			pPlayer->m_ViewPos.x, pPlayer->m_ViewPos.y);
		GameServer()->SendBroadcast(aBuf, ClientId);
		dbg_msg("specbuild", "cid=%d %s", ClientId, aBuf);
		m_aPlayerBroadcastTick[ClientId] = Server()->Tick();
	}
	else if(Server()->Tick() - m_aPlayerBroadcastTick[ClientId] >= Server()->TickSpeed())
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "旁观建造: %s  %s  /specplace放置  /specpaint刷子",
			GetBlockTypeName(m_aPlayerSelectedBlockType[ClientId]),
			m_aPlayerSpectatorBuildPaintMode[ClientId] ? "刷子:开" : "刷子:关");
		GameServer()->SendBroadcast(aBuf, ClientId);
		m_aPlayerBroadcastTick[ClientId] = Server()->Tick();
	}
}

void CGameControllerBuilder::CreateBuilderBlockPreview(int ClientId)  
{  
    if(!AreBuildToolsEnabled(ClientId))
        return;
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

void CGameControllerBuilder::CreateSpectatorBuilderBlockPreview(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !AreBuildToolsEnabled(ClientId))
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer)
		return;

	ClearPlayerPreviewEntities(ClientId);

	int SelectedBlockType = m_aPlayerSelectedBlockType[ClientId];
	CBuilderBlock *pBlock = new CBuilderBlock(&GameServer()->m_World, pPlayer->m_ViewPos, ClientId, SelectedBlockType);
	if(SelectedBlockType == 3)
	{
		pBlock->SetAngle(m_aPlayerPendingAngle[ClientId]);
		pBlock->SetForce(m_aPlayerPendingForce[ClientId]);
	}
	pBlock->OnPreviewUpdate(pPlayer->m_ViewPos);
	m_vpPlayerPreviewEntities[ClientId].push_back(pBlock);
}

void CGameControllerBuilder::CreatePhysicalToolPreview(int ClientId)
{
	if(!AreBuildToolsEnabled(ClientId))
		return;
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
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_HINGE)
	{
		CBuilderHinge *pHinge = new CBuilderHinge(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pHinge);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_SLIDER)
	{
		CBuilderSlider *pSlider = new CBuilderSlider(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true, m_aPlayerSliderAxis[ClientId]);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSlider);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_WEIGHT)
	{
		CBuilderBlock *pBlock = new CBuilderBlock(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, BUILDER_BLOCK_WEIGHT_PLATE);
		m_vpPlayerPreviewEntities[ClientId].push_back(pBlock);
	}
	else if(m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_ROTOR)
	{
		CBuilderHinge *pRotor = new CBuilderHinge(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, true, true);
		m_vpPlayerPreviewEntities[ClientId].push_back(pRotor);
	}
}

void CGameControllerBuilder::CreateSignalToolPreview(int ClientId)
{
	if(!AreBuildToolsEnabled(ClientId))
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE)
		return;

	ClearPlayerPreviewEntities(ClientId);
	CBuilderSignal *pSignal = new CBuilderSignal(&GameServer()->m_World, pPlayer->GetCharacter()->GetPos(), ClientId, m_aPlayerSignalTool[ClientId], true);
	m_vpPlayerPreviewEntities[ClientId].push_back(pSignal);
}

void CGameControllerBuilder::CreateGrenadeToolPreview(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(m_aPlayerGrenadeToolCategory[ClientId] == GRENADETOOL_SIGNAL)
		CreateSignalToolPreview(ClientId);
	else
		CreatePhysicalToolPreview(ClientId);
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
	if(!AreBuildToolsEnabled(ClientId))
		return false;
	if(IsDrivingSeatActive(ClientId))
	{
		if(Weapon == WEAPON_GRENADE)
			return HandleDrivingSeatFire(ClientId);
		return true;
	}
	if(Weapon == WEAPON_SHOTGUN)
		return m_aPlayerRopeStyle[ClientId] == ROPETOOLMODE_WIRE ? HandleWireToolFire(pChr, Direction, ProjStartPos) : HandleRopeToolFire(pChr, Direction, ProjStartPos);
	if(Weapon == WEAPON_GRENADE)
		return HandlePhysicalToolFire(pChr, Direction, ProjStartPos);
	if(Weapon != WEAPON_LASER)
		return false;
	if(m_aPlayerLaserTool[ClientId] == LASERTOOL_MOVE)
		return HandleLaserMoveToolFire(pChr);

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
		GameServer()->CreateHammerHit(ActivatableBlockPos, pChr->TeamMask());
	}
	else if(pBlock && ActivatableBlockType == 1 && ActivateFreezeFlow(ClientId, pBlock, &ActivatedBlocks))
	{
		GameServer()->CreateHammerHit(ActivatableBlockPos, pChr->TeamMask());
	}
	else
	{
		vec2 PhysicalHitPos = To;
		CPhysicalBlock *pPhysicalBlock = IntersectPhysicalBlock(ClientId, ProjStartPos, To, &PhysicalHitPos);
		int RestoredBlocks = 0;
		if(pPhysicalBlock && TryDephysicalizeBlock(ClientId, pPhysicalBlock, &RestoredBlocks))
			GameServer()->CreateHammerHit(PhysicalHitPos, pChr->TeamMask());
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
		CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
		if(pWinch && !pWinch->IsMarkedForDestroy() && IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
		{
			vec2 Hit;
			if(pWinch->IntersectSegment(From, To, &Hit))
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

	for(CCharacter *pTarget = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pTarget; pTarget = (CCharacter *)pTarget->TypeNext())
	{
		if(!pTarget->IsAlive() || pTarget == pChr || !pTarget->GetPlayer())
			continue;

		vec2 Hit;
		if(DistancePointSegment(pTarget->GetPos(), From, To, &Hit) > pTarget->GetProximityRadius())
			continue;
		const float Dist = distance(From, Hit);
		if(Dist >= BestDist)
			continue;

		BestDist = Dist;
		BestAnchor = SBuilderRopeAnchor();
		BestAnchor.m_Type = ERopeAnchorType::PLAYER;
		BestAnchor.m_Pos = pTarget->GetPos();
		BestAnchor.m_pCharacter = pTarget;
		BestAnchor.m_BlockOwner = pTarget->GetPlayer()->GetCid();
		str_copy(aBestLabel, Server()->ClientName(pTarget->GetPlayer()->GetCid()));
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

bool CGameControllerBuilder::GetWireAimTargetFromCharacter(CCharacter *pChr, SBuilderRopeAnchor *pAnchor, char *pLabel, int LabelSize)
{
	if(!pChr || !pChr->GetPlayer())
		return false;

	const int ClientId = pChr->GetPlayer()->GetCid();
	const vec2 TargetOffset = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
	const float MaxReach = pChr->Tuning()->m_LaserReach + 64.0f;
	if(length_squared(TargetOffset) <= 0.0001f || length_squared(TargetOffset) > MaxReach * MaxReach)
		return false;

	const vec2 ClickPos = pChr->GetPos() + TargetOffset;

	bool Found = false;
	float BestDistSq = 1e30f;
	SBuilderRopeAnchor BestAnchor;
	char aBestLabel[32] = "";

	const auto RadiusFromSize = [](vec2 Size, float MinRadius) {
		const float MaxSide = Size.x > Size.y ? Size.x : Size.y;
		const float Radius = MaxSide * 0.5f + 6.0f;
		return Radius > MinRadius ? Radius : MinRadius;
	};

	const auto TryAccept = [&](vec2 Pos, float Radius, const SBuilderRopeAnchor &Anchor, const char *pName) {
		const float DistSq = length_squared(ClickPos - Pos);
		const float RadiusSq = Radius * Radius;
		if(DistSq > RadiusSq || DistSq >= BestDistSq)
			return;
		BestDistSq = DistSq;
		BestAnchor = Anchor;
		BestAnchor.m_Pos = Pos;
		str_copy(aBestLabel, pName);
		Found = true;
	};

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt))
		{
			if(pSeat->IsMarkedForDestroy() || !pSeat->IsPlaced() || !IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId))
				continue;

			SBuilderRopeAnchor Anchor;
			Anchor.m_Type = ERopeAnchorType::DRIVING_SEAT;
			Anchor.m_pSeat = pSeat;
			Anchor.m_BlockOwner = pSeat->GetOwnerId();
			TryAccept(pSeat->GetAttachPos(), RadiusFromSize(pSeat->GetPreviewSize(), 28.0f), Anchor, "驾驶座");
			continue;
		}

		if(CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt))
		{
			if(pWinch->IsMarkedForDestroy() || !pWinch->IsPlaced() || pWinch->IsAttachedToPhysicalBlock() || !IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
				continue;

			SBuilderRopeAnchor Anchor;
			Anchor.m_Type = ERopeAnchorType::WINCH;
			Anchor.m_pWinch = pWinch;
			Anchor.m_BlockOwner = pWinch->GetOwnerId();
			TryAccept(pWinch->GetAttachPos(), RadiusFromSize(pWinch->GetPreviewSize(), 28.0f), Anchor, "铰轮");
			continue;
		}

		if(CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt))
		{
			if(pThruster->IsMarkedForDestroy() || !pThruster->IsPlaced() || !IsBlockVisibleTo(pThruster->GetOwnerId(), ClientId))
				continue;

			SBuilderRopeAnchor Anchor;
			Anchor.m_Type = ERopeAnchorType::THRUSTER;
			Anchor.m_pThruster = pThruster;
			Anchor.m_BlockOwner = pThruster->GetOwnerId();
			TryAccept(pThruster->GetAttachPos(), RadiusFromSize(pThruster->GetPreviewSize(), 28.0f), Anchor, "推进器");
			continue;
		}

		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(pHinge->IsMarkedForDestroy() || !pHinge->IsPlaced() || !pHinge->IsControlled() || !IsBlockVisibleTo(pHinge->GetOwnerId(), ClientId))
				continue;

			SBuilderRopeAnchor Anchor;
			Anchor.m_Type = ERopeAnchorType::HINGE;
			Anchor.m_pHinge = pHinge;
			Anchor.m_BlockOwner = pHinge->GetOwnerId();
			TryAccept(pHinge->GetAnchorPos(), RadiusFromSize(pHinge->GetPreviewSize(), 28.0f), Anchor, "转轴");
			continue;
		}

		if(CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt))
		{
			if(pSignal->IsMarkedForDestroy() || !pSignal->IsPlaced() || !IsBlockVisibleTo(pSignal->GetOwnerId(), ClientId))
				continue;

			SBuilderRopeAnchor Anchor;
			Anchor.m_Type = ERopeAnchorType::SIGNAL;
			Anchor.m_pSignal = pSignal;
			Anchor.m_BlockOwner = pSignal->GetOwnerId();
			TryAccept(pSignal->GetAttachPos(), RadiusFromSize(pSignal->GetPreviewSize(), 26.0f), Anchor, GetSignalToolName(pSignal->GetSignalTool()));
		}
	}

	const int ClickGx = (int)floor(ClickPos.x / 32.0f);
	const int ClickGy = (int)floor(ClickPos.y / 32.0f);
	for(int Dy = -1; Dy <= 1; Dy++)
	{
		for(int Dx = -1; Dx <= 1; Dx++)
		{
			CBuilderBlock *pBlock = GetBlockAtGrid(ClickGx + Dx, ClickGy + Dy);
			if(!IsWeightPlateBlock(pBlock) || !IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
				continue;

			SBuilderRopeAnchor Anchor;
			Anchor.m_Type = ERopeAnchorType::BUILDER_BLOCK;
			Anchor.m_pBuilderBlock = pBlock;
			Anchor.m_BlockOwner = pBlock->GetOwnerId();
			Anchor.m_BlockType = pBlock->GetBlockType();
			TryAccept(pBlock->GetPos(), 26.0f, Anchor, "测重板");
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
		if(!CanCreateBuilderRope(ClientId, true))
		{
			GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
			return true;
		}
		m_aPlayerRopeAnchor[ClientId] = Anchor;
		m_aPlayerHasRopeAnchor[ClientId] = true;
		char aBuf[128];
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

	if((AnchorA.m_Type == ERopeAnchorType::WINCH && AnchorA.m_pWinch && !AnchorA.m_pWinch->CanBindRope()) ||
		(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch && !Anchor.m_pWinch->CanBindRope()))
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		GameServer()->SendChatTarget(ClientId, "该铰轮已有物理绳索，不能再接普通绳索");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	if(!CanCreateBuilderRope(ClientId, true))
	{
		m_aPlayerHasRopeAnchor[ClientId] = false;
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	new CBuilderRope(&GameServer()->m_World, ClientId, AnchorA, Anchor, m_aPlayerRopeStyle[ClientId]);
	m_aPlayerHasRopeAnchor[ClientId] = false;
	GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
	GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
	GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
	GameServer()->SendChatTarget(ClientId, m_aPlayerRopeStyle[ClientId] == ROPETOOLMODE_SPRING ? "弹簧已连接" : "绳索已连接");
	SendImmediateBroadcast(ClientId);
	return true;
}

bool CGameControllerBuilder::HandleWireToolFire(CCharacter *pChr, vec2 Direction, vec2 ProjStartPos)
{
	const int ClientId = pChr->GetPlayer()->GetCid();
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE || m_aPlayerSuppressPlacementUntilFireRelease[ClientId])
		return true;

	SBuilderRopeAnchor Anchor;
	char aLabel[32];
	if(!GetWireAimTargetFromCharacter(pChr, &Anchor, aLabel, sizeof(aLabel)))
	{
		GameServer()->SendChatTarget(ClientId, "电线模式只能连接套件或信号元件");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		return true;
	}

	if(!m_aPlayerHasRopeAnchor[ClientId])
	{
		m_aPlayerRopeAnchor[ClientId] = Anchor;
		m_aPlayerHasRopeAnchor[ClientId] = true;
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "电线A端已连接到[%s]", aLabel);
		GameServer()->SendChatTarget(ClientId, aBuf);
		GameServer()->CreateHammerHit(Anchor.m_Pos, pChr->TeamMask());
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	SBuilderRopeAnchor AnchorA = m_aPlayerRopeAnchor[ClientId];
	vec2 PosA;
	vec2 PosB;
	const bool ValidA = CBuilderRope::GetAnchorWorldPos(AnchorA, &PosA);
	const bool ValidB = CBuilderRope::GetAnchorWorldPos(Anchor, &PosB);
	m_aPlayerHasRopeAnchor[ClientId] = false;
	if(!ValidA || !ValidB || distance(PosA, PosB) < 16.0f)
	{
		GameServer()->SendChatTarget(ClientId, "电线A端失效，已取消");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	const bool AnchorAIsSeat = AnchorA.m_Type == ERopeAnchorType::DRIVING_SEAT;
	const bool AnchorBIsSeat = Anchor.m_Type == ERopeAnchorType::DRIVING_SEAT;
	if(!AnchorAIsSeat && !AnchorBIsSeat)
	{
		const bool SignalToSignal = AnchorA.m_Type == ERopeAnchorType::SIGNAL && Anchor.m_Type == ERopeAnchorType::SIGNAL && AnchorA.m_pSignal && Anchor.m_pSignal;
		const bool SignalToThruster = AnchorA.m_Type == ERopeAnchorType::SIGNAL && Anchor.m_Type == ERopeAnchorType::THRUSTER && AnchorA.m_pSignal && Anchor.m_pThruster;
		const bool SignalToWinch = AnchorA.m_Type == ERopeAnchorType::SIGNAL && Anchor.m_Type == ERopeAnchorType::WINCH && AnchorA.m_pSignal && Anchor.m_pWinch;
		const bool SignalToRotor = AnchorA.m_Type == ERopeAnchorType::SIGNAL && Anchor.m_Type == ERopeAnchorType::HINGE && AnchorA.m_pSignal && Anchor.m_pHinge && Anchor.m_pHinge->IsControlled();
		const bool WeightPlateToSignal = AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && IsWeightPlateBlock(AnchorA.m_pBuilderBlock) && Anchor.m_Type == ERopeAnchorType::SIGNAL && Anchor.m_pSignal;
		const bool WeightPlateToThruster = AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && IsWeightPlateBlock(AnchorA.m_pBuilderBlock) && Anchor.m_Type == ERopeAnchorType::THRUSTER && Anchor.m_pThruster;
		const bool WeightPlateToWinch = AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && IsWeightPlateBlock(AnchorA.m_pBuilderBlock) && Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch;
		const bool WeightPlateToRotor = AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && IsWeightPlateBlock(AnchorA.m_pBuilderBlock) && Anchor.m_Type == ERopeAnchorType::HINGE && Anchor.m_pHinge && Anchor.m_pHinge->IsControlled();
		if(SignalToSignal || SignalToThruster || SignalToWinch || SignalToRotor || WeightPlateToSignal || WeightPlateToThruster || WeightPlateToWinch || WeightPlateToRotor)
		{
			const bool TargetCanReceive = SignalToThruster || SignalToWinch || SignalToRotor || WeightPlateToThruster || WeightPlateToWinch || WeightPlateToRotor ||
				((SignalToSignal || WeightPlateToSignal) && Anchor.m_pSignal->CanSignalInput());
			const bool SourceCanOutput = (AnchorA.m_pSignal && AnchorA.m_pSignal->CanSignalOutput()) || IsWeightPlateBlock(AnchorA.m_pBuilderBlock);
			if(!SourceCanOutput || !TargetCanReceive)
			{
				GameServer()->SendChatTarget(ClientId, "信号线需要从输出元件连到输入元件或套件");
				GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
				SendImmediateBroadcast(ClientId);
				return true;
			}

			bool AlreadyConnected = false;
			for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
				pEnt; pEnt = pEnt->TypeNext())
			{
				CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
				if(!pWire || pWire->IsMarkedForDestroy() || !pWire->IsSignalWire())
					continue;
				const SBuilderRopeAnchor &ExistingA = pWire->GetAnchorA();
				const SBuilderRopeAnchor &ExistingB = pWire->GetAnchorB();
				const bool SameSource = (AnchorA.m_Type == ERopeAnchorType::SIGNAL && ExistingA.m_pSignal == AnchorA.m_pSignal) ||
					(AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && ExistingA.m_pBuilderBlock == AnchorA.m_pBuilderBlock);
				if(SameSource &&
					(((SignalToSignal || WeightPlateToSignal) && ExistingB.m_pSignal == Anchor.m_pSignal) ||
						((SignalToThruster || WeightPlateToThruster) && ExistingB.m_pThruster == Anchor.m_pThruster) ||
						((SignalToWinch || WeightPlateToWinch) && ExistingB.m_pWinch == Anchor.m_pWinch) ||
						((SignalToRotor || WeightPlateToRotor) && ExistingB.m_pHinge == Anchor.m_pHinge)))
				{
					AlreadyConnected = true;
					break;
				}
			}

			if(!AlreadyConnected)
				new CBuilderWire(&GameServer()->m_World, ClientId, AnchorA, Anchor, BUILDERWIRE_SIGNAL);
			GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
			GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
			GameServer()->SendChatTarget(ClientId, AlreadyConnected ? "信号线已存在" : "信号线已连接");
			GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
			SendImmediateBroadcast(ClientId);
			return true;
		}

		bool bCanGroup = false;
		bool bAlreadyGrouped = false;
		const bool BothWinches = AnchorA.m_Type == ERopeAnchorType::WINCH && Anchor.m_Type == ERopeAnchorType::WINCH && AnchorA.m_pWinch && Anchor.m_pWinch;
		const bool BothThrusters = AnchorA.m_Type == ERopeAnchorType::THRUSTER && Anchor.m_Type == ERopeAnchorType::THRUSTER && AnchorA.m_pThruster && Anchor.m_pThruster;
		if(BothWinches && AnchorA.m_pWinch != Anchor.m_pWinch)
		{
			CBuilderSeat *pSeatA = GetDrivingSeatForWinch(AnchorA.m_pWinch);
			CBuilderSeat *pSeatB = GetDrivingSeatForWinch(Anchor.m_pWinch);
			bCanGroup = pSeatA && pSeatA == pSeatB;
			bAlreadyGrouped = bCanGroup && AreWinchesSuiteGrouped(AnchorA.m_pWinch, Anchor.m_pWinch);
		}
		else if(BothThrusters && AnchorA.m_pThruster != Anchor.m_pThruster)
		{
			CBuilderSeat *pSeatA = GetDrivingSeatForThruster(AnchorA.m_pThruster);
			CBuilderSeat *pSeatB = GetDrivingSeatForThruster(Anchor.m_pThruster);
			bCanGroup = pSeatA && pSeatA == pSeatB;
			bAlreadyGrouped = bCanGroup && AreThrustersSuiteGrouped(AnchorA.m_pThruster, Anchor.m_pThruster);
		}

		if(bCanGroup)
		{
			if(!bAlreadyGrouped)
				new CBuilderWire(&GameServer()->m_World, ClientId, AnchorA, Anchor, BUILDERWIRE_SUITE_GROUP);
			GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
			GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
			GameServer()->SendChatTarget(ClientId, bAlreadyGrouped ? "套件已在同组" : (BothWinches ? "铰轮组已连接" : "推进器组已连接"));
			GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
			SendImmediateBroadcast(ClientId);
			return true;
		}

		GameServer()->SendChatTarget(ClientId, "分组电线需要连接同一驾驶座下的同类套件");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}
	if(AnchorAIsSeat == AnchorBIsSeat)
	{
		GameServer()->SendChatTarget(ClientId, "电线需要一端驾驶座，一端铰轮或推进器");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	CBuilderSeat *pSeat = AnchorAIsSeat ? AnchorA.m_pSeat : Anchor.m_pSeat;
	SBuilderRopeAnchor SuiteAnchor = AnchorAIsSeat ? Anchor : AnchorA;
	bool Connected = false;
	bool AlreadyConnected = false;

	if(SuiteAnchor.m_Type == ERopeAnchorType::WINCH && SuiteAnchor.m_pWinch)
	{
		CBuilderSeat *pExistingSeat = GetDrivingSeatForWinch(SuiteAnchor.m_pWinch);
		AlreadyConnected = pExistingSeat == pSeat;
		Connected = AlreadyConnected || ConnectSeatToWinch(ClientId, pSeat, SuiteAnchor.m_pWinch);
	}
	else if(SuiteAnchor.m_Type == ERopeAnchorType::THRUSTER && SuiteAnchor.m_pThruster)
	{
		CBuilderSeat *pExistingSeat = GetDrivingSeatForThruster(SuiteAnchor.m_pThruster);
		AlreadyConnected = pExistingSeat == pSeat;
		Connected = AlreadyConnected || ConnectSeatToThruster(ClientId, pSeat, SuiteAnchor.m_pThruster);
	}
	else
	{
		GameServer()->SendChatTarget(ClientId, "电线只能把驾驶座接到铰轮或推进器");
		GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	if(Connected)
	{
		if(!AlreadyConnected)
			new CBuilderWire(&GameServer()->m_World, ClientId, AnchorA, Anchor);
		GameServer()->CreateHammerHit(PosA, pChr->TeamMask());
		GameServer()->CreateHammerHit(PosB, pChr->TeamMask());
		GameServer()->SendChatTarget(ClientId, AlreadyConnected ? "电线已存在" : "电线已连接");
	}

	GameServer()->CreateSound(pChr->GetPos(), SOUND_SHOTGUN_FIRE, pChr->TeamMask());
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

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
		if(!pSignal || pSignal->IsMarkedForDestroy())
			continue;
		if(!IsBlockVisibleTo(pSignal->GetOwnerId(), ClientId))
			continue;
		if(distance(pSignal->GetAttachPos(), pChr->GetPos()) > 80.0f)
			continue;
		if(pSignal->Trigger(ClientId))
		{
			GameServer()->CreateHammerHit(pSignal->GetAttachPos(), pChr->TeamMask());
			GameServer()->CreateSound(pChr->GetPos(), SOUND_HAMMER_FIRE, pChr->TeamMask());
			return true;
		}
	}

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
		m_aPlayerPrevHookInput[ClientId] = pChr->GetCore().m_Input.m_Hook & 1;
		m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
		SendImmediateBroadcast(ClientId);
		return true;
	}

	return true;
}

int CGameControllerBuilder::CountBuilderRopes(int OwnerId) const
{
	int Count = 0;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(!pRope || pRope->IsMarkedForDestroy())
			continue;
		if(OwnerId >= 0 && pRope->GetOwnerId() != OwnerId)
			continue;
		Count++;
	}
	return Count;
}

bool CGameControllerBuilder::CanCreateBuilderRope(int ClientId, bool Notify)
{
	if(g_Config.m_SvBuilderMaxRopesTotal <= 0 || g_Config.m_SvBuilderMaxRopesPerPlayer <= 0)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "绳索已关闭");
		return false;
	}
	int TotalCount = 0;
	int PlayerCount = 0;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(!pRope || pRope->IsMarkedForDestroy())
			continue;
		TotalCount++;
		if(pRope->GetOwnerId() == ClientId)
			PlayerCount++;
	}
	if(TotalCount >= g_Config.m_SvBuilderMaxRopesTotal)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "全服绳索已达上限");
		return false;
	}
	if(PlayerCount >= g_Config.m_SvBuilderMaxRopesPerPlayer)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "你的绳索已达上限");
		return false;
	}
	return true;
}

int CGameControllerBuilder::CountPhysicalGroups(int OwnerId) const
{
	int Count = 0;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
			continue;
		if(OwnerId >= 0 && pBlock->GetOwnerId() != OwnerId)
			continue;
		Count++;
	}
	return Count;
}

bool CGameControllerBuilder::CanCreatePhysicalGroup(int ClientId, bool Notify)
{
	if(g_Config.m_SvBuilderMaxPhysicalGroupsTotal <= 0 || g_Config.m_SvBuilderMaxPhysicalGroupsPerPlayer <= 0)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "物理活化已关闭");
		return false;
	}
	int TotalCount = 0;
	int PlayerCount = 0;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
			continue;
		TotalCount++;
		if(pBlock->GetOwnerId() == ClientId)
			PlayerCount++;
	}
	if(TotalCount >= g_Config.m_SvBuilderMaxPhysicalGroupsTotal)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "全服物理组已达上限");
		return false;
	}
	if(PlayerCount >= g_Config.m_SvBuilderMaxPhysicalGroupsPerPlayer)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "你的物理组已达上限");
		return false;
	}
	return true;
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

void CGameControllerBuilder::AttachNearbyHingesToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt);
		if(!pHinge || pHinge->IsMarkedForDestroy() || pHinge->IsAttachedToPhysicalBlock(pPhysicalBlock))
			continue;
		if(pHinge->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pHinge->GetOwnerId(), ClientId))
			continue;
		pHinge->TryAttachToPhysicalBlock(pPhysicalBlock, Group);
	}
}

void CGameControllerBuilder::AttachNearbySlidersToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSlider *pSlider = dynamic_cast<CBuilderSlider *>(pEnt);
		if(!pSlider || pSlider->IsMarkedForDestroy() || pSlider->IsAttachedToPhysicalBlock())
			continue;
		if(pSlider->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pSlider->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(length_squared(pSlider->GetAttachPos() - pGroupBlock->GetPos()) <= 48.0f * 48.0f)
			{
				pSlider->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

void CGameControllerBuilder::AttachNearbySignalsToPhysicalBlock(int ClientId, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
		if(!pSignal || pSignal->IsMarkedForDestroy() || !pSignal->IsPlaced() || pSignal->IsAttachedToPhysicalBlock())
			continue;
		if(pSignal->GetOwnerId() != pPhysicalBlock->GetOwnerId())
			continue;
		if(!IsBlockVisibleTo(pSignal->GetOwnerId(), ClientId))
			continue;
		for(CBuilderBlock *pGroupBlock : Group)
		{
			if(!pGroupBlock)
				continue;
			if(length_squared(pSignal->GetAttachPos() - pGroupBlock->GetPos()) <= 48.0f * 48.0f)
			{
				pSignal->AttachToPhysicalBlock(pPhysicalBlock);
				break;
			}
		}
	}
}

void CGameControllerBuilder::RefreshBuilderBlockAnchorsToPhysicalBlock(const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(!pPhysicalBlock)
		return;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(pRope && !pRope->IsMarkedForDestroy())
			pRope->OnBuilderBlockGroupPhysicalized(Group, pPhysicalBlock);
	}
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(m_aPlayerHasRopeAnchor[ClientId])
			CBuilderRope::MoveAnchorToPhysicalBlock(m_aPlayerRopeAnchor[ClientId], Group, pPhysicalBlock);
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

CBuilderSeat *CGameControllerBuilder::GetDrivingSeatForWinch(CBuilderWinch *pWinch) const
{
	auto It = m_WinchSeatConnection.find(pWinch);
	return It != m_WinchSeatConnection.end() ? It->second : nullptr;
}

bool CGameControllerBuilder::AreWinchesSuiteGrouped(CBuilderWinch *pA, CBuilderWinch *pB)
{
	if(!pA || !pB || pA == pB)
		return false;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
		if(pWire && !pWire->IsMarkedForDestroy() && pWire->ConnectsWinches(pA, pB))
			return true;
	}
	return false;
}

bool CGameControllerBuilder::AreThrustersSuiteGrouped(CBuilderThruster *pA, CBuilderThruster *pB)
{
	if(!pA || !pB || pA == pB)
		return false;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
		if(pWire && !pWire->IsMarkedForDestroy() && pWire->ConnectsThrusters(pA, pB))
			return true;
	}
	return false;
}

void CGameControllerBuilder::BuildSeatWinchGroups(CBuilderSeat *pSeat, int ClientId, std::vector<std::vector<CBuilderWinch *>> &OutGroups)
{
	OutGroups.clear();
	std::vector<CBuilderWinch *> *pvWinches = PruneSeatWinchConnections(pSeat, ClientId);
	if(!pvWinches)
		return;

	std::set<CBuilderWinch *> Visited;
	for(CBuilderWinch *pStart : *pvWinches)
	{
		if(!pStart || pStart->IsMarkedForDestroy() || Visited.find(pStart) != Visited.end())
			continue;

		std::vector<CBuilderWinch *> vGroup;
		std::queue<CBuilderWinch *> Queue;
		Queue.push(pStart);
		Visited.insert(pStart);
		while(!Queue.empty())
		{
			CBuilderWinch *pCur = Queue.front();
			Queue.pop();
			vGroup.push_back(pCur);
			for(CBuilderWinch *pOther : *pvWinches)
			{
				if(!pOther || pOther->IsMarkedForDestroy() || Visited.find(pOther) != Visited.end())
					continue;
				if(!AreWinchesSuiteGrouped(pCur, pOther))
					continue;
				Visited.insert(pOther);
				Queue.push(pOther);
			}
		}
		OutGroups.push_back(vGroup);
	}
}

void CGameControllerBuilder::BuildSeatThrusterGroups(CBuilderSeat *pSeat, int ClientId, std::vector<std::vector<CBuilderThruster *>> &OutGroups)
{
	OutGroups.clear();
	std::vector<CBuilderThruster *> *pvThrusters = PruneSeatThrusterConnections(pSeat, ClientId);
	if(!pvThrusters)
		return;

	std::set<CBuilderThruster *> Visited;
	for(CBuilderThruster *pStart : *pvThrusters)
	{
		if(!pStart || pStart->IsMarkedForDestroy() || Visited.find(pStart) != Visited.end())
			continue;

		std::vector<CBuilderThruster *> vGroup;
		std::queue<CBuilderThruster *> Queue;
		Queue.push(pStart);
		Visited.insert(pStart);
		while(!Queue.empty())
		{
			CBuilderThruster *pCur = Queue.front();
			Queue.pop();
			vGroup.push_back(pCur);
			for(CBuilderThruster *pOther : *pvThrusters)
			{
				if(!pOther || pOther->IsMarkedForDestroy() || Visited.find(pOther) != Visited.end())
					continue;
				if(!AreThrustersSuiteGrouped(pCur, pOther))
					continue;
				Visited.insert(pOther);
				Queue.push(pOther);
			}
		}
		OutGroups.push_back(vGroup);
	}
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

	std::vector<std::vector<CBuilderWinch *>> vWinchGroups;
	std::vector<std::vector<CBuilderThruster *>> vThrusterGroups;
	BuildSeatWinchGroups(pSeat, ClientId, vWinchGroups);
	BuildSeatThrusterGroups(pSeat, ClientId, vThrusterGroups);
	const int WinchGroupCount = (int)vWinchGroups.size();
	const int ThrusterGroupCount = (int)vThrusterGroups.size();
	const int TotalSuites = WinchGroupCount + ThrusterGroupCount;
	std::vector<CBuilderThruster *> *pvThrusters = PruneSeatThrusterConnections(pSeat, ClientId);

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
		std::vector<CBuilderWinch *> vGroup;
		for(const std::vector<CBuilderWinch *> &vCandidate : vWinchGroups)
		{
			if(GroupContains(vCandidate, pWinch))
			{
				vGroup = vCandidate;
				break;
			}
		}
		if(vGroup.empty() || !FirstUsableRopeInGroup(vGroup))
		{
			m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
			m_apPlayerOperatingWinch[ClientId] = nullptr;
			SendImmediateBroadcast(ClientId);
		}
		else
		{
			if(!WinchGroupHasSpring(vGroup))
				m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
			if(m_aPlayerWinchAdjustMode[ClientId] == WINCH_ADJUST_STIFFNESS && WinchGroupHasSpring(vGroup))
			{
				const float OldStiffness = GetWinchGroupSpringStiffness(vGroup);
				float NewStiffness = OldStiffness;
				if(NextPresses > 0 && NextPresses < 128)
					NewStiffness += NextPresses * 0.05f;
				if(PrevPresses > 0 && PrevPresses < 128)
					NewStiffness -= PrevPresses * 0.05f;
				NewStiffness = std::clamp(NewStiffness, 0.0f, 1.0f);
				if(NewStiffness != OldStiffness)
				{
					SetWinchGroupSpringStiffness(vGroup, NewStiffness);
					SendImmediateBroadcast(ClientId);
				}
			}
			else
			{
				const float OldScale = GetWinchGroupRestScale(vGroup);
				float NewScale = OldScale;
				if(NextPresses > 0 && NextPresses < 128)
					NewScale += NextPresses * 0.05f;
				if(PrevPresses > 0 && PrevPresses < 128)
					NewScale -= PrevPresses * 0.05f;
				if(NewScale != OldScale)
				{
					SetWinchGroupRestScale(vGroup, NewScale);
					SendImmediateBroadcast(ClientId);
				}
			}
		}
	}
	else if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_THRUSTER)
	{
		CBuilderThruster *pThruster = m_apPlayerOperatingThruster[ClientId];
		std::vector<CBuilderThruster *> vGroup;
		for(const std::vector<CBuilderThruster *> &vCandidate : vThrusterGroups)
		{
			if(GroupContains(vCandidate, pThruster))
			{
				vGroup = vCandidate;
				break;
			}
		}
		if(vGroup.empty())
		{
			m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_MENU;
			m_apPlayerOperatingThruster[ClientId] = nullptr;
			SendImmediateBroadcast(ClientId);
		}
		else
		{
			const float OldScale = GetThrusterGroupForceScale(vGroup);
			float NewScale = OldScale;
			if(NextPresses > 0 && NextPresses < 128)
				NewScale += NextPresses * 0.05f;
			if(PrevPresses > 0 && PrevPresses < 128)
				NewScale -= PrevPresses * 0.05f;
			if(NewScale != OldScale)
			{
				SetThrusterGroupForceScale(vGroup, NewScale);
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
	if(!pSeat || pSeat->IsMarkedForDestroy())
		return true;
	if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_WINCH)
	{
		CBuilderWinch *pWinch = m_apPlayerOperatingWinch[ClientId];
		CBuilderRope *pRope = pWinch ? pWinch->GetRope() : nullptr;
		if(pRope && pRope->IsSpring())
		{
			m_aPlayerWinchAdjustMode[ClientId] = m_aPlayerWinchAdjustMode[ClientId] == WINCH_ADJUST_STIFFNESS ? WINCH_ADJUST_LENGTH : WINCH_ADJUST_STIFFNESS;
			SendImmediateBroadcast(ClientId);
		}
		return true;
	}
	if(m_aPlayerDrivingSeatMode[ClientId] != DRIVINGSEAT_MENU)
		return true;
	std::vector<std::vector<CBuilderWinch *>> vWinchGroups;
	std::vector<std::vector<CBuilderThruster *>> vThrusterGroups;
	BuildSeatWinchGroups(pSeat, ClientId, vWinchGroups);
	BuildSeatThrusterGroups(pSeat, ClientId, vThrusterGroups);
	const int WinchGroupCount = (int)vWinchGroups.size();
	const int ThrusterGroupCount = (int)vThrusterGroups.size();
	if(WinchGroupCount + ThrusterGroupCount <= 0)
	{
		GameServer()->SendChatTarget(ClientId, "驾驶座没有连接可控套件");
		return true;
	}
	int Index = std::clamp(m_aPlayerDrivingSeatSelectedIndex[ClientId], 0, WinchGroupCount + ThrusterGroupCount - 1);
	if(Index < WinchGroupCount)
	{
		std::vector<CBuilderWinch *> &vGroup = vWinchGroups[Index];
		CBuilderWinch *pWinch = nullptr;
		for(CBuilderWinch *pCandidate : vGroup)
		{
			if(pCandidate && !pCandidate->IsMarkedForDestroy() && pCandidate->GetRope())
			{
				pWinch = pCandidate;
				break;
			}
		}
		if(!pWinch)
		{
			GameServer()->SendChatTarget(ClientId, "该铰轮组没有可操作绳索");
			return true;
		}
		m_apPlayerOperatingWinch[ClientId] = pWinch;
		m_apPlayerOperatingThruster[ClientId] = nullptr;
		m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_WINCH;
		m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
		SendImmediateBroadcast(ClientId);
		return true;
	}
	std::vector<CBuilderThruster *> &vGroup = vThrusterGroups[Index - WinchGroupCount];
	CBuilderThruster *pThruster = vGroup.empty() ? nullptr : vGroup[0];
	if(!pThruster || pThruster->IsMarkedForDestroy())
	{
		GameServer()->SendChatTarget(ClientId, "该推进器组不可操作");
		return true;
	}
	m_apPlayerOperatingWinch[ClientId] = nullptr;
	m_apPlayerOperatingThruster[ClientId] = pThruster;
	m_aPlayerDrivingSeatMode[ClientId] = DRIVINGSEAT_THRUSTER;
	SendImmediateBroadcast(ClientId);
	return true;
}

bool CGameControllerBuilder::GetDrivingSeatSelectedSuitePos(int ClientId, vec2 *pOutPos)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pOutPos)
		return false;
	CBuilderSeat *pSeat = m_apPlayerDrivingSeat[ClientId];
	if(!pSeat || pSeat->IsMarkedForDestroy() || pSeat->GetDriverId() != ClientId)
		return false;

	if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_WINCH)
	{
		CBuilderWinch *pWinch = m_apPlayerOperatingWinch[ClientId];
		std::vector<std::vector<CBuilderWinch *>> vWinchGroups;
		BuildSeatWinchGroups(pSeat, ClientId, vWinchGroups);
		for(const std::vector<CBuilderWinch *> &vGroup : vWinchGroups)
		{
			if(GroupContains(vGroup, pWinch))
				return GetWinchGroupCenter(vGroup, pOutPos);
		}
		return false;
	}
	if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_THRUSTER)
	{
		CBuilderThruster *pThruster = m_apPlayerOperatingThruster[ClientId];
		std::vector<std::vector<CBuilderThruster *>> vThrusterGroups;
		BuildSeatThrusterGroups(pSeat, ClientId, vThrusterGroups);
		for(const std::vector<CBuilderThruster *> &vGroup : vThrusterGroups)
		{
			if(GroupContains(vGroup, pThruster))
				return GetThrusterGroupCenter(vGroup, pOutPos);
		}
		return false;
	}
	if(m_aPlayerDrivingSeatMode[ClientId] != DRIVINGSEAT_MENU)
		return false;

	std::vector<std::vector<CBuilderWinch *>> vWinchGroups;
	std::vector<std::vector<CBuilderThruster *>> vThrusterGroups;
	BuildSeatWinchGroups(pSeat, ClientId, vWinchGroups);
	BuildSeatThrusterGroups(pSeat, ClientId, vThrusterGroups);
	const int WinchGroupCount = (int)vWinchGroups.size();
	const int ThrusterGroupCount = (int)vThrusterGroups.size();
	if(WinchGroupCount + ThrusterGroupCount <= 0)
		return false;

	const int Index = std::clamp(m_aPlayerDrivingSeatSelectedIndex[ClientId], 0, WinchGroupCount + ThrusterGroupCount - 1);
	if(Index < WinchGroupCount)
		return GetWinchGroupCenter(vWinchGroups[Index], pOutPos);

	return GetThrusterGroupCenter(vThrusterGroups[Index - WinchGroupCount], pOutPos);
}

void CGameControllerBuilder::SnapDrivingSeatSelectedSuiteMarker(int SnappingClient)
{
	if(SnappingClient < 0 || SnappingClient >= MAX_CLIENTS || m_aPlayerDrivingSeatMarkerId[SnappingClient] < 0)
		return;

	vec2 Pos;
	if(!GetDrivingSeatSelectedSuitePos(SnappingClient, &Pos))
		return;

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	GameServer()->SnapPickup(Ctx, m_aPlayerDrivingSeatMarkerId[SnappingClient], Pos + vec2(0.0f, -28.0f), POWERUP_ARMOR, 0, 0, 0);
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
	if(!CanCreatePhysicalGroup(ClientId, true))
		return false;
	std::vector<vec2> vLocalCells;
	vLocalCells.reserve(Group.size());
	for(CBuilderBlock *pGroupBlock : Group)
		vLocalCells.push_back(pGroupBlock->GetPos() - Pos);
	CPhysicalBlock *pPhysicalBlock = new CPhysicalBlock(&GameServer()->m_World, Pos, OwnerId, pBlock->GetBlockType(), vLocalCells);
	AttachNearbyWinchesToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbySeatsToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbyThrustersToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbyWheelsToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbyHingesToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbySlidersToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	AttachNearbySignalsToPhysicalBlock(ClientId, Group, pPhysicalBlock);
	RefreshBuilderBlockAnchorsToPhysicalBlock(Group, pPhysicalBlock);

	static const int dx[] = {0, 1, 0, -1};
	static const int dy[] = {-1, 0, 1, 0};
	std::set<CBuilderBlock *> DirtyNeighbors;
	for(CBuilderBlock *pGroupBlock : Group)
	{
		const int gx = (int)pGroupBlock->GetPos().x / 32;
		const int gy = (int)pGroupBlock->GetPos().y / 32;
		for(int i = 0; i < 4; i++)
		{
			CBuilderBlock *pNeighbor = GetBlockAtGridForType(gx + dx[i], gy + dy[i], pGroupBlock->GetBlockType());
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

CPhysicalBlock *CGameControllerBuilder::IntersectPhysicalBlock(int ClientId, vec2 From, vec2 To, vec2 *pOutHit)
{
	CPhysicalBlock *pBestBlock = nullptr;
	vec2 BestHit = To;
	float BestDistSq = std::numeric_limits<float>::max();
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG); pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
			continue;
		if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			continue;
		vec2 HitPos;
		if(!pBlock->IntersectRopeSegment(From, To, &HitPos))
			continue;
		const float DistSq = length_squared(HitPos - From);
		if(DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			BestHit = HitPos;
			pBestBlock = pBlock;
		}
	}
	if(pBestBlock && pOutHit)
		*pOutHit = BestHit;
	return pBestBlock;
}

bool CGameControllerBuilder::CanMovePhysicalBlock(int ClientId, CPhysicalBlock *pBlock, bool Notify)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pBlock || pBlock->IsMarkedForDestroy())
		return false;
	if(pBlock->IsBeingMoved())
		return false;
	if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
		return false;

	if(length(pBlock->GetVelocity()) > 0.20f || absolute(pBlock->GetAngularVelocity()) > 0.015f)
	{
		if(Notify)
			GameServer()->SendChatTarget(ClientId, "还在动");
		return false;
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(!pHinge->IsMarkedForDestroy() && pHinge->IsAttachedToPhysicalBlock(pBlock))
			{
				if(Notify)
					GameServer()->SendChatTarget(ClientId, "有连接");
				return false;
			}
			continue;
		}
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(!pWheel->IsMarkedForDestroy() && pWheel->GetAttachedPhysicalBlock() == pBlock)
			{
				if(Notify)
					GameServer()->SendChatTarget(ClientId, "有连接");
				return false;
			}
		}
	}

	auto AnchorTouchesBlock = [pBlock](const SBuilderRopeAnchor &Anchor) {
		if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && Anchor.m_pBlock == pBlock)
			return true;
		if(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch && Anchor.m_pWinch->GetAttachedPhysicalBlock() == pBlock)
			return true;
		if(Anchor.m_Type == ERopeAnchorType::HINGE && Anchor.m_pHinge && Anchor.m_pHinge->IsAttachedToPhysicalBlock(pBlock))
			return true;
		return false;
	};
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(!pRope || pRope->IsMarkedForDestroy())
			continue;
		if(AnchorTouchesBlock(pRope->GetAnchorA()) || AnchorTouchesBlock(pRope->GetAnchorB()))
		{
			if(Notify)
				GameServer()->SendChatTarget(ClientId, "有连接");
			return false;
		}
	}

	return true;
}

CPhysicalBlock *CGameControllerBuilder::GetHoveredPhysicalBlock(int ClientId, CCharacter *pChr, vec2 *pOutMousePos)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChr)
		return nullptr;

	const vec2 TargetOffset = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
	const float MaxReach = pChr->Tuning()->m_LaserReach + 64.0f;
	if(length_squared(TargetOffset) <= 0.0001f || length_squared(TargetOffset) > MaxReach * MaxReach)
		return nullptr;
	const vec2 MousePos = pChr->GetPos() + TargetOffset;
	if(pOutMousePos)
		*pOutMousePos = MousePos;

	CPhysicalBlock *pBestBlock = nullptr;
	float BestDistSq = std::numeric_limits<float>::max();
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy() || pBlock->IsBeingMoved())
			continue;
		if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			continue;
		if(!pBlock->ContainsPoint(MousePos))
			continue;

		const float DistSq = length_squared(pBlock->GetPos() - MousePos);
		if(DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			pBestBlock = pBlock;
		}
	}
	return pBestBlock;
}

void CGameControllerBuilder::TickLaserMoveTool(int ClientId, CCharacter *pChr)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChr)
		return;

	CPhysicalBlock *pBlock = m_apPlayerMovingPhysicalBlock[ClientId];
	if(!pBlock)
		return;
	if(pBlock->IsMarkedForDestroy() || !pBlock->IsBeingMoved() || pBlock->GetMoveOwnerId() != ClientId)
	{
		m_apPlayerMovingPhysicalBlock[ClientId] = nullptr;
		SendImmediateBroadcast(ClientId);
		return;
	}

	int NextPresses = 0;
	int PrevPresses = 0;
	pChr->ConsumeWeaponWheelInput(&NextPresses, &PrevPresses);
	if(NextPresses > 0 && NextPresses < 128)
		m_aPlayerMovingBlockAngle[ClientId] += NextPresses * (pi / 36.0f);
	if(PrevPresses > 0 && PrevPresses < 128)
		m_aPlayerMovingBlockAngle[ClientId] -= PrevPresses * (pi / 36.0f);
	if(!std::isfinite(m_aPlayerMovingBlockAngle[ClientId]))
	{
		CancelMovingPhysicalBlock(ClientId, true);
		return;
	}

	vec2 TargetOffset = vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY);
	const float MaxReach = pChr->Tuning()->m_LaserReach + 64.0f;
	if(!BuilderFiniteVec(TargetOffset) || !std::isfinite(MaxReach) || MaxReach <= 0.0f)
	{
		CancelMovingPhysicalBlock(ClientId, true);
		return;
	}
	if(length_squared(TargetOffset) <= 0.0001f)
		return;
	if(length_squared(TargetOffset) > MaxReach * MaxReach)
		TargetOffset = normalize(TargetOffset) * MaxReach;
	const vec2 MousePos = pChr->GetPos() + TargetOffset;
	const vec2 TargetPos = MousePos + m_aPlayerMovingBlockOffset[ClientId];
	if(!BuilderFiniteVec(TargetPos))
	{
		CancelMovingPhysicalBlock(ClientId, true);
		return;
	}
	pBlock->UpdateBuilderMove(TargetPos, m_aPlayerMovingBlockAngle[ClientId]);
}

bool CGameControllerBuilder::HandleLaserMoveToolFire(CCharacter *pChr)
{
	if(!pChr || !pChr->GetPlayer())
		return false;
	const int ClientId = pChr->GetPlayer()->GetCid();
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE || m_aPlayerSuppressPlacementUntilFireRelease[ClientId])
		return true;

	CPhysicalBlock *pMovingBlock = m_apPlayerMovingPhysicalBlock[ClientId];
	if(pMovingBlock)
	{
		TickLaserMoveTool(ClientId, pChr);
		if(pMovingBlock->IsMarkedForDestroy() || !pMovingBlock->IsBeingMoved())
		{
			m_apPlayerMovingPhysicalBlock[ClientId] = nullptr;
			return true;
		}
		if(!pMovingBlock->CanMoveTo(pMovingBlock->GetPos(), pMovingBlock->GetAngle(), ClientId))
		{
			GameServer()->SendChatTarget(ClientId, "挡住了");
			GameServer()->CreateSound(pChr->GetPos(), SOUND_LASER_FIRE, pChr->TeamMask());
			SendImmediateBroadcast(ClientId);
			return true;
		}

		pMovingBlock->EndBuilderMove(true);
		m_apPlayerMovingPhysicalBlock[ClientId] = nullptr;
		GameServer()->CreateHammerHit(pMovingBlock->GetPos(), pChr->TeamMask());
		GameServer()->CreateSound(pChr->GetPos(), SOUND_LASER_FIRE, pChr->TeamMask());
		SendImmediateBroadcast(ClientId);
		return true;
	}

	vec2 MousePos;
	CPhysicalBlock *pBlock = GetHoveredPhysicalBlock(ClientId, pChr, &MousePos);
	if(!pBlock)
	{
		GameServer()->CreateSound(pChr->GetPos(), SOUND_LASER_FIRE, pChr->TeamMask());
		return true;
	}
	if(!CanMovePhysicalBlock(ClientId, pBlock, true))
	{
		GameServer()->CreateSound(pChr->GetPos(), SOUND_LASER_FIRE, pChr->TeamMask());
		return true;
	}

	m_apPlayerMovingPhysicalBlock[ClientId] = pBlock;
	m_aPlayerMovingBlockOffset[ClientId] = pBlock->GetPos() - MousePos;
	m_aPlayerMovingBlockStartPos[ClientId] = pBlock->GetPos();
	m_aPlayerMovingBlockStartAngle[ClientId] = pBlock->GetAngle();
	m_aPlayerMovingBlockAngle[ClientId] = pBlock->GetAngle();
	pBlock->BeginBuilderMove(ClientId);
	pBlock->UpdateBuilderMove(pBlock->GetPos(), pBlock->GetAngle());
	GameServer()->CreateHammerHit(pBlock->GetPos(), pChr->TeamMask());
	GameServer()->CreateSound(pChr->GetPos(), SOUND_LASER_FIRE, pChr->TeamMask());
	SendImmediateBroadcast(ClientId);
	return true;
}

void CGameControllerBuilder::CancelMovingPhysicalBlock(int ClientId, bool Notify)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CPhysicalBlock *pBlock = m_apPlayerMovingPhysicalBlock[ClientId];
	m_apPlayerMovingPhysicalBlock[ClientId] = nullptr;
	if(!pBlock || pBlock->IsMarkedForDestroy())
		return;
	if(pBlock->IsBeingMoved() && pBlock->GetMoveOwnerId() == ClientId)
	{
		pBlock->UpdateBuilderMove(m_aPlayerMovingBlockStartPos[ClientId], m_aPlayerMovingBlockStartAngle[ClientId]);
		pBlock->EndBuilderMove(true);
	}
	(void)Notify;
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::SnapLaserMoveMarker(int SnappingClient)
{
	if(SnappingClient < 0 || SnappingClient >= MAX_CLIENTS || m_aPlayerMoveMarkerId[SnappingClient] < 0)
		return;
	if(!AreBuildToolsEnabled(SnappingClient) || m_aPlayerLaserTool[SnappingClient] != LASERTOOL_MOVE || m_apPlayerMovingPhysicalBlock[SnappingClient])
		return;

	CPlayer *pPlayer = GameServer()->m_apPlayers[SnappingClient];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	if(!pChr || pChr->GetActiveWeapon() != WEAPON_LASER || m_aPlayerSelectionStage[SnappingClient] != SELECTSTAGE_NONE)
		return;

	CPhysicalBlock *pBlock = GetHoveredPhysicalBlock(SnappingClient, pChr, nullptr);
	if(!pBlock)
		return;
	if(!CanMovePhysicalBlock(SnappingClient, pBlock, false))
		return;

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const vec2 MarkerPos = pBlock->GetPos() + vec2(0.0f, -pBlock->GetSize().y * 0.5f - 28.0f);
	GameServer()->SnapPickup(Ctx, m_aPlayerMoveMarkerId[SnappingClient], MarkerPos, POWERUP_HEALTH, 0, 0, 0);
}

vec2 CGameControllerBuilder::SnapToBuilderGrid(vec2 Pos) const
{
	return vec2(floor(Pos.x / 32.0f) * 32.0f + 16.0f, floor(Pos.y / 32.0f) * 32.0f + 16.0f);
}

bool CGameControllerBuilder::CanRestorePhysicalShapeAt(int ClientId, CPhysicalBlock *pBlock, vec2 AnchorPos, std::vector<vec2> *pvOutCells)
{
	if(!pBlock || (pBlock->GetBlockType() != 0 && pBlock->GetBlockType() != 2))
		return false;

	std::set<uint64_t> UsedCells;
	std::vector<vec2> vCells;
	vCells.reserve(pBlock->GetLocalCells().size());

	for(vec2 LocalCell : pBlock->GetLocalCells())
	{
		const vec2 CellPos = SnapToBuilderGrid(AnchorPos + LocalCell);
		const int Gx = (int)floor(CellPos.x / 32.0f);
		const int Gy = (int)floor(CellPos.y / 32.0f);
		const uint64_t Key = GridKey(Gx, Gy);
		if(UsedCells.find(Key) != UsedCells.end())
			return false;
		UsedCells.insert(Key);

		if(CellPos.x < 0.0f || CellPos.y < 0.0f ||
			CellPos.x >= GameServer()->Collision()->GetWidth() * 32.0f ||
			CellPos.y >= GameServer()->Collision()->GetHeight() * 32.0f)
			return false;
		CBuilderBlock *pExistingBlock = GetBlockAtGrid(Gx, Gy);
		CBuilderHinge *pHinge = GetHingeAtGrid(Gx, Gy);
		bool IsHingeLayerRestore = CanPlaceHingeOverlayBlock(CellPos, ClientId, pBlock->GetBlockType());
		if(!IsHingeLayerRestore && pHinge && pHinge->IsAttachedToPhysicalBlock(pBlock) && pExistingBlock &&
			pExistingBlock->IsPlaced() && !pExistingBlock->IsMarkedForDestroy() &&
			(pExistingBlock->GetBlockType() == 0 || pExistingBlock->GetBlockType() == 2) &&
			pExistingBlock->GetBlockType() != pBlock->GetBlockType() &&
			IsBlockVisibleTo(pExistingBlock->GetOwnerId(), ClientId))
		{
			IsHingeLayerRestore = true;
		}
		if(GameServer()->Collision()->TestBox(CellPos, vec2(28.0f, 28.0f)) && !IsHingeLayerRestore)
			return false;
		if(pExistingBlock && !IsHingeLayerRestore)
			return false;
		if(GetFlowingFreezeAtGrid(Gx, Gy))
			return false;
		if(!CanPlaceBlockAt(CellPos, ClientId))
			return false;

		for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG); pEnt; pEnt = pEnt->TypeNext())
		{
			CPhysicalBlock *pOtherBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
			if(!pOtherBlock || pOtherBlock == pBlock || pOtherBlock->IsMarkedForDestroy())
				continue;
			if(pOtherBlock->BlocksFlowAtGrid(Gx, Gy))
				return false;
		}

		vCells.push_back(CellPos);
	}

	if(pvOutCells)
		*pvOutCells = vCells;
	return !vCells.empty();
}

bool CGameControllerBuilder::FindDephysicalizeRestoreCells(int ClientId, CPhysicalBlock *pBlock, vec2 *pOutAnchor, std::vector<vec2> *pvOutCells)
{
	if(!pBlock)
		return false;
	const int MaxCells = std::clamp(g_Config.m_SvBuilderDephysicalizeMaxCells, 1, 512);
	if((int)pBlock->GetLocalCells().size() > MaxCells)
		return false;

	const vec2 SearchCenter = SnapToBuilderGrid(pBlock->GetPos());
	const int SearchRadius = std::clamp(g_Config.m_SvBuilderDephysicalizeSearchRadius, 0, 32);
	for(int Radius = 0; Radius <= SearchRadius; Radius++)
	{
		bool Found = false;
		float BestDistSq = std::numeric_limits<float>::max();
		vec2 BestAnchor = SearchCenter;
		std::vector<vec2> vBestCells;

		for(int Dy = -Radius; Dy <= Radius; Dy++)
		{
			for(int Dx = -Radius; Dx <= Radius; Dx++)
			{
				if(Radius > 0 && std::abs(Dx) != Radius && std::abs(Dy) != Radius)
					continue;
				const vec2 CandidateAnchor = SearchCenter + vec2(Dx * 32.0f, Dy * 32.0f);
				std::vector<vec2> vCandidateCells;
				if(!CanRestorePhysicalShapeAt(ClientId, pBlock, CandidateAnchor, &vCandidateCells))
					continue;
				const float DistSq = length_squared(CandidateAnchor - pBlock->GetPos());
				if(DistSq < BestDistSq)
				{
					Found = true;
					BestDistSq = DistSq;
					BestAnchor = CandidateAnchor;
					vBestCells = vCandidateCells;
				}
			}
		}

		if(Found)
		{
			if(pOutAnchor)
				*pOutAnchor = BestAnchor;
			if(pvOutCells)
				*pvOutCells = vBestCells;
			return true;
		}
	}
	return false;
}

bool CGameControllerBuilder::TryDephysicalizeBlock(int ClientId, CPhysicalBlock *pBlock, int *pRestoredBlocks)
{
	if(!pBlock || pBlock->IsMarkedForDestroy() || (pBlock->GetBlockType() != 0 && pBlock->GetBlockType() != 2))
		return false;
	if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
		return false;

	vec2 RestoreAnchor;
	std::vector<vec2> vRestoreCells;
	if(!FindDephysicalizeRestoreCells(ClientId, pBlock, &RestoreAnchor, &vRestoreCells))
	{
		GameServer()->SendChatTarget(ClientId, "附近没有足够空位还原物理组");
		return false;
	}

	struct SSuiteRestore
	{
		CBuilderWinch *m_pWinch = nullptr;
		CBuilderSeat *m_pSeat = nullptr;
		CBuilderThruster *m_pThruster = nullptr;
		CBuilderWheel *m_pWheel = nullptr;
		CBuilderSlider *m_pSlider = nullptr;
		CBuilderSignal *m_pSignal = nullptr;
		vec2 m_LocalAnchor = vec2(0.0f, 0.0f);
		vec2 m_LocalDir = vec2(-1.0f, 0.0f);
	};
	std::vector<SSuiteRestore> vSuites;
	std::vector<CBuilderHinge *> vHinges;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt))
		{
			if(pWinch->GetAttachedPhysicalBlock() == pBlock)
			{
				SSuiteRestore Restore;
				Restore.m_pWinch = pWinch;
				Restore.m_LocalAnchor = pBlock->WorldToLocalAnchor(pWinch->GetAttachPos());
				vSuites.push_back(Restore);
			}
			continue;
		}
		if(CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt))
		{
			if(pSeat->GetAttachedPhysicalBlock() == pBlock)
			{
				SSuiteRestore Restore;
				Restore.m_pSeat = pSeat;
				Restore.m_LocalAnchor = pBlock->WorldToLocalAnchor(pSeat->GetAttachPos());
				vSuites.push_back(Restore);
			}
			continue;
		}
		if(CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt))
		{
			if(pThruster->GetAttachedPhysicalBlock() == pBlock)
			{
				SSuiteRestore Restore;
				Restore.m_pThruster = pThruster;
				Restore.m_LocalAnchor = pBlock->WorldToLocalAnchor(pThruster->GetAttachPos());
				Restore.m_LocalDir = pThruster->GetLocalThrustDir();
				vSuites.push_back(Restore);
			}
			continue;
		}
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(pWheel->GetAttachedPhysicalBlock() == pBlock)
			{
				SSuiteRestore Restore;
				Restore.m_pWheel = pWheel;
				Restore.m_LocalAnchor = pBlock->WorldToLocalAnchor(pWheel->GetAttachPos());
				vSuites.push_back(Restore);
			}
			continue;
		}
		if(CBuilderSlider *pSlider = dynamic_cast<CBuilderSlider *>(pEnt))
		{
			if(pSlider->GetAttachedPhysicalBlock() == pBlock)
			{
				SSuiteRestore Restore;
				Restore.m_pSlider = pSlider;
				Restore.m_LocalAnchor = pBlock->WorldToLocalAnchor(pSlider->GetAttachPos());
				vSuites.push_back(Restore);
			}
			continue;
		}
		if(CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt))
		{
			if(pSignal->GetAttachedPhysicalBlock() == pBlock)
			{
				SSuiteRestore Restore;
				Restore.m_pSignal = pSignal;
				Restore.m_LocalAnchor = pBlock->WorldToLocalAnchor(pSignal->GetAttachPos());
				vSuites.push_back(Restore);
			}
			continue;
		}
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(pHinge->IsAttachedToPhysicalBlock(pBlock))
				vHinges.push_back(pHinge);
		}
	}

	std::vector<CBuilderBlock *> vNewBlocks;
	vNewBlocks.reserve(vRestoreCells.size());
	std::unordered_map<uint64_t, CBuilderBlock *> RestoredBlockGrid;
	std::set<CBuilderBlock *> DirtyNeighbors;
	const int OwnerId = pBlock->GetOwnerId();
	const int BlockType = pBlock->GetBlockType();
	for(vec2 CellPos : vRestoreCells)
	{
		CBuilderBlock *pNewBlock = new CBuilderBlock(&GameServer()->m_World, CellPos, OwnerId, BlockType);
		pNewBlock->SetState(CPreviewableEntity::STATE_PLACED);
		if(!OnBuilderBlockPlaced(OwnerId, CellPos, pNewBlock))
		{
			pNewBlock->Reset();
			for(CBuilderBlock *pRollbackBlock : vNewBlocks)
				pRollbackBlock->Reset();
			return false;
		}
		RegisterBlock(pNewBlock);
		const int Gx = (int)floor(CellPos.x / 32.0f);
		const int Gy = (int)floor(CellPos.y / 32.0f);
		RestoredBlockGrid[GridKey(Gx, Gy)] = pNewBlock;
		vNewBlocks.push_back(pNewBlock);
	}

	static const int aDx[] = {0, 1, 0, -1};
	static const int aDy[] = {-1, 0, 1, 0};
	for(vec2 CellPos : vRestoreCells)
	{
		const int Gx = (int)floor(CellPos.x / 32.0f);
		const int Gy = (int)floor(CellPos.y / 32.0f);
		for(int i = 0; i < 4; i++)
		{
			CBuilderBlock *pNeighbor = GetBlockAtGrid(Gx + aDx[i], Gy + aDy[i]);
			if(pNeighbor && pNeighbor->IsPlaced() && !pNeighbor->IsMarkedForDestroy())
				DirtyNeighbors.insert(pNeighbor);
		}
	}

	for(const SSuiteRestore &Restore : vSuites)
	{
		const vec2 AttachPos = SnapToBuilderGrid(RestoreAnchor + Restore.m_LocalAnchor);
		if(Restore.m_pWinch && !Restore.m_pWinch->IsMarkedForDestroy())
			Restore.m_pWinch->DetachFromPhysicalBlock(AttachPos);
		if(Restore.m_pSeat && !Restore.m_pSeat->IsMarkedForDestroy())
			Restore.m_pSeat->DetachFromPhysicalBlock(AttachPos);
		if(Restore.m_pThruster && !Restore.m_pThruster->IsMarkedForDestroy())
			Restore.m_pThruster->DetachFromPhysicalBlock(AttachPos, Restore.m_LocalDir);
		if(Restore.m_pWheel && !Restore.m_pWheel->IsMarkedForDestroy())
			Restore.m_pWheel->DetachFromPhysicalBlock(AttachPos);
		if(Restore.m_pSlider && !Restore.m_pSlider->IsMarkedForDestroy())
			Restore.m_pSlider->DetachFromPhysicalBlock(AttachPos);
		if(Restore.m_pSignal && !Restore.m_pSignal->IsMarkedForDestroy())
			Restore.m_pSignal->DetachFromPhysicalBlock(AttachPos);
	}

	for(CBuilderHinge *pHinge : vHinges)
	{
		if(!pHinge || pHinge->IsMarkedForDestroy())
			continue;
		const vec2 HingeCell = SnapToBuilderGrid(RestoreAnchor + pBlock->WorldToLocalAnchor(pHinge->GetAnchorPos()));
		const uint64_t Key = PosToGridKey(HingeCell);
		auto RestoredIt = RestoredBlockGrid.find(Key);
		CBuilderBlock *pRestoredBlock = RestoredIt != RestoredBlockGrid.end() ? RestoredIt->second : nullptr;
		pHinge->DetachFromPhysicalBlock(pBlock, pRestoredBlock);

		CBuilderBlock *pBaseBlock = pHinge->GetBaseBlock();
		CBuilderBlock *pOverlayBlock = pHinge->GetOverlayBlock();
		if(pBaseBlock)
			m_HingeBaseBlockGrid[Key] = pBaseBlock;
		else
			m_HingeBaseBlockGrid.erase(Key);
		if(pOverlayBlock)
			m_HingeOverlayBlockGrid[Key] = pOverlayBlock;
		else
			m_HingeOverlayBlockGrid.erase(Key);
		if(pOverlayBlock)
		{
			m_BlockGrid[Key] = pOverlayBlock;
			if(pBaseBlock)
				RemoveDoorForBlock(pBaseBlock);
			if(pOverlayBlock->HasCollision())
				CreateDoorForBlock(pOverlayBlock);
		}
		else if(pBaseBlock)
		{
			m_BlockGrid[Key] = pBaseBlock;
			if(pBaseBlock->HasCollision())
				CreateDoorForBlock(pBaseBlock);
		}
	}

	for(CBuilderBlock *pNeighbor : DirtyNeighbors)
		MarkBlockGroupDirty(pNeighbor);
	SetBlockGroupsDirty();
	pBlock->Reset();
	if(pRestoredBlocks)
		*pRestoredBlocks = (int)vNewBlocks.size();
	dbg_msg("builder", "Player %d dephysicalized block group (%d blocks)", ClientId, (int)vNewBlocks.size());
	return true;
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
    else if(IsInSpectatorBuildMode(ClientId))
    {
        CreateSpectatorBuilderBlockPreview(ClientId);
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

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreateGrenadeToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderHingePlaced(int ClientId, vec2 Pos, CBuilderHinge *pHinge)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pHinge)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pHinge), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderSliderPlaced(int ClientId, vec2 Pos, CBuilderSlider *pSlider)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pSlider)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pSlider), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreatePhysicalToolPreview(ClientId);
	return true;
}

bool CGameControllerBuilder::OnBuilderSignalPlaced(int ClientId, vec2 Pos, CBuilderSignal *pSignal)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pSignal)
		return false;

	auto &vpEntities = m_vpPlayerPreviewEntities[ClientId];
	vpEntities.erase(std::remove(vpEntities.begin(), vpEntities.end(), pSignal), vpEntities.end());
	m_aPlayerLastPlacePos[ClientId] = Pos;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;

	GameServer()->CreateHammerHit(Pos);

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->GetCharacter() && pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE && m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_NONE)
		CreateSignalToolPreview(ClientId);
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
}

void CGameControllerBuilder::OnBuilderHingeDestroyed(CBuilderHinge *pHinge)
{
	if(!pHinge)
		return;
}

void CGameControllerBuilder::OnBuilderSliderDestroyed(CBuilderSlider *pSlider)
{
	if(!pSlider)
		return;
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
    if(!AreBuildToolsEnabled(ClientId))
        return;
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
	if(!AreBuildToolsEnabled(ClientId))
		return;
    if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_NONE)
    {
        ExitSelectionMode(ClientId);
        return;
    }

    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
    CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
    if(pChr && pChr->GetActiveWeapon() == WEAPON_SHOTGUN)
    {
        m_aPlayerRopeStyle[ClientId] = (m_aPlayerRopeStyle[ClientId] + 1) % NUM_ROPESTYLES;
        m_aPlayerHasRopeAnchor[ClientId] = false;
        m_aPlayerRopeAnchor[ClientId] = SBuilderRopeAnchor();
        SendImmediateBroadcast(ClientId);
        return;
    }
    if(pChr && pChr->GetActiveWeapon() == WEAPON_GRENADE)
    {
        EnterToolCategorySelectionMode(ClientId);
        return;
    }
    if(pChr && pChr->GetActiveWeapon() == WEAPON_LASER)
    {
        if(m_apPlayerMovingPhysicalBlock[ClientId])
        {
            CancelMovingPhysicalBlock(ClientId, true);
            return;
        }
        EnterLaserToolSelectionMode(ClientId);
        return;
    }

    if(!AllowBlockSelection(ClientId))
        return;
    EnterSelectionMode(ClientId);
} 

void CGameControllerBuilder::HandleF4Input(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	m_aPlayerBuildToolsEnabled[ClientId] = !m_aPlayerBuildToolsEnabled[ClientId];

	if(!m_aPlayerBuildToolsEnabled[ClientId])
	{
		ForceDisableBuildTools(ClientId);
		GameServer()->SendBroadcast("", ClientId);
		GameServer()->SendChatTarget(ClientId, "建筑套件已关闭，武器恢复原功能");
		return;
	}

	GameServer()->SendChatTarget(ClientId, "建筑套件已开启");

	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	if(!pChr)
		return;

	m_aPlayerLastWeapon[ClientId] = -1;
	if(pChr->GetActiveWeapon() == WEAPON_GUN)
		EnterBuildMode(ClientId);
	else if(pChr->GetActiveWeapon() == WEAPON_HAMMER)
		EnterDemolishMode(ClientId);
	else if(pChr->GetActiveWeapon() == WEAPON_GRENADE)
	{
		ClearPlayerPreviewEntities(ClientId);
		CreateGrenadeToolPreview(ClientId);
		SendImmediateBroadcast(ClientId);
	}
	else
		SendImmediateBroadcast(ClientId);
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
            CreateGrenadeToolPreview(ClientId);
    }
      
    // 发送退出选择模式提示  
    m_aPlayerBroadcastTick[ClientId] = 0;  
    HandlePlayerBroadcast(ClientId);  
      
    dbg_msg("builder", "Player %d exited selection mode", ClientId);  
}

void CGameControllerBuilder::EnterToolCategorySelectionMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_TOOL_CATEGORY;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	ClearPlayerPreviewEntities(ClientId);
	CreateToolCategorySelectionPreview(ClientId);
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::CreateToolCategorySelectionPreview(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	ClearPlayerPreviewEntities(ClientId);
	const vec2 PlayerPos = m_aPlayerLockedPosition[ClientId];
	const float Radius = 165.0f;
	const float StartAngle = -105.0f;
	for(int Category = 0; Category < NUM_GRENADETOOL_CATEGORIES; Category++)
	{
		const float Angle = (StartAngle + Category * 30.0f) * pi / 180.0f;
		const vec2 SelectorPos = PlayerPos + vec2(cos(Angle) * Radius, sin(Angle) * Radius);
		CToolCategorySelector *pSelector = new CToolCategorySelector(&GameServer()->m_World, SelectorPos, ClientId, Category);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSelector);
	}
}

void CGameControllerBuilder::OnToolCategorySelected(int ClientId, int Category)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(Category < 0 || Category >= NUM_GRENADETOOL_CATEGORIES)
		Category = GRENADETOOL_PHYSICAL;
	m_aPlayerGrenadeToolCategory[ClientId] = Category;
	if(Category == GRENADETOOL_SIGNAL)
		EnterSignalToolSelectionMode(ClientId);
	else
		EnterPhysicalToolSelectionMode(ClientId);
}

int CGameControllerBuilder::GetHoveredToolCategory(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		CToolCategorySelector *pSelector = dynamic_cast<CToolCategorySelector *>(pEntity);
		if(pSelector && pSelector->IsHovered())
			return pSelector->GetCategory();
	}
	return -1;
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
	const float StartAngle = -90.0f - (NUM_PHYSICALTOOLS - 1) * 15.0f;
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
	m_aPlayerGrenadeToolCategory[ClientId] = GRENADETOOL_PHYSICAL;
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	if(Tool == PHYSICALTOOL_THRUSTER)
	{
		m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_THRUSTER_DIRECTION;
		m_aPlayerPendingThrusterDirection[ClientId] = m_aPlayerThrusterDirection[ClientId];
		CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
		CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
		m_aPlayerPrevHookInput[ClientId] = pChr ? (pChr->GetCore().m_Input.m_Hook & 1) : 0;
		ClearPlayerPreviewEntities(ClientId);
		SendImmediateBroadcast(ClientId);
		return;
	}
	if(Tool == PHYSICALTOOL_SLIDER)
	{
		m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_SLIDER_AXIS;
		m_aPlayerPendingSliderAxis[ClientId] = m_aPlayerSliderAxis[ClientId];
		CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
		CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
		m_aPlayerPrevHookInput[ClientId] = pChr ? (pChr->GetCore().m_Input.m_Hook & 1) : 0;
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
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_HINGE)
		return "铰链";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_SLIDER)
		return "滑轨";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_WEIGHT)
		return "感压板";
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerPhysicalTool[ClientId] == PHYSICALTOOL_ROTOR)
		return "转轴";
	return "铰轮";
}

void CGameControllerBuilder::EnterSignalToolSelectionMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_SIGNAL_TOOL;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	ClearPlayerPreviewEntities(ClientId);
	CreateSignalToolSelectionPreview(ClientId);
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::CreateSignalToolSelectionPreview(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	ClearPlayerPreviewEntities(ClientId);
	const vec2 PlayerPos = m_aPlayerLockedPosition[ClientId];
	const float Radius = 245.0f;
	const float AngleStep = NUM_SIGNALTOOLS > 10 ? 360.0f / NUM_SIGNALTOOLS : 30.0f;
	const float StartAngle = -90.0f - (NUM_SIGNALTOOLS - 1) * AngleStep * 0.5f;
	for(int Tool = 0; Tool < NUM_SIGNALTOOLS; Tool++)
	{
		const float Angle = (StartAngle + Tool * AngleStep) * pi / 180.0f;
		const vec2 SelectorPos = PlayerPos + vec2(cos(Angle) * Radius, sin(Angle) * Radius);
		CSignalToolSelector *pSelector = new CSignalToolSelector(&GameServer()->m_World, SelectorPos, ClientId, Tool);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSelector);
	}
}

void CGameControllerBuilder::OnSignalToolSelected(int ClientId, int Tool)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(Tool < 0 || Tool >= NUM_SIGNALTOOLS)
		Tool = SIGNALTOOL_PRESSURE;
	m_aPlayerSignalTool[ClientId] = Tool;
	m_aPlayerGrenadeToolCategory[ClientId] = GRENADETOOL_SIGNAL;
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	ExitSelectionMode(ClientId);
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;
}

int CGameControllerBuilder::GetHoveredSignalTool(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		CSignalToolSelector *pSelector = dynamic_cast<CSignalToolSelector *>(pEntity);
		if(pSelector && pSelector->IsHovered())
			return pSelector->GetTool();
	}
	return -1;
}

const char *CGameControllerBuilder::GetSignalToolName(int Tool) const
{
	if(Tool == SIGNALTOOL_SWITCH)
		return "开关";
	if(Tool == SIGNALTOOL_BUTTON)
		return "按钮";
	if(Tool == SIGNALTOOL_SPLITTER)
		return "分线器";
	if(Tool == SIGNALTOOL_INVERTER)
		return "反相器";
	if(Tool == SIGNALTOOL_REPEATER)
		return "中继器";
	if(Tool == SIGNALTOOL_THRESHOLD)
		return "阈值器";
	if(Tool == SIGNALTOOL_REGULATOR)
		return "稳压器";
	if(Tool == SIGNALTOOL_DISPLAY)
		return "显示器";
	if(Tool == SIGNALTOOL_CAPACITOR)
		return "电容器";
	if(Tool == SIGNALTOOL_RESISTOR)
		return "电阻器";
	if(Tool == SIGNALTOOL_PULSE)
		return "脉冲器";
	if(Tool == SIGNALTOOL_CLOCK)
		return "时钟";
	if(Tool == SIGNALTOOL_DISTANCE_SENSOR)
		return "距离";
	if(Tool == SIGNALTOOL_VELOCITY_SENSOR)
		return "速度";
	if(Tool == SIGNALTOOL_ANGLE_SENSOR)
		return "角度";
	if(Tool == SIGNALTOOL_RANDOMIZER)
		return "随机";
	if(Tool == SIGNALTOOL_LATCH)
		return "锁存";
	return "感压器";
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
        Style = ROPETOOLMODE_ROPE;

    m_aPlayerRopeStyle[ClientId] = Style;
    m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
    ExitSelectionMode(ClientId);
    m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;
}

void CGameControllerBuilder::OnBlockTypeSelected(int ClientId, int BlockType)    
{    
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)    
        return;    

	if(BlockType == BLOCK_SELECTOR_BLUEPRINT)
	{
		EnterBlueprintSelectionMode(ClientId);
		return;
	}
            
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

void CGameControllerBuilder::EnterBlueprintSelectionMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	ClearPlayerPreviewEntities(ClientId);
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_BLUEPRINT_SELECT;
	m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	m_aPlayerBlueprintHasFirstCorner[ClientId] = false;
	m_aPlayerBlueprintPlaceName[ClientId].clear();
	m_aPlayerBlueprintPrevFire[ClientId] = pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1;
	m_aPlayerBlueprintPrevHook[ClientId] = pPlayer->GetCharacter()->GetCore().m_Input.m_Hook & 1;
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::CancelBlueprintMode(int ClientId, bool Notify)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
	m_aPlayerBlueprintHasFirstCorner[ClientId] = false;
	m_aPlayerBlueprintPlaceName[ClientId].clear();
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;
	ClearPlayerPreviewEntities(ClientId);
	if(IsInBuildMode(ClientId))
		CreateBuilderBlockPreview(ClientId);
	if(Notify)
		GameServer()->SendChatTarget(ClientId, "蓝图已取消");
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::TickBlueprintTool(int ClientId, CCharacter *pChr)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !pChr)
		return;
	const int Fire = pChr->GetCore().m_Input.m_Fire & 1;
	const int Hook = pChr->GetCore().m_Input.m_Hook & 1;
	const bool FirePressed = Fire && !m_aPlayerBlueprintPrevFire[ClientId];
	const bool HookPressed = Hook && !m_aPlayerBlueprintPrevHook[ClientId];
	const vec2 MousePos = SnapToBuilderGrid(pChr->GetPos() + vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY));

	if(HookPressed)
	{
		m_aPlayerBlueprintPrevFire[ClientId] = Fire;
		m_aPlayerBlueprintPrevHook[ClientId] = Hook;
		CancelBlueprintMode(ClientId, true);
		return;
	}

	if(FirePressed && Server()->Tick() - m_aPlayerSelectionExitTick[ClientId] > Server()->TickSpeed() / 4)
	{
		if(m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_BLUEPRINT_SELECT)
		{
			if(!m_aPlayerBlueprintHasFirstCorner[ClientId])
			{
				m_aPlayerBlueprintCornerA[ClientId] = MousePos;
				m_aPlayerBlueprintCornerB[ClientId] = MousePos;
				m_aPlayerBlueprintHasFirstCorner[ClientId] = true;
				GameServer()->SendChatTarget(ClientId, "蓝图: 再点一个角");
			}
			else
			{
				m_aPlayerBlueprintCornerB[ClientId] = MousePos;
				const int W = (int)(absolute(m_aPlayerBlueprintCornerB[ClientId].x - m_aPlayerBlueprintCornerA[ClientId].x) / 32.0f) + 1;
				const int H = (int)(absolute(m_aPlayerBlueprintCornerB[ClientId].y - m_aPlayerBlueprintCornerA[ClientId].y) / 32.0f) + 1;
				if(W > BLUEPRINT_MAX_WIDTH_CELLS || H > BLUEPRINT_MAX_HEIGHT_CELLS)
				{
					char aBuf[96];
					str_format(aBuf, sizeof(aBuf), "蓝图太大，最大%d x %d格", BLUEPRINT_MAX_WIDTH_CELLS, BLUEPRINT_MAX_HEIGHT_CELLS);
					GameServer()->SendChatTarget(ClientId, aBuf);
				}
				else
				{
					m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_BLUEPRINT_READY;
					GameServer()->SendChatTarget(ClientId, "选区已定，用 /bp save 名字 保存");
				}
			}
			m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
			SendImmediateBroadcast(ClientId);
		}
		else if(m_aPlayerSelectionStage[ClientId] == SELECTSTAGE_BLUEPRINT_PLACE)
		{
			PlaceBlueprint(ClientId, MousePos);
			m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
		}
	}

	m_aPlayerBlueprintPrevFire[ClientId] = Fire;
	m_aPlayerBlueprintPrevHook[ClientId] = Hook;
}

bool CGameControllerBuilder::SaveBlueprintSelection(int ClientId, const char *pName)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	const std::string Name = TrimCopy(pName ? pName : "");
	if(m_aPlayerSelectionStage[ClientId] != SELECTSTAGE_BLUEPRINT_READY)
	{
		GameServer()->SendChatTarget(ClientId, "先用蓝图工具框选区域");
		return false;
	}
	if(!BlueprintNameOk(Name))
	{
		GameServer()->SendChatTarget(ClientId, "蓝图名最多7字，且不能含路径符号");
		return false;
	}
	const std::filesystem::path Path = BlueprintPathForName(Name);
	if(std::filesystem::exists(Path))
	{
		GameServer()->SendChatTarget(ClientId, "这个蓝图名已存在");
		return false;
	}

	const vec2 A = m_aPlayerBlueprintCornerA[ClientId];
	const vec2 B = m_aPlayerBlueprintCornerB[ClientId];
	const vec2 MinPos = vec2(minimum(A.x, B.x), minimum(A.y, B.y));
	const vec2 MaxPos = vec2(maximum(A.x, B.x), maximum(A.y, B.y));
	const int W = (int)((MaxPos.x - MinPos.x) / 32.0f) + 1;
	const int H = (int)((MaxPos.y - MinPos.y) / 32.0f) + 1;
	if(W <= 0 || H <= 0 || W > BLUEPRINT_MAX_WIDTH_CELLS || H > BLUEPRINT_MAX_HEIGHT_CELLS)
	{
		GameServer()->SendChatTarget(ClientId, "蓝图范围超限");
		return false;
	}

	SBlueprintData Data;
	Data.m_Name = Name;
	Data.m_Width = W;
	Data.m_Height = H;

	std::unordered_map<CBuilderWinch *, int> WinchIds;
	std::unordered_map<CBuilderSeat *, int> SeatIds;
	std::unordered_map<CBuilderThruster *, int> ThrusterIds;
	std::unordered_map<CBuilderWheel *, int> WheelIds;
	std::unordered_map<CBuilderHinge *, int> HingeIds;
	std::unordered_map<CBuilderSlider *, int> SliderIds;
	std::unordered_map<CBuilderSignal *, int> SignalIds;
	int NextSuiteId = 1;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderBlock *pBlock = dynamic_cast<CBuilderBlock *>(pEnt);
		if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy())
			continue;
		if(!IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			continue;
		const vec2 Pos = pBlock->GetPos();
		if(Pos.x < MinPos.x || Pos.x > MaxPos.x || Pos.y < MinPos.y || Pos.y > MaxPos.y)
			continue;
		SBlueprintBlock Block;
		Block.m_Dx = (int)((Pos.x - MinPos.x) / 32.0f + 0.5f);
		Block.m_Dy = (int)((Pos.y - MinPos.y) / 32.0f + 0.5f);
		Block.m_Type = pBlock->GetBlockType();
		Block.m_Angle = pBlock->GetAngle();
		Block.m_Force = pBlock->GetForce();
		Data.m_vBlocks.push_back(Block);
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt))
		{
			if(pWinch->IsMarkedForDestroy() || !pWinch->IsPlaced() || !IsBlockVisibleTo(pWinch->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pWinch->GetAttachPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_WINCH;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Data.m_vSuites.push_back(Suite);
			WinchIds[pWinch] = Suite.m_Id;
			continue;
		}
		if(CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt))
		{
			if(pSeat->IsMarkedForDestroy() || !pSeat->IsPlaced() || pSeat->IsAttachedToPhysicalBlock() || !IsBlockVisibleTo(pSeat->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pSeat->GetAttachPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_SEAT;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Data.m_vSuites.push_back(Suite);
			SeatIds[pSeat] = Suite.m_Id;
			continue;
		}
		if(CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt))
		{
			if(pThruster->IsMarkedForDestroy() || !pThruster->IsPlaced() || pThruster->IsAttachedToPhysicalBlock() || !IsBlockVisibleTo(pThruster->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pThruster->GetAttachPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			const vec2 Dir = pThruster->GetThrustDir();
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_THRUSTER;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Suite.m_DirX = Dir.x;
			Suite.m_DirY = Dir.y;
			Suite.m_Value = pThruster->GetForceScale();
			Data.m_vSuites.push_back(Suite);
			ThrusterIds[pThruster] = Suite.m_Id;
			continue;
		}
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(pWheel->IsMarkedForDestroy() || !pWheel->IsPlaced() || pWheel->IsAttachedToPhysicalBlock() || !IsBlockVisibleTo(pWheel->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pWheel->GetAttachPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_WHEEL;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Data.m_vSuites.push_back(Suite);
			WheelIds[pWheel] = Suite.m_Id;
			continue;
		}
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(pHinge->IsMarkedForDestroy() || !pHinge->IsPlaced() || pHinge->GetBlockA() || pHinge->GetBlockB() || !IsBlockVisibleTo(pHinge->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pHinge->GetAnchorPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_HINGE;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Suite.m_Extra = pHinge->IsControlled() ? 1 : 0;
			Data.m_vSuites.push_back(Suite);
			HingeIds[pHinge] = Suite.m_Id;
			continue;
		}
		if(CBuilderSlider *pSlider = dynamic_cast<CBuilderSlider *>(pEnt))
		{
			if(pSlider->IsMarkedForDestroy() || !pSlider->IsPlaced() || pSlider->IsAttachedToPhysicalBlock() || !IsBlockVisibleTo(pSlider->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pSlider->GetAttachPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_SLIDER;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Suite.m_DirX = pSlider->GetAxis().x;
			Suite.m_DirY = pSlider->GetAxis().y;
			Data.m_vSuites.push_back(Suite);
			SliderIds[pSlider] = Suite.m_Id;
			continue;
		}
		if(CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt))
		{
			if(pSignal->IsMarkedForDestroy() || !pSignal->IsPlaced() || pSignal->IsAttachedToPhysicalBlock() || !IsBlockVisibleTo(pSignal->GetOwnerId(), ClientId))
				continue;
			const vec2 Pos = pSignal->GetAttachPos();
			if(!IsBlueprintPointInside(Pos, MinPos, MaxPos))
				continue;
			SBlueprintSuite Suite;
			Suite.m_Id = NextSuiteId++;
			Suite.m_Type = BLUEPRINT_SUITE_SIGNAL;
			Suite.m_Dx = BlueprintCellOffset(Pos.x, MinPos.x);
			Suite.m_Dy = BlueprintCellOffset(Pos.y, MinPos.y);
			Suite.m_Extra = pSignal->GetSignalTool();
			Data.m_vSuites.push_back(Suite);
			SignalIds[pSignal] = Suite.m_Id;
			continue;
		}
	}

	auto BuildAnchor = [&](const SBuilderRopeAnchor &Source, SBlueprintAnchor &Out) {
		vec2 Pos;
		if(!CBuilderRope::GetAnchorWorldPos(Source, &Pos) || !IsBlueprintPointInside(Pos, MinPos, MaxPos))
			return false;
		Out.m_OffX = Pos.x - MinPos.x;
		Out.m_OffY = Pos.y - MinPos.y;
		if(Source.m_Type == ERopeAnchorType::WINCH && Source.m_pWinch && WinchIds.count(Source.m_pWinch))
		{
			Out.m_Kind = BLUEPRINT_ANCHOR_SUITE;
			Out.m_Id = WinchIds[Source.m_pWinch];
			return true;
		}
		if(Source.m_Type == ERopeAnchorType::DRIVING_SEAT && Source.m_pSeat && SeatIds.count(Source.m_pSeat))
		{
			Out.m_Kind = BLUEPRINT_ANCHOR_SUITE;
			Out.m_Id = SeatIds[Source.m_pSeat];
			return true;
		}
		if(Source.m_Type == ERopeAnchorType::THRUSTER && Source.m_pThruster && ThrusterIds.count(Source.m_pThruster))
		{
			Out.m_Kind = BLUEPRINT_ANCHOR_SUITE;
			Out.m_Id = ThrusterIds[Source.m_pThruster];
			return true;
		}
		if(Source.m_Type == ERopeAnchorType::HINGE && Source.m_pHinge && HingeIds.count(Source.m_pHinge))
		{
			Out.m_Kind = BLUEPRINT_ANCHOR_SUITE;
			Out.m_Id = HingeIds[Source.m_pHinge];
			return true;
		}
		if(Source.m_Type == ERopeAnchorType::SIGNAL && Source.m_pSignal && SignalIds.count(Source.m_pSignal))
		{
			Out.m_Kind = BLUEPRINT_ANCHOR_SUITE;
			Out.m_Id = SignalIds[Source.m_pSignal];
			return true;
		}
		if(Source.m_Type == ERopeAnchorType::BUILDER_BLOCK && Source.m_pBuilderBlock && Source.m_pBuilderBlock->IsPlaced() && !Source.m_pBuilderBlock->IsMarkedForDestroy())
		{
			const vec2 BlockPos = Source.m_pBuilderBlock->GetPos();
			if(!IsBlueprintPointInside(BlockPos, MinPos, MaxPos))
				return false;
			Out.m_Kind = BLUEPRINT_ANCHOR_BLOCK;
			Out.m_Dx = BlueprintCellOffset(BlockPos.x, MinPos.x);
			Out.m_Dy = BlueprintCellOffset(BlockPos.y, MinPos.y);
			return true;
		}
		if(Source.m_Type == ERopeAnchorType::GROUND)
		{
			Out.m_Kind = BLUEPRINT_ANCHOR_GROUND;
			return true;
		}
		return false;
	};

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE); pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(!pRope || pRope->IsMarkedForDestroy() || !IsBlockVisibleTo(pRope->GetOwnerId(), ClientId))
			continue;
		vec2 PosA;
		vec2 PosB;
		if(!CBuilderRope::GetAnchorWorldPos(pRope->GetAnchorA(), &PosA) || !CBuilderRope::GetAnchorWorldPos(pRope->GetAnchorB(), &PosB))
			continue;
		const bool InsideA = PosA.x >= MinPos.x && PosA.x <= MaxPos.x && PosA.y >= MinPos.y && PosA.y <= MaxPos.y;
		const bool InsideB = PosB.x >= MinPos.x && PosB.x <= MaxPos.x && PosB.y >= MinPos.y && PosB.y <= MaxPos.y;
		if(!InsideA || !InsideB)
			continue;
		SBlueprintRope Rope;
		Rope.m_Ax = PosA.x - MinPos.x;
		Rope.m_Ay = PosA.y - MinPos.y;
		Rope.m_Bx = PosB.x - MinPos.x;
		Rope.m_By = PosB.y - MinPos.y;
		Rope.m_Scale = pRope->GetRestScale();
		Rope.m_Mode = pRope->GetMode();
		Rope.m_Stiffness = pRope->GetSpringStiffness();
		Data.m_vRopes.push_back(Rope);
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE); pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
		if(!pWire || pWire->IsMarkedForDestroy() || !IsBlockVisibleTo(pWire->GetOwnerId(), ClientId))
			continue;
		SBlueprintWire Wire;
		Wire.m_Type = pWire->IsSignalWire() ? BUILDERWIRE_SIGNAL : pWire->IsSuiteGroupWire() ? BUILDERWIRE_SUITE_GROUP : BUILDERWIRE_CONTROL;
		if(!BuildAnchor(pWire->GetAnchorA(), Wire.m_A) || !BuildAnchor(pWire->GetAnchorB(), Wire.m_B))
			continue;
		Data.m_vWires.push_back(Wire);
	}

	if(Data.m_vBlocks.empty() && Data.m_vRopes.empty() && Data.m_vSuites.empty() && Data.m_vWires.empty())
	{
		GameServer()->SendChatTarget(ClientId, "选区里没有可保存的建筑");
		return false;
	}
	if(!WriteBlueprintFile(Path, Data))
	{
		GameServer()->SendChatTarget(ClientId, "蓝图保存失败");
		return false;
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "蓝图已保存:%s", Name.c_str());
	GameServer()->SendChatTarget(ClientId, aBuf);
	CancelBlueprintMode(ClientId, false);
	return true;
}

bool CGameControllerBuilder::LoadBlueprintForPlacement(int ClientId, const char *pName)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	const std::string Name = TrimCopy(pName ? pName : "");
	if(!BlueprintNameOk(Name))
	{
		GameServer()->SendChatTarget(ClientId, "蓝图名最多7字，且不能含路径符号");
		return false;
	}
	SBlueprintData Data;
	if(!LoadBlueprintFile(BlueprintPathForName(Name), &Data))
	{
		GameServer()->SendChatTarget(ClientId, "找不到这个蓝图");
		return false;
	}
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return false;
	ClearPlayerPreviewEntities(ClientId);
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_BLUEPRINT_PLACE;
	m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
	m_aPlayerBlueprintPlaceName[ClientId] = Data.m_Name;
	m_aPlayerBlueprintPlaceSize[ClientId] = vec2((float)Data.m_Width, (float)Data.m_Height);
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	m_aPlayerBlueprintPrevFire[ClientId] = pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1;
	m_aPlayerBlueprintPrevHook[ClientId] = pPlayer->GetCharacter()->GetCore().m_Input.m_Hook & 1;
	SendImmediateBroadcast(ClientId);
	return true;
}

bool CGameControllerBuilder::PlaceBlueprint(int ClientId, vec2 AnchorPos)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	SBlueprintData Data;
	if(!LoadBlueprintFile(BlueprintPathForName(m_aPlayerBlueprintPlaceName[ClientId]), &Data))
	{
		GameServer()->SendChatTarget(ClientId, "蓝图读取失败");
		CancelBlueprintMode(ClientId, false);
		return false;
	}
	if(GetPlayerBlockCount(ClientId) + (int)Data.m_vBlocks.size() > MAX_BLOCKS_PER_PLAYER)
	{
		GameServer()->SendChatTarget(ClientId, "方块数量不够");
		return false;
	}

	const vec2 BasePos = SnapToBuilderGrid(AnchorPos);
	std::set<uint64_t> UsedCells;
	for(const SBlueprintBlock &Block : Data.m_vBlocks)
	{
		const vec2 Pos = BasePos + vec2(Block.m_Dx * 32.0f, Block.m_Dy * 32.0f);
		const int Gx = (int)floor(Pos.x / 32.0f);
		const int Gy = (int)floor(Pos.y / 32.0f);
		const uint64_t Key = GridKey(Gx, Gy);
		if(UsedCells.find(Key) != UsedCells.end())
		{
			GameServer()->SendChatTarget(ClientId, "蓝图数据有重叠方块");
			return false;
		}
		UsedCells.insert(Key);
		if(Pos.x < 0.0f || Pos.y < 0.0f || Pos.x >= GameServer()->Collision()->GetWidth() * 32.0f || Pos.y >= GameServer()->Collision()->GetHeight() * 32.0f)
		{
			GameServer()->SendChatTarget(ClientId, "蓝图放不下");
			return false;
		}
		if(GameServer()->Collision()->TestBox(Pos, vec2(28.0f, 28.0f)) || GetBlockAtGrid(Gx, Gy) || GetFlowingFreezeAtGrid(Gx, Gy) || !CanPlaceBlockAt(Pos, ClientId))
		{
			GameServer()->SendChatTarget(ClientId, "这里有东西挡住");
			return false;
		}
		for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG); pEnt; pEnt = pEnt->TypeNext())
		{
			CPhysicalBlock *pPhysicalBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
			if(pPhysicalBlock && !pPhysicalBlock->IsMarkedForDestroy() && pPhysicalBlock->BlocksFlowAtGrid(Gx, Gy))
			{
				GameServer()->SendChatTarget(ClientId, "这里碰到物理组");
				return false;
			}
		}
	}

	std::vector<CBuilderBlock *> vPlacedBlocks;
	std::vector<CEntity *> vPlacedSuites;
	auto RollbackBlueprint = [&]() {
		for(CEntity *pEnt : vPlacedSuites)
			if(pEnt && !pEnt->IsMarkedForDestroy())
				pEnt->Reset();
		for(CBuilderBlock *pRollback : vPlacedBlocks)
			if(pRollback && !pRollback->IsMarkedForDestroy())
				pRollback->Reset();
	};

	for(const SBlueprintBlock &Block : Data.m_vBlocks)
	{
		const vec2 Pos = BasePos + vec2(Block.m_Dx * 32.0f, Block.m_Dy * 32.0f);
		CBuilderBlock *pBlock = new CBuilderBlock(&GameServer()->m_World, Pos, ClientId, Block.m_Type);
		pBlock->SetAngle(Block.m_Angle);
		pBlock->SetForce(Block.m_Force);
		pBlock->SetState(CPreviewableEntity::STATE_PLACED);
		if(!OnBuilderBlockPlaced(ClientId, Pos, pBlock))
		{
			pBlock->Reset();
			RollbackBlueprint();
			GameServer()->SendChatTarget(ClientId, "蓝图放置失败");
			return false;
		}
		RegisterBlock(pBlock);
		vPlacedBlocks.push_back(pBlock);
	}

	std::unordered_map<int, CBuilderWinch *> PlacedWinches;
	std::unordered_map<int, CBuilderSeat *> PlacedSeats;
	std::unordered_map<int, CBuilderThruster *> PlacedThrusters;
	std::unordered_map<int, CBuilderWheel *> PlacedWheels;
	std::unordered_map<int, CBuilderHinge *> PlacedHinges;
	std::unordered_map<int, CBuilderSlider *> PlacedSliders;
	std::unordered_map<int, CBuilderSignal *> PlacedSignals;

	auto PlaceSuiteFailed = [&](CEntity *pEnt) {
		if(pEnt && !pEnt->IsMarkedForDestroy())
			pEnt->Reset();
		RollbackBlueprint();
		GameServer()->SendChatTarget(ClientId, "蓝图套件放不下");
		return false;
	};

	for(const SBlueprintSuite &Suite : Data.m_vSuites)
	{
		const vec2 Pos = BasePos + vec2(Suite.m_Dx * 32.0f, Suite.m_Dy * 32.0f);
		if(Suite.m_Type == BLUEPRINT_SUITE_WINCH)
		{
			CBuilderWinch *pWinch = new CBuilderWinch(&GameServer()->m_World, Pos, ClientId, false);
			if(!pWinch->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pWinch);
			pWinch->OnPlaced();
			vPlacedSuites.push_back(pWinch);
			PlacedWinches[Suite.m_Id] = pWinch;
		}
		else if(Suite.m_Type == BLUEPRINT_SUITE_SEAT)
		{
			CBuilderSeat *pSeat = new CBuilderSeat(&GameServer()->m_World, Pos, ClientId, false);
			if(!pSeat->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pSeat);
			pSeat->OnPlaced();
			vPlacedSuites.push_back(pSeat);
			PlacedSeats[Suite.m_Id] = pSeat;
		}
		else if(Suite.m_Type == BLUEPRINT_SUITE_THRUSTER)
		{
			CBuilderThruster *pThruster = new CBuilderThruster(&GameServer()->m_World, Pos, ClientId, vec2(Suite.m_DirX, Suite.m_DirY), false);
			pThruster->SetForceScale(Suite.m_Value > 0.0f ? Suite.m_Value : 1.0f);
			if(!pThruster->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pThruster);
			pThruster->OnPlaced();
			vPlacedSuites.push_back(pThruster);
			PlacedThrusters[Suite.m_Id] = pThruster;
		}
		else if(Suite.m_Type == BLUEPRINT_SUITE_WHEEL)
		{
			CBuilderWheel *pWheel = new CBuilderWheel(&GameServer()->m_World, Pos, ClientId, false);
			if(!pWheel->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pWheel);
			pWheel->OnPlaced();
			vPlacedSuites.push_back(pWheel);
			PlacedWheels[Suite.m_Id] = pWheel;
		}
		else if(Suite.m_Type == BLUEPRINT_SUITE_HINGE)
		{
			CBuilderHinge *pHinge = new CBuilderHinge(&GameServer()->m_World, Pos, ClientId, false, Suite.m_Extra != 0);
			if(!pHinge->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pHinge);
			pHinge->OnPlaced();
			vPlacedSuites.push_back(pHinge);
			PlacedHinges[Suite.m_Id] = pHinge;
		}
		else if(Suite.m_Type == BLUEPRINT_SUITE_SLIDER)
		{
			CBuilderSlider *pSlider = new CBuilderSlider(&GameServer()->m_World, Pos, ClientId, false, vec2(Suite.m_DirX, Suite.m_DirY));
			if(!pSlider->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pSlider);
			pSlider->OnPlaced();
			vPlacedSuites.push_back(pSlider);
			PlacedSliders[Suite.m_Id] = pSlider;
		}
		else if(Suite.m_Type == BLUEPRINT_SUITE_SIGNAL)
		{
			CBuilderSignal *pSignal = new CBuilderSignal(&GameServer()->m_World, Pos, ClientId, Suite.m_Extra, false);
			if(!pSignal->CanPlaceAt(Pos))
				return PlaceSuiteFailed(pSignal);
			pSignal->OnPlaced();
			vPlacedSuites.push_back(pSignal);
			PlacedSignals[Suite.m_Id] = pSignal;
		}
	}

	auto ResolveAnchor = [&](const SBlueprintAnchor &Source, SBuilderRopeAnchor &Out) {
		Out = SBuilderRopeAnchor();
		if(Source.m_Kind == BLUEPRINT_ANCHOR_GROUND)
		{
			Out.m_Type = ERopeAnchorType::GROUND;
			Out.m_Pos = BasePos + vec2(Source.m_OffX, Source.m_OffY);
			return true;
		}
		if(Source.m_Kind == BLUEPRINT_ANCHOR_BLOCK)
		{
			CBuilderBlock *pBlock = GetBlockAtGrid((int)floor(BasePos.x / 32.0f) + Source.m_Dx, (int)floor(BasePos.y / 32.0f) + Source.m_Dy);
			if(!pBlock || pBlock->IsMarkedForDestroy())
				return false;
			Out.m_Type = ERopeAnchorType::BUILDER_BLOCK;
			Out.m_pBuilderBlock = pBlock;
			Out.m_BlockOwner = pBlock->GetOwnerId();
			Out.m_BlockType = pBlock->GetBlockType();
			Out.m_Pos = pBlock->GetPos();
			return true;
		}
		if(Source.m_Kind != BLUEPRINT_ANCHOR_SUITE)
			return false;
		if(PlacedWinches.count(Source.m_Id))
		{
			Out.m_Type = ERopeAnchorType::WINCH;
			Out.m_pWinch = PlacedWinches[Source.m_Id];
			Out.m_Pos = Out.m_pWinch->GetAttachPos();
			return true;
		}
		if(PlacedSeats.count(Source.m_Id))
		{
			Out.m_Type = ERopeAnchorType::DRIVING_SEAT;
			Out.m_pSeat = PlacedSeats[Source.m_Id];
			Out.m_Pos = Out.m_pSeat->GetAttachPos();
			return true;
		}
		if(PlacedThrusters.count(Source.m_Id))
		{
			Out.m_Type = ERopeAnchorType::THRUSTER;
			Out.m_pThruster = PlacedThrusters[Source.m_Id];
			Out.m_Pos = Out.m_pThruster->GetAttachPos();
			return true;
		}
		if(PlacedHinges.count(Source.m_Id))
		{
			Out.m_Type = ERopeAnchorType::HINGE;
			Out.m_pHinge = PlacedHinges[Source.m_Id];
			Out.m_Pos = Out.m_pHinge->GetAnchorPos();
			return true;
		}
		if(PlacedSliders.count(Source.m_Id))
			return false;
		if(PlacedSignals.count(Source.m_Id))
		{
			Out.m_Type = ERopeAnchorType::SIGNAL;
			Out.m_pSignal = PlacedSignals[Source.m_Id];
			Out.m_Pos = Out.m_pSignal->GetAttachPos();
			return true;
		}
		return false;
	};

	for(int Pass = 0; Pass < 3; Pass++)
	{
		const int WantedType = Pass == 0 ? BUILDERWIRE_CONTROL : Pass == 1 ? BUILDERWIRE_SIGNAL : BUILDERWIRE_SUITE_GROUP;
		for(const SBlueprintWire &Wire : Data.m_vWires)
		{
			if(Wire.m_Type != WantedType)
				continue;
			SBuilderRopeAnchor AnchorA;
			SBuilderRopeAnchor AnchorB;
			if(!ResolveAnchor(Wire.m_A, AnchorA) || !ResolveAnchor(Wire.m_B, AnchorB))
				continue;
			if(Wire.m_Type == BUILDERWIRE_CONTROL)
			{
				CBuilderSeat *pSeat = AnchorA.m_Type == ERopeAnchorType::DRIVING_SEAT ? AnchorA.m_pSeat :
					AnchorB.m_Type == ERopeAnchorType::DRIVING_SEAT ? AnchorB.m_pSeat : nullptr;
				SBuilderRopeAnchor SuiteAnchor = AnchorA.m_Type == ERopeAnchorType::DRIVING_SEAT ? AnchorB : AnchorA;
				bool Connected = false;
				if(pSeat && SuiteAnchor.m_Type == ERopeAnchorType::WINCH && SuiteAnchor.m_pWinch)
					Connected = ConnectSeatToWinch(ClientId, pSeat, SuiteAnchor.m_pWinch);
				else if(pSeat && SuiteAnchor.m_Type == ERopeAnchorType::THRUSTER && SuiteAnchor.m_pThruster)
					Connected = ConnectSeatToThruster(ClientId, pSeat, SuiteAnchor.m_pThruster);
				if(Connected)
					new CBuilderWire(&GameServer()->m_World, ClientId, AnchorA, AnchorB, BUILDERWIRE_CONTROL);
			}
			else
			{
				new CBuilderWire(&GameServer()->m_World, ClientId, AnchorA, AnchorB, Wire.m_Type);
			}
		}
	}

	for(const SBlueprintRope &Rope : Data.m_vRopes)
	{
		if(!CanCreateBuilderRope(ClientId, false))
			break;
		SBuilderRopeAnchor AnchorA;
		AnchorA.m_Type = ERopeAnchorType::GROUND;
		AnchorA.m_Pos = BasePos + vec2(Rope.m_Ax, Rope.m_Ay);
		SBuilderRopeAnchor AnchorB;
		AnchorB.m_Type = ERopeAnchorType::GROUND;
		AnchorB.m_Pos = BasePos + vec2(Rope.m_Bx, Rope.m_By);
		CBuilderRope *pRope = new CBuilderRope(&GameServer()->m_World, ClientId, AnchorA, AnchorB, Rope.m_Mode);
		pRope->SetRestScale(Rope.m_Scale);
		pRope->SetSpringStiffness(Rope.m_Stiffness);
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "已放置蓝图:%s", Data.m_Name.c_str());
	GameServer()->SendChatTarget(ClientId, aBuf);
	CancelBlueprintMode(ClientId, false);
	return true;
}

void CGameControllerBuilder::SendBlueprintHelp(int ClientId)
{
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "/bp save 名字 | /bp list | /bp use 名字 | /bp up/down 名字  名字最多7字 最大%d x %d格", BLUEPRINT_MAX_WIDTH_CELLS, BLUEPRINT_MAX_HEIGHT_CELLS);
	GameServer()->SendChatTarget(ClientId, aBuf);
}

void CGameControllerBuilder::SendBlueprintList(int ClientId)
{
	std::filesystem::create_directories(BLUEPRINT_DIR);
	std::vector<SBlueprintData> vBlueprints;
	for(const std::filesystem::directory_entry &Entry : std::filesystem::directory_iterator(BLUEPRINT_DIR))
	{
		if(!Entry.is_regular_file() || Entry.path().extension() != ".bp")
			continue;
		SBlueprintData Data;
		if(LoadBlueprintFile(Entry.path(), &Data))
			vBlueprints.push_back(Data);
	}
	std::sort(vBlueprints.begin(), vBlueprints.end(), [](const SBlueprintData &A, const SBlueprintData &B) {
		if(A.m_Score != B.m_Score)
			return A.m_Score > B.m_Score;
		return A.m_Name < B.m_Name;
	});

	std::string Motd = "蓝图列表\n\n";
	if(vBlueprints.empty())
	{
		Motd += "还没有蓝图。";
	}
	else
	{
		const int Count = minimum((int)vBlueprints.size(), 30);
		Motd += "序号   名称        评分   尺寸   方块数\n";
		for(int i = 0; i < Count; i++)
		{
			char aLine[192];
			const int NamePad = maximum(2, 12 - Utf8DisplayWidth(vBlueprints[i].m_Name));
			std::string Padding(NamePad, ' ');
			str_format(aLine, sizeof(aLine), "%02d     %s%s%4d   %2dx%-2d   %3d\n",
				i + 1, vBlueprints[i].m_Name.c_str(), Padding.c_str(), vBlueprints[i].m_Score, vBlueprints[i].m_Width, vBlueprints[i].m_Height, (int)vBlueprints[i].m_vBlocks.size());
			Motd += aLine;
		}
		Motd += "\n/bp use 名字 放置蓝图";
	}
	GameServer()->SendMotdText(ClientId, Motd.c_str());
}

void CGameControllerBuilder::VoteBlueprint(int ClientId, const char *pName, int Delta)
{
	const std::string Name = TrimCopy(pName ? pName : "");
	if(!BlueprintNameOk(Name))
	{
		GameServer()->SendChatTarget(ClientId, "蓝图名最多7字，且不能含路径符号");
		return;
	}
	const std::filesystem::path Path = BlueprintPathForName(Name);
	SBlueprintData Data;
	if(!LoadBlueprintFile(Path, &Data))
	{
		GameServer()->SendChatTarget(ClientId, "找不到这个蓝图");
		return;
	}
	std::string Voter = BlueprintFileStem(Server()->ClientName(ClientId));
	if(Voter.empty())
	{
		char aFallback[16];
		str_format(aFallback, sizeof(aFallback), "cid%d", ClientId);
		Voter = aFallback;
	}
	const int OldVote = Data.m_Votes.count(Voter) ? Data.m_Votes[Voter] : 0;
	if(OldVote == Delta)
	{
		GameServer()->SendChatTarget(ClientId, "你已经投过这个方向");
		return;
	}
	Data.m_Score += Delta - OldVote;
	Data.m_Votes[Voter] = Delta;
	if(!WriteBlueprintFile(Path, Data))
	{
		GameServer()->SendChatTarget(ClientId, "评分失败");
		return;
	}
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%s 评分:%d", Data.m_Name.c_str(), Data.m_Score);
	GameServer()->SendChatTarget(ClientId, aBuf);
}

void CGameControllerBuilder::HandleBlueprintCommand(int ClientId, const char *pArgs)
{
	const std::string Args = TrimCopy(pArgs ? pArgs : "");
	if(Args.empty())
	{
		SendBlueprintHelp(ClientId);
		return;
	}
	const size_t Space = Args.find_first_of(" \t");
	std::string Cmd = Space == std::string::npos ? Args : Args.substr(0, Space);
	std::string Rest = Space == std::string::npos ? "" : TrimCopy(Args.substr(Space + 1));
	std::transform(Cmd.begin(), Cmd.end(), Cmd.begin(), [](unsigned char c) { return (char)std::tolower(c); });
	if(Cmd == "save")
		SaveBlueprintSelection(ClientId, Rest.c_str());
	else if(Cmd == "list")
		SendBlueprintList(ClientId);
	else if(Cmd == "use" || Cmd == "load" || Cmd == "place")
		LoadBlueprintForPlacement(ClientId, Rest.c_str());
	else if(Cmd == "up")
		VoteBlueprint(ClientId, Rest.c_str(), 1);
	else if(Cmd == "down")
		VoteBlueprint(ClientId, Rest.c_str(), -1);
	else if(Cmd == "cancel")
		CancelBlueprintMode(ClientId, true);
	else
		SendBlueprintHelp(ClientId);
}

const char *CGameControllerBuilder::GetRopeStyleName(int Style) const
{
    if(Style == ROPETOOLMODE_WIRE)
        return "电线模式";
    if(Style == ROPETOOLMODE_SPRING)
        return "弹簧模式";
    return "绳索模式";
}

int CGameControllerBuilder::GetRopeLaserType(int ClientId) const
{
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && m_aPlayerRopeStyle[ClientId] == ROPETOOLMODE_SPRING)
		return LASERTYPE_SHOTGUN;
    return LASERTYPE_FREEZE;
}

void CGameControllerBuilder::EnterLaserToolSelectionMode(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_LASER_TOOL;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerLockedPosition[ClientId] = pPlayer->GetCharacter()->GetPos();
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	ClearPlayerPreviewEntities(ClientId);
	CreateLaserToolSelectionPreview(ClientId);
	SendImmediateBroadcast(ClientId);
}

void CGameControllerBuilder::CreateLaserToolSelectionPreview(int ClientId)
{
	CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];
	if(!pPlayer || !pPlayer->GetCharacter())
		return;

	ClearPlayerPreviewEntities(ClientId);
	const vec2 PlayerPos = m_aPlayerLockedPosition[ClientId];
	const float Radius = 180.0f;
	const float StartAngle = -105.0f;
	for(int Tool = 0; Tool < NUM_LASERTOOLS; Tool++)
	{
		const float Angle = (StartAngle + Tool * 30.0f) * pi / 180.0f;
		const vec2 SelectorPos = PlayerPos + vec2(cos(Angle) * Radius, sin(Angle) * Radius);
		CLaserToolSelector *pSelector = new CLaserToolSelector(&GameServer()->m_World, SelectorPos, ClientId, Tool);
		m_vpPlayerPreviewEntities[ClientId].push_back(pSelector);
	}
}

void CGameControllerBuilder::OnLaserToolSelected(int ClientId, int Tool)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(Tool < 0 || Tool >= NUM_LASERTOOLS)
		Tool = LASERTOOL_ACTIVATE;
	if(Tool != LASERTOOL_MOVE)
		CancelMovingPhysicalBlock(ClientId, true);
	m_aPlayerLaserTool[ClientId] = Tool;
	m_aPlayerSelectionExitTick[ClientId] = Server()->Tick();
	ExitSelectionMode(ClientId);
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = true;
}

int CGameControllerBuilder::GetHoveredLaserTool(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return -1;
	for(CPreviewableEntity *pEntity : m_vpPlayerPreviewEntities[ClientId])
	{
		CLaserToolSelector *pSelector = dynamic_cast<CLaserToolSelector *>(pEntity);
		if(pSelector && pSelector->IsHovered())
			return pSelector->GetTool();
	}
	return -1;
}

const char *CGameControllerBuilder::GetLaserToolName(int Tool) const
{
	if(Tool == LASERTOOL_MOVE)
		return "移动";
	return "活化";
}

void CGameControllerBuilder::HandlePlayerBroadcast(int ClientId)
{
    CPlayer *pPlayer = GameServer()->m_apPlayers[ClientId];  
    if(!pPlayer || !pPlayer->GetCharacter())  
        return;  
    if(!AreBuildToolsEnabled(ClientId))
    {
        if(Server()->Tick() - m_aPlayerBroadcastTick[ClientId] >= Server()->TickSpeed() / 2)
        {
            m_aPlayerBroadcastTick[ClientId] = Server()->Tick();
            GameServer()->SendBroadcast("", ClientId);
        }
        return;
    }
  
    // 检查是否到了发送广播的时间（每秒一次）  
    if(Server()->Tick() - m_aPlayerBroadcastTick[ClientId] >= Server()->TickSpeed())  
    {  
        m_aPlayerBroadcastTick[ClientId] = Server()->Tick();

        int iStage = m_aPlayerSelectionStage[ClientId];
        if(IsDrivingSeatActive(ClientId))
        {
            CBuilderSeat *pSeat = m_apPlayerDrivingSeat[ClientId];
            CPhysicalBlock *pSeatBlock = pSeat ? pSeat->GetAttachedPhysicalBlock() : nullptr;
            const float SpeedTilesPerSecond = pSeatBlock ? length(pSeatBlock->GetVelocity()) * (float)Server()->TickSpeed() / 32.0f : 0.0f;
            std::vector<std::vector<CBuilderWinch *>> vWinchGroups;
            std::vector<std::vector<CBuilderThruster *>> vThrusterGroups;
            BuildSeatWinchGroups(pSeat, ClientId, vWinchGroups);
            BuildSeatThrusterGroups(pSeat, ClientId, vThrusterGroups);
            if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_WINCH)
            {
                CBuilderWinch *pWinch = m_apPlayerOperatingWinch[ClientId];
                std::vector<CBuilderWinch *> vGroup;
                for(const std::vector<CBuilderWinch *> &vCandidate : vWinchGroups)
                {
                    if(GroupContains(vCandidate, pWinch))
                    {
                        vGroup = vCandidate;
                        break;
                    }
                }
                const bool HasSpring = WinchGroupHasSpring(vGroup);
                if(!HasSpring)
                    m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
                float Scale = GetWinchGroupRestScale(vGroup);
                const float Stiffness = GetWinchGroupSpringStiffness(vGroup);
                const bool AdjustStiffness = HasSpring && m_aPlayerWinchAdjustMode[ClientId] == WINCH_ADJUST_STIFFNESS;
                const int Steps = 18;
                const int Filled = std::clamp((int)((AdjustStiffness ? Stiffness : Scale / 2.0f) * Steps + 0.5f), 0, Steps);
                char aBar[32];
                for(int i = 0; i < Steps; i++)
                    aBar[i] = i < Filled ? 'I' : ' ';
                aBar[Steps] = '\0';
                char aBuf[192];
                if(AdjustStiffness)
                    str_format(aBuf, sizeof(aBuf), "时速:%.1f格/秒  %s劲度:%s 短[%s]硬  左键切换 右键返回",
                        SpeedTilesPerSecond, vGroup.size() > 1 ? "铰轮组" : "铰轮", Stiffness >= 0.995f ? "刚性" : std::to_string((int)(Stiffness * 100.0f + 0.5f)).c_str(), aBar);
                else
                    str_format(aBuf, sizeof(aBuf), "时速:%.1f格/秒  %s绳长:%.0f%% 短[%s]长  左键切换 右键返回",
                        SpeedTilesPerSecond, vGroup.size() > 1 ? "铰轮组" : "铰轮", Scale * 100.0f, aBar);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else if(m_aPlayerDrivingSeatMode[ClientId] == DRIVINGSEAT_THRUSTER)
            {
                CBuilderThruster *pThruster = m_apPlayerOperatingThruster[ClientId];
                std::vector<CBuilderThruster *> vGroup;
                for(const std::vector<CBuilderThruster *> &vCandidate : vThrusterGroups)
                {
                    if(GroupContains(vCandidate, pThruster))
                    {
                        vGroup = vCandidate;
                        break;
                    }
                }
                const float Scale = GetThrusterGroupForceScale(vGroup);
                const int Steps = 18;
                const int Filled = std::clamp((int)(Scale / 2.0f * Steps + 0.5f), 0, Steps);
                char aBar[32];
                for(int i = 0; i < Steps; i++)
                    aBar[i] = i < Filled ? 'I' : ' ';
                aBar[Steps] = '\0';
                char aBuf[192];
                str_format(aBuf, sizeof(aBuf), "时速:%.1f格/秒  驾驶座->%s  推力:%.0f%% 小[%s]大  右键返回 跳跃离座",
                    SpeedTilesPerSecond, vGroup.size() > 1 ? "推进器组" : "推进器", Scale * 100.0f, aBar);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else if(vWinchGroups.empty() && vThrusterGroups.empty())
            {
                char aBuf[96];
                str_format(aBuf, sizeof(aBuf), "时速:%.1f格/秒  驾驶座:未连接可控套件  跳跃离座", SpeedTilesPerSecond);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else
            {
                char aBuf[768];
                int Offset = 0;
                Offset += str_format(aBuf + Offset, sizeof(aBuf) - Offset, "时速:%.1f格/秒  驾驶座套件菜单  滚轮选择 左键操作 跳跃离座\n", SpeedTilesPerSecond);
                const int WinchGroupCount = (int)vWinchGroups.size();
                const int ThrusterGroupCount = (int)vThrusterGroups.size();
                for(int i = 0; i < WinchGroupCount && Offset < (int)sizeof(aBuf); i++)
                {
                    const bool Selected = i == m_aPlayerDrivingSeatSelectedIndex[ClientId];
                    const bool IsGroup = vWinchGroups[i].size() > 1;
                    Offset += str_format(aBuf + Offset, sizeof(aBuf) - Offset, "%s%s%d%s%s",
                        Selected ? ">" : "", IsGroup ? "铰轮组" : "铰轮", i + 1, Selected ? "<" : "", i + 1 < WinchGroupCount + ThrusterGroupCount ? "\n" : "");
                    if(Offset >= (int)sizeof(aBuf) - 1)
                    {
                        Offset = (int)sizeof(aBuf) - 1;
                        break;
                    }
                }
                for(int i = 0; i < ThrusterGroupCount && Offset < (int)sizeof(aBuf); i++)
                {
                    const int MenuIndex = WinchGroupCount + i;
                    const bool Selected = MenuIndex == m_aPlayerDrivingSeatSelectedIndex[ClientId];
                    const bool IsGroup = vThrusterGroups[i].size() > 1;
                    Offset += str_format(aBuf + Offset, sizeof(aBuf) - Offset, "%s%s%d%s%s",
                        Selected ? ">" : "", IsGroup ? "推进器组" : "推进器", i + 1, Selected ? "<" : "", MenuIndex + 1 < WinchGroupCount + ThrusterGroupCount ? "\n" : "");
                    if(Offset >= (int)sizeof(aBuf) - 1)
                    {
                        Offset = (int)sizeof(aBuf) - 1;
                        break;
                    }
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
            float Stiffness = pRope ? pRope->GetSpringStiffness() : 0.25f;
            const bool AdjustStiffness = pRope && pRope->IsSpring() && m_aPlayerWinchAdjustMode[ClientId] == WINCH_ADJUST_STIFFNESS;
            const int Steps = 18;
            const int Filled = std::clamp((int)((AdjustStiffness ? Stiffness : Scale / 2.0f) * Steps + 0.5f), 0, Steps);
            char aBar[32];
            for(int i = 0; i < Steps; i++)
                aBar[i] = i < Filled ? 'I' : ' ';
            aBar[Steps] = '\0';
            char aBuf[128];
            if(AdjustStiffness)
                str_format(aBuf, sizeof(aBuf), "弹簧劲度:%s 短[%s]硬  右键切换 左键确认", Stiffness >= 0.995f ? "刚性" : std::to_string((int)(Stiffness * 100.0f + 0.5f)).c_str(), aBar);
            else if(pRope && pRope->IsSpring())
                str_format(aBuf, sizeof(aBuf), "弹簧原长:%.0f%% 短[%s]长  右键切换 左键确认", Scale * 100.0f, aBar);
            else
                str_format(aBuf, sizeof(aBuf), "操作绳长:%.0f%% 短[%s]长  左键确认", Scale * 100.0f, aBar);
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_LASER_TOOL)
        {
            const int HoveredTool = GetHoveredLaserTool(ClientId);
            char aBuf[96];
            if(HoveredTool >= 0)
                str_format(aBuf, sizeof(aBuf), "激光工具:%s", GetLaserToolName(HoveredTool));
            else
                str_format(aBuf, sizeof(aBuf), "激光工具:%s / %s", GetLaserToolName(LASERTOOL_ACTIVATE), GetLaserToolName(LASERTOOL_MOVE));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_TOOL_CATEGORY)
        {
            const int HoveredCategory = GetHoveredToolCategory(ClientId);
            if(HoveredCategory == GRENADETOOL_SIGNAL)
                GameServer()->SendBroadcast("榴弹菜单:信号元件", ClientId);
            else if(HoveredCategory == GRENADETOOL_PHYSICAL)
                GameServer()->SendBroadcast("榴弹菜单:物理套件", ClientId);
            else
                GameServer()->SendBroadcast("榴弹菜单:物理套件 / 信号元件", ClientId);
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
					HoveredTool == PHYSICALTOOL_WHEEL ? "车轮" :
					HoveredTool == PHYSICALTOOL_HINGE ? "铰链" :
					HoveredTool == PHYSICALTOOL_SLIDER ? "滑轨" :
					HoveredTool == PHYSICALTOOL_WEIGHT ? "感压板" :
					HoveredTool == PHYSICALTOOL_ROTOR ? "转轴" : "铰轮");
            else
                str_format(aBuf, sizeof(aBuf), "物理工具:%s  左键选择", GetPhysicalToolName(ClientId));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_SIGNAL_TOOL)
        {
            const int HoveredTool = GetHoveredSignalTool(ClientId);
            char aBuf[96];
            if(HoveredTool >= 0)
                str_format(aBuf, sizeof(aBuf), "信号元件:%s", GetSignalToolName(HoveredTool));
            else
                str_format(aBuf, sizeof(aBuf), "信号元件:%s  左键选择", GetSignalToolName(m_aPlayerSignalTool[ClientId]));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_THRUSTER_DIRECTION)
        {
            char aBuf[96];
            str_format(aBuf, sizeof(aBuf), "推进面:%s  左键确认  右键取消", CardinalDirectionName(m_aPlayerPendingThrusterDirection[ClientId]));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_SLIDER_AXIS)
        {
            char aBuf[96];
            str_format(aBuf, sizeof(aBuf), "滑轨:%s  左键确认  右键取消", SliderAxisName(m_aPlayerPendingSliderAxis[ClientId]));
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_BLUEPRINT_SELECT)
        {
            GameServer()->SendBroadcast(m_aPlayerBlueprintHasFirstCorner[ClientId] ? "蓝图: 选择第二个角" : "蓝图: 选择第一个角", ClientId);
        }
        else if(iStage == SELECTSTAGE_BLUEPRINT_READY)
        {
            GameServer()->SendBroadcast("蓝图: /bp save 名字 保存", ClientId);
        }
        else if(iStage == SELECTSTAGE_BLUEPRINT_PLACE)
        {
            char aBuf[128];
            str_format(aBuf, sizeof(aBuf), "蓝图:%s  左键放置  右键取消", m_aPlayerBlueprintPlaceName[ClientId].c_str());
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
        else if(iStage == SELECTSTAGE_ROPE_STYLE)
        {
            if(IsPlayerHoveringRopeStyleSelector(ClientId))
            {
                const int HoveredStyle = GetHoveredRopeStyle(ClientId);
                char aBuf[96];
                str_format(aBuf, sizeof(aBuf), "霰弹枪:%s", GetRopeStyleName(HoveredStyle));
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else
            {
                GameServer()->SendBroadcast("霰弹枪: 绳索 / 电线 / 弹簧", ClientId);
            }
        }
	        else if(IsInSelectionMode(ClientId))
            // 检查鼠标是否悬停在方块选择器上  
            if(IsPlayerHoveringBlockSelector(ClientId))  
            {  
                int hoveredBlockType = GetHoveredBlockType(ClientId);  
                if(hoveredBlockType >= 0)  
                {  
                    const char *pBlockName = hoveredBlockType == BLOCK_SELECTOR_BLUEPRINT ? "BLUEPRINT" : GetBlockTypeName(hoveredBlockType);
                    const char *pBlockDesc = hoveredBlockType == BLOCK_SELECTOR_BLUEPRINT ? "保存/放置建筑蓝图" : GetBlockTypeDescription(hoveredBlockType);
                    char aBuf[256];  
                    str_format(aBuf, sizeof(aBuf), "%s:%s", pBlockName, pBlockDesc);  
                    GameServer()->SendBroadcast(aBuf, ClientId);  
                }  
            }
  
            else  
            {  
                // 显示选择提示  
                GameServer()->SendBroadcast("左键选择", ClientId);  
        }   
          
        // 根据玩家当前模式发送相应的广播消息  
        else if(pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_LASER)
        {
            char aBuf[160];
            if(m_apPlayerMovingPhysicalBlock[ClientId])
                str_copy(aBuf, "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n激光: 移动中  滚轮旋转 左键放下");
            else if(m_aPlayerLaserTool[ClientId] == LASERTOOL_MOVE)
                str_copy(aBuf, "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n激光: 移动  左键拿起  F3");
            else
                str_copy(aBuf, "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n激光: 活化  F3");
            GameServer()->SendBroadcast(aBuf, ClientId);
        }
		else if(pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_SHOTGUN)
		{
			char aTarget[32] = "无目标";
			if(m_aPlayerRopeStyle[ClientId] == ROPETOOLMODE_WIRE)
				GetWireAimTargetFromCharacter(pPlayer->GetCharacter(), nullptr, aTarget, sizeof(aTarget));
			else
				GetRopeAimTarget(ClientId, nullptr, aTarget, sizeof(aTarget));
			char aBuf[256];
			str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n%s: [%s] %s端  F3切换",
				GetRopeStyleName(m_aPlayerRopeStyle[ClientId]), aTarget, m_aPlayerHasRopeAnchor[ClientId] ? "B" : "A");
			GameServer()->SendBroadcast(aBuf, ClientId);
		}
        else if(pPlayer->GetCharacter()->GetActiveWeapon() == WEAPON_GRENADE)
        {
            if(CBuilderSeat *pSeat = FindUsableSeatNear(ClientId, pPlayer->GetCharacter()->GetPos()))
            {
                (void)pSeat;
                GameServer()->SendBroadcast("驾驶座: 左键进入", ClientId);
            }
            else if(CBuilderWinch *pWinch = FindUsableWinchNear(ClientId, pPlayer->GetCharacter()->GetPos()))
            {
                CBuilderRope *pRope = pWinch->GetRope();
                char aBuf[128];
                if(pRope && pRope->IsSpring())
                    str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n铰轮: 左键调弹簧 %.0f%% / %.0f%%", pRope->GetRestScale() * 100.0f, pRope->GetSpringStiffness() * 100.0f);
                else
                    str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n铰轮: 左键调绳 %.0f%%", (pRope ? pRope->GetRestScale() : 1.0f) * 100.0f);
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
            else
            {
                char aBuf[128];
                if(m_aPlayerGrenadeToolCategory[ClientId] == GRENADETOOL_SIGNAL)
                    str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n信号元件: %s  F3", GetSignalToolName(m_aPlayerSignalTool[ClientId]));
                else
                    str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n套件: %s  F3", GetPhysicalToolName(ClientId));
                GameServer()->SendBroadcast(aBuf, ClientId);
            }
        }
        else if(IsInDemolishMode(ClientId))  
        {  
            GameServer()->SendBroadcast("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n拆除: 左键", ClientId);  
        }  
        else if(IsInBuildMode(ClientId))  
        {  
            // 使用动态方块名称  
            const char *pBlockName = GetBlockTypeName(m_aPlayerSelectedBlockType[ClientId]);  
            char aBuf[256];  
			str_format(aBuf, sizeof(aBuf), "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n放置: %s  %d/%d  F3", pBlockName, m_aPlayerBlockCount[ClientId], MAX_BLOCKS_PER_PLAYER);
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

void CGameControllerBuilder::SnapBlueprintTool(int SnappingClient)
{
	if(SnappingClient < 0 || SnappingClient >= MAX_CLIENTS)
		return;
	const int Stage = m_aPlayerSelectionStage[SnappingClient];
	if(Stage != SELECTSTAGE_BLUEPRINT_SELECT && Stage != SELECTSTAGE_BLUEPRINT_READY && Stage != SELECTSTAGE_BLUEPRINT_PLACE)
	{
		for(int i = 0; i < 8; i++)
		{
			if(m_aPlayerBlueprintLaserIds[SnappingClient][i] >= 0)
			{
				Server()->SnapFreeId(m_aPlayerBlueprintLaserIds[SnappingClient][i]);
				m_aPlayerBlueprintLaserIds[SnappingClient][i] = -1;
			}
		}
		return;
	}

	CPlayer *pPlayer = GameServer()->m_apPlayers[SnappingClient];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	if(!pChr)
		return;

	vec2 MinPos;
	vec2 MaxPos;
	if(Stage == SELECTSTAGE_BLUEPRINT_PLACE)
	{
		const vec2 MousePos = SnapToBuilderGrid(pChr->GetPos() + vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY));
		MinPos = MousePos;
		MaxPos = MousePos + vec2((m_aPlayerBlueprintPlaceSize[SnappingClient].x - 1.0f) * 32.0f, (m_aPlayerBlueprintPlaceSize[SnappingClient].y - 1.0f) * 32.0f);
	}
	else
	{
		if(Stage == SELECTSTAGE_BLUEPRINT_SELECT && !m_aPlayerBlueprintHasFirstCorner[SnappingClient])
			return;
		const vec2 MousePos = SnapToBuilderGrid(pChr->GetPos() + vec2(pChr->GetCore().m_Input.m_TargetX, pChr->GetCore().m_Input.m_TargetY));
		const vec2 A = m_aPlayerBlueprintCornerA[SnappingClient];
		const vec2 B = Stage == SELECTSTAGE_BLUEPRINT_READY ? m_aPlayerBlueprintCornerB[SnappingClient] : MousePos;
		MinPos = vec2(minimum(A.x, B.x), minimum(A.y, B.y));
		MaxPos = vec2(maximum(A.x, B.x), maximum(A.y, B.y));
	}

	const vec2 TL = MinPos + vec2(-16.0f, -16.0f);
	const vec2 TR = vec2(MaxPos.x + 16.0f, MinPos.y - 16.0f);
	const vec2 BR = MaxPos + vec2(16.0f, 16.0f);
	const vec2 BL = vec2(MinPos.x - 16.0f, MaxPos.y + 16.0f);
	for(int i = 0; i < 4; i++)
		if(m_aPlayerBlueprintLaserIds[SnappingClient][i] < 0)
			m_aPlayerBlueprintLaserIds[SnappingClient][i] = Server()->SnapNewId();
	for(int i = 4; i < 8; i++)
	{
		if(m_aPlayerBlueprintLaserIds[SnappingClient][i] >= 0)
		{
			Server()->SnapFreeId(m_aPlayerBlueprintLaserIds[SnappingClient][i]);
			m_aPlayerBlueprintLaserIds[SnappingClient][i] = -1;
		}
	}

	const int Ver = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	const int Color = Stage == SELECTSTAGE_BLUEPRINT_READY ? 0xFFFFFF : Stage == SELECTSTAGE_BLUEPRINT_PLACE ? 0x66CCFF : 0xBFE9FF;
	GameServer()->SnapLaserObject(Ctx, m_aPlayerBlueprintLaserIds[SnappingClient][0], TL, TR, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_aPlayerBlueprintLaserIds[SnappingClient][1], TR, BR, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_aPlayerBlueprintLaserIds[SnappingClient][2], BR, BL, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_aPlayerBlueprintLaserIds[SnappingClient][3], BL, TL, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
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
	SnapDrivingSeatSelectedSuiteMarker(SnappingClient);
	SnapLaserMoveMarker(SnappingClient);
	// 角度/速度选择阶段渲染预览箭头
	int SnapStage = m_aPlayerSelectionStage[SnappingClient];
	if(SnapStage == SELECTSTAGE_ANGLE || SnapStage == SELECTSTAGE_SPEED || SnapStage == SELECTSTAGE_THRUSTER_DIRECTION || SnapStage == SELECTSTAGE_SLIDER_AXIS)
	{
		// 分配激光ID
		for(int k = 0; k < 3; k++)
			if(m_aPlayerStageLaserIds[SnappingClient][k] < 0)
				m_aPlayerStageLaserIds[SnappingClient][k] = Server()->SnapNewId();

		// 箭头居中于角色上方，避免被角色遮挡
		vec2 Center = m_aPlayerLockedPosition[SnappingClient] + vec2(0, -48);
		float ArrowAngle = m_aPlayerPendingAngle[SnappingClient];
		vec2 Dir = SnapStage == SELECTSTAGE_THRUSTER_DIRECTION ? m_aPlayerPendingThrusterDirection[SnappingClient] :
			SnapStage == SELECTSTAGE_SLIDER_AXIS ? m_aPlayerPendingSliderAxis[SnappingClient] : direction(ArrowAngle);
		vec2 Perp = vec2(-Dir.y, Dir.x);

		// 角度预览箭头(同比例放大，避开角色)
		vec2 Vertex = Center + Dir * 24.0f;
		vec2 LeftWing = Center + Perp * 19.0f;
		vec2 RightWing = Center - Perp * 19.0f;
		vec2 Back = Center - Dir * 30.0f;

		int Ver = GameServer()->GetClientVersion(SnappingClient);
		bool Sixup = Server()->IsSixup(SnappingClient);
		CSnapContext Ctx(Ver, Sixup, SnappingClient);

		int Color = SnapStage == SELECTSTAGE_THRUSTER_DIRECTION ? 0xFFCC66 : SnapStage == SELECTSTAGE_SLIDER_AXIS ? 0xBFE9FF : (SnapStage == SELECTSTAGE_ANGLE) ? 0xFFFF00 : 0xFF8800;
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
	SnapBlueprintTool(SnappingClient);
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
	for(auto& Pair : m_HingeBaseBlockGrid)
	{
		CBuilderBlock* pBlock = Pair.second;
		if(pBlock && pBlock->GetOwnerId() == ClientId && pBlock->IsPlaced() &&
			std::find(vpBlocks.begin(), vpBlocks.end(), pBlock) == vpBlocks.end())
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

void CGameControllerBuilder::ClearPlayerBuildEntities(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(pRope && !pRope->IsMarkedForDestroy() && pRope->GetOwnerId() == ClientId)
			pRope->Reset();
		CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
		if(pWire && !pWire->IsMarkedForDestroy() && pWire->GetOwnerId() == ClientId)
			pWire->Reset();
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt))
		{
			if(!pWinch->IsMarkedForDestroy() && pWinch->GetOwnerId() == ClientId)
				pWinch->Reset();
			continue;
		}
		if(CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt))
		{
			if(!pSeat->IsMarkedForDestroy() && pSeat->GetOwnerId() == ClientId)
				pSeat->Reset();
			continue;
		}
		if(CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt))
		{
			if(!pThruster->IsMarkedForDestroy() && pThruster->GetOwnerId() == ClientId)
				pThruster->Reset();
			continue;
		}
		if(CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt))
		{
			if(!pSignal->IsMarkedForDestroy() && pSignal->GetOwnerId() == ClientId)
				pSignal->Reset();
			continue;
		}
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			if(!pWheel->IsMarkedForDestroy() && pWheel->GetOwnerId() == ClientId)
				pWheel->Reset();
			continue;
		}
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(!pHinge->IsMarkedForDestroy() && pHinge->GetOwnerId() == ClientId)
				pHinge->Reset();
			continue;
		}
		if(CBuilderSlider *pSlider = dynamic_cast<CBuilderSlider *>(pEnt))
		{
			if(!pSlider->IsMarkedForDestroy() && pSlider->GetOwnerId() == ClientId)
				pSlider->Reset();
			continue;
		}
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(pBlock && !pBlock->IsMarkedForDestroy() && pBlock->GetOwnerId() == ClientId)
			pBlock->Reset();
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

bool CGameControllerBuilder::AreBuildToolsEnabled(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return m_aPlayerBuildToolsEnabled[ClientId];
}

void CGameControllerBuilder::ForceDisableBuildTools(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	m_aPlayerInBuildMode[ClientId] = false;
	m_aPlayerInDemolishMode[ClientId] = false;
	m_aPlayerSelectionStage[ClientId] = SELECTSTAGE_NONE;
	m_aPlayerSuppressPlacementUntilFireRelease[ClientId] = false;
	m_aPlayerHasRopeAnchor[ClientId] = false;
	m_aPlayerRopeAnchor[ClientId] = SBuilderRopeAnchor();
	m_aPlayerBlueprintHasFirstCorner[ClientId] = false;
	m_aPlayerBlueprintPlaceName[ClientId].clear();
	m_aPlayerBlueprintPrevFire[ClientId] = 0;
	m_aPlayerBlueprintPrevHook[ClientId] = 0;
	m_apPlayerOperatingWinch[ClientId] = nullptr;
	m_aPlayerWinchAdjustMode[ClientId] = WINCH_ADJUST_LENGTH;
	m_apPlayerOperatingThruster[ClientId] = nullptr;
	CancelMovingPhysicalBlock(ClientId, true);
	m_aPlayerPrevSpecBuildPlaceInput[ClientId] = 0;
	m_aPlayerLastSpecBuildPaintTick[ClientId] = 0;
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
	auto HingeIt = m_HingeGrid.find(Key);
	auto ExistingIt = m_BlockGrid.find(Key);
	if(HingeIt != m_HingeGrid.end() && ExistingIt != m_BlockGrid.end() && ExistingIt->second != pBlock)
	{
		CBuilderBlock *pBaseBlock = ExistingIt->second;
		if(pBaseBlock && pBaseBlock->IsPlaced() && !pBaseBlock->IsMarkedForDestroy() &&
			(pBaseBlock->GetBlockType() == 0 || pBaseBlock->GetBlockType() == 2) &&
			(pBlock->GetBlockType() == 0 || pBlock->GetBlockType() == 2) &&
			pBaseBlock->GetBlockType() != pBlock->GetBlockType())
		{
			m_HingeBaseBlockGrid[Key] = pBaseBlock;
			m_HingeOverlayBlockGrid[Key] = pBlock;
			HingeIt->second->SetBaseBlock(pBaseBlock);
			HingeIt->second->SetOverlayBlock(pBlock);
			RemoveDoorForBlock(pBaseBlock);
			m_BlockGrid[Key] = pBlock;
			if(pBlock->HasCollision())
				CreateDoorForBlock(pBlock);
			MarkBlockGroupDirty(pBaseBlock);
			MarkBlockGroupDirty(pBlock);
			SetBlockGroupsDirty();
			return;
		}
	}
	m_BlockGrid[Key] = pBlock;
}

void CGameControllerBuilder::UnregisterBlock(CBuilderBlock* pBlock)
{
	if(!pBlock) return;
	uint64_t Key = PosToGridKey(pBlock->GetPos());
	auto BaseIt = m_HingeBaseBlockGrid.find(Key);
	if(BaseIt != m_HingeBaseBlockGrid.end() && BaseIt->second == pBlock)
	{
		m_HingeBaseBlockGrid.erase(BaseIt);
		auto HingeIt = m_HingeGrid.find(Key);
		if(HingeIt != m_HingeGrid.end())
			HingeIt->second->SetBaseBlock(nullptr);
	}
	auto OverlayIt = m_HingeOverlayBlockGrid.find(Key);
	if(OverlayIt != m_HingeOverlayBlockGrid.end() && OverlayIt->second == pBlock)
	{
		m_HingeOverlayBlockGrid.erase(OverlayIt);
		auto HingeIt = m_HingeGrid.find(Key);
		if(HingeIt != m_HingeGrid.end())
			HingeIt->second->SetOverlayBlock(nullptr);
		auto BaseIt2 = m_HingeBaseBlockGrid.find(Key);
		if(BaseIt2 != m_HingeBaseBlockGrid.end() && BaseIt2->second && !BaseIt2->second->IsMarkedForDestroy())
		{
			m_BlockGrid[Key] = BaseIt2->second;
			if(BaseIt2->second->HasCollision())
				CreateDoorForBlock(BaseIt2->second);
			return;
		}
	}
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

CBuilderBlock* CGameControllerBuilder::GetBlockAtGridForType(int gx, int gy, int BlockType)
{
	const uint64_t Key = GridKey(gx, gy);
	auto OverlayIt = m_HingeOverlayBlockGrid.find(Key);
	if(OverlayIt != m_HingeOverlayBlockGrid.end() && OverlayIt->second && OverlayIt->second->GetBlockType() == BlockType)
		return OverlayIt->second;
	auto BaseIt = m_HingeBaseBlockGrid.find(Key);
	if(BaseIt != m_HingeBaseBlockGrid.end() && BaseIt->second && BaseIt->second->GetBlockType() == BlockType)
		return BaseIt->second;
	CBuilderBlock *pBlock = GetBlockAtGrid(gx, gy);
	if(pBlock && pBlock->GetBlockType() == BlockType)
		return pBlock;
	return nullptr;
}

CBuilderBlock* CGameControllerBuilder::GetBlockAtPos(vec2 Pos)
{
	return GetBlockAtGrid((int)Pos.x / 32, (int)Pos.y / 32);
}

CBuilderBlock* CGameControllerBuilder::GetHingeBaseBlockAtGrid(int gx, int gy)
{
	auto It = m_HingeBaseBlockGrid.find(GridKey(gx, gy));
	return It != m_HingeBaseBlockGrid.end() ? It->second : nullptr;
}

CBuilderBlock* CGameControllerBuilder::GetHingeOverlayBlockAtGrid(int gx, int gy)
{
	auto It = m_HingeOverlayBlockGrid.find(GridKey(gx, gy));
	return It != m_HingeOverlayBlockGrid.end() ? It->second : nullptr;
}

CBuilderHinge* CGameControllerBuilder::GetHingeAtGrid(int gx, int gy)
{
	auto It = m_HingeGrid.find(GridKey(gx, gy));
	return It != m_HingeGrid.end() ? It->second : nullptr;
}

bool CGameControllerBuilder::IsBlockValid(CBuilderBlock* pBlock)
{
	if(!pBlock) return false;
	uint64_t Key = PosToGridKey(pBlock->GetPos());
	auto BaseIt = m_HingeBaseBlockGrid.find(Key);
	if(BaseIt != m_HingeBaseBlockGrid.end() && BaseIt->second == pBlock)
		return true;
	auto OverlayIt = m_HingeOverlayBlockGrid.find(Key);
	if(OverlayIt != m_HingeOverlayBlockGrid.end() && OverlayIt->second == pBlock)
		return true;
	auto it = m_BlockGrid.find(Key);
	return it != m_BlockGrid.end() && it->second == pBlock;
}

bool CGameControllerBuilder::CanPlaceHingeOverlayBlock(vec2 GridPos, int ClientId, int BlockType)
{
	if(BlockType != 0 && BlockType != 2)
		return false;
	const uint64_t Key = PosToGridKey(GridPos);
	auto HingeIt = m_HingeGrid.find(Key);
	if(HingeIt == m_HingeGrid.end() || !HingeIt->second || HingeIt->second->IsMarkedForDestroy())
		return false;
	if(m_HingeOverlayBlockGrid.find(Key) != m_HingeOverlayBlockGrid.end())
		return false;
	auto BaseIt = m_HingeBaseBlockGrid.find(Key);
	CBuilderBlock *pBaseBlock = BaseIt != m_HingeBaseBlockGrid.end() ? BaseIt->second : nullptr;
	if(!pBaseBlock)
	{
		auto MainIt = m_BlockGrid.find(Key);
		pBaseBlock = MainIt != m_BlockGrid.end() ? MainIt->second : nullptr;
	}
	if(!pBaseBlock || !pBaseBlock->IsPlaced() || pBaseBlock->IsMarkedForDestroy())
		return false;
	if(pBaseBlock->GetBlockType() != 0 && pBaseBlock->GetBlockType() != 2)
		return false;
	if(pBaseBlock->GetBlockType() == BlockType)
		return false;
	return IsBlockVisibleTo(pBaseBlock->GetOwnerId(), ClientId);
}

bool CGameControllerBuilder::IsBlockHiddenByHingeOverlay(CBuilderBlock *pBlock) const
{
	if(!pBlock)
		return false;
	const uint64_t Key = PosToGridKey(pBlock->GetPos());
	auto BaseIt = m_HingeBaseBlockGrid.find(Key);
	auto OverlayIt = m_HingeOverlayBlockGrid.find(Key);
	if(m_BlockOutlines.find(pBlock) != m_BlockOutlines.end())
		return false;
	return BaseIt != m_HingeBaseBlockGrid.end() && BaseIt->second == pBlock &&
		OverlayIt != m_HingeOverlayBlockGrid.end() && OverlayIt->second && !OverlayIt->second->IsMarkedForDestroy();
}

bool CGameControllerBuilder::IsPhysicalizedHingeAt(vec2 Pos) const
{
	const uint64_t Key = PosToGridKey(Pos);
	auto HingeIt = m_HingeGrid.find(Key);
	return HingeIt != m_HingeGrid.end() && HingeIt->second && !HingeIt->second->IsMarkedForDestroy() && HingeIt->second->IsReadyForJoint();
}

void CGameControllerBuilder::RegisterHinge(CBuilderHinge *pHinge, CBuilderBlock *pBaseBlock)
{
	if(!pHinge || !pBaseBlock)
		return;
	const uint64_t Key = PosToGridKey(pHinge->GetPos());
	m_HingeGrid[Key] = pHinge;
	m_HingeBaseBlockGrid[Key] = pBaseBlock;
	pHinge->SetBaseBlock(pBaseBlock);
}

void CGameControllerBuilder::UnregisterHinge(CBuilderHinge *pHinge)
{
	if(!pHinge)
		return;
	const uint64_t Key = PosToGridKey(pHinge->GetPos());
	auto HingeIt = m_HingeGrid.find(Key);
	if(HingeIt != m_HingeGrid.end() && HingeIt->second == pHinge)
		m_HingeGrid.erase(HingeIt);
}

bool CGameControllerBuilder::DemolishTopHingeLayer(int ClientId, vec2 Pos)
{
	const uint64_t Key = PosToGridKey(Pos);
	auto OverlayIt = m_HingeOverlayBlockGrid.find(Key);
	if(OverlayIt == m_HingeOverlayBlockGrid.end() || !OverlayIt->second)
		return false;
	CBuilderBlock *pOverlayBlock = OverlayIt->second;
	if(pOverlayBlock->IsMarkedForDestroy() || !pOverlayBlock->IsPlaced())
		return false;
	if(!IsBlockVisibleToSnap(ClientId, pOverlayBlock->GetPos(), pOverlayBlock->GetOwnerId()))
		return false;
	if(IsPhysicalizedHingeAt(Pos))
	{
		GameServer()->SendChatTarget(ClientId, "先反物理化，再拆除铰链方块");
		return false;
	}

	RemoveDoorForBlock(pOverlayBlock);
	ClearBlockOutline(pOverlayBlock);
	UnregisterBlock(pOverlayBlock);
	pOverlayBlock->Reset();
	auto BaseIt = m_HingeBaseBlockGrid.find(Key);
	if(BaseIt != m_HingeBaseBlockGrid.end() && BaseIt->second && !BaseIt->second->IsMarkedForDestroy())
	{
		m_BlockGrid[Key] = BaseIt->second;
		CreateDoorForBlock(BaseIt->second);
		MarkBlockGroupDirty(BaseIt->second);
	}
	SetBlockGroupsDirty();
	OnBuilderBlockDemolished(ClientId, Pos);
	GameServer()->CreateHammerHit(Pos);
	GameServer()->SendChatTarget(ClientId, "已拆除铰链上层方块");
	return true;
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
