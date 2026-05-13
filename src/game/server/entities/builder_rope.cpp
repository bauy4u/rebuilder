#include "builder_rope.h"

#include "physical_block.h"

#include <algorithm>
#include <cmath>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

CBuilderRope::CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, vec2(0.0f, 0.0f), 0),
	m_OwnerId(OwnerId),
	m_AnchorA(AnchorA),
	m_AnchorB(AnchorB),
	m_RestLength(32.0f),
	m_SnapIdBank(0)
{
	vec2 PosA;
	vec2 PosB;
	if(GetAnchorPos(m_AnchorA, &PosA) && GetAnchorPos(m_AnchorB, &PosB))
	{
		m_Pos = (PosA + PosB) * 0.5f;
		m_RestLength = maximum(distance(PosA, PosB), 32.0f);
	}
	GameWorld()->InsertEntity(this);
}

CBuilderRope::~CBuilderRope()
{
	for(auto &vPointIds : m_avPointIds)
	{
		for(int Id : vPointIds)
			Server()->SnapFreeId(Id);
	}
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
	return true;
}

void CBuilderRope::EnsurePointIds(int Count)
{
	for(auto &vPointIds : m_avPointIds)
	{
		while((int)vPointIds.size() < Count)
			vPointIds.push_back(Server()->SnapNewId());
		while((int)vPointIds.size() > Count)
		{
			Server()->SnapFreeId(vPointIds.back());
			vPointIds.pop_back();
		}
	}
}

std::vector<vec2> CBuilderRope::BuildPath(vec2 PosA, vec2 PosB) const
{
	std::vector<vec2> vPath;
	vPath.reserve(m_vPathPoints.size() + 2);
	vPath.push_back(PosA);
	for(vec2 Point : m_vPathPoints)
		vPath.push_back(Point);
	vPath.push_back(PosB);
	return vPath;
}

float CBuilderRope::GetPathLength(const std::vector<vec2> &vPath) const
{
	float Len = 0.0f;
	for(size_t i = 1; i < vPath.size(); i++)
		Len += distance(vPath[i - 1], vPath[i]);
	return Len;
}

void CBuilderRope::UpdatePathPoints(vec2 PosA, vec2 PosB)
{
	CGameControllerBuilder *pController = dynamic_cast<CGameControllerBuilder *>(GameServer()->m_pController);
	if(!pController)
		return;

	bool Changed = true;
	for(int Pass = 0; Pass < 4 && Changed; Pass++)
	{
		Changed = false;
		for(size_t i = 0; i < m_vPathPoints.size(); i++)
		{
			const vec2 Prev = i == 0 ? PosA : m_vPathPoints[i - 1];
			const vec2 Next = i + 1 == m_vPathPoints.size() ? PosB : m_vPathPoints[i + 1];
			if(pController->IsRopeSegmentStaticClear(m_OwnerId, Prev, Next, &m_AnchorA, &m_AnchorB))
			{
				m_vPathPoints.erase(m_vPathPoints.begin() + i);
				Changed = true;
				break;
			}
		}
	}

	for(int Additions = 0; Additions < 3; Additions++)
	{
		std::vector<vec2> vPath = BuildPath(PosA, PosB);
		bool Added = false;
		for(size_t i = 1; i < vPath.size(); i++)
		{
			vec2 Hit;
			vec2 WrapPoint;
			float Fraction = 0.0f;
			if(!pController->FindRopeStaticCollision(m_OwnerId, vPath[i - 1], vPath[i], &m_AnchorA, &m_AnchorB, &Hit, &WrapPoint, &Fraction))
				continue;
			if(m_vPathPoints.size() >= 12)
			{
				Reset();
				return;
			}
			if(distance(Hit, WrapPoint) < 1.0f)
				continue;

			const size_t InsertIndex = i - 1;
			if((InsertIndex > 0 && distance(m_vPathPoints[InsertIndex - 1], WrapPoint) < 4.0f) ||
				(InsertIndex < m_vPathPoints.size() && distance(m_vPathPoints[InsertIndex], WrapPoint) < 4.0f))
			{
				Added = true;
				return;
			}
			m_vPathPoints.insert(m_vPathPoints.begin() + InsertIndex, WrapPoint);
			Added = true;
			break;
		}
		if(!Added)
			break;
	}
}

void CBuilderRope::ApplyElasticForces(const std::vector<vec2> &vPath)
{
	if(vPath.size() < 2)
		return;

	const float Len = GetPathLength(vPath);
	const float Stretch = Len - m_RestLength;
	if(Stretch <= 0.0f)
		return;
	const float Pull = std::clamp(Stretch * 0.012f, 0.0f, 3.2f);
	const float BreakStretch = m_vPathPoints.empty() ? maximum(320.0f, m_RestLength * 0.85f) : maximum(640.0f, m_RestLength * 1.75f);
	if(Stretch > BreakStretch)
	{
		m_MarkedForDestroy = true;
		return;
	}

	const vec2 DeltaA = vPath[1] - vPath[0];
	const vec2 DeltaB = vPath[vPath.size() - 2] - vPath[vPath.size() - 1];
	if(length(DeltaA) < 0.01f || length(DeltaB) < 0.01f)
		return;
	const vec2 DirA = normalize(DeltaA);
	const vec2 DirB = normalize(DeltaB);
	if(m_AnchorA.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && m_AnchorA.m_pBlock && !m_AnchorA.m_pBlock->IsMarkedForDestroy())
		m_AnchorA.m_pBlock->ApplyRopeForce(m_AnchorA.m_LocalPos, DirA * Pull);
	if(m_AnchorB.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && m_AnchorB.m_pBlock && !m_AnchorB.m_pBlock->IsMarkedForDestroy())
		m_AnchorB.m_pBlock->ApplyRopeForce(m_AnchorB.m_LocalPos, DirB * Pull);
}

std::vector<vec2> CBuilderRope::BuildVisualPoints(const std::vector<vec2> &vPath) const
{
	std::vector<vec2> vPoints;
	const float Len = GetPathLength(vPath);
	if(Len < 1.0f)
		return vPoints;

	const float Stretch = maximum(0.0f, Len - m_RestLength);
	const float Spacing = std::clamp(32.0f + Stretch * 0.12f, 32.0f, 56.0f);
	const int MaxPoints = m_vPathPoints.empty() ? 48 : 72;
	const float Slack = m_vPathPoints.empty() ? maximum(0.0f, m_RestLength - Len) : 0.0f;
	const float Sag = minimum(48.0f, Slack * 0.22f + 4.0f);

	vPoints.reserve(std::min(MaxPoints + 1, 80));
	float DistanceToNextPoint = 0.0f;
	float TotalTravel = 0.0f;
	for(size_t Segment = 1; Segment < vPath.size(); Segment++)
	{
		const vec2 From = vPath[Segment - 1];
		const vec2 To = vPath[Segment];
		const vec2 Delta = To - From;
		const float SegmentLen = length(Delta);
		if(SegmentLen < 0.01f)
			continue;
		const vec2 Dir = Delta / SegmentLen;
		float d = DistanceToNextPoint;
		for(; d <= SegmentLen && (int)vPoints.size() < MaxPoints; d += Spacing)
		{
			vec2 Pos = From + Dir * d;
			if(Slack > 0.0f)
			{
				const float t = (TotalTravel + d) / Len;
				Pos.y += sinf(t * pi) * Sag;
			}
			vPoints.push_back(Pos);
		}
		DistanceToNextPoint = d - SegmentLen;
		TotalTravel += SegmentLen;
	}
	return vPoints;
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
	UpdatePathPoints(PosA, PosB);
	if(m_MarkedForDestroy)
		return;
	std::vector<vec2> vPath = BuildPath(PosA, PosB);
	ApplyElasticForces(vPath);
}

void CBuilderRope::Snap(int SnappingClient)
{
	if(!IsVisibleTo(SnappingClient))
		return;

	vec2 PosA;
	vec2 PosB;
	if(!GetAnchorPos(m_AnchorA, &PosA) || !GetAnchorPos(m_AnchorB, &PosB))
		return;

	std::vector<vec2> vPath = BuildPath(PosA, PosB);
	std::vector<vec2> vPoints = BuildVisualPoints(vPath);
	EnsurePointIds((int)vPoints.size());
	m_SnapIdBank ^= 1;
	std::vector<int> &vPointIds = m_avPointIds[m_SnapIdBank];
	for(size_t i = 0; i < vPoints.size(); i++)
	{
		CNetObj_Projectile *pProj = Server()->SnapNewItem<CNetObj_Projectile>(vPointIds[i]);
		if(!pProj)
			continue;
		pProj->m_X = (int)vPoints[i].x;
		pProj->m_Y = (int)vPoints[i].y;
		pProj->m_VelX = 0;
		pProj->m_VelY = 0;
		pProj->m_StartTick = Server()->Tick();
		pProj->m_Type = WEAPON_HAMMER;
	}
}
