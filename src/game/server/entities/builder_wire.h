#ifndef GAME_SERVER_ENTITIES_BUILDER_WIRE_H
#define GAME_SERVER_ENTITIES_BUILDER_WIRE_H

#include "builder_rope.h"

class CBuilderThruster;
class CBuilderWinch;
class CBuilderSignal;

enum EBuilderWireType
{
	BUILDERWIRE_CONTROL = 0,
	BUILDERWIRE_SUITE_GROUP = 1,
	BUILDERWIRE_SIGNAL = 2,
};

class CBuilderWire : public CEntity
{
	int m_OwnerId;
	SBuilderRopeAnchor m_AnchorA;
	SBuilderRopeAnchor m_AnchorB;
	int m_WireType;
	int m_LaserId;
	int m_SignalStrength;
	std::vector<int> m_vSignalIds;

	bool GetAnchorPos(const SBuilderRopeAnchor &Anchor, vec2 *pOutPos);
	bool IsConnectionAlive();
	void RemoveControlConnection();

public:
	CBuilderWire(CGameWorld *pGameWorld, int OwnerId, const SBuilderRopeAnchor &AnchorA, const SBuilderRopeAnchor &AnchorB, int WireType = BUILDERWIRE_CONTROL);
	~CBuilderWire() override;

	void Reset() override { m_MarkedForDestroy = true; }
	void Tick() override;
	void Snap(int SnappingClient) override;
	int GetOwnerId() const override { return m_OwnerId; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr);
	bool IsControlWire() const { return m_WireType == BUILDERWIRE_CONTROL; }
	bool IsSuiteGroupWire() const { return m_WireType == BUILDERWIRE_SUITE_GROUP; }
	bool IsSignalWire() const { return m_WireType == BUILDERWIRE_SIGNAL; }
	const SBuilderRopeAnchor &GetAnchorA() const { return m_AnchorA; }
	const SBuilderRopeAnchor &GetAnchorB() const { return m_AnchorB; }
	void SetSignalActive(bool Active) { SetSignalStrength(Active ? 100 : 0); }
	void SetSignalStrength(int Strength);
	int GetSignalStrength() const { return m_SignalStrength; }
	bool IsSignalActive() const { return m_SignalStrength > 0; }
	bool ConnectsWinches(CBuilderWinch *pA, CBuilderWinch *pB) const;
	bool ConnectsThrusters(CBuilderThruster *pA, CBuilderThruster *pB) const;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_WIRE_H
