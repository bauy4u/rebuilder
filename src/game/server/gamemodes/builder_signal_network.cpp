/* Builder signal network implementation */
#include "builder.h"

#include "../entities/builder_block.h"
#include "../entities/builder_hinge.h"
#include "../entities/builder_rope.h"
#include "../entities/builder_signal.h"
#include "../entities/builder_thruster.h"
#include "../entities/builder_wire.h"
#include "../entities/builder_winch.h"
#include "../entities/character.h"
#include "../entities/physical_block.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <engine/server.h>
#include <game/server/entity.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>


bool CGameControllerBuilder::ShouldShowBuilderWire(int SnappingClient, int OwnerId)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return true;
	if(SnappingClient < 0 || SnappingClient >= MAX_CLIENTS)
		return false;
	if(OwnerId >= 0 && !IsBlockVisibleTo(OwnerId, SnappingClient))
		return false;

	CPlayer *pPlayer = GameServer()->m_apPlayers[SnappingClient];
	CCharacter *pChr = pPlayer ? pPlayer->GetCharacter() : nullptr;
	return pChr && m_aPlayerRopeStyle[SnappingClient] == ROPETOOLMODE_WIRE &&
		(pChr->GetActiveWeapon() == WEAPON_SHOTGUN || pChr->GetActiveWeapon() == WEAPON_HAMMER);
}

bool CGameControllerBuilder::IsWeightPlateBlock(CBuilderBlock *pBlock) const
{
	return pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() &&
		pBlock->GetBlockType() == BUILDER_BLOCK_WEIGHT_PLATE;
}

int CGameControllerBuilder::CalculateWeightPlateSignal(CBuilderBlock *pStart)
{
	if(!IsWeightPlateBlock(pStart))
		return 0;

	std::vector<CBuilderBlock *> vGroup;
	std::vector<CBuilderBlock *> vQueue;
	std::unordered_set<CBuilderBlock *> GroupSet;
	vGroup.push_back(pStart);
	vQueue.push_back(pStart);
	GroupSet.insert(pStart);
	for(size_t Head = 0; Head < vQueue.size(); Head++)
	{
		CBuilderBlock *pCur = vQueue[Head];
		const int Gx = (int)floor(pCur->GetPos().x / 32.0f);
		const int Gy = (int)floor(pCur->GetPos().y / 32.0f);
		const int aDx[] = {1, -1, 0, 0};
		const int aDy[] = {0, 0, 1, -1};
		for(int i = 0; i < 4; i++)
		{
			CBuilderBlock *pOther = GetBlockAtGridForType(Gx + aDx[i], Gy + aDy[i], BUILDER_BLOCK_WEIGHT_PLATE);
			if(!IsWeightPlateBlock(pOther) || GroupSet.find(pOther) != GroupSet.end())
				continue;
			GroupSet.insert(pOther);
			vGroup.push_back(pOther);
			vQueue.push_back(pOther);
		}
	}

	auto IsPlateSupportingPoint = [&](vec2 Pos, float XPad, float TopRange, float BottomRange) {
		for(CBuilderBlock *pPlate : vGroup)
		{
			const vec2 PlatePos = pPlate->GetPos();
			if(absolute(Pos.x - PlatePos.x) <= XPad && Pos.y >= PlatePos.y - TopRange && Pos.y <= PlatePos.y + BottomRange)
				return true;
		}
		return false;
	};

	int Strength = 0;
	std::unordered_set<CBuilderBlock *> CountedStaticBlocks;
	auto CountStaticGroupFromSeed = [&](CBuilderBlock *pSeed) {
		if(!pSeed || !pSeed->IsPlaced() || pSeed->IsMarkedForDestroy() || IsWeightPlateBlock(pSeed))
			return;
		if(CountedStaticBlocks.find(pSeed) != CountedStaticBlocks.end())
			return;
		std::vector<CBuilderBlock *> vObject;
		std::vector<CBuilderBlock *> vObjectQueue;
		std::unordered_set<CBuilderBlock *> ObjectSet;
		vObject.push_back(pSeed);
		vObjectQueue.push_back(pSeed);
		ObjectSet.insert(pSeed);
		for(size_t Head = 0; Head < vObjectQueue.size(); Head++)
		{
			CBuilderBlock *pCur = vObjectQueue[Head];
			const int Gx = (int)floor(pCur->GetPos().x / 32.0f);
			const int Gy = (int)floor(pCur->GetPos().y / 32.0f);
			const int aDx[] = {1, -1, 0, 0};
			const int aDy[] = {0, 0, 1, -1};
			for(int i = 0; i < 4; i++)
			{
				CBuilderBlock *pOther = GetBlockAtGridForType(Gx + aDx[i], Gy + aDy[i], pSeed->GetBlockType());
				if(!pOther || !pOther->IsPlaced() || pOther->IsMarkedForDestroy() || ObjectSet.find(pOther) != ObjectSet.end())
					continue;
				ObjectSet.insert(pOther);
				vObject.push_back(pOther);
				vObjectQueue.push_back(pOther);
			}
		}
		for(CBuilderBlock *pBlock : vObject)
		{
			if(CountedStaticBlocks.insert(pBlock).second)
			{
				Strength += 5;
			}
		}
	};

	for(CBuilderBlock *pPlate : vGroup)
	{
		const int Gx = (int)floor(pPlate->GetPos().x / 32.0f);
		const int Gy = (int)floor(pPlate->GetPos().y / 32.0f);
		CountStaticGroupFromSeed(GetBlockAtGrid(Gx, Gy - 1));
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
			continue;
		const float C = cosf(pBlock->GetAngle());
		const float S = sinf(pBlock->GetAngle());
		bool Supported = false;
		for(vec2 Cell : pBlock->GetLocalCells())
		{
			const vec2 WorldCell = pBlock->GetPos() + vec2(Cell.x * C - Cell.y * S, Cell.x * S + Cell.y * C);
			if(IsPlateSupportingPoint(WorldCell, 22.0f, 56.0f, 8.0f))
			{
				Supported = true;
				break;
			}
		}
		if(!Supported)
			continue;
		Strength += (int)pBlock->GetLocalCells().size() * 5;
	}

	auto IsPlayerOnPlateGroup = [&](vec2 Pos) {
		for(CBuilderBlock *pPlate : vGroup)
		{
			if(absolute(Pos.x - pPlate->GetPos().x) <= 22.0f &&
				Pos.y >= pPlate->GetPos().y - 64.0f && Pos.y <= pPlate->GetPos().y - 20.0f)
				return true;
		}
		return false;
	};

	bool aPlayerCounted[MAX_CLIENTS] = {};
	for(CCharacter *pChr = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChr; pChr = (CCharacter *)pChr->TypeNext())
	{
		if(!pChr->IsAlive())
			continue;
		const int ClientId = pChr->GetPlayer() ? pChr->GetPlayer()->GetCid() : -1;
		if(ClientId >= 0 && ClientId < MAX_CLIENTS && aPlayerCounted[ClientId])
			continue;
		if(IsPlayerOnPlateGroup(pChr->GetPos()))
		{
			Strength += 5;
			if(ClientId >= 0 && ClientId < MAX_CLIENTS)
				aPlayerCounted[ClientId] = true;
		}
	}

	return std::clamp(Strength, 0, 100);
}

void CGameControllerBuilder::UpdateSignalNetwork()
{
	std::vector<CBuilderSignal *> vSignals;
	std::vector<CBuilderThruster *> vThrusters;
	std::vector<CBuilderWinch *> vWinches;
	std::vector<CBuilderHinge *> vRotors;
	std::vector<CBuilderWire *> vSignalWires;

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt))
		{
			if(!pSignal->IsMarkedForDestroy() && pSignal->IsPlaced())
				vSignals.push_back(pSignal);
			continue;
		}
		if(CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt))
		{
			if(!pThruster->IsMarkedForDestroy() && pThruster->IsPlaced())
				vThrusters.push_back(pThruster);
			continue;
		}
		if(CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt))
		{
			if(!pWinch->IsMarkedForDestroy() && pWinch->IsPlaced())
				vWinches.push_back(pWinch);
			continue;
		}
		if(CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt))
		{
			if(!pHinge->IsMarkedForDestroy() && pHinge->IsPlaced() && pHinge->IsControlled())
				vRotors.push_back(pHinge);
		}
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
		if(pWire && !pWire->IsMarkedForDestroy() && pWire->IsSignalWire())
			vSignalWires.push_back(pWire);
	}

	for(CBuilderSignal *pSignal : vSignals)
	{
		pSignal->ResetSignalInput();
		pSignal->RefreshSignalOutput();
	}
	for(CBuilderThruster *pThruster : vThrusters)
		pThruster->SetSignalStrength(0);
	for(CBuilderWinch *pWinch : vWinches)
		pWinch->SetSignalStrength(0);
	for(CBuilderHinge *pRotor : vRotors)
		pRotor->SetSignalStrength(0);
	for(CBuilderWire *pWire : vSignalWires)
		pWire->SetSignalStrength(0);

	auto IsValidSignalTarget = [](const SBuilderRopeAnchor &Anchor) {
		return Anchor.m_Type == ERopeAnchorType::SIGNAL && Anchor.m_pSignal &&
			!Anchor.m_pSignal->IsMarkedForDestroy() && Anchor.m_pSignal->CanSignalInput();
	};
	auto IsValidThrusterTarget = [](const SBuilderRopeAnchor &Anchor) {
		return Anchor.m_Type == ERopeAnchorType::THRUSTER && Anchor.m_pThruster &&
			!Anchor.m_pThruster->IsMarkedForDestroy();
	};
	auto IsValidWinchTarget = [](const SBuilderRopeAnchor &Anchor) {
		return Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch &&
			!Anchor.m_pWinch->IsMarkedForDestroy();
	};
	auto IsValidRotorTarget = [](const SBuilderRopeAnchor &Anchor) {
		return Anchor.m_Type == ERopeAnchorType::HINGE && Anchor.m_pHinge &&
			!Anchor.m_pHinge->IsMarkedForDestroy() && Anchor.m_pHinge->IsControlled();
	};
	auto CountSplitterOutputs = [&](CBuilderSignal *pSource) {
		int Count = 0;
		for(CBuilderWire *pWire : vSignalWires)
		{
			const SBuilderRopeAnchor &A = pWire->GetAnchorA();
			const SBuilderRopeAnchor &B = pWire->GetAnchorB();
			if(A.m_Type == ERopeAnchorType::SIGNAL && A.m_pSignal == pSource &&
				(IsValidSignalTarget(B) || IsValidThrusterTarget(B) || IsValidWinchTarget(B) || IsValidRotorTarget(B)))
				Count++;
		}
		return maximum(Count, 1);
	};
	std::unordered_map<CBuilderBlock *, int> WeightPlateSignalCache;
	auto GetWeightPlateSignal = [&](CBuilderBlock *pBlock) {
		auto It = WeightPlateSignalCache.find(pBlock);
		if(It != WeightPlateSignalCache.end())
			return It->second;
		const int Strength = CalculateWeightPlateSignal(pBlock);
		WeightPlateSignalCache.emplace(pBlock, Strength);
		return Strength;
	};
	auto AttenuateWireSignal = [](CBuilderWire *pWire, int Strength, bool Regulated) {
		if(Regulated || Strength <= 0)
			return std::clamp(Strength, 0, 100);
		vec2 PosA;
		vec2 PosB;
		if(!CBuilderRope::GetAnchorWorldPos(pWire->GetAnchorA(), &PosA) || !CBuilderRope::GetAnchorWorldPos(pWire->GetAnchorB(), &PosB))
			return 0;
		const int Cells = maximum(1, (int)ceilf(distance(PosA, PosB) / 32.0f));
		return std::clamp(Strength - maximum(0, Cells - 1) * 5, 0, 100);
	};

	for(int Iteration = 0; Iteration < 8; Iteration++)
	{
		for(CBuilderSignal *pSignal : vSignals)
			pSignal->ResetSignalInput();
		for(CBuilderThruster *pThruster : vThrusters)
			pThruster->SetSignalStrength(0);
		for(CBuilderWinch *pWinch : vWinches)
			pWinch->SetSignalStrength(0);
		for(CBuilderHinge *pRotor : vRotors)
			pRotor->SetSignalStrength(0);
		for(CBuilderWire *pWire : vSignalWires)
			pWire->SetSignalStrength(0);

		for(CBuilderWire *pWire : vSignalWires)
		{
			const SBuilderRopeAnchor &A = pWire->GetAnchorA();
			const SBuilderRopeAnchor &B = pWire->GetAnchorB();
			CBuilderSignal *pSource = A.m_Type == ERopeAnchorType::SIGNAL ? A.m_pSignal : nullptr;
			CBuilderBlock *pWeightPlateSource = A.m_Type == ERopeAnchorType::BUILDER_BLOCK ? A.m_pBuilderBlock : nullptr;
			if(pSource && (pSource->IsMarkedForDestroy() || !pSource->CanSignalOutput()))
				continue;
			if(!pSource && !IsWeightPlateBlock(pWeightPlateSource))
				continue;
			int Strength = pSource ? pSource->GetSignalOutputStrength() : GetWeightPlateSignal(pWeightPlateSource);
			if(Strength <= 0)
				continue;
			if(pSource && pSource->GetSignalTool() == SIGNALTOOL_SPLITTER)
			{
				const int OutputCount = CountSplitterOutputs(pSource);
				Strength = (Strength + OutputCount - 1) / OutputCount;
			}
			Strength = AttenuateWireSignal(pWire, Strength, pSource && pSource->GetSignalTool() == SIGNALTOOL_REGULATOR);
			if(Strength <= 0)
				continue;

			if(IsValidSignalTarget(B))
			{
				B.m_pSignal->SetSignalInput(Strength);
				pWire->SetSignalStrength(Strength);
			}
			else if(IsValidThrusterTarget(B))
			{
				B.m_pThruster->SetSignalStrength(Strength);
				pWire->SetSignalStrength(Strength);
			}
			else if(IsValidWinchTarget(B))
			{
				B.m_pWinch->SetSignalStrength(Strength);
				pWire->SetSignalStrength(Strength);
			}
			else if(IsValidRotorTarget(B))
			{
				B.m_pHinge->SetSignalStrength(Strength);
				pWire->SetSignalStrength(Strength);
			}
		}

		for(CBuilderSignal *pSignal : vSignals)
			pSignal->RefreshSignalOutput();
	}
	for(CBuilderSignal *pSignal : vSignals)
		pSignal->CommitSignalState();
}
