#include "physical_block.h"

#include "builder_buoyancy_solver.h"
#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_signal.h"
#include "character.h"
#include "flowing_freeze.h"
#include "physical_block_utils.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <engine/shared/config.h>
#include <unordered_map>
#include <game/gamecore.h>
#include <game/generated/protocol.h>
#include <game/mapitems.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>
#include <game/server/player.h>

static float Cross(vec2 A, vec2 B);
static vec2 RotateVector(vec2 Local, float Angle);
static vec2 ClosestPointOnSegment(vec2 Point, vec2 A, vec2 B, float *pT = nullptr);
static bool IntersectSegments(vec2 A, vec2 B, vec2 C, vec2 D, float *pT);

CPhysicalBlock::CPhysicalBlock(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType) :
	CPhysicalBlock(pGameWorld, Pos, OwnerId, BlockType, std::vector<vec2>{vec2(0.0f, 0.0f)})
{
}

CPhysicalBlock::CPhysicalBlock(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType, const std::vector<vec2> &vLocalCells) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_FLAG, Pos, 16),
	m_Vel(0, 0),
	m_Size(32, 32),
	m_CollisionSize(28, 28),
	m_PrevPos(Pos),
	m_Angle(0.0f),
	m_PrevAngle(0.0f),
	m_AngularVel(0.0f),
	m_OwnerId(OwnerId),
	m_BlockType(BlockType),
	m_Grounded(false),
	m_BlockedLeft(false),
	m_BlockedRight(false),
	m_BlockedUp(false),
	m_LastThrusterImpulseTick(-1),
	m_ThrusterImpulsesThisTick(0),
	m_MoveOwnerId(-1)
{
	InitializeShape(vLocalCells);
	m_PrevPos = m_Pos;
	m_PrevAngle = m_Angle;
	EnsureLaserIds((int)m_vLocalOutlineEdges.size() + 2);
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		m_aLastCharacterPos[i] = vec2(0.0f, 0.0f);
		m_aHasLastCharacterPos[i] = false;
		m_aHookLocalPos[i] = vec2(0.0f, 0.0f);
		m_aHookedByCharacter[i] = false;
	}

	GameWorld()->InsertEntity(this);
}

CPhysicalBlock::~CPhysicalBlock()
{
	ClearAllHookAttachments(true);
	for(int Id : m_LaserIds)
		Server()->SnapFreeId(Id);
}

void CPhysicalBlock::Reset()
{
	ClearAllHookAttachments(true);
	m_MarkedForDestroy = true;
}

bool CPhysicalBlock::ContainsPoint(vec2 Pos) const
{
	if(IsMarkedForDestroy())
		return false;
	const vec2 Local = RotateVector(Pos - m_Pos, -m_Angle);
	for(vec2 Cell : m_vLocalCells)
	{
		if(absolute(Local.x - Cell.x) <= 17.0f && absolute(Local.y - Cell.y) <= 17.0f)
			return true;
	}
	return false;
}

void CPhysicalBlock::BeginBuilderMove(int ClientId)
{
	m_MoveOwnerId = ClientId;
	m_Vel = vec2(0.0f, 0.0f);
	m_AngularVel = 0.0f;
	ClearAllHookAttachments(true);
}

void CPhysicalBlock::UpdateBuilderMove(vec2 Pos, float Angle)
{
	m_PrevPos = m_Pos;
	m_PrevAngle = m_Angle;
	m_Pos = Pos;
	m_Angle = Angle;
	m_Vel = vec2(0.0f, 0.0f);
	m_AngularVel = 0.0f;
}

void CPhysicalBlock::EndBuilderMove(bool KeepPose)
{
	(void)KeepPose;
	m_MoveOwnerId = -1;
	m_Vel = vec2(0.0f, 0.0f);
	m_AngularVel = 0.0f;
	m_PrevPos = m_Pos;
	m_PrevAngle = m_Angle;
}

bool CPhysicalBlock::BlocksFlowAtGrid(int gx, int gy) const
{
	if(IsMarkedForDestroy())
		return false;
	const vec2 Pos(gx * 32.0f + 16.0f, gy * 32.0f + 16.0f);
	const vec2 Local = RotateVector(Pos - m_Pos, -m_Angle);
	for(vec2 Cell : m_vLocalCells)
	{
		if(absolute(Local.x - Cell.x) <= 16.0f && absolute(Local.y - Cell.y) <= 16.0f)
			return true;
	}
	return false;
}

bool CPhysicalBlock::IntersectRopeSegment(vec2 From, vec2 To, vec2 *pOutHit) const
{
	return IntersectHookSegment(From, To, pOutHit);
}

vec2 CPhysicalBlock::WorldToLocalAnchor(vec2 Pos) const
{
	return RotateVector(Pos - m_Pos, -m_Angle);
}

vec2 CPhysicalBlock::LocalAnchorToWorld(vec2 Local) const
{
	return m_Pos + RotateLocal(Local);
}

void CPhysicalBlock::ApplyRopeForce(vec2 LocalAnchor, vec2 Force)
{
	ApplyImpulse(Force, LocalAnchorToWorld(LocalAnchor));
}

void CPhysicalBlock::ApplyThrusterForce(vec2 LocalAnchor, vec2 Direction, float ForceScale)
{
	if(ForceScale <= 0.0f || length_squared(Direction) <= 0.0001f)
		return;
	if(m_LastThrusterImpulseTick != Server()->Tick())
	{
		m_LastThrusterImpulseTick = Server()->Tick();
		m_ThrusterImpulsesThisTick = 0;
	}
	const int MaxImpulses = std::clamp(g_Config.m_SvBuilderMaxThrusterImpulsesPerTick, 1, 32);
	if(m_ThrusterImpulsesThisTick >= MaxImpulses)
		return;
	m_ThrusterImpulsesThisTick++;
	Direction = normalize(Direction);
	const float TargetSpeed = 24.0f * ForceScale;
	const float CurrentSpeed = dot(Direction, m_Vel);
	const float SpeedLeft = TargetSpeed - CurrentSpeed;
	if(SpeedLeft <= 0.0f)
		return;
	const float BaseImpulse = 0.34f * ForceScale;
	const float StartupBoost = absolute(CurrentSpeed) < 2.0f ? 0.12f * ForceScale : 0.0f;
	const float Impulse = minimum(BaseImpulse + StartupBoost, SpeedLeft);
	ApplyImpulse(Direction * Impulse, LocalAnchorToWorld(LocalAnchor));
}

void CPhysicalBlock::InitializeShape(const std::vector<vec2> &vLocalCells)
{
	m_vLocalCells.clear();
	for(vec2 Cell : vLocalCells)
	{
		bool Duplicate = false;
		for(vec2 Existing : m_vLocalCells)
		{
			if(Existing == Cell)
			{
				Duplicate = true;
				break;
			}
		}
		if(!Duplicate)
			m_vLocalCells.push_back(Cell);
	}
	if(m_vLocalCells.empty())
		m_vLocalCells.push_back(vec2(0.0f, 0.0f));

	vec2 Min = m_vLocalCells[0] - vec2(16.0f, 16.0f);
	vec2 Max = m_vLocalCells[0] + vec2(16.0f, 16.0f);
	for(vec2 Cell : m_vLocalCells)
	{
		Min.x = minimum(Min.x, Cell.x - 16.0f);
		Min.y = minimum(Min.y, Cell.y - 16.0f);
		Max.x = maximum(Max.x, Cell.x + 16.0f);
		Max.y = maximum(Max.y, Cell.y + 16.0f);
	}

	const vec2 Center = (Min + Max) * 0.5f;
	for(vec2 &Cell : m_vLocalCells)
		Cell -= Center;
	m_Pos += Center;
	m_Size = Max - Min;
	m_CollisionSize = vec2(maximum(m_Size.x - 4.0f, 4.0f), maximum(m_Size.y - 4.0f, 4.0f));
	BuildLocalOutlineEdges();
}

bool CPhysicalBlock::HasLocalCellAt(vec2 LocalCell) const
{
	for(vec2 Cell : m_vLocalCells)
	{
		if(absolute(Cell.x - LocalCell.x) < 0.1f && absolute(Cell.y - LocalCell.y) < 0.1f)
			return true;
	}
	return false;
}

void CPhysicalBlock::BuildLocalOutlineEdges()
{
	std::vector<std::pair<vec2, vec2>> vRawEdges;
	static const vec2 s_aDirs[4] = {
		vec2(0.0f, -32.0f),
		vec2(32.0f, 0.0f),
		vec2(0.0f, 32.0f),
		vec2(-32.0f, 0.0f)};
	for(vec2 Cell : m_vLocalCells)
	{
		const vec2 TopLeft = Cell + vec2(-16.0f, -16.0f);
		const vec2 TopRight = Cell + vec2(16.0f, -16.0f);
		const vec2 BottomRight = Cell + vec2(16.0f, 16.0f);
		const vec2 BottomLeft = Cell + vec2(-16.0f, 16.0f);
		const std::pair<vec2, vec2> aEdges[4] = {
			{TopLeft, TopRight},
			{TopRight, BottomRight},
			{BottomRight, BottomLeft},
			{BottomLeft, TopLeft}};
		for(int i = 0; i < 4; i++)
		{
			if(!HasLocalCellAt(Cell + s_aDirs[i]))
				vRawEdges.push_back(aEdges[i]);
		}
	}

	m_vLocalOutlineEdges.clear();
	std::vector<bool> vUsed(vRawEdges.size(), false);
	for(size_t i = 0; i < vRawEdges.size(); i++)
	{
		if(vUsed[i])
			continue;
		vUsed[i] = true;
		vec2 A = vRawEdges[i].first;
		vec2 B = vRawEdges[i].second;
		const bool Horizontal = absolute(A.y - B.y) < 0.1f;
		const float Line = Horizontal ? A.y : A.x;
		float Min = Horizontal ? minimum(A.x, B.x) : minimum(A.y, B.y);
		float Max = Horizontal ? maximum(A.x, B.x) : maximum(A.y, B.y);
		bool Changed = true;
		while(Changed)
		{
			Changed = false;
			for(size_t j = 0; j < vRawEdges.size(); j++)
			{
				if(vUsed[j])
					continue;
				vec2 C = vRawEdges[j].first;
				vec2 D = vRawEdges[j].second;
				const bool OtherHorizontal = absolute(C.y - D.y) < 0.1f;
				if(OtherHorizontal != Horizontal)
					continue;
				const float OtherLine = Horizontal ? C.y : C.x;
				if(absolute(OtherLine - Line) > 0.1f)
					continue;
				const float OtherMin = Horizontal ? minimum(C.x, D.x) : minimum(C.y, D.y);
				const float OtherMax = Horizontal ? maximum(C.x, D.x) : maximum(C.y, D.y);
				if(OtherMin > Max + 0.1f || OtherMax < Min - 0.1f)
					continue;
				Min = minimum(Min, OtherMin);
				Max = maximum(Max, OtherMax);
				vUsed[j] = true;
				Changed = true;
			}
		}
		if(Horizontal)
			m_vLocalOutlineEdges.push_back({vec2(Min, Line), vec2(Max, Line)});
		else
			m_vLocalOutlineEdges.push_back({vec2(Line, Min), vec2(Line, Max)});
	}
}

void CPhysicalBlock::EnsureLaserIds(int Count)
{
	while((int)m_LaserIds.size() < Count)
		m_LaserIds.push_back(Server()->SnapNewId());
	while((int)m_LaserIds.size() > Count)
	{
		Server()->SnapFreeId(m_LaserIds.back());
		m_LaserIds.pop_back();
	}
}

vec2 CPhysicalBlock::RotateLocal(vec2 Local) const
{
	return RotateLocal(Local, m_Angle);
}

vec2 CPhysicalBlock::RotateLocal(vec2 Local, float Angle) const
{
	return RotateVector(Local, Angle);
}

void CPhysicalBlock::GetCorners(vec2 Pos, float Angle, vec2 Size, vec2 *pCorners) const
{
	const float S = std::sin(Angle);
	const float C = std::cos(Angle);
	const vec2 AxisX(C, S);
	const vec2 AxisY(-S, C);
	const vec2 Half = Size * 0.5f;
	pCorners[0] = Pos - AxisX * Half.x - AxisY * Half.y;
	pCorners[1] = Pos + AxisX * Half.x - AxisY * Half.y;
	pCorners[2] = Pos + AxisX * Half.x + AxisY * Half.y;
	pCorners[3] = Pos - AxisX * Half.x + AxisY * Half.y;
}

void CPhysicalBlock::GetCorners(vec2 *pCorners) const
{
	GetCorners(m_Pos, m_Angle, m_Size, pCorners);
}

bool CPhysicalBlock::SolidOrStaticAt(vec2 Pos)
{
	if(Collision()->CheckPoint(Pos))
		return true;

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(!pController)
		return false;
	CBuilderBlock *pBlock = pController->GetBlockAtGrid((int)floor(Pos.x / 32.0f), (int)floor(Pos.y / 32.0f));
	if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || !pBlock->HasCollision())
		return false;
	CBuilderHinge *pHinge = pController->GetHingeAtGrid((int)floor(Pos.x / 32.0f), (int)floor(Pos.y / 32.0f));
	if(pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
		(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock))
		return false;
	const int VisibilityClient = m_OwnerId >= 0 && m_OwnerId < MAX_CLIENTS ? m_OwnerId : SERVER_DEMO_CLIENT;
	return pController->IsBlockVisibleTo(pBlock->GetOwnerId(), VisibilityClient);
}

bool CPhysicalBlock::MapBlockedAt(vec2 Pos, float Angle)
{
	for(vec2 Cell : m_vLocalCells)
	{
		vec2 aCorners[4];
		GetCorners(Pos + RotateLocal(Cell, Angle), Angle, vec2(26.0f, 26.0f), aCorners);
		for(int i = 0; i < 4; i++)
		{
			const vec2 Mid = (aCorners[i] + aCorners[(i + 1) % 4]) * 0.5f;
			if(SolidOrStaticAt(aCorners[i]) || SolidOrStaticAt(Mid))
				return true;
		}
	}
	return false;
}

bool CPhysicalBlock::CollidesWithMapOrBuilderAt(vec2 Pos, float Angle, int ClientId)
{
	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(!pController)
		return true;

	const float MapWidth = Collision() ? Collision()->GetWidth() * 32.0f : 0.0f;
	const float MapHeight = Collision() ? Collision()->GetHeight() * 32.0f : 0.0f;
	for(vec2 Cell : m_vLocalCells)
	{
		vec2 aCorners[4];
		GetCorners(Pos + RotateLocal(Cell, Angle), Angle, vec2(26.0f, 26.0f), aCorners);
		vec2 aSamples[9];
		for(int i = 0; i < 4; i++)
			aSamples[i] = aCorners[i];
		for(int i = 0; i < 4; i++)
			aSamples[4 + i] = (aCorners[i] + aCorners[(i + 1) % 4]) * 0.5f;
		aSamples[8] = Pos + RotateLocal(Cell, Angle);

		for(vec2 Sample : aSamples)
		{
			if(Sample.x < 0.0f || Sample.y < 0.0f || Sample.x >= MapWidth || Sample.y >= MapHeight)
				return true;
			if(Collision()->CheckPoint(Sample))
				return true;

			const int Gx = (int)floor(Sample.x / 32.0f);
			const int Gy = (int)floor(Sample.y / 32.0f);
			CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx, Gy);
			if(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() && pBlock->HasCollision() &&
				pController->IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			{
				CBuilderHinge *pHinge = pController->GetHingeAtGrid(Gx, Gy);
				const bool HingeStaticAnchor = pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
					(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock);
				if(!HingeStaticAnchor)
					return true;
			}
			if(pController->GetFlowingFreezeAtGrid(Gx, Gy))
				return true;
		}
	}

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
		if(!pSignal || pSignal->IsMarkedForDestroy() || pSignal->GetAttachedPhysicalBlock() != this)
			continue;

		const vec2 SignalPos = Pos + RotateLocal(pSignal->GetLocalAnchor(), Angle);
		vec2 aCorners[4];
		GetCorners(SignalPos, Angle, vec2(26.0f, 26.0f), aCorners);
		vec2 aSamples[9];
		for(int i = 0; i < 4; i++)
			aSamples[i] = aCorners[i];
		for(int i = 0; i < 4; i++)
			aSamples[4 + i] = (aCorners[i] + aCorners[(i + 1) % 4]) * 0.5f;
		aSamples[8] = SignalPos;

		for(vec2 Sample : aSamples)
		{
			if(Sample.x < 0.0f || Sample.y < 0.0f || Sample.x >= MapWidth || Sample.y >= MapHeight)
				return true;
			if(Collision()->CheckPoint(Sample))
				return true;

			const int Gx = (int)floor(Sample.x / 32.0f);
			const int Gy = (int)floor(Sample.y / 32.0f);
			CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx, Gy);
			if(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() && pBlock->HasCollision() &&
				pController->IsBlockVisibleTo(pBlock->GetOwnerId(), ClientId))
			{
				CBuilderHinge *pHinge = pController->GetHingeAtGrid(Gx, Gy);
				const bool HingeStaticAnchor = pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
					(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock);
				if(!HingeStaticAnchor)
					return true;
			}
			if(pController->GetFlowingFreezeAtGrid(Gx, Gy))
				return true;
		}
	}
	return false;
}

bool CPhysicalBlock::CollidesWithPhysicalBlocksAt(vec2 Pos, float Angle)
{
	std::unordered_map<CPhysicalBlock *, std::vector<CBuilderSignal *>> SignalsByBlock;
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
	{
		CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
		CPhysicalBlock *pAttachedBlock = pSignal && !pSignal->IsMarkedForDestroy() ? pSignal->GetAttachedPhysicalBlock() : nullptr;
		if(pAttachedBlock)
			SignalsByBlock[pAttachedBlock].push_back(pSignal);
	}
	const std::vector<CBuilderSignal *> EmptySignals;
	auto GetSignals = [&](CPhysicalBlock *pBlock) -> const std::vector<CBuilderSignal *> & {
		auto It = SignalsByBlock.find(pBlock);
		return It != SignalsByBlock.end() ? It->second : EmptySignals;
	};

	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pOtherBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pOtherBlock || pOtherBlock == this || pOtherBlock->IsMarkedForDestroy())
			continue;

		const std::vector<CBuilderSignal *> &vSelfSignals = GetSignals(this);
		const std::vector<CBuilderSignal *> &vOtherSignals = GetSignals(pOtherBlock);
		for(vec2 SelfCell : m_vLocalCells)
		{
			const vec2 SelfPos = Pos + RotateLocal(SelfCell, Angle);
			for(vec2 OtherCell : pOtherBlock->m_vLocalCells)
			{
				const vec2 OtherPos = pOtherBlock->m_Pos + pOtherBlock->RotateLocal(OtherCell);
				if(TestSingleObb(SelfPos, vec2(26.0f, 26.0f), Angle, OtherPos, vec2(26.0f, 26.0f), pOtherBlock->m_Angle, nullptr, nullptr))
					return true;
			}
			for(CBuilderSignal *pOtherSignal : vOtherSignals)
			{
				const vec2 OtherPos = pOtherBlock->m_Pos + pOtherBlock->RotateLocal(pOtherSignal->GetLocalAnchor());
				if(TestSingleObb(SelfPos, vec2(26.0f, 26.0f), Angle, OtherPos, vec2(26.0f, 26.0f), pOtherBlock->m_Angle, nullptr, nullptr))
					return true;
			}
		}
		for(CBuilderSignal *pSelfSignal : vSelfSignals)
		{
			const vec2 SelfPos = Pos + RotateLocal(pSelfSignal->GetLocalAnchor(), Angle);
			for(vec2 OtherCell : pOtherBlock->m_vLocalCells)
			{
				const vec2 OtherPos = pOtherBlock->m_Pos + pOtherBlock->RotateLocal(OtherCell);
				if(TestSingleObb(SelfPos, vec2(26.0f, 26.0f), Angle, OtherPos, vec2(26.0f, 26.0f), pOtherBlock->m_Angle, nullptr, nullptr))
					return true;
			}
			for(CBuilderSignal *pOtherSignal : vOtherSignals)
			{
				const vec2 OtherPos = pOtherBlock->m_Pos + pOtherBlock->RotateLocal(pOtherSignal->GetLocalAnchor());
				if(TestSingleObb(SelfPos, vec2(26.0f, 26.0f), Angle, OtherPos, vec2(26.0f, 26.0f), pOtherBlock->m_Angle, nullptr, nullptr))
					return true;
			}
		}
	}
	return false;
}

bool CPhysicalBlock::CanMoveTo(vec2 Pos, float Angle, int ClientId)
{
	if(IsMarkedForDestroy() || !IsFiniteVec(Pos) || !std::isfinite(Angle))
		return false;
	if(CollidesWithMapOrBuilderAt(Pos, Angle, ClientId))
		return false;
	if(CollidesWithPhysicalBlocksAt(Pos, Angle))
		return false;
	return true;
}

void CPhysicalBlock::MoveBody(bool *pGrounded)
{
	if(pGrounded)
		*pGrounded = false;

	vec2 Pos = m_Pos;
	vec2 Vel = m_Vel;
	const float Distance = length(Vel);
	const int Max = (int)Distance;
	if(Distance > 0.00001f)
	{
		const float Fraction = 1.0f / (float)(Max + 1);
		for(int i = 0; i <= Max; i++)
		{
			if(Vel == vec2(0, 0))
				break;
			const vec2 NewPos = Pos + Vel * Fraction;
			if(NewPos == Pos)
				break;
			if(MapBlockedAt(NewPos, m_Angle))
			{
				bool Hit = false;
				vec2 AxisPos = Pos;
				if(!MapBlockedAt(vec2(NewPos.x, Pos.y), m_Angle))
				{
					AxisPos.x = NewPos.x;
				}
				else
				{
					Vel.x *= -0.28f;
					Hit = true;
				}
				if(!MapBlockedAt(vec2(AxisPos.x, NewPos.y), m_Angle))
				{
					AxisPos.y = NewPos.y;
				}
				else
				{
					if(pGrounded && Vel.y > 0.0f)
						*pGrounded = true;
					Vel.y = 0.0f;
					Hit = true;
				}
				if(!Hit)
					Vel = vec2(0, 0);
				Pos = AxisPos;
			}
			else
			{
				Pos = NewPos;
			}
		}
	}

	m_Pos = Pos;
	m_Vel = Vel;
}

void CPhysicalBlock::ApplySupportTorque()
{
	std::vector<vec2> vSupports;
	for(vec2 Cell : m_vLocalCells)
	{
		const vec2 BottomCenter = m_Pos + RotateLocal(Cell + vec2(0.0f, 17.0f));
		const vec2 BottomLeft = m_Pos + RotateLocal(Cell + vec2(-12.0f, 17.0f));
		const vec2 BottomRight = m_Pos + RotateLocal(Cell + vec2(12.0f, 17.0f));
		if(SolidOrStaticAt(BottomCenter + vec2(0.0f, 2.0f)))
			vSupports.push_back(BottomCenter);
		if(SolidOrStaticAt(BottomLeft + vec2(0.0f, 2.0f)))
			vSupports.push_back(BottomLeft);
		if(SolidOrStaticAt(BottomRight + vec2(0.0f, 2.0f)))
			vSupports.push_back(BottomRight);
	}
	if(vSupports.empty())
		return;

	vec2 SupportCenter(0.0f, 0.0f);
	float MinX = vSupports[0].x;
	float MaxX = vSupports[0].x;
	for(vec2 Support : vSupports)
	{
		SupportCenter += Support;
		MinX = minimum(MinX, Support.x);
		MaxX = maximum(MaxX, Support.x);
	}
	SupportCenter /= (float)vSupports.size();
	const float SupportSpan = MaxX - MinX;
	const float Lever = m_Pos.x - SupportCenter.x;
	if(absolute(Lever) < 6.0f || SupportSpan > m_Size.x * 0.45f)
		return;

	const float Torque = Cross(m_Pos - SupportCenter, vec2(0.0f, Tuning()->m_Gravity));
	m_AngularVel += std::clamp(Torque * 0.0016f, -0.035f, 0.035f);
}

void CPhysicalBlock::UpdateMapContacts()
{
	m_Grounded = MapBlockedAt(m_Pos + vec2(0.0f, 1.0f), m_Angle);
	m_BlockedLeft = MapBlockedAt(m_Pos + vec2(-1.0f, 0.0f), m_Angle);
	m_BlockedRight = MapBlockedAt(m_Pos + vec2(1.0f, 0.0f), m_Angle);
	m_BlockedUp = MapBlockedAt(m_Pos + vec2(0.0f, -1.0f), m_Angle);
}

bool CPhysicalBlock::FindCharacterSupport(CCharacter *pChar, vec2 *pContactPoint, vec2 *pSupportNormal)
{
	if(!pChar)
		return false;

	const vec2 CharPos = pChar->GetPos();
	vec2 Normal;
	float Depth = 0.0f;
	vec2 SelfHitPos;
	vec2 OtherHitPos;
	if(!TestObb(CharPos + vec2(0.0f, 2.0f), CCharacterCore::PhysicalSizeVec2(), 0.0f, &Normal, &Depth, &SelfHitPos, &OtherHitPos))
		return false;
	if(Normal.y <= 0.45f || absolute(Normal.y) < absolute(Normal.x))
		return false;

	if(pContactPoint)
		*pContactPoint = (SelfHitPos + CharPos) * 0.5f;
	if(pSupportNormal)
		*pSupportNormal = Normal;
	return true;
}

bool CPhysicalBlock::IsPointInsideBodyBoundsAt(vec2 Pos, vec2 BodyPos, float BodyAngle) const
{
	const vec2 Local = RotateVector(Pos - BodyPos, -BodyAngle);
	const vec2 Half = m_Size * 0.5f;
	return Local.x > -Half.x + 10.0f && Local.x < Half.x - 10.0f &&
	       Local.y > -Half.y + 10.0f && Local.y < Half.y - 10.0f;
}

bool CPhysicalBlock::IsPointInsideBodyBounds(vec2 Pos) const
{
	return IsPointInsideBodyBoundsAt(Pos, m_Pos, m_Angle);
}

vec2 CPhysicalBlock::ApplyBodyDeltaToPoint(vec2 PrevPoint, vec2 CurrentPoint) const
{
	const vec2 PrevLocal = RotateVector(PrevPoint - m_PrevPos, -m_PrevAngle);
	const vec2 BodyMovedPrevPoint = m_Pos + RotateVector(PrevLocal, m_Angle);
	return CurrentPoint + (BodyMovedPrevPoint - PrevPoint);
}

vec2 CPhysicalBlock::ClampPointInsideBodyBounds(vec2 Pos) const
{
	vec2 Local = RotateVector(Pos - m_Pos, -m_Angle);
	const vec2 Half = m_Size * 0.5f;
	Local.x = std::clamp(Local.x, -Half.x + 15.0f, Half.x - 15.0f);
	Local.y = std::clamp(Local.y, -Half.y + 15.0f, Half.y - 15.0f);
	return m_Pos + RotateLocal(Local);
}

bool CPhysicalBlock::IntersectBodyOutline(vec2 From, vec2 To, vec2 *pOutBefore) const
{
	float BestT = 2.0f;
	for(const auto &Edge : m_vLocalOutlineEdges)
	{
		const vec2 A = m_Pos + RotateLocal(Edge.first);
		const vec2 B = m_Pos + RotateLocal(Edge.second);
		float T = 0.0f;
		if(IntersectSegments(From, To, A, B, &T) && T < BestT)
			BestT = T;
	}
	if(BestT > 1.0f)
		return false;
	if(pOutBefore)
		*pOutBefore = From + (To - From) * maximum(0.0f, BestT - 0.03f);
	return true;
}

bool CPhysicalBlock::IntersectHookSegment(vec2 From, vec2 To, vec2 *pOutHit) const
{
	float BestT = 2.0f;
	for(const auto &Edge : m_vLocalOutlineEdges)
	{
		const vec2 A = m_Pos + RotateLocal(Edge.first);
		const vec2 B = m_Pos + RotateLocal(Edge.second);
		float T = 0.0f;
		if(IntersectSegments(From, To, A, B, &T) && T < BestT)
			BestT = T;
	}
	if(BestT > 1.0f)
		return false;
	if(pOutHit)
		*pOutHit = From + (To - From) * BestT;
	return true;
}

bool CPhysicalBlock::IsHookable() const
{
	return m_BlockType == 2;
}

float CPhysicalBlock::GetPhysicsDensity() const
{
	return IsHookable() ? 0.65f : 1.0f;
}

float CPhysicalBlock::GetHookMassScale() const
{
	const float Cells = maximum((float)m_vLocalCells.size(), 1.0f);
	if(!IsHookable())
		return maximum(std::sqrt(Cells * GetPhysicsDensity()), 1.0f);
	return maximum(std::sqrt(Cells * GetPhysicsDensity()), 0.85f);
}

void CPhysicalBlock::ClearHookAttachment(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aHookedByCharacter[ClientId] = false;
	m_aHookLocalPos[ClientId] = vec2(0.0f, 0.0f);
}

void CPhysicalBlock::ClearAllHookAttachments(bool ReleaseCharacters)
{
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(!m_aHookedByCharacter[ClientId])
			continue;
		if(ReleaseCharacters && GameServer()->m_apPlayers[ClientId] && GameServer()->m_apPlayers[ClientId]->GetCharacter())
			GameServer()->m_apPlayers[ClientId]->GetCharacter()->ReleaseHook();
		ClearHookAttachment(ClientId);
	}
}

bool CPhysicalBlock::ResolveCharacterOutlineContacts(vec2 PrevCharPos, vec2 *pCharPos, vec2 *pCharVel)
{
	if(!pCharPos || !pCharVel)
		return false;

	constexpr float ContactSkin = 0.75f;
	constexpr float MaxCorrection = 72.0f;
	const float Radius = CCharacterCore::PhysicalSize() * 0.5f + ContactSkin;
	bool Changed = false;

	for(int Iteration = 0; Iteration < 4; Iteration++)
	{
		bool IterationChanged = false;
		for(const auto &Edge : m_vLocalOutlineEdges)
		{
			const vec2 PrevA = m_PrevPos + RotateLocal(Edge.first, m_PrevAngle);
			const vec2 PrevB = m_PrevPos + RotateLocal(Edge.second, m_PrevAngle);
			const vec2 A = m_Pos + RotateLocal(Edge.first);
			const vec2 B = m_Pos + RotateLocal(Edge.second);
			const vec2 EdgeVector = B - A;
			const float EdgeLength = length(EdgeVector);
			if(EdgeLength < 0.001f)
				continue;

			const vec2 Dir = EdgeVector / EdgeLength;
			vec2 Normal(-Dir.y, Dir.x);
			const vec2 PrevClosest = ClosestPointOnSegment(PrevCharPos, PrevA, PrevB);
			vec2 PrevSide = PrevCharPos - PrevClosest;
			if(length_squared(PrevSide) < 0.01f)
			{
				const vec2 CurrClosest = ClosestPointOnSegment(*pCharPos, A, B);
				PrevSide = *pCharPos - CurrClosest;
			}
			if(length_squared(PrevSide) < 0.01f)
				PrevSide = *pCharPos - m_Pos;
			if(dot(Normal, PrevSide) < 0.0f)
				Normal = -Normal;

			const float EdgeT = dot(*pCharPos - A, Dir);
			if(EdgeT < -Radius || EdgeT > EdgeLength + Radius)
				continue;

			const float SignedDistance = dot(*pCharPos - A, Normal);
			if(SignedDistance >= Radius)
				continue;
			if(SignedDistance < -MaxCorrection)
				continue;

			const float Correction = minimum(Radius - SignedDistance, MaxCorrection);
			vec2 NewPos = *pCharPos + Normal * Correction;
			if(Collision()->TestBox(NewPos, CCharacterCore::PhysicalSizeVec2()))
			{
				const int Steps = std::clamp((int)(Correction / 3.0f) + 1, 1, 24);
				NewPos = *pCharPos;
				for(int Step = 1; Step <= Steps; Step++)
				{
					const vec2 Candidate = *pCharPos + Normal * (Correction * (float)Step / (float)Steps);
					if(Collision()->TestBox(Candidate, CCharacterCore::PhysicalSizeVec2()))
						break;
					NewPos = Candidate;
				}
				if(distance(NewPos, *pCharPos) <= 0.01f)
					continue;
			}

			const vec2 ContactPoint = A + Dir * std::clamp(EdgeT, 0.0f, EdgeLength);
			const vec2 WallVelocity = VelocityAt(ContactPoint);
			const float RelativeNormalVelocity = dot(*pCharVel - WallVelocity, Normal);
			if(RelativeNormalVelocity < 0.0f)
			{
				if(absolute(Normal.x) > absolute(Normal.y) * 1.25f)
				{
					const float Impulse = minimum(-RelativeNormalVelocity * 0.68f, 7.0f);
					ApplyImpulse(-Normal * Impulse, ContactPoint);
				}
				*pCharVel -= Normal * RelativeNormalVelocity;
			}

			*pCharPos = NewPos;
			Changed = true;
			IterationChanged = true;
		}
		if(!IterationChanged)
			break;
	}

	return Changed;
}

void CPhysicalBlock::Tick()
{
	if(!IsFiniteVec(m_Pos) || !IsFiniteVec(m_Vel) || !std::isfinite(m_Angle) || !std::isfinite(m_AngularVel))
	{
		Reset();
		return;
	}
	m_PrevPos = m_Pos;
	m_PrevAngle = m_Angle;

	if(IsBeingMoved())
	{
		m_Vel = vec2(0.0f, 0.0f);
		m_AngularVel = 0.0f;
		return;
	}

	m_Vel.y += Tuning()->m_Gravity;
	ApplyMapSpeedups();
	ApplyBuilderSpeedups();
	ApplyFlowingFreezeForces();
	m_Vel = ClampBuilderPhysicalVelocity(m_Vel);
	m_AngularVel *= 0.992f;
	m_AngularVel = std::clamp(m_AngularVel, -0.25f, 0.25f);
	m_Grounded = false;
	m_BlockedLeft = false;
	m_BlockedRight = false;
	m_BlockedUp = false;

	if(GameLayerClipped(m_Pos))
		Reset();
}

void CPhysicalBlock::TickDeferred()
{
	if(IsBeingMoved())
		return;
	if(!ShouldRunBuilderPhysicsTick(Server()->Tick(), Server()->TickSpeed()))
		return;
	ResolvePhysicalBlockCollisions();
	ResolvePhysicalBlockHooks();
}

void CPhysicalBlock::ResolvePhysicalBlockHooks()
{
	static int s_LastHookSolveTick = -1;
	if(s_LastHookSolveTick == Server()->Tick())
		return;
	s_LastHookSolveTick = Server()->Tick();

	std::vector<CPhysicalBlock *> vHookBlocks;
	vHookBlocks.reserve(32);
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy() || pBlock->IsBeingMoved() || !pBlock->IsHookable())
			continue;
		vHookBlocks.push_back(pBlock);
	}
	if(vHookBlocks.empty())
		return;

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;

	auto ClearClientHooks = [&](int ClientId) {
		for(CPhysicalBlock *pBlock : vHookBlocks)
			pBlock->ClearHookAttachment(ClientId);
	};

	auto HookSegmentMayTouchBlock = [](CPhysicalBlock *pBlock, vec2 From, vec2 To) {
		const float ReachSkin = 48.0f;
		const vec2 SegmentMin(minimum(From.x, To.x), minimum(From.y, To.y));
		const vec2 SegmentMax(maximum(From.x, To.x), maximum(From.y, To.y));
		const vec2 BlockHalf = pBlock->m_Size * 0.5f + vec2(ReachSkin, ReachSkin);
		const vec2 BlockMin = pBlock->m_Pos - BlockHalf;
		const vec2 BlockMax = pBlock->m_Pos + BlockHalf;
		return SegmentMax.x >= BlockMin.x && SegmentMin.x <= BlockMax.x &&
		       SegmentMax.y >= BlockMin.y && SegmentMin.y <= BlockMax.y;
	};

	auto ApplyHookReaction = [&](CPhysicalBlock *pBlock, CCharacter *pChar, vec2 HookPos) {
		const vec2 ToChar = pChar->GetPos() - HookPos;
		const float Distance = length(ToChar);
		if(Distance <= CCharacterCore::PhysicalSize() * 1.5f || Distance < 0.001f)
			return;

		const vec2 PullDir = ToChar / Distance;
		const float MassScale = pBlock->GetHookMassScale();
		const float HookAccel = pChar->Tuning()->m_HookDragAccel * (Distance / pChar->Tuning()->m_HookLength);
		const float DragSpeed = pChar->Tuning()->m_HookDragSpeed * maximum(MassScale, 1.0f);
		const vec2 OldVel = pBlock->m_Vel;
		vec2 NewVel;
		NewVel.x = SaturatedAdd(-DragSpeed, DragSpeed, OldVel.x, HookAccel * PullDir.x * 1.5f / MassScale);
		NewVel.y = SaturatedAdd(-DragSpeed, DragSpeed, OldVel.y, HookAccel * PullDir.y * 1.5f / MassScale);
		pBlock->ApplyImpulse(NewVel - OldVel, HookPos);
		pBlock->m_Vel = ClampBuilderPhysicalVelocity(pBlock->m_Vel);
		pBlock->m_AngularVel = std::clamp(pBlock->m_AngularVel, -0.25f, 0.25f);
	};

	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive() || !pChar->GetPlayer())
			continue;

		const int ClientId = pChar->GetPlayer()->GetCid();
		CCharacterCore Core = pChar->GetCore();
		if(!pChar->m_Input.m_Hook || Core.m_HookState == HOOK_IDLE || Core.m_HookState == HOOK_RETRACTED)
		{
			ClearClientHooks(ClientId);
			continue;
		}
		if(Core.HookedPlayer() != -1 || (Core.m_HookState != HOOK_FLYING && Core.m_HookState != HOOK_GRABBED))
		{
			ClearClientHooks(ClientId);
			continue;
		}

		CPhysicalBlock *pAttachedBlock = nullptr;
		for(CPhysicalBlock *pBlock : vHookBlocks)
		{
			if(pBlock->m_aHookedByCharacter[ClientId])
			{
				pAttachedBlock = pBlock;
				break;
			}
		}

		if(pAttachedBlock && Core.m_HookState == HOOK_GRABBED)
		{
			if(pController && !pController->IsBlockVisibleTo(pAttachedBlock->m_OwnerId, ClientId))
			{
				pChar->ReleaseHook();
				ClearClientHooks(ClientId);
				continue;
			}

			const vec2 HookPos = pAttachedBlock->m_Pos + pAttachedBlock->RotateLocal(pAttachedBlock->m_aHookLocalPos[ClientId]);
			Core.m_HookPos = HookPos;
			Core.SetHookedPlayer(-1);
			pChar->SetCore(Core);
			ApplyHookReaction(pAttachedBlock, pChar, HookPos);
			continue;
		}

		const bool CanAttachNewPhysicalHook = Core.m_HookState == HOOK_FLYING || (!pAttachedBlock && Core.m_HookState == HOOK_GRABBED && Core.m_HookTick <= 2);
		if(!CanAttachNewPhysicalHook || length_squared(Core.m_HookDir) < 0.0001f)
			continue;

		const vec2 HookDir = normalize(Core.m_HookDir);
		const vec2 To = Core.m_HookPos;
		const vec2 From = To - HookDir * pChar->Tuning()->m_HookFireSpeed;
		CPhysicalBlock *pBestBlock = nullptr;
		vec2 BestHit = To;
		float BestDistance = 10000000.0f;
		for(CPhysicalBlock *pBlock : vHookBlocks)
		{
			if(!HookSegmentMayTouchBlock(pBlock, From, To))
				continue;
			if(pController && !pController->IsBlockVisibleTo(pBlock->m_OwnerId, ClientId))
				continue;
			vec2 HitPos;
			if(!pBlock->IntersectHookSegment(From, To, &HitPos))
				continue;
			const float HitDistance = distance(From, HitPos);
			if(HitDistance < BestDistance)
			{
				BestDistance = HitDistance;
				BestHit = HitPos;
				pBestBlock = pBlock;
			}
		}

		if(!pBestBlock)
			continue;

		ClearClientHooks(ClientId);
		pBestBlock->m_aHookedByCharacter[ClientId] = true;
		pBestBlock->m_aHookLocalPos[ClientId] = RotateVector(BestHit - pBestBlock->m_Pos, -pBestBlock->m_Angle);

		Core.m_HookState = HOOK_GRABBED;
		Core.SetHookedPlayer(-1);
		Core.m_HookPos = BestHit;
		Core.m_TriggeredEvents |= COREEVENT_HOOK_ATTACH_GROUND;
		pChar->SetCore(Core);
		GameServer()->CreateSound(BestHit, SOUND_HOOK_ATTACH_GROUND, pChar->TeamMask());
	}
}

static float Cross(vec2 A, vec2 B)
{
	return A.x * B.y - A.y * B.x;
}

static bool IntersectSegments(vec2 A, vec2 B, vec2 C, vec2 D, float *pT)
{
	const vec2 R = B - A;
	const vec2 S = D - C;
	const float Den = Cross(R, S);
	if(absolute(Den) < 0.0001f)
		return false;
	const float T = Cross(C - A, S) / Den;
	const float U = Cross(C - A, R) / Den;
	if(T < 0.0f || T > 1.0f || U < 0.0f || U > 1.0f)
		return false;
	if(pT)
		*pT = T;
	return true;
}

static vec2 ClosestPointOnSegment(vec2 Point, vec2 A, vec2 B, float *pT)
{
	const vec2 Segment = B - A;
	const float SegmentLengthSquared = length_squared(Segment);
	float T = 0.0f;
	if(SegmentLengthSquared > 0.000001f)
		T = std::clamp(dot(Point - A, Segment) / SegmentLengthSquared, 0.0f, 1.0f);
	if(pT)
		*pT = T;
	return A + Segment * T;
}

static vec2 RotateVector(vec2 Local, float Angle)
{
	const float S = std::sin(Angle);
	const float C = std::cos(Angle);
	return vec2(Local.x * C - Local.y * S, Local.x * S + Local.y * C);
}

static float NormalizeRadians(float Angle)
{
	constexpr float TwoPi = 6.28318530718f;
	while(Angle > 3.14159265359f)
		Angle -= TwoPi;
	while(Angle < -3.14159265359f)
		Angle += TwoPi;
	return Angle;
}

static void ProjectCorners(const vec2 *pCorners, vec2 Axis, float *pMin, float *pMax)
{
	*pMin = dot(pCorners[0], Axis);
	*pMax = *pMin;
	for(int i = 1; i < 4; i++)
	{
		const float Projection = dot(pCorners[i], Axis);
		*pMin = minimum(*pMin, Projection);
		*pMax = maximum(*pMax, Projection);
	}
}

bool CPhysicalBlock::TestSingleObb(vec2 SelfPos, vec2 SelfSize, float SelfAngle, vec2 OtherPos, vec2 OtherSize, float OtherAngle, vec2 *pNormal, float *pDepth) const
{
	if(!IsFiniteVec(SelfPos) || !IsFiniteVec(SelfSize) || !std::isfinite(SelfAngle) ||
		!IsFiniteVec(OtherPos) || !IsFiniteVec(OtherSize) || !std::isfinite(OtherAngle) ||
		SelfSize.x <= 0.0f || SelfSize.y <= 0.0f || OtherSize.x <= 0.0f || OtherSize.y <= 0.0f)
	{
		return false;
	}

	vec2 aSelfCorners[4];
	vec2 aOtherCorners[4];
	GetCorners(SelfPos, SelfAngle, SelfSize, aSelfCorners);
	GetCorners(OtherPos, OtherAngle, OtherSize, aOtherCorners);

	const vec2 aAxes[4] = {
		vec2(cosf(SelfAngle), sinf(SelfAngle)),
		vec2(-sinf(SelfAngle), cosf(SelfAngle)),
		vec2(cosf(OtherAngle), sinf(OtherAngle)),
		vec2(-sinf(OtherAngle), cosf(OtherAngle))};

	float BestDepth = 1000000.0f;
	vec2 BestNormal(0.0f, -1.0f);
	for(const vec2 Axis : aAxes)
	{
		if(!IsFiniteVec(Axis) || length_squared(Axis) <= 0.000001f)
			return false;
		float SelfMin, SelfMax, OtherMin, OtherMax;
		ProjectCorners(aSelfCorners, Axis, &SelfMin, &SelfMax);
		ProjectCorners(aOtherCorners, Axis, &OtherMin, &OtherMax);
		if(!std::isfinite(SelfMin) || !std::isfinite(SelfMax) || !std::isfinite(OtherMin) || !std::isfinite(OtherMax))
			return false;
		const float Overlap = minimum(SelfMax, OtherMax) - maximum(SelfMin, OtherMin);
		if(Overlap <= 0.0f)
			return false;
		if(Overlap < BestDepth)
		{
			BestDepth = Overlap;
			BestNormal = Axis;
		}
	}

	if(dot(SelfPos - OtherPos, BestNormal) < 0.0f)
		BestNormal = -BestNormal;

	if(pNormal)
		*pNormal = BestNormal;
	if(pDepth)
		*pDepth = BestDepth;
	return true;
}

bool CPhysicalBlock::TestObb(vec2 OtherPos, vec2 OtherSize, float OtherAngle, vec2 *pNormal, float *pDepth, vec2 *pSelfHitPos, vec2 *pOtherHitPos) const
{
	bool Hit = false;
	float BestDepth = 1000000.0f;
	vec2 BestNormal(0.0f, -1.0f);
	vec2 BestSelfPos = m_Pos;
	for(vec2 Cell : m_vLocalCells)
	{
		const vec2 SelfPos = m_Pos + RotateLocal(Cell);
		vec2 Normal;
		float Depth = 0.0f;
		if(!TestSingleObb(SelfPos, vec2(32.0f, 32.0f), m_Angle, OtherPos, OtherSize, OtherAngle, &Normal, &Depth))
			continue;
		if(Depth < BestDepth)
		{
			Hit = true;
			BestDepth = Depth;
			BestNormal = Normal;
			BestSelfPos = SelfPos;
		}
	}
	if(!Hit)
		return false;
	if(pNormal)
		*pNormal = BestNormal;
	if(pDepth)
		*pDepth = BestDepth;
	if(pSelfHitPos)
		*pSelfHitPos = BestSelfPos;
	if(pOtherHitPos)
		*pOtherHitPos = OtherPos;
	return true;
}

void CPhysicalBlock::ApplyImpulse(vec2 Impulse, vec2 ContactPoint)
{
	if(!IsFiniteVec(Impulse) || !IsFiniteVec(ContactPoint))
		return;
	Impulse = ClampVectorLength(Impulse, 48.0f);
	m_Vel += Impulse;
	const float InvInertia = 12.0f / (m_Size.x * m_Size.x + m_Size.y * m_Size.y);
	m_AngularVel += Cross(ContactPoint - m_Pos, Impulse) * InvInertia * 0.35f;
	m_AngularVel = std::clamp(m_AngularVel, -0.25f, 0.25f);
}

void CPhysicalBlock::ApplySpeedup(vec2 Direction, float Force, int MaxSpeed, int Type)
{
	if(Force <= 0.0f || length_squared(Direction) <= 0.000001f)
		return;

	Direction = normalize(Direction);
	if(Type == TILE_SPEED_BOOST_OLD && Force >= 255.0f && MaxSpeed > 0)
	{
		m_Vel = Direction * (MaxSpeed / 5.0f);
		return;
	}

	if(MaxSpeed > 0)
	{
		const float TargetSpeed = maximum(MaxSpeed / 5.0f, 1.0f);
		const float CurrentDirectionalSpeed = dot(Direction, m_Vel);
		const float SpeedLeft = TargetSpeed - CurrentDirectionalSpeed;
		if(SpeedLeft <= 0.0f)
			return;
		m_Vel += Direction * minimum(Force, SpeedLeft);
	}
	else
	{
		m_Vel += Direction * Force;
	}
}

void CPhysicalBlock::ApplyMapSpeedups()
{
	std::vector<int> vHandledIndices;
	for(vec2 Cell : m_vLocalCells)
	{
		vec2 aSamplePoints[9];
		GetCorners(m_Pos + RotateLocal(Cell), m_Angle, vec2(28.0f, 28.0f), aSamplePoints);
		for(int i = 0; i < 4; i++)
			aSamplePoints[4 + i] = (aSamplePoints[i] + aSamplePoints[(i + 1) % 4]) * 0.5f;
		aSamplePoints[8] = m_Pos + RotateLocal(Cell);

		for(const vec2 Sample : aSamplePoints)
		{
			const int Index = Collision()->GetPureMapIndex(Sample);
			if(Index < 0 || !Collision()->IsSpeedup(Index))
				continue;
			if(std::find(vHandledIndices.begin(), vHandledIndices.end(), Index) != vHandledIndices.end())
				continue;
			vHandledIndices.push_back(Index);

			vec2 Direction;
			int Force = 0;
			int MaxSpeed = 0;
			int Type = 0;
			Collision()->GetSpeedup(Index, &Direction, &Force, &MaxSpeed, &Type);
			ApplySpeedup(Direction, (float)Force, MaxSpeed, Type);
		}
	}
}

void CPhysicalBlock::ApplyBuilderSpeedups()
{
	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(!pController)
		return;

	const int MinGx = (int)floor((m_Pos.x - m_Size.x) / 32.0f);
	const int MaxGx = (int)floor((m_Pos.x + m_Size.x) / 32.0f);
	const int MinGy = (int)floor((m_Pos.y - m_Size.y) / 32.0f);
	const int MaxGy = (int)floor((m_Pos.y + m_Size.y) / 32.0f);
	for(int gy = MinGy; gy <= MaxGy; gy++)
	{
		for(int gx = MinGx; gx <= MaxGx; gx++)
		{
			CBuilderBlock *pBlock = pController->GetBlockAtGrid(gx, gy);
			if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || pBlock->GetBlockType() != 3)
				continue;
			const int VisibilityClient = m_OwnerId >= 0 && m_OwnerId < MAX_CLIENTS ? m_OwnerId : SERVER_DEMO_CLIENT;
			if(!pController->IsBlockVisibleTo(pBlock->GetOwnerId(), VisibilityClient))
				continue;
			bool TouchingBody = false;
			for(vec2 Cell : m_vLocalCells)
			{
				const vec2 Local = RotateVector(pBlock->GetPos() - (m_Pos + RotateLocal(Cell)), -m_Angle);
				if(absolute(Local.x) <= 14.0f && absolute(Local.y) <= 14.0f)
				{
					TouchingBody = true;
					break;
				}
			}
			if(!TouchingBody)
 				continue;

			ApplySpeedup(direction(pBlock->GetAngle()), pBlock->GetForce() / 50.0f, 0, TILE_SPEED_BOOST);
		}
	}
}

void CPhysicalBlock::StabilizeRotation(float Strength)
{
	constexpr float QuarterTurn = 1.57079632679f;
	const float TargetAngle = std::round(m_Angle / QuarterTurn) * QuarterTurn;
	const float Delta = NormalizeRadians(TargetAngle - m_Angle);
	m_AngularVel += std::clamp(Delta * Strength, -0.035f, 0.035f);
	m_AngularVel *= std::clamp(1.0f - Strength * 2.2f, 0.25f, 0.98f);
	if(absolute(Delta) < 0.012f && absolute(m_AngularVel) < 0.01f)
	{
		m_Angle = TargetAngle;
		m_AngularVel = 0.0f;
	}
}

void CPhysicalBlock::ApplyFlowingFreezeForces()
{
	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(!pController)
		return;

	auto WaterAt = [&](int Gx, int Gy, vec2 *pFlowDir, float *pFill) {
		CFlowingFreeze *pFreeze = pController->GetFlowingFreezeAtGrid(Gx, Gy);
		if(pFreeze && pController->IsBlockVisibleTo(pFreeze->GetOwnerId(), m_OwnerId))
		{
			if(pFlowDir)
				*pFlowDir = pFreeze->GetFlowDir();
			if(pFill)
				*pFill = 1.0f - minimum((float)pFreeze->GetLevel(), 6.0f) / 7.0f;
			return true;
		}

		CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx, Gy);
		if(pBlock && pBlock->IsPlaced() && !pBlock->IsMarkedForDestroy() && pBlock->GetBlockType() == 1 &&
			pController->IsBlockVisibleTo(pBlock->GetOwnerId(), m_OwnerId))
		{
			if(pFlowDir)
				*pFlowDir = vec2(0.0f, 0.0f);
			if(pFill)
				*pFill = 1.0f;
			return true;
		}

		const int MapIndex = Collision()->GetPureMapIndex(Gx * 32.0f + 16.0f, Gy * 32.0f + 16.0f);
		const int GameTile = Collision()->GetTileIndex(MapIndex);
		const int FrontTile = Collision()->GetFrontTileIndex(MapIndex);
		if(GameTile == TILE_FREEZE || GameTile == TILE_DFREEZE || GameTile == TILE_LFREEZE ||
			FrontTile == TILE_FREEZE || FrontTile == TILE_DFREEZE || FrontTile == TILE_LFREEZE)
		{
			if(pFlowDir)
				*pFlowDir = vec2(0.0f, 0.0f);
			if(pFill)
				*pFill = 1.0f;
			return true;
		}
		return false;
	};
	auto SampleWaterOverlap = [&](int Gx, int Gy, vec2 WorldCell, vec2 *pFlowDir = nullptr) {
		float Fill = 0.0f;
		vec2 Dir(0.0f, 0.0f);
		if(WaterAt(Gx, Gy, &Dir, &Fill) && Fill > 0.0f)
		{
			if(pFlowDir)
				*pFlowDir = Dir;
			const float ClampedFill = std::clamp(Fill, 0.0f, 1.0f);
			const float VerticalHalf = 16.0f * (absolute(std::cos(m_Angle)) + absolute(std::sin(m_Angle)));
			const float SampleTop = WorldCell.y - VerticalHalf;
			const float SampleBottom = WorldCell.y + VerticalHalf;
			const float TileTop = (float)Gy * 32.0f;
			const float TileBottom = TileTop + 32.0f;
			const float WaterTop = TileBottom - 32.0f * ClampedFill;
			const float Overlap = minimum(SampleBottom, TileBottom) - maximum(SampleTop, WaterTop);
			return std::clamp(Overlap / maximum(VerticalHalf * 2.0f, 1.0f), 0.0f, 1.0f);
		}
		if(pFlowDir)
			*pFlowDir = vec2(0.0f, 0.0f);
		return 0.0f;
	};

	const int LocalCellCount = (int)m_vLocalCells.size();
	const int MaxBuoyancySamples = std::clamp(g_Config.m_SvBuilderBuoyancySamples, 8, 192);
	const int SampleStride = maximum(1, (LocalCellCount + MaxBuoyancySamples - 1) / MaxBuoyancySamples);
	std::vector<SBuilderBuoyancyProbe> vProbes;
	vProbes.reserve(minimum(LocalCellCount, MaxBuoyancySamples));
	for(int CellIndex = 0; CellIndex < LocalCellCount; CellIndex += SampleStride)
	{
		SBuilderBuoyancyProbe Probe;
		Probe.m_Weight = (float)minimum(SampleStride, LocalCellCount - CellIndex);
		const vec2 Cell = m_vLocalCells[CellIndex];
		Probe.m_Local = Cell;
		const vec2 WorldCell = m_Pos + RotateLocal(Cell);
		const int Gx = (int)floor(WorldCell.x / 32.0f);
		const int Gy = (int)floor(WorldCell.y / 32.0f);

		vec2 CellFlow(0.0f, 0.0f);
		vec2 BelowFlow(0.0f, 0.0f);
		Probe.m_CellFill = SampleWaterOverlap(Gx, Gy, WorldCell, &CellFlow);
		Probe.m_BelowFill = SampleWaterOverlap(Gx, Gy + 1, WorldCell, &BelowFlow);
		if(Probe.m_CellFill > 0.0f)
		{
			Probe.m_FlowDir = CellFlow;
			Probe.m_FlowFill = Probe.m_CellFill;
			Probe.m_FlowWeight = Probe.m_Weight;
		}
		else if(Probe.m_BelowFill > 0.0f)
		{
			Probe.m_FlowDir = BelowFlow;
			Probe.m_FlowFill = Probe.m_BelowFill;
			Probe.m_FlowWeight = Probe.m_Weight * 0.7f;
		}
		if(Probe.m_CellFill > 0.0f || Probe.m_BelowFill > 0.0f || Probe.m_FlowWeight > 0.0f)
			vProbes.push_back(Probe);
	}

	if(vProbes.empty())
		return;

	SBuilderBuoyancyState State;
	State.m_Vel = m_Vel;
	State.m_Angle = m_Angle;
	State.m_AngularVel = m_AngularVel;

	SBuilderBuoyancyConfig Config;
	Config.m_Gravity = Tuning()->m_Gravity;
	Config.m_LiftScale = (float)g_Config.m_SvBuilderBuoyancyLift / 100.0f;
	Config.m_DragScale = (float)g_Config.m_SvBuilderBuoyancyDrag / 100.0f;
	Config.m_LevelStrength = (float)g_Config.m_SvBuilderBuoyancyLevel / 100.0f;
	Config.m_MaxRiseSpeed = std::clamp((float)g_Config.m_SvBuilderPhysicsMaxUpSpeed * 0.14f, 1.5f, 6.0f);

	const SBuilderBuoyancyResult Result = CBuilderBuoyancySolver::Solve(State, vProbes, Config);
	if(!Result.m_Active)
		return;
	m_Vel = ClampBuilderPhysicalVelocity(Result.m_Vel);
	m_AngularVel = Result.m_AngularVel;
}

vec2 CPhysicalBlock::VelocityAt(vec2 Point) const
{
	const vec2 Radius = Point - m_Pos;
	return m_Vel + vec2(-Radius.y, Radius.x) * m_AngularVel;
}

bool CPhysicalBlock::ResolveObb(vec2 OtherPos, vec2 OtherSize, float OtherAngle, vec2 OtherVel, float OtherAngularVel, CPhysicalBlock *pOtherBlock)
{
	vec2 Normal;
	float Depth = 0.0f;
	const bool MovableOther = pOtherBlock != nullptr;
	vec2 SelfHitPos = m_Pos;
	vec2 OtherHitPos = OtherPos;
	if(MovableOther)
	{
		bool Hit = false;
		float BestDepth = 1000000.0f;
		for(vec2 SelfCell : m_vLocalCells)
		{
			const vec2 SelfCellPos = m_Pos + RotateLocal(SelfCell);
			for(vec2 OtherCell : pOtherBlock->m_vLocalCells)
			{
				const vec2 OtherCellPos = pOtherBlock->m_Pos + pOtherBlock->RotateLocal(OtherCell);
				vec2 TestNormal;
				float TestDepth = 0.0f;
				if(!TestSingleObb(SelfCellPos, vec2(32.0f, 32.0f), m_Angle, OtherCellPos, vec2(32.0f, 32.0f), pOtherBlock->m_Angle, &TestNormal, &TestDepth))
					continue;
				if(TestDepth < BestDepth)
				{
					Hit = true;
					BestDepth = TestDepth;
					Normal = TestNormal;
					Depth = TestDepth;
					SelfHitPos = SelfCellPos;
					OtherHitPos = OtherCellPos;
				}
			}
		}
		if(!Hit)
			return false;
	}
	else if(!TestObb(OtherPos, OtherSize, OtherAngle, &Normal, &Depth, &SelfHitPos, &OtherHitPos))
	{
		return false;
	}

	float SelfMove = MovableOther ? 0.5f : 1.0f;
	float OtherMove = MovableOther ? 0.5f : 0.0f;
	if(MovableOther)
	{
		const bool SelfBlockedDir = (Normal.y > 0.55f && m_Grounded) || (Normal.y < -0.55f && m_BlockedUp) || (Normal.x < -0.55f && m_BlockedLeft) || (Normal.x > 0.55f && m_BlockedRight);
		const bool OtherBlockedDir = (Normal.y < -0.55f && pOtherBlock->m_Grounded) || (Normal.y > 0.55f && pOtherBlock->m_BlockedUp) || (Normal.x > 0.55f && pOtherBlock->m_BlockedLeft) || (Normal.x < -0.55f && pOtherBlock->m_BlockedRight);
		if(SelfBlockedDir && !OtherBlockedDir)
		{
			SelfMove = 0.0f;
			OtherMove = 1.0f;
		}
		else if(OtherBlockedDir && !SelfBlockedDir)
		{
			SelfMove = 1.0f;
			OtherMove = 0.0f;
		}
		else if(SelfBlockedDir && OtherBlockedDir)
		{
			SelfMove = 0.0f;
			OtherMove = 0.0f;
		}
	}

	const float TotalPush = Depth + 0.1f;
	vec2 SelfDelta = Normal * (TotalPush * SelfMove);
	vec2 OtherDelta = -Normal * (TotalPush * OtherMove);
	const bool SelfBlocked = SelfMove > 0.0f && MapBlockedAt(m_Pos + SelfDelta, m_Angle);
	const bool OtherBlocked = MovableOther && OtherMove > 0.0f && pOtherBlock->MapBlockedAt(pOtherBlock->m_Pos + OtherDelta, pOtherBlock->m_Angle);
	if(SelfBlocked && MovableOther && !OtherBlocked)
	{
		OtherDelta -= Normal * (TotalPush * SelfMove);
		SelfDelta = vec2(0.0f, 0.0f);
	}
	if(OtherBlocked && !SelfBlocked)
	{
		SelfDelta += Normal * (TotalPush * OtherMove);
		OtherDelta = vec2(0.0f, 0.0f);
	}
	if(!MapBlockedAt(m_Pos + SelfDelta, m_Angle))
		m_Pos += SelfDelta;
	if(MovableOther && !pOtherBlock->MapBlockedAt(pOtherBlock->m_Pos + OtherDelta, pOtherBlock->m_Angle))
		pOtherBlock->m_Pos += OtherDelta;

	if(!MovableOther)
	{
		const float NormalSpeed = dot(m_Vel, Normal);
		if(NormalSpeed < 0.0f)
			m_Vel -= Normal * (NormalSpeed * 1.18f);
		if(Normal.y < -0.55f)
		{
			m_Vel.x *= 0.94f;
			m_AngularVel *= 0.45f;
			StabilizeRotation(0.16f);
		}
		else if(absolute(Normal.x) > 0.55f || Normal.y > 0.55f)
		{
			m_AngularVel *= 0.55f;
			StabilizeRotation(0.08f);
		}
		m_Vel = ClampBuilderPhysicalVelocity(m_Vel);
		m_AngularVel = std::clamp(m_AngularVel, -0.25f, 0.25f);
		UpdateMapContacts();
		return true;
	}

	const vec2 ContactPoint = (SelfHitPos + OtherHitPos) * 0.5f - Normal * (Depth * 0.5f);
	const vec2 SelfContactVel = VelocityAt(ContactPoint);
	const vec2 OtherContactVel = MovableOther ? pOtherBlock->VelocityAt(ContactPoint) : OtherVel + vec2(-(ContactPoint.y - OtherPos.y), ContactPoint.x - OtherPos.x) * OtherAngularVel;
	const float ClosingSpeed = dot(SelfContactVel - OtherContactVel, Normal);
	const bool SelfAgainstMap = (Normal.y > 0.55f && m_Grounded) || (Normal.y < -0.55f && m_BlockedUp) || (Normal.x < -0.55f && m_BlockedLeft) || (Normal.x > 0.55f && m_BlockedRight);
	const bool OtherAgainstMap = MovableOther && ((Normal.y < -0.55f && pOtherBlock->m_Grounded) || (Normal.y > 0.55f && pOtherBlock->m_BlockedUp) || (Normal.x > 0.55f && pOtherBlock->m_BlockedLeft) || (Normal.x < -0.55f && pOtherBlock->m_BlockedRight));
	const bool GroundedSideContact = absolute(Normal.x) > 0.55f && (m_Grounded || pOtherBlock->m_Grounded);
	if(GroundedSideContact)
	{
		const float SelfNormalSpeed = dot(m_Vel, Normal);
		const float OtherNormalSpeed = dot(pOtherBlock->m_Vel, Normal);
		if(SelfNormalSpeed - OtherNormalSpeed < 0.0f)
		{
			const float AverageSpeed = (SelfNormalSpeed + OtherNormalSpeed) * 0.5f;
			const float SeparationSpeed = (OtherNormalSpeed - SelfNormalSpeed) * 0.35f;
			m_Vel += Normal * (AverageSpeed + SeparationSpeed - SelfNormalSpeed);
			pOtherBlock->m_Vel += Normal * (AverageSpeed - SeparationSpeed - OtherNormalSpeed);
		}
		m_AngularVel *= 0.62f;
		pOtherBlock->m_AngularVel *= 0.62f;
		StabilizeRotation(0.035f);
		pOtherBlock->StabilizeRotation(0.035f);
	}
	if(SelfAgainstMap && dot(m_Vel, Normal) < 0.0f)
		m_Vel -= Normal * dot(m_Vel, Normal);
	if(OtherAgainstMap && dot(pOtherBlock->m_Vel, -Normal) < 0.0f)
		pOtherBlock->m_Vel += Normal * dot(pOtherBlock->m_Vel, -Normal);
	if(ClosingSpeed < 0.0f && !SelfAgainstMap && !OtherAgainstMap && !GroundedSideContact)
	{
		const float Restitution = MovableOther ? 0.45f : 0.28f;
		const float ImpulseAmount = minimum(-(1.0f + Restitution) * ClosingSpeed / (MovableOther ? 2.0f : 1.0f), 12.0f);
		ApplyImpulse(Normal * ImpulseAmount, ContactPoint);
		if(MovableOther)
			pOtherBlock->ApplyImpulse(-Normal * ImpulseAmount, ContactPoint);
	}

	m_Vel = ClampBuilderPhysicalVelocity(m_Vel);
	m_AngularVel = std::clamp(m_AngularVel, -0.25f, 0.25f);
	if(MovableOther)
	{
		pOtherBlock->m_Vel = ClampBuilderPhysicalVelocity(pOtherBlock->m_Vel);
		pOtherBlock->m_AngularVel = std::clamp(pOtherBlock->m_AngularVel, -0.25f, 0.25f);
		pOtherBlock->UpdateMapContacts();
	}
	UpdateMapContacts();
	return true;
}

void CPhysicalBlock::ResolveStaticBuilderCollisions()
{
	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(!pController)
		return;

	const int MinGx = (int)floor((m_Pos.x - m_Size.x - 32.0f) / 32.0f);
	const int MaxGx = (int)floor((m_Pos.x + m_Size.x + 32.0f) / 32.0f);
	const int MinGy = (int)floor((m_Pos.y - m_Size.y - 32.0f) / 32.0f);
	const int MaxGy = (int)floor((m_Pos.y + m_Size.y + 32.0f) / 32.0f);

	for(int gy = MinGy; gy <= MaxGy; gy++)
	{
		for(int gx = MinGx; gx <= MaxGx; gx++)
		{
			CBuilderBlock *pBlock = pController->GetBlockAtGrid(gx, gy);
			if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || !pBlock->HasCollision())
				continue;
			CBuilderHinge *pHinge = pController->GetHingeAtGrid(gx, gy);
			if(pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
				(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock))
				continue;
			const int VisibilityClient = m_OwnerId >= 0 && m_OwnerId < MAX_CLIENTS ? m_OwnerId : SERVER_DEMO_CLIENT;
			if(!pController->IsBlockVisibleTo(pBlock->GetOwnerId(), VisibilityClient))
				continue;
			ResolveObb(pBlock->GetPos(), vec2(32.0f, 32.0f), 0.0f, vec2(0, 0), 0.0f, nullptr);
		}
	}
}

void CPhysicalBlock::ResolveCharacterCollisions()
{
	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;

	for(int SolverIteration = 0; SolverIteration < 3; SolverIteration++)
	{
		for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
			pChar; pChar = (CCharacter *)pChar->TypeNext())
		{
			if(!pChar->IsAlive() || !pChar->GetPlayer())
				continue;

			const int ClientId = pChar->GetPlayer()->GetCid();
			if(pController && !pController->IsBlockVisibleTo(m_OwnerId, ClientId))
				continue;

			vec2 CharPos = pChar->GetPos();
			vec2 PrevCharPos = CharPos;
			const bool HasPrevCharPos = m_aHasLastCharacterPos[ClientId];
			if(HasPrevCharPos)
				PrevCharPos = m_aLastCharacterPos[ClientId];

			auto StoreCharacterPos = [&]() {
				if(SolverIteration == 0)
				{
					m_aLastCharacterPos[ClientId] = pChar->GetPos();
					m_aHasLastCharacterPos[ClientId] = true;
				}
			};

			if(SolverIteration == 0)
			{
				const bool WasInsideBody = HasPrevCharPos && IsPointInsideBodyBoundsAt(PrevCharPos, m_PrevPos, m_PrevAngle);
				const bool IsInsideBody = IsPointInsideBodyBounds(CharPos);
				if(HasPrevCharPos && (WasInsideBody || IsInsideBody))
				{
					const vec2 CarriedPos = ApplyBodyDeltaToPoint(PrevCharPos, CharPos);
					const vec2 CarryDelta = CarriedPos - CharPos;
					const float CarryLength = length(CarryDelta);
					if(CarryLength > 0.01f && CarryLength < 96.0f)
					{
						vec2 SafeCarriedPos = CharPos;
						const int Steps = std::clamp((int)(CarryLength / 4.0f) + 1, 1, 24);
						for(int Step = 1; Step <= Steps; Step++)
						{
							const vec2 Candidate = CharPos + CarryDelta * ((float)Step / (float)Steps);
							if(Collision()->TestBox(Candidate, CCharacterCore::PhysicalSizeVec2()))
								break;
							SafeCarriedPos = Candidate;
						}
						if(distance(SafeCarriedPos, CharPos) > 0.01f)
						{
							pChar->SetPosition(SafeCarriedPos);
							vec2 CharVel = pChar->Core()->m_Vel;
							CharVel += (SafeCarriedPos - CharPos) * 0.32f;
							pChar->SetVelocity(CharVel);
							CharPos = SafeCarriedPos;
						}
					}
				}

				vec2 CharVel = pChar->Core()->m_Vel;
				const bool OutlineContactResolved = ResolveCharacterOutlineContacts(PrevCharPos, &CharPos, &CharVel);
				if(OutlineContactResolved)
				{
					pChar->SetPosition(CharPos);
					pChar->SetVelocity(CharVel);
				}

				vec2 BlockedPos;
				if(!OutlineContactResolved && HasPrevCharPos && distance(PrevCharPos, CharPos) > 0.1f && IntersectBodyOutline(PrevCharPos, CharPos, &BlockedPos) && !Collision()->TestBox(BlockedPos, CCharacterCore::PhysicalSizeVec2()))
				{
					pChar->SetPosition(BlockedPos);
					vec2 CharVel = pChar->Core()->m_Vel;
					CharVel *= 0.35f;
					pChar->SetVelocity(CharVel);
					StoreCharacterPos();
					continue;
				}
			}

			vec2 Normal;
			float Depth = 0.0f;
			vec2 SelfHitPos;
			vec2 OtherHitPos;
			if(!TestObb(CharPos, CCharacterCore::PhysicalSizeVec2(), 0.0f, &Normal, &Depth, &SelfHitPos, &OtherHitPos))
			{
				vec2 SupportPoint;
				vec2 SupportNormal;
				if(FindCharacterSupport(pChar, &SupportPoint, &SupportNormal))
				{
					pChar->ResetJumps();
					vec2 SupportVel = VelocityAt(SupportPoint);
					vec2 CharVel = pChar->Core()->m_Vel;
					if(CharVel.y >= SupportVel.y)
						CharVel.y = SupportVel.y;
					const float HorizontalPush = std::clamp((CharVel.x - SupportVel.x) * 0.035f, -0.45f, 0.45f);
					m_Vel.x += HorizontalPush;
					m_AngularVel += std::clamp(Cross(SupportPoint - m_Pos, vec2(HorizontalPush, 0.0f)) * 0.0011f, -0.018f, 0.018f);
					CharVel.x += (SupportVel.x - CharVel.x) * 0.05f;
					pChar->SetVelocity(CharVel);
				}
				else if(SolverIteration == 0 && IsPointInsideBodyBounds(CharPos))
				{
					vec2 CarryVel = VelocityAt(CharPos);
					vec2 CharVel = pChar->Core()->m_Vel;
					CharVel += (CarryVel - CharVel) * 0.26f;
					pChar->SetVelocity(CharVel);
					const vec2 ClampedPos = ClampPointInsideBodyBounds(CharPos);
					if(distance(ClampedPos, CharPos) > 0.1f && !Collision()->TestBox(ClampedPos, CCharacterCore::PhysicalSizeVec2()))
						pChar->SetPosition(ClampedPos);
				}
				StoreCharacterPos();
				continue;
			}

			vec2 NewPos = CharPos;
			vec2 NewVel = pChar->Core()->m_Vel;
			const vec2 ContactPoint = (SelfHitPos + OtherHitPos) * 0.5f - Normal * (Depth * 0.5f);

			NewPos -= Normal * (Depth + 0.1f);
			if(absolute(Normal.y) > absolute(Normal.x))
			{
				const float BlockNormalVel = dot(VelocityAt(ContactPoint), Normal);
				const float NewNormalVel = dot(NewVel, Normal);
				if(NewNormalVel > BlockNormalVel)
					NewVel -= Normal * (NewNormalVel - BlockNormalVel);
				if(Normal.y > 0.0f)
				{
					pChar->ResetJumps();
					const float HorizontalPush = std::clamp((NewVel.x - m_Vel.x) * 0.04f, -0.55f, 0.55f);
					m_Vel.x += HorizontalPush;
					m_AngularVel += std::clamp(Cross(ContactPoint - m_Pos, vec2(HorizontalPush, 0.0f)) * 0.0012f, -0.02f, 0.02f);
				}
			}
			else
			{
				const float TeePushSpeed = dot(NewVel, Normal);
				const float BlockSpeed = dot(VelocityAt(ContactPoint), Normal);

				if(TeePushSpeed > BlockSpeed)
				{
					const float Impulse = minimum((TeePushSpeed - BlockSpeed) * 0.72f, 7.0f);
					ApplyImpulse(Normal * Impulse, ContactPoint);
				}
				else if(BlockSpeed > 0.0f)
				{
					m_Vel.x *= 0.72f;
					m_AngularVel *= 0.86f;
				}

				const float NewVelIntoBlock = dot(NewVel, Normal);
				const float BlockVelIntoTee = dot(VelocityAt(ContactPoint), Normal);
				if(NewVelIntoBlock > BlockVelIntoTee)
					NewVel -= Normal * (NewVelIntoBlock - BlockVelIntoTee);
			}

			m_Vel = ClampBuilderPhysicalVelocity(m_Vel);
			m_AngularVel = std::clamp(m_AngularVel, -0.25f, 0.25f);
			if(Collision()->TestBox(NewPos, CCharacterCore::PhysicalSizeVec2()))
			{
				m_Vel.x *= 0.2f;
				m_Vel.y *= 0.2f;
				m_AngularVel *= 0.4f;
				NewPos = CharPos;
			}
			pChar->SetPosition(NewPos);
			pChar->SetVelocity(NewVel);
			StoreCharacterPos();
		}
	}
}

void CPhysicalBlock::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient) && m_Size.x <= 32.0f && m_Size.y <= 32.0f)
		return;

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(pController && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return;

	DrawBlock(SnappingClient);
}

void CPhysicalBlock::DrawBlock(int SnappingClient)
{
	const BlockTypeConfig *pConfig = CBuilderBlock::GetBlockTypeConfig(m_BlockType);
	const int LaserType = pConfig ? pConfig->laserType : LASERTYPE_RIFLE;
	const int Color = pConfig ? pConfig->color : 0x0000FF;

	const int Version = GameServer()->GetClientVersion(SnappingClient);
	CSnapContext Ctx(Version, Server()->IsSixup(SnappingClient), SnappingClient);
	const int NumEdges = (int)m_vLocalOutlineEdges.size();
	for(int i = 0; i < NumEdges && i < (int)m_LaserIds.size(); i++)
	{
		const vec2 From = m_Pos + RotateLocal(m_vLocalOutlineEdges[i].first);
		const vec2 To = m_Pos + RotateLocal(m_vLocalOutlineEdges[i].second);
		if(NetworkClippedLine(SnappingClient, From, To))
			continue;
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[i], From, To,
			Server()->Tick(), -1, LaserType, 0, Color);
	}

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	if(!pController || !pController->IsPhysicalDebugEnabled(SnappingClient) || (int)m_LaserIds.size() < NumEdges + 2)
		return;

	const float Speed = length(m_Vel);
	if(Speed > 0.05f)
	{
		const vec2 VelocityEnd = m_Pos + normalize(m_Vel) * minimum(Speed * 3.0f, 96.0f);
		if(!NetworkClippedLine(SnappingClient, m_Pos, VelocityEnd))
		{
			GameServer()->SnapLaserObject(Ctx, m_LaserIds[NumEdges], m_Pos, VelocityEnd,
				Server()->Tick(), -1, LASERTYPE_RIFLE, 0, 0x00FFFF);
		}
	}

	const vec2 FacingEnd = m_Pos + RotateLocal(vec2(22.0f, 0.0f));
	if(!NetworkClippedLine(SnappingClient, m_Pos, FacingEnd))
	{
		GameServer()->SnapLaserObject(Ctx, m_LaserIds[NumEdges + 1], m_Pos, FacingEnd,
			Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, 0xFF00FF);
	}
}
