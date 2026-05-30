#ifndef GAME_SERVER_ENTITIES_BUILDER_WHEEL_H
#define GAME_SERVER_ENTITIES_BUILDER_WHEEL_H

#include "previewable_entity.h"

#include <vector>

class CPhysicalBlock;

class CBuilderWheel : public CPreviewableEntity
{
	CPhysicalBlock *m_pAttachedBlock;
	vec2 m_LocalPos;
	float m_SpinAngle;
	int m_LastPhysicsTick;
	std::vector<int> m_LaserIds;

	void EnsureLaserIds(int Count);
	void DrawWheel(int SnappingClient, bool Preview);

public:
	CBuilderWheel(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview = true);
	~CBuilderWheel() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAttachPos() const;
	vec2 GetLocalAnchor() const { return m_LocalPos; }
	float GetWheelRadius() const { return 15.0f; }
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	void DetachFromPhysicalBlock(vec2 AttachPos);
	CPhysicalBlock *GetAttachedPhysicalBlock() const;
	bool IsAttachedToPhysicalBlock() const { return GetAttachedPhysicalBlock() != nullptr; }
	void SetPhysicsState(vec2 Pos, float Angle, int Tick);
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_WHEEL_H
