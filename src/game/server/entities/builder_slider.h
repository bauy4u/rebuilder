#ifndef GAME_SERVER_ENTITIES_BUILDER_SLIDER_H
#define GAME_SERVER_ENTITIES_BUILDER_SLIDER_H

#include "previewable_entity.h"

#include <vector>

class CPhysicalBlock;

class CBuilderSlider : public CPreviewableEntity
{
	CPhysicalBlock *m_pAttachedBlock;
	vec2 m_LocalPos;
	vec2 m_Axis;
	std::vector<int> m_LaserIds;

	void EnsureLaserIds(int Count);
	void DrawSlider(int SnappingClient, bool Preview);

public:
	CBuilderSlider(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview = true, vec2 Axis = vec2(1.0f, 0.0f));
	~CBuilderSlider() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAttachPos() const;
	vec2 GetLocalAnchor() const { return m_LocalPos; }
	vec2 GetAxis() const { return m_Axis; }
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	void DetachFromPhysicalBlock(vec2 AttachPos);
	CPhysicalBlock *GetAttachedPhysicalBlock() const;
	bool IsAttachedToPhysicalBlock() const { return GetAttachedPhysicalBlock() != nullptr; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_SLIDER_H
