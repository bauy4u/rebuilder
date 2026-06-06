#include "physical_block.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_rope.h"
#include "builder_seat.h"
#include "builder_signal.h"
#include "builder_slider.h"
#include "builder_wheel.h"
#include "builder_winch.h"
#include "character.h"
#include "physical_block_utils.h"

#include <algorithm>
#include <box2d/box2d.h>
#include <cstdint>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <engine/shared/config.h>
#include <game/gamecore.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>


void CPhysicalBlock::ResolvePhysicalBlockCollisions()
{
	static int s_LastBox2DSolveTick = -1;
	if(s_LastBox2DSolveTick == Server()->Tick())
		return;
	if(!ShouldRunBuilderPhysicsTick(Server()->Tick(), Server()->TickSpeed()))
		return;
	s_LastBox2DSolveTick = Server()->Tick();

	struct SBlockBody
	{
		CPhysicalBlock *m_pBlock;
		b2Body *m_pBody;
		bool m_HasStaticSupportContact;
		bool m_HasStaticSideContact;
		vec2 m_StartPos;
		float m_StartAngle;
	};
	struct SGridRect
	{
		int m_MinGx;
		int m_MaxGx;
		int m_MinGy;
		int m_MaxGy;
	};
	struct SCharacterBody
	{
		CCharacter *m_pChar;
		b2Body *m_pBody;
		bool m_HasBlockContact;
		bool m_SupportedByBlock;
		vec2 m_BlockNormal;
	};
	struct SStaticRunKey
	{
		int m_RunStart;
		int m_RunEnd;
		int m_Gy;

		bool operator==(const SStaticRunKey &Other) const
		{
			return m_RunStart == Other.m_RunStart && m_RunEnd == Other.m_RunEnd && m_Gy == Other.m_Gy;
		}
	};
	struct SStaticRunKeyHash
	{
		std::size_t operator()(const SStaticRunKey &Key) const
		{
			uint64_t Hash = (uint32_t)Key.m_RunStart;
			Hash = (Hash * 1099511628211ULL) ^ (uint32_t)Key.m_RunEnd;
			Hash = (Hash * 1099511628211ULL) ^ (uint32_t)Key.m_Gy;
			return (std::size_t)Hash;
		}
	};
	struct SStaticBodyCacheEntry
	{
		b2Body *m_pBody;
		int m_LastUsedTick;
	};
	struct SHingeJointCacheEntry
	{
		b2RevoluteJoint *m_pJoint;
		b2Body *m_pProxyBody;
		CPhysicalBlock *m_pBlockA;
		CPhysicalBlock *m_pBlockB;
		CPhysicalBlock *m_pBaseBlock;
		CPhysicalBlock *m_pDrivenBlock;
		bool m_StaticAnchor;
		bool m_Controlled;
		bool m_UsesProxy;
	};
	struct SSliderJointCacheEntry
	{
		b2PrismaticJoint *m_pJoint;
		CPhysicalBlock *m_pBlock;
	};
	struct SSpringJointCacheEntry
	{
		b2DistanceJoint *m_pJoint;
		b2Body *m_pBodyA;
		b2Body *m_pBodyB;
		float m_RestLength;
		float m_Stiffness;
		bool m_Rigid;
	};
	struct SNoCollideBlockPair
	{
		uintptr_t m_A;
		uintptr_t m_B;

		bool operator==(const SNoCollideBlockPair &Other) const
		{
			return m_A == Other.m_A && m_B == Other.m_B;
		}
	};
	struct SNoCollideBlockPairHash
	{
		std::size_t operator()(const SNoCollideBlockPair &Pair) const
		{
			return (std::size_t)(Pair.m_A ^ (Pair.m_B * 1099511628211ULL));
		}
	};
	auto MakeNoCollidePair = [](CPhysicalBlock *pA, CPhysicalBlock *pB) {
		uintptr_t A = reinterpret_cast<uintptr_t>(pA);
		uintptr_t B = reinterpret_cast<uintptr_t>(pB);
		if(A > B)
			std::swap(A, B);
		return SNoCollideBlockPair{A, B};
	};
	struct SBuilderContactFilter : public b2ContactFilter
	{
		std::unordered_set<SNoCollideBlockPair, SNoCollideBlockPairHash> m_NoCollideBlockPairs;

		bool ShouldCollide(b2Fixture *pFixtureA, b2Fixture *pFixtureB) override
		{
			b2Body *pBodyA = pFixtureA->GetBody();
			b2Body *pBodyB = pFixtureB->GetBody();
			CPhysicalBlock *pBlockA = pBodyA ? reinterpret_cast<CPhysicalBlock *>(pBodyA->GetUserData().pointer) : nullptr;
			CPhysicalBlock *pBlockB = pBodyB ? reinterpret_cast<CPhysicalBlock *>(pBodyB->GetUserData().pointer) : nullptr;
			if(pBlockA && pBlockB && pBlockA != pBlockB)
			{
				uintptr_t A = reinterpret_cast<uintptr_t>(pBlockA);
				uintptr_t B = reinterpret_cast<uintptr_t>(pBlockB);
				if(A > B)
					std::swap(A, B);
				if(m_NoCollideBlockPairs.find(SNoCollideBlockPair{A, B}) != m_NoCollideBlockPairs.end())
					return false;
			}

			const b2Filter &FilterA = pFixtureA->GetFilterData();
			const b2Filter &FilterB = pFixtureB->GetFilterData();
			if(FilterA.groupIndex == FilterB.groupIndex && FilterA.groupIndex != 0)
				return FilterA.groupIndex > 0;
			return (FilterA.maskBits & FilterB.categoryBits) != 0 && (FilterA.categoryBits & FilterB.maskBits) != 0;
		}
	};
	struct SPersistentBox2DState
	{
		std::unique_ptr<b2World> m_pWorld;
		CCollision *m_pCollision = nullptr;
		b2Body *m_pGroundBody = nullptr;
		std::unordered_map<CPhysicalBlock *, b2Body *> m_BlockBodies;
		std::unordered_map<SStaticRunKey, SStaticBodyCacheEntry, SStaticRunKeyHash> m_MapStaticBodiesByRun;
		std::unordered_map<SStaticRunKey, SStaticBodyCacheEntry, SStaticRunKeyHash> m_BuilderStaticBodiesByRun;
		std::unordered_map<CBuilderHinge *, SHingeJointCacheEntry> m_HingeJoints;
		std::unordered_map<CBuilderSlider *, SSliderJointCacheEntry> m_SliderJoints;
		std::unordered_map<CBuilderRope *, SSpringJointCacheEntry> m_SpringJoints;
	};

	std::vector<SBlockBody> vBodies;
	vBodies.reserve(64);
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
			continue;
		if(pBlock->IsBeingMoved())
			continue;
		if(!IsFiniteVec(pBlock->m_Pos) || !IsFiniteVec(pBlock->m_Vel) || !std::isfinite(pBlock->m_Angle) || !std::isfinite(pBlock->m_AngularVel))
		{
			pBlock->Reset();
			continue;
		}
		vBodies.push_back({pBlock, nullptr, false, false, pBlock->m_Pos, pBlock->m_Angle});
	}

	static constexpr float PhysScale = 32.0f;
	static constexpr float InvPhysScale = 1.0f / PhysScale;
	static constexpr uint16_t Box2DCategoryBlockSolver = 0x0001;
	static constexpr uint16_t Box2DCategoryStatic = 0x0002;
	static constexpr uint16_t Box2DCategoryCharacter = 0x0004;
	static constexpr uint16_t Box2DCategoryBlockCharacter = 0x0008;
	static constexpr uint16_t Box2DCategoryWheel = 0x0010;
	static SPersistentBox2DState s_Box2D;
	static SBuilderContactFilter s_BuilderContactFilter;

	if(vBodies.empty())
	{
		if(s_Box2D.m_pWorld)
		{
			for(auto &Entry : s_Box2D.m_HingeJoints)
			{
				s_Box2D.m_pWorld->DestroyJoint(Entry.second.m_pJoint);
				if(Entry.second.m_pProxyBody)
					s_Box2D.m_pWorld->DestroyBody(Entry.second.m_pProxyBody);
			}
			s_Box2D.m_HingeJoints.clear();
			for(auto &Entry : s_Box2D.m_SliderJoints)
				s_Box2D.m_pWorld->DestroyJoint(Entry.second.m_pJoint);
			s_Box2D.m_SliderJoints.clear();
			for(auto &Entry : s_Box2D.m_SpringJoints)
				s_Box2D.m_pWorld->DestroyJoint(Entry.second.m_pJoint);
			s_Box2D.m_SpringJoints.clear();
			for(auto &Entry : s_Box2D.m_BlockBodies)
				s_Box2D.m_pWorld->DestroyBody(Entry.second);
			s_Box2D.m_BlockBodies.clear();
			for(auto &Entry : s_Box2D.m_BuilderStaticBodiesByRun)
				s_Box2D.m_pWorld->DestroyBody(Entry.second.m_pBody);
			s_Box2D.m_BuilderStaticBodiesByRun.clear();
			if(s_Box2D.m_pGroundBody)
			{
				s_Box2D.m_pWorld->DestroyBody(s_Box2D.m_pGroundBody);
				s_Box2D.m_pGroundBody = nullptr;
			}
		}
		return;
	}

	const bool ResetWorld = !s_Box2D.m_pWorld || s_Box2D.m_pCollision != Collision();
	if(ResetWorld)
	{
		s_Box2D = SPersistentBox2DState{};
		s_Box2D.m_pWorld = std::make_unique<b2World>(b2Vec2(0.0f, 0.0f));
		s_Box2D.m_pWorld->SetContactFilter(&s_BuilderContactFilter);
		s_Box2D.m_pWorld->SetAllowSleeping(false);
		s_Box2D.m_pWorld->SetWarmStarting(true);
		s_Box2D.m_pWorld->SetContinuousPhysics(true);
		s_Box2D.m_pCollision = Collision();
		b2BodyDef GroundBodyDef;
		s_Box2D.m_pGroundBody = s_Box2D.m_pWorld->CreateBody(&GroundBodyDef);
	}

	b2World &World = *s_Box2D.m_pWorld;
	World.SetContactFilter(&s_BuilderContactFilter);
	s_BuilderContactFilter.m_NoCollideBlockPairs.clear();

	auto CreateStaticRunBody = [&](int RunStart, int RunEnd, int Gy) {
		const float RunWidth = (float)(RunEnd - RunStart + 1);
		const float CenterX = ((float)(RunStart + RunEnd) * 16.0f + 16.0f) * InvPhysScale;
		const float CenterY = ((float)Gy * 32.0f + 16.0f) * InvPhysScale;

		b2BodyDef BodyDef;
		BodyDef.type = b2_staticBody;
		BodyDef.position.Set(CenterX, CenterY);
		b2Body *pBody = World.CreateBody(&BodyDef);

		b2PolygonShape Shape;
		const float HalfWidth = RunWidth * 0.5f;
		const float HalfHeight = 0.5f;
		const float Bevel = minimum(0.10f, minimum(HalfWidth, HalfHeight) * 0.35f);
		if(HalfWidth > Bevel + 0.01f && HalfHeight > Bevel + 0.01f)
		{
			b2Vec2 aVerts[8] = {
				b2Vec2(-HalfWidth + Bevel, -HalfHeight),
				b2Vec2(HalfWidth - Bevel, -HalfHeight),
				b2Vec2(HalfWidth, -HalfHeight + Bevel),
				b2Vec2(HalfWidth, HalfHeight - Bevel),
				b2Vec2(HalfWidth - Bevel, HalfHeight),
				b2Vec2(-HalfWidth + Bevel, HalfHeight),
				b2Vec2(-HalfWidth, HalfHeight - Bevel),
				b2Vec2(-HalfWidth, -HalfHeight + Bevel)};
			Shape.Set(aVerts, 8);
		}
		else
		{
			Shape.SetAsBox(HalfWidth, HalfHeight);
		}
		b2FixtureDef FixtureDef;
		FixtureDef.shape = &Shape;
		FixtureDef.friction = 0.58f;
		FixtureDef.restitution = 0.0f;
		FixtureDef.filter.categoryBits = Box2DCategoryStatic;
		FixtureDef.filter.maskBits = Box2DCategoryBlockSolver | Box2DCategoryWheel | Box2DCategoryCharacter;
		pBody->CreateFixture(&FixtureDef);
		return pBody;
	};

	auto EnsureMapStaticBodies = [&](int MinGx, int MaxGx, int MinGy, int MaxGy) {
		if(!Collision() || Collision()->GetWidth() <= 0 || Collision()->GetHeight() <= 0)
			return;

		const int MapMinGx = std::clamp(MinGx, 0, Collision()->GetWidth() - 1);
		const int MapMaxGx = std::clamp(MaxGx, 0, Collision()->GetWidth() - 1);
		const int MapMinGy = std::clamp(MinGy, 0, Collision()->GetHeight() - 1);
		const int MapMaxGy = std::clamp(MaxGy, 0, Collision()->GetHeight() - 1);
		for(int Gy = MapMinGy; Gy <= MapMaxGy; Gy++)
		{
			for(int Gx = MapMinGx; Gx <= MapMaxGx;)
			{
				if(!Collision()->IsSolid(Gx * 32 + 16, Gy * 32 + 16))
				{
					Gx++;
					continue;
				}

				int RunStart = Gx;
				while(RunStart > 0 && Collision()->IsSolid((RunStart - 1) * 32 + 16, Gy * 32 + 16))
					RunStart--;
				int RunEnd = Gx;
				while(RunEnd + 1 < Collision()->GetWidth() && Collision()->IsSolid((RunEnd + 1) * 32 + 16, Gy * 32 + 16))
					RunEnd++;

				const SStaticRunKey Key = {RunStart, RunEnd, Gy};
				auto It = s_Box2D.m_MapStaticBodiesByRun.find(Key);
				if(It == s_Box2D.m_MapStaticBodiesByRun.end())
					s_Box2D.m_MapStaticBodiesByRun.emplace(Key, SStaticBodyCacheEntry{CreateStaticRunBody(RunStart, RunEnd, Gy), Server()->Tick()});
				else
					It->second.m_LastUsedTick = Server()->Tick();
				Gx = RunEnd + 1;
			}
		}
	};

	auto PruneUnusedMapStaticBodies = [&]() {
		static int s_LastPruneTick = -1;
		if(s_LastPruneTick >= 0 && Server()->Tick() - s_LastPruneTick < Server()->TickSpeed())
			return;
		s_LastPruneTick = Server()->Tick();
		const int KeepTicks = Server()->TickSpeed() * 10;
		for(auto It = s_Box2D.m_MapStaticBodiesByRun.begin(); It != s_Box2D.m_MapStaticBodiesByRun.end();)
		{
			if(Server()->Tick() - It->second.m_LastUsedTick <= KeepTicks)
			{
				++It;
				continue;
			}
			World.DestroyBody(It->second.m_pBody);
			It = s_Box2D.m_MapStaticBodiesByRun.erase(It);
		}
	};

	auto UseContinuousCollisionForBlock = [](CPhysicalBlock *pBlock) {
		if(!pBlock)
			return false;
		const int CellCount = (int)pBlock->m_vLocalCells.size();
		return CellCount <= 24 && length(pBlock->m_Vel) > 18.0f;
	};

	std::unordered_set<CPhysicalBlock *> ActiveBlocks;
	ActiveBlocks.reserve(vBodies.size());
	for(const SBlockBody &BodyData : vBodies)
		ActiveBlocks.insert(BodyData.m_pBlock);

	std::unordered_map<CPhysicalBlock *, std::vector<CBuilderSeat *>> SeatsByBlock;
	std::unordered_map<CPhysicalBlock *, std::vector<CBuilderSignal *>> SignalsByBlock;
	std::unordered_map<CPhysicalBlock *, std::vector<CBuilderWheel *>> WheelsByBlock;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		if(CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt))
		{
			CPhysicalBlock *pAttachedBlock = pSeat->GetAttachedPhysicalBlock();
			if(pAttachedBlock && ActiveBlocks.find(pAttachedBlock) != ActiveBlocks.end() &&
				!pSeat->IsMarkedForDestroy() && pSeat->IsPlaced())
				SeatsByBlock[pAttachedBlock].push_back(pSeat);
			continue;
		}
		if(CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt))
		{
			CPhysicalBlock *pAttachedBlock = pSignal->GetAttachedPhysicalBlock();
			if(pAttachedBlock && ActiveBlocks.find(pAttachedBlock) != ActiveBlocks.end() &&
				!pSignal->IsMarkedForDestroy() && pSignal->IsPlaced())
				SignalsByBlock[pAttachedBlock].push_back(pSignal);
			continue;
		}
		if(CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt))
		{
			CPhysicalBlock *pAttachedBlock = pWheel->GetAttachedPhysicalBlock();
			if(pAttachedBlock && ActiveBlocks.find(pAttachedBlock) != ActiveBlocks.end() &&
				!pWheel->IsMarkedForDestroy() && pWheel->IsPlaced())
				WheelsByBlock[pAttachedBlock].push_back(pWheel);
		}
	}

	auto CreatePhysicalBlockBody = [&](CPhysicalBlock *pBlock) {
		b2BodyDef BodyDef;
		BodyDef.type = b2_dynamicBody;
		BodyDef.position.Set(pBlock->m_Pos.x * InvPhysScale, pBlock->m_Pos.y * InvPhysScale);
		BodyDef.angle = pBlock->m_Angle;
		BodyDef.linearVelocity.Set(pBlock->m_Vel.x * InvPhysScale, pBlock->m_Vel.y * InvPhysScale);
		BodyDef.angularVelocity = pBlock->m_AngularVel;
		BodyDef.linearDamping = 0.01f;
		BodyDef.angularDamping = 0.08f;
		BodyDef.bullet = UseContinuousCollisionForBlock(pBlock);
		BodyDef.userData.pointer = reinterpret_cast<uintptr_t>(pBlock);
		b2Body *pBody = World.CreateBody(&BodyDef);

		std::vector<vec2> vFixtureCells = pBlock->m_vLocalCells;
		std::sort(vFixtureCells.begin(), vFixtureCells.end(), [](const vec2 &A, const vec2 &B) {
			if(absolute(A.y - B.y) > 0.1f)
				return A.y < B.y;
			return A.x < B.x;
		});

		for(size_t i = 0; i < vFixtureCells.size();)
		{
			const float RowY = vFixtureCells[i].y;
			size_t RowEnd = i + 1;
			while(RowEnd < vFixtureCells.size() && absolute(vFixtureCells[RowEnd].y - RowY) <= 0.1f)
				RowEnd++;

			for(size_t RunStart = i; RunStart < RowEnd;)
			{
				size_t RunEnd = RunStart;
				while(RunEnd + 1 < RowEnd && absolute(vFixtureCells[RunEnd + 1].x - vFixtureCells[RunEnd].x - 32.0f) <= 0.1f)
					RunEnd++;

				const float StartX = vFixtureCells[RunStart].x;
				const float EndX = vFixtureCells[RunEnd].x;
				const float Width = (EndX - StartX + 32.0f) * InvPhysScale;
				const float CenterX = (StartX + EndX) * 0.5f * InvPhysScale;
				const float CenterY = RowY * InvPhysScale;

				b2PolygonShape Shape;
				const float HalfWidth = maximum(Width * 0.5f - PHYSICAL_BLOCK_FIXTURE_SKIN, 0.05f);
				const float HalfHeight = maximum(0.5f - PHYSICAL_BLOCK_FIXTURE_SKIN, 0.05f);
				const float Bevel = minimum(0.05f, minimum(HalfWidth, HalfHeight) * 0.25f);
				if(HalfWidth > Bevel + 0.01f && HalfHeight > Bevel + 0.01f)
				{
					b2Vec2 aVerts[8] = {
						b2Vec2(CenterX - HalfWidth + Bevel, CenterY - HalfHeight),
						b2Vec2(CenterX + HalfWidth - Bevel, CenterY - HalfHeight),
						b2Vec2(CenterX + HalfWidth, CenterY - HalfHeight + Bevel),
						b2Vec2(CenterX + HalfWidth, CenterY + HalfHeight - Bevel),
						b2Vec2(CenterX + HalfWidth - Bevel, CenterY + HalfHeight),
						b2Vec2(CenterX - HalfWidth + Bevel, CenterY + HalfHeight),
						b2Vec2(CenterX - HalfWidth, CenterY + HalfHeight - Bevel),
						b2Vec2(CenterX - HalfWidth, CenterY - HalfHeight + Bevel)};
					Shape.Set(aVerts, 8);
				}
				else
				{
					Shape.SetAsBox(HalfWidth, HalfHeight, b2Vec2(CenterX, CenterY), 0.0f);
				}

				b2FixtureDef FixtureDef;
				FixtureDef.shape = &Shape;
				FixtureDef.density = pBlock->GetPhysicsDensity();
				FixtureDef.friction = 0.52f;
				FixtureDef.restitution = 0.0f;
				FixtureDef.filter.categoryBits = Box2DCategoryBlockSolver;
				FixtureDef.filter.maskBits = Box2DCategoryBlockSolver | Box2DCategoryStatic | Box2DCategoryWheel;
				pBody->CreateFixture(&FixtureDef);

				b2PolygonShape CharacterShape;
				const float CharacterHalfWidth = maximum(Width * 0.5f - 0.01f, 0.05f);
				const float CharacterHalfHeight = 0.49f;
				CharacterShape.SetAsBox(CharacterHalfWidth, CharacterHalfHeight, b2Vec2(CenterX, CenterY), 0.0f);

				b2FixtureDef CharacterFixtureDef;
				CharacterFixtureDef.shape = &CharacterShape;
				CharacterFixtureDef.density = 0.0f;
				CharacterFixtureDef.friction = 0.03f;
				CharacterFixtureDef.restitution = 0.0f;
				CharacterFixtureDef.filter.categoryBits = Box2DCategoryBlockCharacter;
				CharacterFixtureDef.filter.maskBits = Box2DCategoryCharacter;
				pBody->CreateFixture(&CharacterFixtureDef);

				RunStart = RunEnd + 1;
			}

			i = RowEnd;
		}

		auto SeatsIt = SeatsByBlock.find(pBlock);
		const std::vector<CBuilderSeat *> *pvSeats = SeatsIt != SeatsByBlock.end() ? &SeatsIt->second : nullptr;
		if(pvSeats)
		{
			for(CBuilderSeat *pSeat : *pvSeats)
			{
				const vec2 SeatLocal = pSeat->GetLocalAnchor();
				b2PolygonShape SeatShape;
				SeatShape.SetAsBox(0.46f, 0.46f, b2Vec2(SeatLocal.x * InvPhysScale, SeatLocal.y * InvPhysScale), 0.0f);

				b2FixtureDef SeatFixtureDef;
				SeatFixtureDef.shape = &SeatShape;
				SeatFixtureDef.density = pBlock->GetPhysicsDensity() * 0.35f;
				SeatFixtureDef.friction = 0.45f;
				SeatFixtureDef.restitution = 0.0f;
				SeatFixtureDef.filter.categoryBits = Box2DCategoryBlockSolver;
				SeatFixtureDef.filter.maskBits = Box2DCategoryBlockSolver | Box2DCategoryStatic | Box2DCategoryWheel;
				pBody->CreateFixture(&SeatFixtureDef);
			}
		}

		auto SignalsIt = SignalsByBlock.find(pBlock);
		const std::vector<CBuilderSignal *> *pvSignals = SignalsIt != SignalsByBlock.end() ? &SignalsIt->second : nullptr;
		if(pvSignals)
		{
			for(CBuilderSignal *pSignal : *pvSignals)
			{
				const vec2 SignalLocal = pSignal->GetLocalAnchor();
				b2PolygonShape SignalShape;
				SignalShape.SetAsBox(0.42f, 0.42f, b2Vec2(SignalLocal.x * InvPhysScale, SignalLocal.y * InvPhysScale), 0.0f);

				b2FixtureDef SignalFixtureDef;
				SignalFixtureDef.shape = &SignalShape;
				SignalFixtureDef.density = pBlock->GetPhysicsDensity() * 0.22f;
				SignalFixtureDef.friction = 0.42f;
				SignalFixtureDef.restitution = 0.0f;
				SignalFixtureDef.filter.categoryBits = Box2DCategoryBlockSolver;
				SignalFixtureDef.filter.maskBits = Box2DCategoryBlockSolver | Box2DCategoryStatic | Box2DCategoryWheel;
				pBody->CreateFixture(&SignalFixtureDef);

				b2FixtureDef SignalCharacterFixtureDef;
				SignalCharacterFixtureDef.shape = &SignalShape;
				SignalCharacterFixtureDef.density = 0.0f;
				SignalCharacterFixtureDef.friction = 0.03f;
				SignalCharacterFixtureDef.restitution = 0.0f;
				SignalCharacterFixtureDef.filter.categoryBits = Box2DCategoryBlockCharacter;
				SignalCharacterFixtureDef.filter.maskBits = Box2DCategoryCharacter;
				pBody->CreateFixture(&SignalCharacterFixtureDef);
			}
		}

		auto WheelsIt = WheelsByBlock.find(pBlock);
		const std::vector<CBuilderWheel *> *pvWheels = WheelsIt != WheelsByBlock.end() ? &WheelsIt->second : nullptr;
		if(pvWheels)
		{
			for(CBuilderWheel *pWheel : *pvWheels)
			{
				const vec2 WheelLocal = pWheel->GetLocalAnchor();
				b2CircleShape WheelShape;
				WheelShape.m_p.Set(WheelLocal.x * InvPhysScale, WheelLocal.y * InvPhysScale);
				WheelShape.m_radius = pWheel->GetWheelRadius() * InvPhysScale;

				b2FixtureDef WheelFixtureDef;
				WheelFixtureDef.shape = &WheelShape;
				WheelFixtureDef.density = pBlock->GetPhysicsDensity() * 0.45f;
				WheelFixtureDef.friction = 0.08f;
				WheelFixtureDef.restitution = 0.0f;
				WheelFixtureDef.filter.categoryBits = Box2DCategoryBlockSolver;
				WheelFixtureDef.filter.maskBits = Box2DCategoryBlockSolver | Box2DCategoryStatic;
				pBody->CreateFixture(&WheelFixtureDef);

				b2FixtureDef WheelCharacterFixtureDef;
				WheelCharacterFixtureDef.shape = &WheelShape;
				WheelCharacterFixtureDef.density = 0.0f;
				WheelCharacterFixtureDef.friction = 0.03f;
				WheelCharacterFixtureDef.restitution = 0.0f;
				WheelCharacterFixtureDef.filter.categoryBits = Box2DCategoryBlockCharacter;
				WheelCharacterFixtureDef.filter.maskBits = Box2DCategoryCharacter;
				pBody->CreateFixture(&WheelCharacterFixtureDef);
			}
		}

		return pBody;
	};

	for(auto It = s_Box2D.m_HingeJoints.begin(); It != s_Box2D.m_HingeJoints.end();)
	{
		CBuilderHinge *pHinge = It->first;
		CPhysicalBlock *pBlockA = pHinge && !pHinge->IsMarkedForDestroy() ? pHinge->GetBlockA() : nullptr;
		CPhysicalBlock *pBlockB = pHinge && !pHinge->IsMarkedForDestroy() ? pHinge->GetBlockB() : nullptr;
		const bool StaticAnchor = pHinge && pHinge->HasStaticAnchor();
		const bool Controlled = pHinge && pHinge->IsControlled();
		bool Valid = false;
		if(Controlled)
		{
			CPhysicalBlock *pBaseBlock = pBlockA;
			CPhysicalBlock *pDrivenBlock = pBlockB;
			const bool UsesProxy = pBaseBlock != nullptr;
			Valid = pHinge && !pHinge->IsMarkedForDestroy() && pHinge->IsReadyForJoint() &&
				pDrivenBlock && ActiveBlocks.find(pDrivenBlock) != ActiveBlocks.end() &&
				(!pBaseBlock || ActiveBlocks.find(pBaseBlock) != ActiveBlocks.end()) &&
				It->second.m_pBaseBlock == pBaseBlock &&
				It->second.m_pDrivenBlock == pDrivenBlock &&
				It->second.m_Controlled == true &&
				It->second.m_UsesProxy == UsesProxy;
		}
		else
		{
			CPhysicalBlock *pJointBlockA = pBlockA ? pBlockA : pBlockB;
			CPhysicalBlock *pJointBlockB = StaticAnchor ? nullptr : pBlockB;
			Valid = pHinge && !pHinge->IsMarkedForDestroy() && pHinge->IsReadyForJoint() &&
				pJointBlockA && ActiveBlocks.find(pJointBlockA) != ActiveBlocks.end() &&
				(StaticAnchor || (pJointBlockB && ActiveBlocks.find(pJointBlockB) != ActiveBlocks.end())) &&
				It->second.m_pBlockA == pJointBlockA &&
				It->second.m_pBlockB == pJointBlockB &&
				It->second.m_StaticAnchor == StaticAnchor &&
				It->second.m_Controlled == false;
		}
		if(Valid)
		{
			++It;
			continue;
		}
		World.DestroyJoint(It->second.m_pJoint);
		if(It->second.m_pProxyBody)
			World.DestroyBody(It->second.m_pProxyBody);
		It = s_Box2D.m_HingeJoints.erase(It);
	}

	for(auto It = s_Box2D.m_SliderJoints.begin(); It != s_Box2D.m_SliderJoints.end();)
	{
		CBuilderSlider *pSlider = It->first;
		CPhysicalBlock *pBlock = pSlider && !pSlider->IsMarkedForDestroy() ? pSlider->GetAttachedPhysicalBlock() : nullptr;
		const bool Valid = pSlider && !pSlider->IsMarkedForDestroy() && pSlider->IsPlaced() &&
			pBlock && ActiveBlocks.find(pBlock) != ActiveBlocks.end() &&
			It->second.m_pBlock == pBlock;
		if(Valid)
		{
			++It;
			continue;
		}
		World.DestroyJoint(It->second.m_pJoint);
		It = s_Box2D.m_SliderJoints.erase(It);
	}

	for(auto It = s_Box2D.m_SpringJoints.begin(); It != s_Box2D.m_SpringJoints.end();)
	{
		CBuilderRope *pRope = It->first;
		const float WantedRest = pRope ? pRope->GetRestLength() * InvPhysScale : 0.0f;
		const float WantedStiffness = pRope ? pRope->GetSpringStiffness() : 0.0f;
		const bool WantedRigid = pRope && pRope->IsRigidRod();
		auto BodyStillActive = [&](b2Body *pBody) {
			if(!pBody)
				return false;
			if(pBody == s_Box2D.m_pGroundBody)
				return true;
			CPhysicalBlock *pBlock = reinterpret_cast<CPhysicalBlock *>(pBody->GetUserData().pointer);
			auto BodyIt = pBlock ? s_Box2D.m_BlockBodies.find(pBlock) : s_Box2D.m_BlockBodies.end();
			return pBlock && ActiveBlocks.find(pBlock) != ActiveBlocks.end() && BodyIt != s_Box2D.m_BlockBodies.end() && BodyIt->second == pBody;
		};
		const bool Valid = pRope && !pRope->IsMarkedForDestroy() && pRope->IsSpring() &&
			It->second.m_pJoint && It->second.m_pBodyA && It->second.m_pBodyB &&
			BodyStillActive(It->second.m_pBodyA) && BodyStillActive(It->second.m_pBodyB) &&
			absolute(It->second.m_RestLength - WantedRest) <= 0.02f &&
			absolute(It->second.m_Stiffness - WantedStiffness) <= 0.02f &&
			It->second.m_Rigid == WantedRigid;
		if(Valid)
		{
			++It;
			continue;
		}
		World.DestroyJoint(It->second.m_pJoint);
		It = s_Box2D.m_SpringJoints.erase(It);
	}

	for(auto It = s_Box2D.m_BlockBodies.begin(); It != s_Box2D.m_BlockBodies.end();)
	{
		if(ActiveBlocks.find(It->first) != ActiveBlocks.end() && !It->first->IsMarkedForDestroy())
		{
			++It;
			continue;
		}
		World.DestroyBody(It->second);
		It = s_Box2D.m_BlockBodies.erase(It);
	}

	vec2 BoundsMin(10000000.0f, 10000000.0f);
	vec2 BoundsMax(-10000000.0f, -10000000.0f);
	std::vector<SGridRect> vBodyGridRects;
	vBodyGridRects.reserve(vBodies.size());
	for(SBlockBody &BodyData : vBodies)
	{
		CPhysicalBlock *pBlock = BodyData.m_pBlock;
		pBlock->m_Vel = ClampBuilderPhysicalVelocity(pBlock->m_Vel);
		const vec2 PredictedPos = pBlock->m_Pos + pBlock->m_Vel;
		const vec2 SweepMin(minimum(pBlock->m_Pos.x, PredictedPos.x) - pBlock->m_Size.x - 64.0f,
			minimum(pBlock->m_Pos.y, PredictedPos.y) - pBlock->m_Size.y - 64.0f);
		const vec2 SweepMax(maximum(pBlock->m_Pos.x, PredictedPos.x) + pBlock->m_Size.x + 64.0f,
			maximum(pBlock->m_Pos.y, PredictedPos.y) + pBlock->m_Size.y + 64.0f);
		BoundsMin.x = minimum(BoundsMin.x, SweepMin.x);
		BoundsMin.y = minimum(BoundsMin.y, SweepMin.y);
		BoundsMax.x = maximum(BoundsMax.x, SweepMax.x);
		BoundsMax.y = maximum(BoundsMax.y, SweepMax.y);
		vBodyGridRects.push_back({
			(int)floor(SweepMin.x / 32.0f),
			(int)floor(SweepMax.x / 32.0f),
			(int)floor(SweepMin.y / 32.0f),
			(int)floor(SweepMax.y / 32.0f),
		});

		auto BodyIt = s_Box2D.m_BlockBodies.find(pBlock);
		if(BodyIt == s_Box2D.m_BlockBodies.end())
		{
			BodyData.m_pBody = CreatePhysicalBlockBody(pBlock);
			s_Box2D.m_BlockBodies.emplace(pBlock, BodyData.m_pBody);
		}
		else
		{
			BodyData.m_pBody = BodyIt->second;
		}

		const b2Vec2 BodyPos = BodyData.m_pBody->GetPosition();
		const vec2 BodyPosPx(BodyPos.x * PhysScale, BodyPos.y * PhysScale);
		if(length_squared(BodyPosPx - pBlock->m_Pos) > 4.0f || absolute(BodyData.m_pBody->GetAngle() - pBlock->m_Angle) > 0.08f)
			BodyData.m_pBody->SetTransform(b2Vec2(pBlock->m_Pos.x * InvPhysScale, pBlock->m_Pos.y * InvPhysScale), pBlock->m_Angle);
		BodyData.m_pBody->SetLinearVelocity(b2Vec2(pBlock->m_Vel.x * InvPhysScale, pBlock->m_Vel.y * InvPhysScale));
		BodyData.m_pBody->SetAngularVelocity(pBlock->m_AngularVel);
		BodyData.m_pBody->SetBullet(UseContinuousCollisionForBlock(pBlock));
		BodyData.m_pBody->SetAwake(true);
		BodyData.m_pBody->GetUserData().pointer = reinterpret_cast<uintptr_t>(pBlock);
	}

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	for(const SGridRect &Rect : vBodyGridRects)
		EnsureMapStaticBodies(Rect.m_MinGx, Rect.m_MaxGx, Rect.m_MinGy, Rect.m_MaxGy);
	PruneUnusedMapStaticBodies();

	std::unordered_set<SStaticRunKey, SStaticRunKeyHash> CurrentBuilderStaticRuns;
	if(pController)
	{
		const int VisibilityClient = vBodies[0].m_pBlock->m_OwnerId >= 0 && vBodies[0].m_pBlock->m_OwnerId < MAX_CLIENTS ? vBodies[0].m_pBlock->m_OwnerId : SERVER_DEMO_CLIENT;
		for(const SGridRect &Rect : vBodyGridRects)
		{
			for(int Gy = Rect.m_MinGy; Gy <= Rect.m_MaxGy; Gy++)
			{
				for(int Gx = Rect.m_MinGx; Gx <= Rect.m_MaxGx;)
				{
					CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx, Gy);
					CBuilderHinge *pHinge = pBlock ? pController->GetHingeAtGrid(Gx, Gy) : nullptr;
					const bool SolidBuilderBlock = pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() && pBlock->HasCollision() &&
						!(pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
							(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock)) &&
						pController->IsBlockVisibleTo(pBlock->GetOwnerId(), VisibilityClient);
					if(!SolidBuilderBlock)
					{
						Gx++;
						continue;
					}

					const int RunStart = Gx;
					do
					{
						Gx++;
						if(Gx > Rect.m_MaxGx)
							break;
						pBlock = pController->GetBlockAtGrid(Gx, Gy);
						pHinge = pBlock ? pController->GetHingeAtGrid(Gx, Gy) : nullptr;
					} while(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() && pBlock->HasCollision() &&
						!(pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
							(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock)) &&
						pController->IsBlockVisibleTo(pBlock->GetOwnerId(), VisibilityClient));

					const int RunEnd = Gx - 1;
					const SStaticRunKey Key = {RunStart, RunEnd, Gy};
					if(!CurrentBuilderStaticRuns.insert(Key).second)
						continue;
					if(s_Box2D.m_BuilderStaticBodiesByRun.find(Key) == s_Box2D.m_BuilderStaticBodiesByRun.end())
						s_Box2D.m_BuilderStaticBodiesByRun.emplace(Key, SStaticBodyCacheEntry{CreateStaticRunBody(RunStart, RunEnd, Gy), Server()->Tick()});
				}
			}
		}
	}
	for(auto It = s_Box2D.m_BuilderStaticBodiesByRun.begin(); It != s_Box2D.m_BuilderStaticBodiesByRun.end();)
	{
		if(CurrentBuilderStaticRuns.find(It->first) != CurrentBuilderStaticRuns.end())
		{
			++It;
			continue;
		}
		World.DestroyBody(It->second.m_pBody);
		It = s_Box2D.m_BuilderStaticBodiesByRun.erase(It);
	}

	std::vector<SCharacterBody> vCharacterBodies;
	vCharacterBodies.reserve(MAX_CLIENTS);
	auto IsNearAnyBodyRect = [&](vec2 Pos) {
		const int Gx = (int)floor(Pos.x / 32.0f);
		const int Gy = (int)floor(Pos.y / 32.0f);
		for(const SGridRect &Rect : vBodyGridRects)
		{
			if(Gx >= Rect.m_MinGx - 3 && Gx <= Rect.m_MaxGx + 3 &&
				Gy >= Rect.m_MinGy - 3 && Gy <= Rect.m_MaxGy + 3)
				return true;
		}
		return false;
	};
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive() || !pChar->GetPlayer())
			continue;
		const vec2 CharPos = pChar->GetPos();
		if(!IsNearAnyBodyRect(CharPos))
			continue;
		vCharacterBodies.push_back({pChar, nullptr, false, false, vec2(0.0f, 0.0f)});
	}

	std::unordered_map<CCharacter *, SCharacterBody *> CharacterBodyByEntity;
	CharacterBodyByEntity.reserve(vCharacterBodies.size());
	for(SCharacterBody &CharData : vCharacterBodies)
		CharacterBodyByEntity.emplace(CharData.m_pChar, &CharData);
	std::unordered_map<CPhysicalBlock *, SBlockBody *> BlockBodyByEntity;
	BlockBodyByEntity.reserve(vBodies.size());
	for(SBlockBody &BodyData : vBodies)
		BlockBodyByEntity.emplace(BodyData.m_pBlock, &BodyData);

	for(SCharacterBody &CharData : vCharacterBodies)
	{
		CCharacter *pChar = CharData.m_pChar;
		b2BodyDef BodyDef;
		BodyDef.type = b2_dynamicBody;
		BodyDef.position.Set(pChar->GetPos().x * InvPhysScale, pChar->GetPos().y * InvPhysScale);
		BodyDef.linearVelocity.Set(pChar->Core()->m_Vel.x * InvPhysScale, pChar->Core()->m_Vel.y * InvPhysScale);
		BodyDef.fixedRotation = true;
		BodyDef.bullet = true;
		BodyDef.userData.pointer = reinterpret_cast<uintptr_t>(pChar);
		CharData.m_pBody = World.CreateBody(&BodyDef);

		b2PolygonShape Shape;
		const float TeeHalf = (CCharacterCore::PhysicalSize() * 0.5f) * InvPhysScale;
		const float TeeBevel = 3.0f * InvPhysScale;
		b2Vec2 aTeeVerts[8] = {
			b2Vec2(-TeeHalf + TeeBevel, -TeeHalf),
			b2Vec2(TeeHalf - TeeBevel, -TeeHalf),
			b2Vec2(TeeHalf, -TeeHalf + TeeBevel),
			b2Vec2(TeeHalf, TeeHalf - TeeBevel),
			b2Vec2(TeeHalf - TeeBevel, TeeHalf),
			b2Vec2(-TeeHalf + TeeBevel, TeeHalf),
			b2Vec2(-TeeHalf, TeeHalf - TeeBevel),
			b2Vec2(-TeeHalf, -TeeHalf + TeeBevel)};
		Shape.Set(aTeeVerts, 8);
		b2FixtureDef FixtureDef;
		FixtureDef.shape = &Shape;
		FixtureDef.density = 1.0f;
		FixtureDef.friction = 0.03f;
		FixtureDef.restitution = 0.0f;
		FixtureDef.filter.categoryBits = Box2DCategoryCharacter;
		FixtureDef.filter.maskBits = Box2DCategoryBlockCharacter | Box2DCategoryWheel | Box2DCategoryStatic;
		CharData.m_pBody->CreateFixture(&FixtureDef);
	}

	if(!s_Box2D.m_pGroundBody)
	{
		b2BodyDef GroundBodyDef;
		s_Box2D.m_pGroundBody = World.CreateBody(&GroundBodyDef);
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSlider *pSlider = dynamic_cast<CBuilderSlider *>(pEnt);
		if(!pSlider || pSlider->IsMarkedForDestroy() || !pSlider->IsPlaced())
			continue;
		CPhysicalBlock *pBlock = pSlider->GetAttachedPhysicalBlock();
		if(!pBlock || ActiveBlocks.find(pBlock) == ActiveBlocks.end())
			continue;
		auto BodyIt = s_Box2D.m_BlockBodies.find(pBlock);
		if(BodyIt == s_Box2D.m_BlockBodies.end())
			continue;
		if(s_Box2D.m_SliderJoints.find(pSlider) != s_Box2D.m_SliderJoints.end())
			continue;

		b2Body *pBody = BodyIt->second;
		if(!pBody || !s_Box2D.m_pGroundBody)
			continue;
		const vec2 RawAxis = pSlider->GetAxis();
		const vec2 Axis = IsFiniteVec(RawAxis) && length_squared(RawAxis) > 0.0001f ? normalize(RawAxis) : vec2(1.0f, 0.0f);
		const vec2 Anchor = pSlider->GetAttachPos();
		if(!IsFiniteVec(Anchor) || !IsFiniteVec(Axis))
			continue;
		b2PrismaticJointDef JointDef;
		JointDef.Initialize(s_Box2D.m_pGroundBody, pBody, b2Vec2(Anchor.x * InvPhysScale, Anchor.y * InvPhysScale), b2Vec2(Axis.x, Axis.y));
		JointDef.collideConnected = false;
		JointDef.enableLimit = false;
		JointDef.enableMotor = true;
		JointDef.motorSpeed = 0.0f;
		JointDef.maxMotorForce = absolute(Axis.y) > absolute(Axis.x) ? 6.0f : 2.5f;
		b2PrismaticJoint *pJoint = static_cast<b2PrismaticJoint *>(World.CreateJoint(&JointDef));
		s_Box2D.m_SliderJoints.emplace(pSlider, SSliderJointCacheEntry{pJoint, pBlock});
	}

	auto ResolveSpringBody = [&](const SBuilderRopeAnchor &Anchor, b2Body **ppBody, b2Vec2 *pLocalAnchor) {
		if(!ppBody || !pLocalAnchor)
			return false;
		*ppBody = nullptr;
		*pLocalAnchor = b2Vec2(0.0f, 0.0f);
		vec2 WorldPos;
		if(!CBuilderRope::GetAnchorWorldPos(Anchor, &WorldPos))
			return false;
		CPhysicalBlock *pBlock = nullptr;
		vec2 LocalPos(0.0f, 0.0f);
		if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && Anchor.m_pBlock && !Anchor.m_pBlock->IsMarkedForDestroy())
		{
			pBlock = Anchor.m_pBlock;
			LocalPos = Anchor.m_LocalPos;
		}
		else if(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch && !Anchor.m_pWinch->IsMarkedForDestroy())
		{
			pBlock = Anchor.m_pWinch->GetAttachedPhysicalBlock();
			if(pBlock)
				LocalPos = pBlock->WorldToLocalAnchor(Anchor.m_pWinch->GetAttachPos());
		}
		if(pBlock)
		{
			if(ActiveBlocks.find(pBlock) == ActiveBlocks.end())
				return false;
			auto BodyIt = s_Box2D.m_BlockBodies.find(pBlock);
			if(BodyIt == s_Box2D.m_BlockBodies.end())
				return false;
			*ppBody = BodyIt->second;
			pLocalAnchor->Set(LocalPos.x * InvPhysScale, LocalPos.y * InvPhysScale);
			return *ppBody != nullptr;
		}
		if(Anchor.m_Type == ERopeAnchorType::GROUND || Anchor.m_Type == ERopeAnchorType::BUILDER_BLOCK)
		{
			*ppBody = s_Box2D.m_pGroundBody;
			*pLocalAnchor = s_Box2D.m_pGroundBody->GetLocalPoint(b2Vec2(WorldPos.x * InvPhysScale, WorldPos.y * InvPhysScale));
			return *ppBody != nullptr;
		}
		return false;
	};

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
		if(!pRope || pRope->IsMarkedForDestroy() || !pRope->IsSpring())
			continue;
		if(s_Box2D.m_SpringJoints.find(pRope) != s_Box2D.m_SpringJoints.end())
			continue;
		b2Body *pBodyA = nullptr;
		b2Body *pBodyB = nullptr;
		b2Vec2 LocalA;
		b2Vec2 LocalB;
		if(!ResolveSpringBody(pRope->GetAnchorA(), &pBodyA, &LocalA) || !ResolveSpringBody(pRope->GetAnchorB(), &pBodyB, &LocalB))
			continue;
		if(!pBodyA || !pBodyB || pBodyA == pBodyB)
			continue;
		const float WantedRestLength = pRope->GetRestLength() * InvPhysScale;
		if(!std::isfinite(WantedRestLength))
			continue;
		const float RestLength = std::clamp(WantedRestLength, 0.12f, 64.0f);
		b2DistanceJointDef JointDef;
		JointDef.bodyA = pBodyA;
		JointDef.bodyB = pBodyB;
		JointDef.localAnchorA = LocalA;
		JointDef.localAnchorB = LocalB;
		JointDef.length = RestLength;
		const bool Rigid = pRope->IsRigidRod();
		if(Rigid)
		{
			JointDef.minLength = RestLength;
			JointDef.maxLength = RestLength;
			JointDef.stiffness = 0.0f;
			JointDef.damping = 0.0f;
		}
		else
		{
			JointDef.minLength = maximum(0.04f, RestLength * 0.12f);
			JointDef.maxLength = maximum(RestLength * 3.0f, RestLength + 2.0f);
			const float Frequency = 0.45f + std::clamp(pRope->GetSpringStiffness(), 0.0f, 1.0f) * 2.1f;
			const float DampingRatio = 0.55f + std::clamp(pRope->GetSpringStiffness(), 0.0f, 1.0f) * 0.25f;
			b2LinearStiffness(JointDef.stiffness, JointDef.damping, Frequency, DampingRatio, pBodyA, pBodyB);
		}
		JointDef.collideConnected = true;
		b2DistanceJoint *pJoint = static_cast<b2DistanceJoint *>(World.CreateJoint(&JointDef));
		s_Box2D.m_SpringJoints.emplace(pRope, SSpringJointCacheEntry{pJoint, pBodyA, pBodyB, RestLength, pRope->GetSpringStiffness(), Rigid});
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderHinge *pHinge = dynamic_cast<CBuilderHinge *>(pEnt);
		if(!pHinge || pHinge->IsMarkedForDestroy() || !pHinge->IsReadyForJoint())
			continue;

		CPhysicalBlock *pBlockA = pHinge->GetBlockA();
		CPhysicalBlock *pBlockB = pHinge->GetBlockB();
		const bool StaticAnchor = pHinge->HasStaticAnchor();
		if(pHinge->IsControlled())
		{
			if(!pBlockB)
				continue;
			auto DrivenBodyIt = s_Box2D.m_BlockBodies.find(pBlockB);
			if(DrivenBodyIt == s_Box2D.m_BlockBodies.end())
				continue;
			b2Body *pDrivenBody = DrivenBodyIt->second;
			b2Body *pReferenceBody = s_Box2D.m_pGroundBody;
			b2Body *pProxyBody = nullptr;
			if(pBlockA)
			{
				auto BaseBodyIt = s_Box2D.m_BlockBodies.find(pBlockA);
				if(BaseBodyIt == s_Box2D.m_BlockBodies.end())
					continue;
				b2Body *pBaseBody = BaseBodyIt->second;
				b2BodyDef ProxyBodyDef;
				ProxyBodyDef.type = b2_kinematicBody;
				ProxyBodyDef.position = pBaseBody->GetPosition();
				ProxyBodyDef.angle = pBaseBody->GetAngle();
				ProxyBodyDef.linearVelocity = pBaseBody->GetLinearVelocity();
				ProxyBodyDef.angularVelocity = pBaseBody->GetAngularVelocity();
				pProxyBody = World.CreateBody(&ProxyBodyDef);
				pReferenceBody = pProxyBody;
			}
			if(!pDrivenBody || !pReferenceBody || pDrivenBody == pReferenceBody)
				continue;

			auto JointIt = s_Box2D.m_HingeJoints.find(pHinge);
			if(JointIt != s_Box2D.m_HingeJoints.end())
				continue;

			const vec2 Anchor = pHinge->GetAnchorPos();
			b2RevoluteJointDef JointDef;
			JointDef.bodyA = pDrivenBody;
			JointDef.bodyB = pReferenceBody;
			const vec2 DrivenLocal = pHinge->GetLocalAnchorB();
			JointDef.localAnchorA.Set(DrivenLocal.x * InvPhysScale, DrivenLocal.y * InvPhysScale);
			if(pBlockA)
			{
				const vec2 BaseLocal = pHinge->GetLocalAnchorA();
				JointDef.localAnchorB.Set(BaseLocal.x * InvPhysScale, BaseLocal.y * InvPhysScale);
			}
			else
			{
				JointDef.localAnchorB = pReferenceBody->GetLocalPoint(b2Vec2(Anchor.x * InvPhysScale, Anchor.y * InvPhysScale));
			}
			JointDef.referenceAngle = pReferenceBody->GetAngle() - pDrivenBody->GetAngle();
			JointDef.collideConnected = false;
			JointDef.enableLimit = false;
			JointDef.enableMotor = true;
			JointDef.maxMotorTorque = 650.0f;
			JointDef.motorSpeed = 0.0f;
			b2RevoluteJoint *pJoint = static_cast<b2RevoluteJoint *>(World.CreateJoint(&JointDef));
			s_Box2D.m_HingeJoints.emplace(pHinge, SHingeJointCacheEntry{pJoint, pProxyBody, pBlockB, pBlockA ? pBlockA : nullptr, pBlockA, pBlockB, !pBlockA, true, pBlockA != nullptr});
			continue;
		}

		CPhysicalBlock *pJointBlockA = pBlockA ? pBlockA : pBlockB;
		CPhysicalBlock *pJointBlockB = StaticAnchor ? nullptr : pBlockB;
		auto BodyAIt = pJointBlockA ? s_Box2D.m_BlockBodies.find(pJointBlockA) : s_Box2D.m_BlockBodies.end();
		auto BodyBIt = (!StaticAnchor && pJointBlockB) ? s_Box2D.m_BlockBodies.find(pJointBlockB) : s_Box2D.m_BlockBodies.end();
		if(BodyAIt == s_Box2D.m_BlockBodies.end())
			continue;
		b2Body *pBodyA = BodyAIt->second;
		b2Body *pBodyB = StaticAnchor ? s_Box2D.m_pGroundBody : (BodyBIt != s_Box2D.m_BlockBodies.end() ? BodyBIt->second : nullptr);
		if(!pBodyA || !pBodyB || pBodyA == pBodyB)
			continue;

		auto JointIt = s_Box2D.m_HingeJoints.find(pHinge);
		if(JointIt != s_Box2D.m_HingeJoints.end())
			continue;

		const vec2 Anchor = pHinge->GetAnchorPos();
		b2RevoluteJointDef JointDef;
		JointDef.bodyA = pBodyA;
		JointDef.bodyB = pBodyB;
		const vec2 LocalA = pBlockA ? pHinge->GetLocalAnchorA() : pHinge->GetLocalAnchorB();
		JointDef.localAnchorA.Set(LocalA.x * InvPhysScale, LocalA.y * InvPhysScale);
		if(StaticAnchor)
			JointDef.localAnchorB = pBodyB->GetLocalPoint(b2Vec2(Anchor.x * InvPhysScale, Anchor.y * InvPhysScale));
		else
		{
			const vec2 LocalB = pHinge->GetLocalAnchorB();
			JointDef.localAnchorB.Set(LocalB.x * InvPhysScale, LocalB.y * InvPhysScale);
		}
		JointDef.referenceAngle = pBodyB->GetAngle() - pBodyA->GetAngle();
		JointDef.collideConnected = false;
		JointDef.enableLimit = false;
		JointDef.enableMotor = false;
		JointDef.maxMotorTorque = 0.0f;
		JointDef.motorSpeed = 0.0f;
		b2RevoluteJoint *pJoint = static_cast<b2RevoluteJoint *>(World.CreateJoint(&JointDef));
		s_Box2D.m_HingeJoints.emplace(pHinge, SHingeJointCacheEntry{pJoint, nullptr, pJointBlockA, pJointBlockB, nullptr, nullptr, StaticAnchor, false, false});
	}

	for(auto &Entry : s_Box2D.m_HingeJoints)
	{
		CBuilderHinge *pHinge = Entry.first;
		SHingeJointCacheEntry &Cache = Entry.second;
		if(!pHinge || pHinge->IsMarkedForDestroy() || !Cache.m_Controlled || !Cache.m_pJoint)
			continue;
		if(Cache.m_UsesProxy && Cache.m_pBaseBlock && Cache.m_pProxyBody)
		{
			auto BaseBodyIt = s_Box2D.m_BlockBodies.find(Cache.m_pBaseBlock);
			if(BaseBodyIt != s_Box2D.m_BlockBodies.end())
			{
				b2Body *pBaseBody = BaseBodyIt->second;
				Cache.m_pProxyBody->SetTransform(pBaseBody->GetPosition(), pBaseBody->GetAngle());
				Cache.m_pProxyBody->SetLinearVelocity(pBaseBody->GetLinearVelocity());
				Cache.m_pProxyBody->SetAngularVelocity(pBaseBody->GetAngularVelocity());
			}
		}
		const float Target = -pHinge->GetTargetAngle();
		const float Current = Cache.m_pJoint->GetJointAngle();
		const float Delta = std::clamp(Target - Current, -0.75f, 0.75f);
		Cache.m_pJoint->EnableMotor(true);
		Cache.m_pJoint->SetMaxMotorTorque(650.0f);
		Cache.m_pJoint->SetMotorSpeed(Delta * 6.0f);
	}
	for(const auto &Entry : s_Box2D.m_HingeJoints)
	{
		const SHingeJointCacheEntry &Cache = Entry.second;
		if(Cache.m_Controlled && Cache.m_pBaseBlock && Cache.m_pDrivenBlock)
			s_BuilderContactFilter.m_NoCollideBlockPairs.insert(MakeNoCollidePair(Cache.m_pBaseBlock, Cache.m_pDrivenBlock));
	}

	const int SubSteps = std::clamp(g_Config.m_SvBuilderPhysicsSubsteps, 1, 8);
	const float TimeStep = BuilderPhysicsStepScale(Server()->TickSpeed()) / (float)SubSteps;
	auto CorrectRigidRodJoints = [&]() {
		for(auto &Entry : s_Box2D.m_SpringJoints)
		{
			SSpringJointCacheEntry &Cache = Entry.second;
			if(!Cache.m_Rigid || !Cache.m_pJoint || !Cache.m_pBodyA || !Cache.m_pBodyB)
				continue;

			b2Body *pBodyA = Cache.m_pBodyA;
			b2Body *pBodyB = Cache.m_pBodyB;
			const float InvMassA = pBodyA->GetType() == b2_dynamicBody && pBodyA->GetMass() > 0.0f ? 1.0f / pBodyA->GetMass() : 0.0f;
			const float InvMassB = pBodyB->GetType() == b2_dynamicBody && pBodyB->GetMass() > 0.0f ? 1.0f / pBodyB->GetMass() : 0.0f;
			const float InvInertiaA = pBodyA->GetType() == b2_dynamicBody && pBodyA->GetInertia() > 0.0f ? 1.0f / pBodyA->GetInertia() : 0.0f;
			const float InvInertiaB = pBodyB->GetType() == b2_dynamicBody && pBodyB->GetInertia() > 0.0f ? 1.0f / pBodyB->GetInertia() : 0.0f;
			if(InvMassA + InvMassB + InvInertiaA + InvInertiaB <= 0.0f)
				continue;

			b2Vec2 Axis(1.0f, 0.0f);
			b2Vec2 rA(0.0f, 0.0f);
			b2Vec2 rB(0.0f, 0.0f);
			float EffectiveInvMass = 0.0f;
			for(int Iter = 0; Iter < 8; Iter++)
			{
				const b2Vec2 AnchorA = pBodyA->GetWorldPoint(Cache.m_pJoint->GetLocalAnchorA());
				const b2Vec2 AnchorB = pBodyB->GetWorldPoint(Cache.m_pJoint->GetLocalAnchorB());
				b2Vec2 Delta = AnchorB - AnchorA;
				const float Len = Delta.Length();
				if(Len <= 0.0001f)
					break;
				Axis = (1.0f / Len) * Delta;
				const float Error = Len - Cache.m_RestLength;
				if(std::fabs(Error) <= 0.0002f)
					break;

				rA = AnchorA - pBodyA->GetWorldCenter();
				rB = AnchorB - pBodyB->GetWorldCenter();
				const float CrA = b2Cross(rA, Axis);
				const float CrB = b2Cross(rB, Axis);
				EffectiveInvMass = InvMassA + InvMassB + InvInertiaA * CrA * CrA + InvInertiaB * CrB * CrB;
				if(EffectiveInvMass <= 0.000001f)
					break;

				const float Impulse = std::clamp(-Error / EffectiveInvMass, -0.35f, 0.35f);
				const b2Vec2 P = Impulse * Axis;
				if(InvMassA > 0.0f || InvInertiaA > 0.0f)
				{
					const b2Vec2 NewPos = pBodyA->GetPosition() - InvMassA * P;
					const float NewAngle = pBodyA->GetAngle() - InvInertiaA * b2Cross(rA, P);
					pBodyA->SetTransform(NewPos, NewAngle);
				}
				if(InvMassB > 0.0f || InvInertiaB > 0.0f)
				{
					const b2Vec2 NewPos = pBodyB->GetPosition() + InvMassB * P;
					const float NewAngle = pBodyB->GetAngle() + InvInertiaB * b2Cross(rB, P);
					pBodyB->SetTransform(NewPos, NewAngle);
				}
			}

			const b2Vec2 AnchorA = pBodyA->GetWorldPoint(Cache.m_pJoint->GetLocalAnchorA());
			const b2Vec2 AnchorB = pBodyB->GetWorldPoint(Cache.m_pJoint->GetLocalAnchorB());
			b2Vec2 Delta = AnchorB - AnchorA;
			const float Len = Delta.Length();
			if(Len <= 0.0001f)
				continue;
			Axis = (1.0f / Len) * Delta;
			rA = AnchorA - pBodyA->GetWorldCenter();
			rB = AnchorB - pBodyB->GetWorldCenter();
			const float CrA = b2Cross(rA, Axis);
			const float CrB = b2Cross(rB, Axis);
			EffectiveInvMass = InvMassA + InvMassB + InvInertiaA * CrA * CrA + InvInertiaB * CrB * CrB;
			if(EffectiveInvMass <= 0.000001f)
				continue;

			const b2Vec2 AnchorVelA = pBodyA->GetLinearVelocity() + b2Cross(pBodyA->GetAngularVelocity(), rA);
			const b2Vec2 AnchorVelB = pBodyB->GetLinearVelocity() + b2Cross(pBodyB->GetAngularVelocity(), rB);
			const float Error = Len - Cache.m_RestLength;
			const float Bias = std::clamp((Error / TimeStep) * 0.35f, -6.0f, 6.0f);
			const float AxisVel = b2Dot(AnchorVelB - AnchorVelA, Axis);
			if(std::fabs(AxisVel) > 0.0005f || std::fabs(Bias) > 0.0005f)
			{
				const float Impulse = std::clamp(-(AxisVel + Bias) / EffectiveInvMass, -0.8f, 0.8f);
				const b2Vec2 P = Impulse * Axis;
				if(InvMassA > 0.0f)
					pBodyA->SetLinearVelocity(pBodyA->GetLinearVelocity() - InvMassA * P);
				if(InvInertiaA > 0.0f)
					pBodyA->SetAngularVelocity(pBodyA->GetAngularVelocity() - InvInertiaA * b2Cross(rA, P));
				if(InvMassB > 0.0f)
					pBodyB->SetLinearVelocity(pBodyB->GetLinearVelocity() + InvMassB * P);
				if(InvInertiaB > 0.0f)
					pBodyB->SetAngularVelocity(pBodyB->GetAngularVelocity() + InvInertiaB * b2Cross(rB, P));
			}
		}
	};
	for(int i = 0; i < SubSteps; i++)
	{
		CorrectRigidRodJoints();
		World.Step(TimeStep, 12, 8);
		CorrectRigidRodJoints();
	}

	int ProcessedContacts = 0;
	static constexpr int MaxProcessedContacts = 4096;
	for(b2Contact *pContact = World.GetContactList(); pContact && ProcessedContacts < MaxProcessedContacts; pContact = pContact->GetNext(), ProcessedContacts++)
	{
		if(!pContact->IsTouching())
			continue;
		b2Body *pBodyA = pContact->GetFixtureA()->GetBody();
		b2Body *pBodyB = pContact->GetFixtureB()->GetBody();
		const uint16_t CategoryA = pContact->GetFixtureA()->GetFilterData().categoryBits;
		const uint16_t CategoryB = pContact->GetFixtureB()->GetFilterData().categoryBits;
		const bool StaticA = (CategoryA & Box2DCategoryStatic) != 0;
		const bool StaticB = (CategoryB & Box2DCategoryStatic) != 0;
		const bool CharacterA = (CategoryA & Box2DCategoryCharacter) != 0;
		const bool CharacterB = (CategoryB & Box2DCategoryCharacter) != 0;
		const bool WheelA = (CategoryA & Box2DCategoryWheel) != 0;
		const bool WheelB = (CategoryB & Box2DCategoryWheel) != 0;
		const bool BlockA = (CategoryA & (Box2DCategoryBlockSolver | Box2DCategoryBlockCharacter)) != 0;
		const bool BlockB = (CategoryB & (Box2DCategoryBlockSolver | Box2DCategoryBlockCharacter)) != 0;
		CCharacter *pCharA = CharacterA ? reinterpret_cast<CCharacter *>(pBodyA->GetUserData().pointer) : nullptr;
		CCharacter *pCharB = CharacterB ? reinterpret_cast<CCharacter *>(pBodyB->GetUserData().pointer) : nullptr;
		CPhysicalBlock *pBlockA = BlockA ? reinterpret_cast<CPhysicalBlock *>(pBodyA->GetUserData().pointer) : nullptr;
		CPhysicalBlock *pBlockB = BlockB ? reinterpret_cast<CPhysicalBlock *>(pBodyB->GetUserData().pointer) : nullptr;
		CBuilderWheel *pWheelA = WheelA ? reinterpret_cast<CBuilderWheel *>(pBodyA->GetUserData().pointer) : nullptr;
		CBuilderWheel *pWheelB = WheelB ? reinterpret_cast<CBuilderWheel *>(pBodyB->GetUserData().pointer) : nullptr;

		if((pBlockA && StaticB) || (pBlockB && StaticA) || (pWheelA && StaticB) || (pWheelB && StaticA))
		{
			CPhysicalBlock *pWheelBlock = pWheelA ? pWheelA->GetAttachedPhysicalBlock() : (pWheelB ? pWheelB->GetAttachedPhysicalBlock() : nullptr);
			CPhysicalBlock *pBlock = pBlockA ? pBlockA : (pBlockB ? pBlockB : pWheelBlock);
			auto BlockBodyIt = BlockBodyByEntity.find(pBlock);
			if(BlockBodyIt != BlockBodyByEntity.end())
			{
				b2WorldManifold WorldManifold;
				pContact->GetWorldManifold(&WorldManifold);
				const b2Vec2 Normal = WorldManifold.normal;
				const bool DynamicBodyIsA = pBlockA || pWheelA;
				const b2Vec2 NormalOnBlock = DynamicBodyIsA ? b2Vec2(-Normal.x, -Normal.y) : Normal;
				if(NormalOnBlock.y < -0.45f && absolute(NormalOnBlock.y) > absolute(NormalOnBlock.x))
					BlockBodyIt->second->m_HasStaticSupportContact = true;
				else if(absolute(NormalOnBlock.x) > 0.45f)
					BlockBodyIt->second->m_HasStaticSideContact = true;
			}
		}

		CCharacter *pChar = pCharA ? pCharA : pCharB;
		CPhysicalBlock *pWheelBlockForChar = pWheelA ? pWheelA->GetAttachedPhysicalBlock() : (pWheelB ? pWheelB->GetAttachedPhysicalBlock() : nullptr);
		CPhysicalBlock *pBlock = pBlockA ? pBlockA : (pBlockB ? pBlockB : pWheelBlockForChar);
		if(!pChar)
			continue;
		const bool HasBlockContact = (pCharA && (pBlockB || pWheelB)) || (pCharB && (pBlockA || pWheelA));
		if(!HasBlockContact)
			continue;

		auto CharBodyIt = CharacterBodyByEntity.find(pChar);
		if(CharBodyIt == CharacterBodyByEntity.end())
			continue;
		SCharacterBody *pCharData = CharBodyIt->second;
		pCharData->m_HasBlockContact = true;

		b2WorldManifold WorldManifold;
		pContact->GetWorldManifold(&WorldManifold);
		const b2Vec2 Normal = WorldManifold.normal;
		const b2Vec2 NormalOnChar = pCharA ? b2Vec2(-Normal.x, -Normal.y) : Normal;
		const vec2 CharNormal(NormalOnChar.x, NormalOnChar.y);
		pCharData->m_BlockNormal += vec2(NormalOnChar.x, NormalOnChar.y);
		if(NormalOnChar.y < -0.45f && absolute(NormalOnChar.y) > absolute(NormalOnChar.x))
			pCharData->m_SupportedByBlock = true;

		b2Body *pBlockBody = pBlockA ? pBodyA : (pBlockB ? pBodyB : (pWheelA ? pBodyA : (pWheelB ? pBodyB : nullptr)));
		if(pBlock && pBlockBody)
		{
			b2Vec2 BlockVel = pBlockBody->GetLinearVelocity();
			const vec2 BlockVelPx(BlockVel.x * PhysScale, BlockVel.y * PhysScale);
			const vec2 CharVel = pChar->Core()->m_Vel;
			if(absolute(CharNormal.x) > absolute(CharNormal.y) * 1.2f)
			{
				const vec2 PushDir = -CharNormal;
				const float RelativePush = dot(CharVel - BlockVelPx, PushDir);
				if(RelativePush > 0.5f)
				{
					const float MassScale = maximum(std::sqrt(maximum(pBlockBody->GetMass(), 1.0f)), 1.0f);
					const float PushAmount = minimum(RelativePush * 0.18f / MassScale, 4.5f);
					BlockVel.x += PushDir.x * PushAmount * InvPhysScale;
					BlockVel.y += PushDir.y * PushAmount * InvPhysScale;
					pBlockBody->SetLinearVelocity(BlockVel);
				}
			}
			else if(CharNormal.y < -0.45f)
			{
				const float AddedX = BlockVel.x - pBlock->m_Vel.x * InvPhysScale;
				if(absolute(AddedX) > 0.001f && AddedX * CharVel.x > 0.0f)
				{
					BlockVel.x -= AddedX * 0.72f;
					pBlockBody->SetLinearVelocity(BlockVel);
				}
			}
		}
	}

	for(SBlockBody &BodyData : vBodies)
	{
		CPhysicalBlock *pBlock = BodyData.m_pBlock;
		if(!pBlock || pBlock->IsMarkedForDestroy() || !BodyData.m_pBody)
			continue;

		const b2Vec2 BodyPos = BodyData.m_pBody->GetPosition();
		const b2Vec2 BodyVel = BodyData.m_pBody->GetLinearVelocity();
		const vec2 SolvedPos = vec2(BodyPos.x * PhysScale, BodyPos.y * PhysScale);
		const float SolvedAngle = BodyData.m_pBody->GetAngle();
		const vec2 StartVel = pBlock->m_Vel;
		vec2 SolvedVel(BodyVel.x * PhysScale, BodyVel.y * PhysScale);
		if(!IsFiniteVec(SolvedPos) || !IsFiniteVec(SolvedVel) || !std::isfinite(SolvedAngle) || !std::isfinite(BodyData.m_pBody->GetAngularVelocity()))
		{
			pBlock->Reset();
			continue;
		}

		vec2 SolveDelta = SolvedPos - BodyData.m_StartPos;
		bool ExcessiveSolveDelta = false;
		if(length(SolveDelta) > 96.0f)
		{
			SolveDelta = ClampVectorLength(SolveDelta, 96.0f);
			ExcessiveSolveDelta = true;
		}

		pBlock->m_Pos = BodyData.m_StartPos + SolveDelta;
		pBlock->m_Angle = std::isfinite(SolvedAngle) ? SolvedAngle : BodyData.m_StartAngle;

		if(BodyData.m_HasStaticSupportContact && !BodyData.m_HasStaticSideContact)
		{
			const float MaxSupportAccel = 1.35f + minimum(absolute(pBlock->m_AngularVel) * 10.0f, 1.4f);
			const float DeltaX = std::clamp(SolvedVel.x - StartVel.x, -MaxSupportAccel, MaxSupportAccel);
			SolvedVel.x = StartVel.x + DeltaX;
		}
		pBlock->m_Vel = ClampBuilderPhysicalVelocity(SolvedVel);
		pBlock->m_AngularVel = BodyData.m_pBody->GetAngularVelocity();
		if(ExcessiveSolveDelta)
		{
			pBlock->m_Vel *= 0.35f;
			pBlock->m_Vel = ClampBuilderPhysicalVelocity(pBlock->m_Vel);
			pBlock->m_AngularVel *= 0.35f;
		}
		if(absolute(pBlock->m_AngularVel) > 0.14f && length(pBlock->m_Vel) > 18.0f)
			pBlock->m_AngularVel *= 0.82f;
		pBlock->m_AngularVel = std::clamp(pBlock->m_AngularVel, -0.16f, 0.16f);
		pBlock->m_Grounded = false;
		pBlock->m_BlockedLeft = false;
		pBlock->m_BlockedRight = false;
		pBlock->m_BlockedUp = false;
		if(pBlock->GameLayerClipped(pBlock->m_Pos))
			pBlock->Reset();
	}

	for(SCharacterBody &CharData : vCharacterBodies)
	{
		CCharacter *pChar = CharData.m_pChar;
		if(!pChar || !pChar->IsAlive() || !CharData.m_pBody || !CharData.m_HasBlockContact)
			continue;

		const b2Vec2 BodyPos = CharData.m_pBody->GetPosition();
		const b2Vec2 BodyVel = CharData.m_pBody->GetLinearVelocity();
		vec2 SolvedPos(BodyPos.x * PhysScale, BodyPos.y * PhysScale);
		const vec2 CurrentPos = pChar->GetPos();
		vec2 Delta = SolvedPos - CurrentPos;
		if(length_squared(CharData.m_BlockNormal) > 0.0001f)
		{
			const vec2 Normal = normalize(CharData.m_BlockNormal);
			const float AlongNormal = maximum(0.0f, dot(Delta, Normal));
			vec2 TangentDelta = Delta - Normal * dot(Delta, Normal);
			const float TangentLength = length(TangentDelta);
			const float TangentLimit = CharData.m_SupportedByBlock ? 4.0f : 1.5f;
			if(TangentLength > TangentLimit)
				TangentDelta *= TangentLimit / TangentLength;
			Delta = Normal * minimum(AlongNormal, 32.0f) + TangentDelta;
			SolvedPos = CurrentPos + Delta;
		}
		const float DeltaLength = length(Delta);
		if(DeltaLength > 48.0f)
			SolvedPos = CurrentPos + Delta * (48.0f / DeltaLength);
		if(Collision()->TestBox(SolvedPos, CCharacterCore::PhysicalSizeVec2()))
		{
			vec2 SafePos = CurrentPos;
			const vec2 XOnly(SolvedPos.x, CurrentPos.y);
			const vec2 YOnly(CurrentPos.x, SolvedPos.y);
			if(!Collision()->TestBox(XOnly, CCharacterCore::PhysicalSizeVec2()))
				SafePos = XOnly;
			else if(!Collision()->TestBox(YOnly, CCharacterCore::PhysicalSizeVec2()))
				SafePos = YOnly;
			else
			{
				const vec2 SafeDelta = SolvedPos - CurrentPos;
				const float SafeDeltaLen = length(SafeDelta);
				const int Steps = std::clamp((int)(SafeDeltaLen / 2.0f) + 1, 1, 24);
				for(int Step = 1; Step <= Steps; Step++)
				{
					const vec2 Candidate = CurrentPos + SafeDelta * ((float)Step / (float)Steps);
					if(Collision()->TestBox(Candidate, CCharacterCore::PhysicalSizeVec2()))
						break;
					SafePos = Candidate;
				}
			}
			if(distance(SafePos, CurrentPos) <= 0.01f)
				continue;
			SolvedPos = SafePos;
		}

		vec2 SolvedVel(BodyVel.x * PhysScale, BodyVel.y * PhysScale);
		const vec2 CurrentVel = pChar->Core()->m_Vel;
		SolvedVel.x = CurrentVel.x + std::clamp(SolvedVel.x - CurrentVel.x, -6.0f, 6.0f);
		SolvedVel.y = CurrentVel.y + std::clamp(SolvedVel.y - CurrentVel.y, -8.0f, 8.0f);

		pChar->SetPosition(SolvedPos);
		pChar->m_Pos = SolvedPos;
		pChar->SetVelocity(SolvedVel);
		if(CharData.m_SupportedByBlock)
			pChar->ResetJumps();
	}

	for(SCharacterBody &CharData : vCharacterBodies)
	{
		if(CharData.m_pBody)
			World.DestroyBody(CharData.m_pBody);
	}
}
