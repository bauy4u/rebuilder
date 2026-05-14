#include "builder_rope.h"

#include "physical_block.h"

#include <algorithm>
#include <game/generated/protocol.h>
#include <game/server/gamecontext.h>
#include <game/server/gamemodes/builder.h>

CBuilderRope::CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, vec2(0.0f, 0.0f), 0),
	m_OwnerId(OwnerId),
	m_AnchorA(AnchorA),
	m_AnchorB(AnchorB),
	m_RestLength(32.0f)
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
	if(Stretch > maximum(320.0f, m_RestLength * 0.85f))
	{
		m_MarkedForDestroy = true;
		return;
	}

	if(m_AnchorA.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && m_AnchorA.m_pBlock && !m_AnchorA.m_pBlock->IsMarkedForDestroy())
		m_AnchorA.m_pBlock->ApplyRopeForce(m_AnchorA.m_LocalPos, Dir * Pull);
	if(m_AnchorB.m_Type == ERopeAnchorType::PHYSICAL_BLOCK && m_AnchorB.m_pBlock && !m_AnchorB.m_pBlock->IsMarkedForDestroy())
		m_AnchorB.m_pBlock->ApplyRopeForce(m_AnchorB.m_LocalPos, -Dir * Pull);
}

std::vector<vec2> CBuilderRope::BuildVisualPoints(vec2 PosA, vec2 PosB) const
{
	std::vector<vec2> vPoints;
	const float Len = distance(PosA, PosB);
	if(Len < 1.0f)
		return vPoints;

	const float Stretch = maximum(0.0f, Len - m_RestLength);
	const float Spacing = std::clamp(32.0f + Stretch * 0.12f, 32.0f, 56.0f);
	const int PointCount = std::clamp((int)(Len / Spacing), 1, 48);
	const vec2 Delta = PosB - PosA;
	const float Slack = maximum(0.0f, m_RestLength - Len);
	const float Sag = minimum(48.0f, Slack * 0.22f + 4.0f);

	vPoints.reserve(PointCount + 1);
	for(int i = 0; i <= PointCount; i++)
	{
		const float t = (float)i / (float)PointCount;
		vec2 Pos = PosA + Delta * t;
		if(Slack > 0.0f)
			Pos.y += sinf(t * pi) * Sag;
		vPoints.push_back(Pos);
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
	static const int s_aLaserTypes[] = {
		LASERTYPE_RIFLE,
		LASERTYPE_SHOTGUN,
		LASERTYPE_DOOR,
		LASERTYPE_FREEZE,
		LASERTYPE_DRAGGER,
		LASERTYPE_GUN,
		LASERTYPE_PLASMA,
	};
	const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	for(size_t i = 0; i < vPoints.size(); i++)
	{
		const int LaserType = s_aLaserTypes[i % std::size(s_aLaserTypes)];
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
