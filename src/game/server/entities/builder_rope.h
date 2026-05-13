#ifndef GAME_SERVER_ENTITIES_BUILDER_ROPE_H
#define GAME_SERVER_ENTITIES_BUILDER_ROPE_H

#include <game/server/entity.h>

#include <vector>

class CPhysicalBlock;
class CBuilderBlock;

enum class ERopeAnchorType
{
	NONE = 0,
	GROUND,
	BUILDER_BLOCK,
	PHYSICAL_BLOCK,
};

struct SBuilderRopeAnchor
{
	ERopeAnchorType m_Type = ERopeAnchorType::NONE;
	vec2 m_Pos = vec2(0.0f, 0.0f);
	CPhysicalBlock *m_pBlock = nullptr;
	CBuilderBlock *m_pBuilderBlock = nullptr;
	vec2 m_LocalPos = vec2(0.0f, 0.0f);
	int m_BlockOwner = -1;
	int m_BlockType = -1;

	bool IsValid() const { return m_Type != ERopeAnchorType::NONE; }
};

class CBuilderRope : public CEntity
{
	int m_OwnerId;
	SBuilderRopeAnchor m_AnchorA;
	SBuilderRopeAnchor m_AnchorB;
	float m_RestLength;
	int m_SnapIdBank;
	std::vector<vec2> m_vPathPoints;
	std::vector<int> m_avPointIds[2];

	bool GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos) const;
	bool IsVisibleTo(int SnappingClient);
	void EnsurePointIds(int Count);
	std::vector<vec2> BuildPath(vec2 PosA, vec2 PosB) const;
	float GetPathLength(const std::vector<vec2> &vPath) const;
	void UpdatePathPoints(vec2 PosA, vec2 PosB);
	void ApplyElasticForces(const std::vector<vec2> &vPath);
	std::vector<vec2> BuildVisualPoints(const std::vector<vec2> &vPath) const;

public:
	CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB);
	~CBuilderRope() override;

	void Reset() override { m_MarkedForDestroy = true; }
	void Tick() override;
	void Snap(int SnappingClient) override;
	int GetOwnerId() const override { return m_OwnerId; }

	static bool GetAnchorWorldPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_ROPE_H
