#ifndef GAME_SERVER_ENTITIES_BUILDER_WINCH_H
#define GAME_SERVER_ENTITIES_BUILDER_WINCH_H

#include <game/server/entity.h>

#include <vector>

class CBuilderRope;
class CPhysicalBlock;

class CBuilderWinch : public CEntity
{
	int m_OwnerId;
	CPhysicalBlock *m_pAttachedBlock;
	CBuilderRope *m_pRope;
	vec2 m_LocalPos;
	std::vector<int> m_LaserIds;

	void EnsureLaserIds(int Count);
	vec2 FindMountDirection();

public:
	CBuilderWinch(CGameWorld *pGameWorld, vec2 Pos, int OwnerId);
	~CBuilderWinch() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }

	vec2 GetAttachPos() const;
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	bool IsAttachedToPhysicalBlock() const { return m_pAttachedBlock != nullptr; }
	bool CanBindRope() const;
	void BindRope(CBuilderRope *pRope);
	void UnbindRope(CBuilderRope *pRope);
	CBuilderRope *GetRope() const;
	bool HasUsableRope() const;
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_WINCH_H
