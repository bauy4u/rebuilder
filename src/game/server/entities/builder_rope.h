#ifndef GAME_SERVER_ENTITIES_BUILDER_ROPE_H
#define GAME_SERVER_ENTITIES_BUILDER_ROPE_H

#include <game/server/entity.h>

#include <set>
#include <vector>

class CPhysicalBlock;
class CBuilderBlock;
class CBuilderWinch;
class CBuilderSeat;
class CBuilderThruster;
class CBuilderSignal;
class CBuilderHinge;
class CCharacter;

enum class ERopeAnchorType
{
	NONE = 0,
	GROUND,
	BUILDER_BLOCK,
	WINCH,
	DRIVING_SEAT,
	THRUSTER,
	SIGNAL,
	HINGE,
	PHYSICAL_BLOCK,
	PLAYER,
};

struct SBuilderRopeAnchor
{
	ERopeAnchorType m_Type = ERopeAnchorType::NONE;
	vec2 m_Pos = vec2(0.0f, 0.0f);
	CPhysicalBlock *m_pBlock = nullptr;
	CBuilderBlock *m_pBuilderBlock = nullptr;
	CBuilderWinch *m_pWinch = nullptr;
	CBuilderSeat *m_pSeat = nullptr;
	CBuilderThruster *m_pThruster = nullptr;
	CBuilderSignal *m_pSignal = nullptr;
	CBuilderHinge *m_pHinge = nullptr;
	CCharacter *m_pCharacter = nullptr;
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
	float m_OriginalLength;
	float m_RestLength;
	float m_SpringStiffness;
	int m_Mode;
	std::vector<int> m_vPointIds;

	bool GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos) const;
	bool IsVisibleTo(int SnappingClient);
	void EnsurePointIds(int Count);
	void ApplyElasticForces(vec2 PosA, vec2 PosB);
	bool ApplyAnchorForce(const SBuilderRopeAnchor &Anchor, vec2 Force);
	std::vector<vec2> BuildVisualPoints(vec2 PosA, vec2 PosB) const;

public:
	CBuilderRope(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB, int Mode = 0);
	~CBuilderRope() override;

	void Reset() override { m_MarkedForDestroy = true; }
	void Tick() override;
	void Snap(int SnappingClient) override;
	int GetOwnerId() const override { return m_OwnerId; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
	float GetRestLength() const { return m_RestLength; }
	float GetOriginalLength() const { return m_OriginalLength; }
	float GetRestScale() const { return m_OriginalLength > 0.0f ? m_RestLength / m_OriginalLength : 1.0f; }
	int GetMode() const { return m_Mode; }
	bool IsSpring() const { return m_Mode == 2; }
	float GetSpringStiffness() const { return m_SpringStiffness; }
	bool IsRigidRod() const { return IsSpring() && m_SpringStiffness >= 0.995f; }
	const SBuilderRopeAnchor &GetAnchorA() const { return m_AnchorA; }
	const SBuilderRopeAnchor &GetAnchorB() const { return m_AnchorB; }
	void SetRestLength(float Length);
	void SetRestScale(float Scale);
	void SetSpringStiffness(float Stiffness);
	void OnWinchDestroyed(CBuilderWinch *pWinch);
	void OnBuilderBlockGroupPhysicalized(const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock);

	static bool GetAnchorWorldPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos);
	static bool MoveAnchorToPhysicalBlock(SBuilderRopeAnchor &Anchor, const std::set<CBuilderBlock *> &Group, CPhysicalBlock *pPhysicalBlock);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_ROPE_H
