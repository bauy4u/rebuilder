#ifndef GAME_SERVER_ENTITIES_BUILDER_SEAT_H
#define GAME_SERVER_ENTITIES_BUILDER_SEAT_H

#include "previewable_entity.h"

class CPhysicalBlock;

class CBuilderSeat : public CPreviewableEntity
{
	CPhysicalBlock *m_pAttachedBlock;
	vec2 m_LocalPos;
	int m_DriverId;

	bool FindMountDirection(vec2 *pOutDir);
	void DrawSeat(int SnappingClient, bool Preview);

public:
	CBuilderSeat(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, bool Preview = true);
	~CBuilderSeat() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAttachPos() const;
	vec2 GetSeatPos() const { return GetAttachPos(); }
	vec2 GetLocalAnchor() const { return m_LocalPos; }
	float GetSeatAngle() const;
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	void DetachFromPhysicalBlock(vec2 AttachPos);
	CPhysicalBlock *GetAttachedPhysicalBlock() const;
	bool IsAttachedToPhysicalBlock() const { return GetAttachedPhysicalBlock() != nullptr; }

	bool IsOccupied() const { return m_DriverId >= 0; }
	int GetDriverId() const { return m_DriverId; }
	void SetDriverId(int ClientId) { m_DriverId = ClientId; }
	void ClearDriverId() { m_DriverId = -1; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_SEAT_H
