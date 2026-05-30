#ifndef GAME_SERVER_ENTITIES_BUILDER_THRUSTER_H
#define GAME_SERVER_ENTITIES_BUILDER_THRUSTER_H

#include "previewable_entity.h"

#include <vector>

class CPhysicalBlock;

class CBuilderThruster : public CPreviewableEntity
{
	CPhysicalBlock *m_pAttachedBlock;
	vec2 m_LocalPos;
	vec2 m_ThrustDir;
	vec2 m_LocalThrustDir;
	float m_ForceScale;
	int m_SignalStrength;
	int m_LastEffectTick;
	int m_NextEffectDelay;
	std::vector<int> m_LaserIds;

	void EnsureLaserIds(int Count);
	void DrawThruster(int SnappingClient, bool Preview);
	vec2 GetMountDir() const { return -GetThrustDir(); }
	vec2 GetWorldPoint(vec2 LocalOffset) const;
	void SpawnThrustEffect();

public:
	CBuilderThruster(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, vec2 ThrustDir, bool Preview = true);
	~CBuilderThruster() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAttachPos() const;
	vec2 GetThrustDir() const;
	vec2 GetLocalThrustDir() const { return m_LocalThrustDir; }
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	void DetachFromPhysicalBlock(vec2 AttachPos, vec2 ThrustDir);
	CPhysicalBlock *GetAttachedPhysicalBlock() const;
	bool IsAttachedToPhysicalBlock() const { return GetAttachedPhysicalBlock() != nullptr; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
	void ApplyDriveThrust(float SignalScale = 1.0f);
	void SetSignalActive(bool Active) { SetSignalStrength(Active ? 100 : 0); }
	void SetSignalStrength(int Strength);
	int GetSignalStrength() const { return m_SignalStrength; }
	bool IsSignalActive() const { return m_SignalStrength > 0; }
	float GetForceScale() const { return m_ForceScale; }
	void SetForceScale(float Scale);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_THRUSTER_H
