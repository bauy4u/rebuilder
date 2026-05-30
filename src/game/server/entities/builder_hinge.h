#ifndef GAME_SERVER_ENTITIES_BUILDER_HINGE_H
#define GAME_SERVER_ENTITIES_BUILDER_HINGE_H

#include "previewable_entity.h"

#include <set>
#include <vector>

class CBuilderBlock;
class CPhysicalBlock;

class CBuilderHinge : public CPreviewableEntity
{
	CPhysicalBlock *m_pBlockA;
	CPhysicalBlock *m_pBlockB;
	CBuilderBlock *m_pBaseBlock;
	CBuilderBlock *m_pOverlayBlock;
	vec2 m_LocalAnchorA;
	vec2 m_LocalAnchorB;
	bool m_Controlled;
	int m_SignalStrength;
	std::vector<int> m_LaserIds;

	void EnsureLaserIds(int Count);
	void DrawHinge(int SnappingClient, bool Preview);
	bool GroupTouchesHinge(const std::set<CBuilderBlock *> &Group) const;

public:
	CBuilderHinge(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview = true, bool Controlled = false);
	~CBuilderHinge() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAnchorPos() const;
	vec2 GetLocalAnchorA() const { return m_LocalAnchorA; }
	vec2 GetLocalAnchorB() const { return m_LocalAnchorB; }
	CBuilderBlock *GetBaseBlock() const;
	CBuilderBlock *GetOverlayBlock() const;
	void SetBaseBlock(CBuilderBlock *pBlock) { m_pBaseBlock = pBlock; }
	void SetOverlayBlock(CBuilderBlock *pBlock) { m_pOverlayBlock = pBlock; }
	bool TryAttachToPhysicalBlock(CPhysicalBlock *pBlock, const std::set<CBuilderBlock *> &Group);
	bool DetachFromPhysicalBlock(CPhysicalBlock *pBlock, CBuilderBlock *pRestoredBlock);
	CPhysicalBlock *GetBlockA() const;
	CPhysicalBlock *GetBlockB() const;
	bool HasStaticAnchor() const { return (GetBlockA() != nullptr) != (GetBlockB() != nullptr); }
	bool IsReadyForJoint() const { return GetBlockA() || GetBlockB(); }
	bool IsAttachedToPhysicalBlock(CPhysicalBlock *pBlock) const { return pBlock && (GetBlockA() == pBlock || GetBlockB() == pBlock); }
	bool IsControlled() const { return m_Controlled; }
	void SetSignalStrength(int Strength);
	int GetSignalStrength() const { return m_SignalStrength; }
	float GetTargetAngle() const;
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_HINGE_H
