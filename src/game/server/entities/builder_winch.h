#ifndef GAME_SERVER_ENTITIES_BUILDER_WINCH_H
#define GAME_SERVER_ENTITIES_BUILDER_WINCH_H

#include "previewable_entity.h"

#include <vector>

class CBuilderRope;
class CPhysicalBlock;

class CBuilderWinch : public CPreviewableEntity
{
	CPhysicalBlock *m_pAttachedBlock;
	CBuilderRope *m_pRope;
	vec2 m_LocalPos;
	int m_SignalStrength;
	std::vector<int> m_LaserIds;

	void EnsureLaserIds(int Count);
	bool FindMountDirection(vec2 *pOutDir);
	void DrawWinch(int SnappingClient, bool Preview);

public:
	CBuilderWinch(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview = true);
	~CBuilderWinch() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAttachPos() const;
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	void DetachFromPhysicalBlock(vec2 AttachPos);
	CPhysicalBlock *GetAttachedPhysicalBlock() const;
	bool IsAttachedToPhysicalBlock() const { return GetAttachedPhysicalBlock() != nullptr; }
	bool ApplyRopeForce(vec2 Force);
	bool CanBindRope() const;
	void BindRope(CBuilderRope *pRope);
	void UnbindRope(CBuilderRope *pRope);
	CBuilderRope *GetRope() const;
	bool HasUsableRope() const;
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
	void SetSignalStrength(int Strength);
	int GetSignalStrength() const { return m_SignalStrength; }
	void ApplySignalControl();
};

#endif // GAME_SERVER_ENTITIES_BUILDER_WINCH_H
