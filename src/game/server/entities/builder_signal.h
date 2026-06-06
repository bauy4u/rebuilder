#ifndef GAME_SERVER_ENTITIES_BUILDER_SIGNAL_H
#define GAME_SERVER_ENTITIES_BUILDER_SIGNAL_H

#include "previewable_entity.h"

#include <vector>

struct CSnapContext;
class CPhysicalBlock;

class CBuilderSignal : public CPreviewableEntity
{
	CPhysicalBlock *m_pAttachedBlock;
	vec2 m_LocalPos;
	int m_Tool;
	int m_InputStrength;
	int m_OutputStrength;
	int m_StoredStrength;
	int m_LastInputStrength;
	int m_LastStateCommitTick;
	bool m_Toggled;
	int m_PulseUntilTick;
	std::vector<int> m_vLaserIds;

	void EnsureLaserIds(int Count);
	void DrawSignal(int SnappingClient, bool Preview);
	void DrawSevenSegmentDigit(const CSnapContext &Ctx, int &IdIndex, vec2 Origin, int Digit, int Color, float Angle);
	void DrawStrengthDisplay(const CSnapContext &Ctx, int StartId, int Color, float Angle);
	CPhysicalBlock *FindSensorPhysicalBlock(float Radius);
	int CalculateDistanceSensorStrength();
	int CalculateVelocitySensorStrength();
	int CalculateAngleSensorStrength();
	int GetAdjacentThreshold();
	bool HasAdjacentFullStrengthSource();

public:
	CBuilderSignal(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool, bool Preview = true);
	~CBuilderSignal() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	void OnPlaced() override;
	bool CanPlaceAt(vec2 Pos) override;
	void OnPreviewUpdate(vec2 MousePos) override;

	vec2 GetAttachPos() const;
	vec2 GetLocalAnchor() const { return m_LocalPos; }
	float GetSignalAngle() const;
	void AttachToPhysicalBlock(CPhysicalBlock *pBlock);
	void DetachFromPhysicalBlock(vec2 AttachPos);
	CPhysicalBlock *GetAttachedPhysicalBlock() const;
	bool IsAttachedToPhysicalBlock() const { return GetAttachedPhysicalBlock() != nullptr; }
	int GetSignalTool() const { return m_Tool; }
	bool CanSignalInput() const;
	bool CanSignalOutput() const;
	bool IsSignalSource() const;
	void ResetSignalInput() { m_InputStrength = 0; }
	void SetSignalInput(bool Input) { SetSignalInput(Input ? 100 : 0); }
	void SetSignalInput(int Strength);
	void RefreshSignalOutput();
	void CommitSignalState();
	bool GetSignalOutput() const { return m_OutputStrength > 0; }
	int GetSignalOutputStrength() const { return m_OutputStrength; }
	bool IntersectSegment(vec2 From, vec2 To, vec2 *pOutHit = nullptr) const;
	bool Trigger(int ClientId);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_SIGNAL_H
