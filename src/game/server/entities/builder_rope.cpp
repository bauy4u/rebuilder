#include "builder_rope.h"

#include "builder_block.h"
#include "builder_hinge.h"
#include "builder_winch.h"
#include "builder_seat.h"
#include "builder_signal.h"
#include "builder_thruster.h"
#include "character.h"
#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <engine/shared/config.h>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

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

static float Cross(vec2 A, vec2 B)
{
	return A.x * B.y - A.y * B.x;
}

static bool SegmentsIntersect(vec2 A, vec2 B, vec2 C, vec2 D)
{
	const vec2 AB = B - A;
	const vec2 CD = D - C;
	const float Den = Cross(AB, CD);
	if(absolute(Den) < 0.0001f)
		return false;
	const float t = Cross(C - A, CD) / Den;
	const float u = Cross(C - A, AB) / Den;
	return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

static bool ShouldRunBuilderRateTick(int Tick, int TickSpeed, int Tps)
{
	Tps = std::clamp(Tps, 1, maximum(TickSpeed, 1));
	if(Tps >= TickSpeed)
		return true;
	const int PrevBucket = ((Tick - 1) * Tps) / TickSpeed;
	const int CurBucket = (Tick * Tps) / TickSpeed;
	return CurBucket != PrevBucket;
}

static CPhysicalBlock *GetAnchorPhysicalBody(const SBuilderRopeAnchor &Anchor)
{
	if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && Anchor.m_pBlock && !Anchor.m_pBlock->IsMarkedForDestroy())
		return Anchor.m_pBlock;
	if(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch)
		return Anchor.m_pWinch->GetAttachedPhysicalBlock();
	return nullptr;
}

static CCharacter *GetAnchorCharacter(const SBuilderRopeAnchor &Anchor)
{
	if(Anchor.m_Type == ERopeAnchorType::PLAYER && Anchor.m_pCharacter && !Anchor.m_pCharacter->IsMarkedForDestroy() && Anchor.m_pCharacter->IsAlive())
		return Anchor.m_pCharacter;
	return nullptr;
}

CBuilderRope::CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB, int Mode) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, vec2(0.0f, 0.0f), 0),
	m_OwnerId(OwnerId),
	m_AnchorA(AnchorA),
	m_AnchorB(AnchorB),
	m_OriginalLength(32.0f),
	m_RestLength(32.0f),
	m_SpringStiffness(0.25f),
	m_Mode(Mode == ROPETOOLMODE_SPRING ? ROPETOOLMODE_SPRING : ROPETOOLMODE_ROPE)
{
	vec2 PosA;
	vec2 PosB;
	if(GetAnchorPos(m_AnchorA, &PosA) && GetAnchorPos(m_AnchorB, &PosB))
	{
		m_Pos = (PosA + PosB) * 0.5f;
		m_OriginalLength = maximum(distance(PosA, PosB), 32.0f);
		m_RestLength = m_OriginalLength;
	}
	GameWorld()->InsertEntity(this);
	if(m_AnchorA.m_Type == ERopeAnchorType::WINCH && m_AnchorA.m_pWinch)
		m_AnchorA.m_pWinch->BindRope(this);
	if(m_AnchorB.m_Type == ERopeAnchorType::WINCH && m_AnchorB.m_pWinch)
		m_AnchorB.m_pWinch->BindRope(this);
}

CBuilderRope::~CBuilderRope()
{
	if(m_AnchorA.m_Type == ERopeAnchorType::WINCH && m_AnchorA.m_pWinch)
		m_AnchorA.m_pWinch->UnbindRope(this);
	if(m_AnchorB.m_Type == ERopeAnchorType::WINCH && m_AnchorB.m_pWinch)
		m_AnchorB.m_pWinch->UnbindRope(this);
	for(int Id : m_vPointIds)
		Server()->SnapFreeId(Id);
}

bool CBuilderRope::GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos) const
{
	return GetAnchorWorldPos(Anchor, pOutPos);
}

bool CBuilderRope::GetAnchorWorldPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos)
{
	if(Anchor.m_Type == ERopeAnchorType::GROUND)
	{
		*pOutPos = Anchor.m_Pos;
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::BUILDER_BLOCK)
	{
		if(!Anchor.m_pBuilderBlock || Anchor.m_pBuilderBlock->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_Pos;
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::WINCH)
	{
		if(!Anchor.m_pWinch || Anchor.m_pWinch->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pWinch->GetAttachPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::DRIVING_SEAT)
	{
		if(!Anchor.m_pSeat || Anchor.m_pSeat->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pSeat->GetAttachPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::THRUSTER)
	{
		if(!Anchor.m_pThruster || Anchor.m_pThruster->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pThruster->GetAttachPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::SIGNAL)
	{
		if(!Anchor.m_pSignal || Anchor.m_pSignal->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pSignal->GetAttachPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::HINGE)
	{
		if(!Anchor.m_pHinge || Anchor.m_pHinge->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pHinge->GetAnchorPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK)
	{
		if(!Anchor.m_pBlock || Anchor.m_pBlock->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pBlock->LocalAnchorToWorld(Anchor.m_LocalPos);
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::PLAYER)
	{
		if(!Anchor.m_pCharacter || Anchor.m_pCharacter->IsMarkedForDestroy() || !Anchor.m_pCharacter->IsAlive())
			return false;
		*pOutPos = Anchor.m_pCharacter->GetPos();
		return true;
	}
	return false;
}

bool CBuilderRope::IsVisibleTo(int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return true;
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return true;
	if(m_OwnerId >= 0 && !pController->IsBlockVisibleTo(m_OwnerId, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::BUILDER_BLOCK && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::BUILDER_BLOCK && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::WINCH && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::WINCH && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::DRIVING_SEAT && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::DRIVING_SEAT && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::THRUSTER && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::THRUSTER && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::SIGNAL && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::SIGNAL && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::HINGE && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::HINGE && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	return true;
}

void CBuilderRope::EnsurePointIds(int Count)
{
	while((int)m_vPointIds.size() < Count)
		m_vPointIds.push_back(Server()->SnapNewId());
	while((int)m_vPointIds.size() > Count)
	{
		Server()->SnapFreeId(m_vPointIds.back());
		m_vPointIds.pop_back();
	}
}

void CBuilderRope::ApplyElasticForces(vec2 PosA, vec2 PosB)
{
	vec2 Delta = PosB - PosA;
	float Len = length(Delta);
	if(Len < 0.01f)
		return;

	const float Stretch = Len - m_RestLength;
	const vec2 Dir = Delta / Len;
	if(IsSpring())
	{
		if(absolute(Stretch) < 1.0f)
			return;
		const float Stiffness = std::clamp(m_SpringStiffness, 0.0f, 1.0f);
		const float PullFactor = IsRigidRod() ? 0.055f : (0.004f + Stiffness * 0.012f);
		const float PullLimit = IsRigidRod() ? 14.0f : (1.2f + Stiffness * 2.8f);
		const float Pull = std::clamp(Stretch * PullFactor, -PullLimit, PullLimit);
		CPhysicalBlock *pBodyA = GetAnchorPhysicalBody(m_AnchorA);
		CPhysicalBlock *pBodyB = GetAnchorPhysicalBody(m_AnchorB);
		if(pBodyA && pBodyA == pBodyB)
			return;
		CCharacter *pCharA = GetAnchorCharacter(m_AnchorA);
		CCharacter *pCharB = GetAnchorCharacter(m_AnchorB);
		if(pCharA && pCharA == pCharB)
			return;
		ApplyAnchorForce(m_AnchorA, Dir * Pull);
		ApplyAnchorForce(m_AnchorB, -Dir * Pull);
		return;
	}

	if(Stretch <= 0.0f)
		return;
	const float Pull = std::clamp(Stretch * 0.012f, 0.0f, 3.2f);
	if(Stretch > maximum(320.0f, m_OriginalLength * 0.85f))
	{
		m_MarkedForDestroy = true;
		return;
	}

	CPhysicalBlock *pBodyA = GetAnchorPhysicalBody(m_AnchorA);
	CPhysicalBlock *pBodyB = GetAnchorPhysicalBody(m_AnchorB);
	if(pBodyA && pBodyA == pBodyB)
		return;
	CCharacter *pCharA = GetAnchorCharacter(m_AnchorA);
	CCharacter *pCharB = GetAnchorCharacter(m_AnchorB);
	if(pCharA && pCharA == pCharB)
		return;

	ApplyAnchorForce(m_AnchorA, Dir * Pull);
	ApplyAnchorForce(m_AnchorB, -Dir * Pull);
}

void CBuilderRope::SetRestLength(float Length)
{
	if(!std::isfinite(m_OriginalLength) || m_OriginalLength <= 0.0f)
		m_OriginalLength = 32.0f;
	if(!std::isfinite(Length))
		Length = m_OriginalLength;
	const float MaxLength = maximum(m_OriginalLength * 2.0f, 32.0f);
	m_RestLength = std::clamp(Length, 4.0f, MaxLength);
}

void CBuilderRope::SetRestScale(float Scale)
{
	if(!std::isfinite(Scale))
		Scale = 1.0f;
	SetRestLength(m_OriginalLength * std::clamp(Scale, 0.02f, 2.0f));
}

void CBuilderRope::SetSpringStiffness(float Stiffness)
{
	if(!std::isfinite(Stiffness))
		Stiffness = 0.25f;
	m_SpringStiffness = std::clamp(Stiffness, 0.0f, 1.0f);
}

bool CBuilderRope::ApplyAnchorForce(const SBuilderRopeAnchor &Anchor, vec2 Force)
{
	if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && Anchor.m_pBlock && !Anchor.m_pBlock->IsMarkedForDestroy())
	{
		Anchor.m_pBlock->ApplyRopeForce(Anchor.m_LocalPos, Force);
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch && !Anchor.m_pWinch->IsMarkedForDestroy())
		return Anchor.m_pWinch->ApplyRopeForce(Force);
	if(Anchor.m_Type == ERopeAnchorType::PLAYER && Anchor.m_pCharacter && !Anchor.m_pCharacter->IsMarkedForDestroy() && Anchor.m_pCharacter->IsAlive())
	{
		Anchor.m_pCharacter->AddVelocity(Force);
		return true;
	}
	return false;
}

void CBuilderRope::OnWinchDestroyed(CBuilderWinch *pWinch)
{
	if(m_AnchorA.m_Type == ERopeAnchorType::WINCH && m_AnchorA.m_pWinch == pWinch)
		m_AnchorA.m_pWinch = nullptr;
	if(m_AnchorB.m_Type == ERopeAnchorType::WINCH && m_AnchorB.m_pWinch == pWinch)
		m_AnchorB.m_pWinch = nullptr;
	Reset();
}

bool CBuilderRope::MoveAnchorToPhysicalBlock(SBuilderRopeAnchor &Anchor, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	if(Anchor.m_Type != ERopeAnchorType::BUILDER_BLOCK || !pPhysicalBlock || pPhysicalBlock->IsMarkedForDestroy())
		return false;

	bool Match = Anchor.m_pBuilderBlock && Group.find(Anchor.m_pBuilderBlock) != Group.end();
	if(!Match)
	{
		for(CBuilderBlock *pBlock : Group)
		{
			if(!pBlock || pBlock->IsMarkedForDestroy())
				continue;
			const vec2 Delta = Anchor.m_Pos - pBlock->GetPos();
			if(absolute(Delta.x) <= 18.0f && absolute(Delta.y) <= 18.0f)
			{
				Match = true;
				break;
			}
		}
	}
	if(!Match)
		return false;

	const vec2 AnchorPos = Anchor.m_Pos;
	Anchor = SBuilderRopeAnchor();
	Anchor.m_Type = ERopeAnchorType::PHYSICAL_BLOCK;
	Anchor.m_Pos = AnchorPos;
	Anchor.m_pBlock = pPhysicalBlock;
	Anchor.m_LocalPos = pPhysicalBlock->WorldToLocalAnchor(AnchorPos);
	Anchor.m_BlockOwner = pPhysicalBlock->GetOwnerId();
	Anchor.m_BlockType = pPhysicalBlock->GetBlockType();
	return true;
}

void CBuilderRope::OnBuilderBlockGroupPhysicalized(const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock)
{
	MoveAnchorToPhysicalBlock(m_AnchorA, Group, pPhysicalBlock);
	MoveAnchorToPhysicalBlock(m_AnchorB, Group, pPhysicalBlock);
}

std::vector<vec2> CBuilderRope::BuildVisualPoints(vec2 PosA, vec2 PosB) const
{
	std::vector<vec2> vPoints;
	const float Len = distance(PosA, PosB);
	if(Len < 1.0f)
		return vPoints;

	const float StretchRatio = m_RestLength > 1.0f ? std::clamp(Len / m_RestLength, 1.0f, 2.5f) : 2.5f;
	const float Spacing = (IsSpring() ? 18.0f : 32.0f) * StretchRatio;
	const int MaxPoints = std::clamp(g_Config.m_SvBuilderRopeMaxVisualPoints, 8, 96);
	const vec2 Delta = PosB - PosA;
	const vec2 Dir = Delta / Len;
	const float Slack = maximum(0.0f, m_RestLength - Len);
	const float Sag = minimum(48.0f, Slack * 0.22f + 4.0f);
	const int PointCount = std::clamp((int)(Len / Spacing) + 2, 2, MaxPoints);

	vPoints.reserve(PointCount);
	for(int i = 0; i < PointCount; i++)
	{
		const float t = PointCount == 1 ? 0.0f : (float)i / (float)(PointCount - 1);
		vec2 Pos = PosA + Dir * (Len * t);
		if(Slack > 0.0f && !IsSpring())
			Pos.y += sinf(t * pi) * Sag;
		if(IsSpring() && i > 0 && i + 1 < PointCount)
			Pos += vec2(-Dir.y, Dir.x) * (sinf(t * pi * (float)(PointCount - 1)) * 7.0f);
		vPoints.push_back(Pos);
	}
	return vPoints;
}

bool CBuilderRope::IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit) const
{
	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB))
		return false;

	if(SegmentsIntersect(From, To, PosA, PosB))
	{
		if(pOutHit)
			*pOutHit = (PosA + PosB) * 0.5f;
		return true;
	}

	vec2 ClosestOnAim;
	const float D1 = DistancePointSegment(PosA, From, To, &ClosestOnAim);
	float BestDist = D1;
	vec2 BestHit = ClosestOnAim;

	const float D2 = DistancePointSegment(PosB, From, To, &ClosestOnAim);
	if(D2 < BestDist)
	{
		BestDist = D2;
		BestHit = ClosestOnAim;
	}

	vec2 ClosestOnRope;
	const float D3 = DistancePointSegment(From, PosA, PosB, &ClosestOnRope);
	if(D3 < BestDist)
	{
		BestDist = D3;
		BestHit = ClosestOnRope;
	}

	const float D4 = DistancePointSegment(To, PosA, PosB, &ClosestOnRope);
	if(D4 < BestDist)
	{
		BestDist = D4;
		BestHit = ClosestOnRope;
	}

	if(BestDist > 18.0f)
		return false;
	if(pOutHit)
		*pOutHit = BestHit;
	return true;
}

void CBuilderRope::Tick()
{
	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB))
	{
		Reset();
		return;
	}
	m_Pos = (PosA + PosB) * 0.5f;
	if(ShouldRunBuilderRateTick(Server()->Tick(), Server()->TickSpeed(), g_Config.m_SvBuilderRopeTps))
		ApplyElasticForces(PosA, PosB);
}

void CBuilderRope::Snap(int SnappingClient)
{
	if(!IsVisibleTo(SnappingClient))
		return;

	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB))
		return;
	if(NetworkClippedLine(SnappingClient, PosA, PosB))
		return;

	std::vector<vec2> vPoints = BuildVisualPoints(PosA, PosB);
	EnsurePointIds((int)vPoints.size());
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	const int LaserType = IsSpring() ? LASERTYPE_SHOTGUN : (pController ? pController->GetRopeLaserType(m_OwnerId) : LASERTYPE_FREEZE);
	const int Color = IsRigidRod() ? 0xFFFFFF : (IsSpring() ? 0xFFD166 : 0);
	const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	for(size_t i = 0; i < vPoints.size(); i++)
	{
		const vec2 From = vPoints[i] + vec2(1.0f, 0.0f);
		GameServer()->SnapLaserObject(
			CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
			m_vPointIds[i],
			vPoints[i],
			From,
			Server()->Tick(),
			-1,
			LaserType,
			0,
			Color);
	}
}
