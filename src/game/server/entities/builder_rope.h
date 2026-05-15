#ifndef GAME_SERVER_ENTITIES_BUILDER_ROPE_H
#define GAME_SERVER_ENTITIES_BUILDER_ROPE_H

#include <game/server/entity.h>

#include <vector>

class CPhysicalBlock;
class CBuilderBlock;
class CBuilderWinch;

enum class ERopeAnchorType
{
	NONE = 0,
	GROUND,
	BUILDER_BLOCK,
	WINCH,
	PHYSICAL_BLOCK,
};

struct SBuilderRopeAnchor
{
	ERopeAnchorType m_Type = ERopeAnchorType::NONE;
	vec2 m_Pos = vec2(0.0f, 0.0f);
	CPhysicalBlock *m_pBlock = nullptr;
	CBuilderBlock *m_pBuilderBlock = nullptr;
	CBuilderWinch *m_pWinch = nullptr;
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
	float m_BaseLength;
	float m_LengthControl;
	std::vector<int> m_vPointIds;

	bool GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos) const;
	bool IsVisibleTo(int SnappingClient);
	void EnsurePointIds(int Count);
	void ApplyElasticForces(vec2 PosA, vec2 PosB);
	void SetLengthFromControl(float Control);
	std::vector<vec2> BuildVisualPoints(vec2 PosA, vec2 PosB) const;

public:
	CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB);
	~CBuilderRope() override;

	void Reset() override { m_MarkedForDestroy = true; }
	void Tick() override;
	void Snap(int SnappingClient) override;
	int GetOwnerId() const override { return m_OwnerId; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
	float GetRestLength() const { return m_LengthControl; }
	float GetActualRestLength() const { return m_RestLength; }
	float GetBaseLength() const { return m_BaseLength; }
	void SetRestLength(float Length);
	void OnWinchDestroyed(CBuilderWinch *pWinch);

	static bool GetAnchorWorldPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_ROPE_H
