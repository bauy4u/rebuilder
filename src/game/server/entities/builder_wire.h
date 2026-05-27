#ifndef GAME_SERVER_ENTITIES_BUILDER_WIRE_H
#define GAME_SERVER_ENTITIES_BUILDER_WIRE_H

#include "builder_rope.h"

class CBuilderWire : public CEntity
{
	int m_OwnerId;
	SBuilderRopeAnchor m_AnchorA;
	SBuilderRopeAnchor m_AnchorB;
	int m_LaserId;

	bool GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos);
	bool IsConnectionAlive();
	void RemoveControlConnection();

public:
	CBuilderWire(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB);
	~CBuilderWire() override;

	void Reset() override { m_MarkedForDestroy = true; }
	void Tick() override;
	void Snap(int SnappingClient) override;
	int GetOwnerId() const override { return m_OwnerId; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_WIRE_H
