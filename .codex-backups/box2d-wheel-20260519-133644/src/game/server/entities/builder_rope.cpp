#include "builder_rope.h"

#include "builder_winch.h"
#include "builder_seat.h"
#include "builder_suspension.h"
#include "builder_thruster.h"
#include "builder_wheel.h"
#include "physical_block.h"

#include <algorithm>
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

static CPhysicalBlock *GetAnchorPhysicalBody(const SBuilderRopeAnchor &Anchor)
{
	if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && Anchor.m_pBlock && !Anchor.m_pBlock->IsMarkedForDestroy())
		return Anchor.m_pBlock;
	if(Anchor.m_Type == ERopeAnchorType::WINCH && Anchor.m_pWinch)
		return Anchor.m_pWinch->GetAttachedPhysicalBlock();
	return nullptr;
}

CBuilderRope::CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, vec2(0.0f, 0.0f), 0),
	m_OwnerId(OwnerId),
	m_AnchorA(AnchorA),
	m_AnchorB(AnchorB),
	m_OriginalLength(32.0f),
	m_RestLength(32.0f)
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
	if(Anchor.m_Type == ERopeAnchorType::WHEEL)
	{
		if(!Anchor.m_pWheel || Anchor.m_pWheel->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pWheel->GetAttachPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::SUSPENSION)
	{
		if(!Anchor.m_pSuspension || Anchor.m_pSuspension->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pSuspension->GetAttachPos();
		return true;
	}
	if(Anchor.m_Type == ERopeAnchorType::PHYSICAL_BLOCK)
	{
		if(!Anchor.m_pBlock || Anchor.m_pBlock->IsMarkedForDestroy())
			return false;
		*pOutPos = Anchor.m_pBlock->LocalAnchorToWorld(Anchor.m_LocalPos);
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
	if(m_AnchorA.m_Type == ERopeAnchorType::WHEEL && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::WHEEL && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorA.m_Type == ERopeAnchorType::SUSPENSION && !pController->IsBlockVisibleTo(m_AnchorA.m_BlockOwner, SnappingClient))
		return false;
	if(m_AnchorB.m_Type == ERopeAnchorType::SUSPENSION && !pController->IsBlockVisibleTo(m_AnchorB.m_BlockOwner, SnappingClient))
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
	if(Stretch <= 0.0f)
		return;
	const vec2 Dir = Delta / Len;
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

	ApplyAnchorForce(m_AnchorA, Dir * Pull);
	ApplyAnchorForce(m_AnchorB, -Dir * Pull);
}

void CBuilderRope::SetRestLength(float Length)
{
	const float MaxLength = maximum(m_OriginalLength * 2.0f, 32.0f);
	m_RestLength = std::clamp(Length, 4.0f, MaxLength);
}

void CBuilderRope::SetRestScale(float Scale)
{
	SetRestLength(m_OriginalLength * std::clamp(Scale, 0.02f, 2.0f));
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

std::vector<vec2> CBuilderRope::BuildVisualPoints(vec2 PosA, vec2 PosB) const
{
	std::vector<vec2> vPoints;
	const float Len = distance(PosA, PosB);
	if(Len < 1.0f)
		return vPoints;

	const float StretchRatio = m_RestLength > 1.0f ? std::clamp(Len / m_RestLength, 1.0f, 2.5f) : 2.5f;
	const float Spacing = 32.0f * StretchRatio;
	const int MaxPoints = 48;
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
		if(Slack > 0.0f)
			Pos.y += sinf(t * pi) * Sag;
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
	const int LaserType = pController ? pController->GetRopeLaserType(m_OwnerId) : LASERTYPE_FREEZE;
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
			0);
	}
}
