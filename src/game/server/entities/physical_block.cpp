#include "physical_block.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_seat.h"
#include "builder_wheel.h"
#include "character.h"
#include "flowing_freeze.h"

#include <algorithm>
#include <box2d/box2d.h>
#include <cstdint>
#include <cmath>
#include <engine/shared/config.h>
#include <memory>
#include <unordered_map>
#include <unordered_set>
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
static constexpr float PHYSICAL_BLOCK_FIXTURE_SKIN = 0.04f;

static bool ShouldRunBuilderPhysicsTick(int Tick, int TickSpeed)
{
	const int Tps = std::clamp(g_Config.m_SvBuilderPhysicsTps, 1, maximum(TickSpeed, 1));
	if(Tps >= TickSpeed)
		return true;
	const int PrevBucket = ((Tick - 1) * Tps) / TickSpeed;
	const int CurBucket = (Tick * Tps) / TickSpeed;
	return CurBucket != PrevBucket;
}

static float BuilderPhysicsStepScale(int TickSpeed)
{
	const int Tps = std::clamp(g_Config.m_SvBuilderPhysicsTps, 1, maximum(TickSpeed, 1));
	return Tps >= TickSpeed ? 1.0f : minimum((float)TickSpeed / (float)Tps, 2.0f);
}

static bool IsFiniteVec(vec2 Value)
{
	return std::isfinite(Value.x) && std::isfinite(Value.y);
}

static vec2 ClampVectorLength(vec2 Value, float MaxLength)
{
	const float Len = length(Value);
	if(!std::isfinite(Len) || Len <= MaxLength || Len <= 0.0001f)
		return Value;
	return Value * (MaxLength / Len);
}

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
	m_ThrusterImpulsesThisTick(0)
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

	m_Vel.y += Tuning()->m_Gravity;
	ApplyMapSpeedups();
	ApplyBuilderSpeedups();
	ApplyFlowingFreezeForces();
	m_Vel.x = std::clamp(m_Vel.x, -64.0f, 64.0f);
	m_Vel.y = std::clamp(m_Vel.y, -64.0f, 64.0f);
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
		if(!pBlock || pBlock->IsMarkedForDestroy() || !pBlock->IsHookable())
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
		pBlock->m_Vel.x = std::clamp(pBlock->m_Vel.x, -64.0f, 64.0f);
		pBlock->m_Vel.y = std::clamp(pBlock->m_Vel.y, -64.0f, 64.0f);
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
	vec2 aSelfCorners[4];
	vec2 aOtherCorners[4];
	GetCorners(SelfPos, SelfAngle, SelfSize, aSelfCorners);
	GetCorners(OtherPos, OtherAngle, OtherSize, aOtherCorners);

	const vec2 aAxes[4] = {
		normalize(aSelfCorners[1] - aSelfCorners[0]),
		normalize(aSelfCorners[3] - aSelfCorners[0]),
		normalize(aOtherCorners[1] - aOtherCorners[0]),
		normalize(aOtherCorners[3] - aOtherCorners[0])};

	float BestDepth = 1000000.0f;
	vec2 BestNormal(0.0f, -1.0f);
	for(const vec2 Axis : aAxes)
	{
		float SelfMin, SelfMax, OtherMin, OtherMax;
		ProjectCorners(aSelfCorners, Axis, &SelfMin, &SelfMax);
		ProjectCorners(aOtherCorners, Axis, &OtherMin, &OtherMax);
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

	*pNormal = BestNormal;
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
	*pNormal = BestNormal;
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

	vec2 FlowForce(0.0f, 0.0f);
	float FlowSamples = 0.0f;
	float SubmergedCells = 0.0f;
	float SupportCells = 0.0f;
	std::vector<uint64_t> vHandledFlowCells;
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
	auto SampleFlowCell = [&](int Gx, int Gy, float Weight) {
		if(Weight <= 0.0f)
			return;
		const uint64_t Key = CGameControllerBuilder::GridKey(Gx, Gy);
		if(std::find(vHandledFlowCells.begin(), vHandledFlowCells.end(), Key) != vHandledFlowCells.end())
			return;
		vHandledFlowCells.push_back(Key);

		vec2 Dir(0.0f, 0.0f);
		float Fill = 1.0f;
		if(!WaterAt(Gx, Gy, &Dir, &Fill))
			return;
		FlowForce += Dir * (0.18f + 0.18f * Fill) * Weight;
		FlowSamples += Weight;
	};

	for(vec2 Cell : m_vLocalCells)
	{
		const vec2 WorldCell = m_Pos + RotateLocal(Cell);
		const int Gx = (int)floor(WorldCell.x / 32.0f);
		const int Gy = (int)floor(WorldCell.y / 32.0f);

		if(WaterAt(Gx, Gy, nullptr, nullptr))
			SubmergedCells += 1.0f;
		if(WaterAt(Gx, Gy + 1, nullptr, nullptr))
			SupportCells += 1.0f;

		SampleFlowCell(Gx, Gy, 1.0f);
		SampleFlowCell(Gx, Gy + 1, 0.85f);
		SampleFlowCell(Gx - 1, Gy, 0.35f);
		SampleFlowCell(Gx + 1, Gy, 0.35f);
	}

	if(SubmergedCells <= 0.0f && SupportCells <= 0.0f && FlowSamples <= 0.0f)
		return;

	const float CellCount = maximum((float)m_vLocalCells.size(), 1.0f);
	const float SupportTarget = std::clamp(std::sqrt(CellCount), 1.0f, 4.0f);
	const float SupportCoverage = std::clamp(SupportCells / SupportTarget, 0.0f, 1.0f);
	const float SubmergedCoverage = std::clamp(SubmergedCells / CellCount, 0.0f, 1.0f);
	const float Coverage = maximum(SupportCoverage, SubmergedCoverage);
	if(FlowSamples > 0.0f)
		m_Vel += FlowForce / FlowSamples;
	m_Vel.y -= Tuning()->m_Gravity * (1.65f * SupportCoverage + 0.45f * SubmergedCoverage);
	const float Drag = std::clamp(1.0f - 0.08f * Coverage, 0.84f, 1.0f);
	m_Vel.x *= Drag;
	m_Vel.y *= std::clamp(1.0f - 0.035f * Coverage, 0.90f, 1.0f);
	m_AngularVel *= std::clamp(1.0f - 0.07f * Coverage, 0.86f, 1.0f);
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
		m_Vel.x = std::clamp(m_Vel.x, -64.0f, 64.0f);
		m_Vel.y = std::clamp(m_Vel.y, -64.0f, 64.0f);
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

	m_Vel.x = std::clamp(m_Vel.x, -64.0f, 64.0f);
	m_Vel.y = std::clamp(m_Vel.y, -64.0f, 64.0f);
	m_AngularVel = std::clamp(m_AngularVel, -0.25f, 0.25f);
	if(MovableOther)
	{
		pOtherBlock->m_Vel.x = std::clamp(pOtherBlock->m_Vel.x, -64.0f, 64.0f);
		pOtherBlock->m_Vel.y = std::clamp(pOtherBlock->m_Vel.y, -64.0f, 64.0f);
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
	};

	std::vector<SBlockBody> vBodies;
	vBodies.reserve(64);
	for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_FLAG);
		pEnt; pEnt = pEnt->TypeNext())
	{
		CPhysicalBlock *pBlock = dynamic_cast<CPhysicalBlock *>(pEnt);
		if(!pBlock || pBlock->IsMarkedForDestroy())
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

	auto CreatePhysicalBlockBody = [&](CPhysicalBlock *pBlock) {
		b2BodyDef BodyDef;
		BodyDef.type = b2_dynamicBody;
		BodyDef.position.Set(pBlock->m_Pos.x * InvPhysScale, pBlock->m_Pos.y * InvPhysScale);
		BodyDef.angle = pBlock->m_Angle;
		BodyDef.linearVelocity.Set(pBlock->m_Vel.x * InvPhysScale, pBlock->m_Vel.y * InvPhysScale);
		BodyDef.angularVelocity = pBlock->m_AngularVel;
		BodyDef.linearDamping = 0.01f;
		BodyDef.angularDamping = 0.08f;
		BodyDef.bullet = true;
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

		for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
			pEnt; pEnt = pEnt->TypeNext())
		{
			CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
			if(!pSeat || pSeat->IsMarkedForDestroy() || !pSeat->IsPlaced() || pSeat->GetAttachedPhysicalBlock() != pBlock)
				continue;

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

		for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
			pEnt; pEnt = pEnt->TypeNext())
		{
			CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
			if(!pWheel || pWheel->IsMarkedForDestroy() || !pWheel->IsPlaced() || pWheel->GetAttachedPhysicalBlock() != pBlock)
				continue;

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

		return pBody;
	};

	std::unordered_set<CPhysicalBlock *> ActiveBlocks;
	ActiveBlocks.reserve(vBodies.size());
	for(const SBlockBody &BodyData : vBodies)
		ActiveBlocks.insert(BodyData.m_pBlock);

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
	for(SBlockBody &BodyData : vBodies)
	{
		CPhysicalBlock *pBlock = BodyData.m_pBlock;
		const vec2 PredictedPos = pBlock->m_Pos + pBlock->m_Vel;
		const vec2 SweepMin(minimum(pBlock->m_Pos.x, PredictedPos.x) - pBlock->m_Size.x - 64.0f,
			minimum(pBlock->m_Pos.y, PredictedPos.y) - pBlock->m_Size.y - 64.0f);
		const vec2 SweepMax(maximum(pBlock->m_Pos.x, PredictedPos.x) + pBlock->m_Size.x + 64.0f,
			maximum(pBlock->m_Pos.y, PredictedPos.y) + pBlock->m_Size.y + 64.0f);
		BoundsMin.x = minimum(BoundsMin.x, SweepMin.x);
		BoundsMin.y = minimum(BoundsMin.y, SweepMin.y);
		BoundsMax.x = maximum(BoundsMax.x, SweepMax.x);
		BoundsMax.y = maximum(BoundsMax.y, SweepMax.y);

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
		BodyData.m_pBody->SetAwake(true);
		BodyData.m_pBody->GetUserData().pointer = reinterpret_cast<uintptr_t>(pBlock);
	}

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	int MinGx = (int)floor(BoundsMin.x / 32.0f);
	int MaxGx = (int)floor(BoundsMax.x / 32.0f);
	int MinGy = (int)floor(BoundsMin.y / 32.0f);
	int MaxGy = (int)floor(BoundsMax.y / 32.0f);
	const int GridWidth = MaxGx - MinGx + 1;
	const int GridHeight = MaxGy - MinGy + 1;
	EnsureMapStaticBodies(MinGx, MaxGx, MinGy, MaxGy);
	PruneUnusedMapStaticBodies();
	std::vector<unsigned char> vStaticGrid;
	if(GridWidth > 0 && GridHeight > 0)
		vStaticGrid.resize((size_t)GridWidth * (size_t)GridHeight, 0);

	if(pController)
	{
		const int VisibilityClient = vBodies[0].m_pBlock->m_OwnerId >= 0 && vBodies[0].m_pBlock->m_OwnerId < MAX_CLIENTS ? vBodies[0].m_pBlock->m_OwnerId : SERVER_DEMO_CLIENT;
		for(int Gy = MinGy; Gy <= MaxGy; Gy++)
		{
			for(int Gx = MinGx; Gx <= MaxGx; Gx++)
			{
				CBuilderBlock *pBlock = pController->GetBlockAtGrid(Gx, Gy);
				if(!pBlock || !pBlock->IsPlaced() || pBlock->IsMarkedForDestroy() || !pBlock->HasCollision())
					continue;
				CBuilderHinge *pHinge = pController->GetHingeAtGrid(Gx, Gy);
				if(pHinge && !pHinge->IsMarkedForDestroy() && pHinge->HasStaticAnchor() &&
					(pHinge->GetBaseBlock() == pBlock || pHinge->GetOverlayBlock() == pBlock))
					continue;
				if(!pController->IsBlockVisibleTo(pBlock->GetOwnerId(), VisibilityClient))
					continue;
				vStaticGrid[(size_t)(Gy - MinGy) * (size_t)GridWidth + (size_t)(Gx - MinGx)] = 1;
			}
		}
	}

	std::unordered_set<SStaticRunKey, SStaticRunKeyHash> CurrentBuilderStaticRuns;
	for(int Gy = MinGy; Gy <= MaxGy; Gy++)
	{
		for(int Gx = MinGx; Gx <= MaxGx;)
		{
			const size_t GridIndex = (size_t)(Gy - MinGy) * (size_t)GridWidth + (size_t)(Gx - MinGx);
			if(vStaticGrid.empty() || !vStaticGrid[GridIndex])
			{
				Gx++;
				continue;
			}

			const int RunStart = Gx;
			while(Gx <= MaxGx)
			{
				const size_t RunIndex = (size_t)(Gy - MinGy) * (size_t)GridWidth + (size_t)(Gx - MinGx);
				if(!vStaticGrid[RunIndex])
					break;
				Gx++;
			}
			const int RunEnd = Gx - 1;
			const SStaticRunKey Key = {RunStart, RunEnd, Gy};
			CurrentBuilderStaticRuns.insert(Key);
			if(s_Box2D.m_BuilderStaticBodiesByRun.find(Key) == s_Box2D.m_BuilderStaticBodiesByRun.end())
				s_Box2D.m_BuilderStaticBodiesByRun.emplace(Key, SStaticBodyCacheEntry{CreateStaticRunBody(RunStart, RunEnd, Gy), Server()->Tick()});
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
	const vec2 CharBoundsMin = BoundsMin - vec2(96.0f, 96.0f);
	const vec2 CharBoundsMax = BoundsMax + vec2(96.0f, 96.0f);
	for(CCharacter *pChar = (CCharacter *)GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive() || !pChar->GetPlayer())
			continue;
		const vec2 CharPos = pChar->GetPos();
		if(CharPos.x < CharBoundsMin.x || CharPos.x > CharBoundsMax.x || CharPos.y < CharBoundsMin.y || CharPos.y > CharBoundsMax.y)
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
	for(int i = 0; i < SubSteps; i++)
		World.Step(TimeStep, 12, 8);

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
		pBlock->m_Vel = SolvedVel;
		pBlock->m_AngularVel = BodyData.m_pBody->GetAngularVelocity();
		if(ExcessiveSolveDelta)
		{
			pBlock->m_Vel *= 0.35f;
			pBlock->m_AngularVel *= 0.35f;
		}
		pBlock->m_Vel.x = std::clamp(pBlock->m_Vel.x, -64.0f, 64.0f);
		pBlock->m_Vel.y = std::clamp(pBlock->m_Vel.y, -64.0f, 64.0f);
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

			m_Vel.x = std::clamp(m_Vel.x, -64.0f, 64.0f);
			m_Vel.y = std::clamp(m_Vel.y, -64.0f, 64.0f);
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
