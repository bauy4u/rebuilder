#ifndef GAME_SERVER_ENTITIES_PHYSICAL_BLOCK_H
#define GAME_SERVER_ENTITIES_PHYSICAL_BLOCK_H

#include <game/server/entity.h>

#include <utility>
#include <vector>

class CPhysicalBlock : public CEntity
{
	vec2 m_Vel;
	vec2 m_Size;
	vec2 m_CollisionSize;
	vec2 m_PrevPos;
	float m_Angle;
	float m_PrevAngle;
	float m_AngularVel;
	int m_OwnerId;
	int m_BlockType;
	bool m_Grounded;
	bool m_BlockedLeft;
	bool m_BlockedRight;
	bool m_BlockedUp;
	std::vector<vec2> m_vLocalCells;
	std::vector<std::pair<vec2, vec2>> m_vLocalOutlineEdges;
	std::vector<int> m_LaserIds;
	vec2 m_aLastCharacterPos[MAX_CLIENTS];
	bool m_aHasLastCharacterPos[MAX_CLIENTS];
	vec2 m_aHookLocalPos[MAX_CLIENTS];
	bool m_aHookedByCharacter[MAX_CLIENTS];
	int m_LastThrusterImpulseTick;
	int m_ThrusterImpulsesThisTick;
	int m_MoveOwnerId;

	void InitializeShape(const std::vector<vec2> &vLocalCells);
	bool HasLocalCellAt(vec2 LocalCell) const;
	void BuildLocalOutlineEdges();
	void EnsureLaserIds(int Count);
	bool SolidOrStaticAt(vec2 Pos);
	vec2 RotateLocal(vec2 Local) const;
	vec2 RotateLocal(vec2 Local, float Angle) const;
	void GetCorners(vec2 Pos, float Angle, vec2 Size, vec2 *pCorners) const;
	void GetCorners(vec2 *pCorners) const;
	bool MapBlockedAt(vec2 Pos, float Angle);
	void MoveBody(bool *pGrounded);
	void ApplySupportTorque();
	void UpdateMapContacts();
	bool FindCharacterSupport(class CCharacter *pChar, vec2 *pContactPoint, vec2 *pSupportNormal);
	bool IsPointInsideBodyBoundsAt(vec2 Pos, vec2 BodyPos, float BodyAngle) const;
	bool IsPointInsideBodyBounds(vec2 Pos) const;
	vec2 ApplyBodyDeltaToPoint(vec2 PrevPoint, vec2 CurrentPoint) const;
	vec2 ClampPointInsideBodyBounds(vec2 Pos) const;
	bool IntersectBodyOutline(vec2 From, vec2 To, vec2 *pOutBefore) const;
	bool IntersectHookSegment(vec2 From, vec2 To, vec2 *pOutHit) const;
	bool CollidesWithMapOrBuilderAt(vec2 Pos, float Angle, int ClientId);
	bool CollidesWithPhysicalBlocksAt(vec2 Pos, float Angle);
	bool ResolveCharacterOutlineContacts(vec2 PrevCharPos, vec2 *pCharPos, vec2 *pCharVel);
	bool IsHookable() const;
	float GetPhysicsDensity() const;
	float GetHookMassScale() const;
	void ClearHookAttachment(int ClientId);
	void ClearAllHookAttachments(bool ReleaseCharacters);
	void ResolvePhysicalBlockHooks();
	bool TestSingleObb(vec2 SelfPos, vec2 SelfSize, float SelfAngle, vec2 OtherPos, vec2 OtherSize, float OtherAngle, vec2 *pNormal, float *pDepth) const;
	bool TestObb(vec2 OtherPos, vec2 OtherSize, float OtherAngle, vec2 *pNormal, float *pDepth, vec2 *pSelfHitPos = nullptr, vec2 *pOtherHitPos = nullptr) const;
	void ApplyImpulse(vec2 Impulse, vec2 ContactPoint);
	void ApplySpeedup(vec2 Direction, float Force, int MaxSpeed, int Type);
	void ApplyMapSpeedups();
	void ApplyBuilderSpeedups();
	void ApplyFlowingFreezeForces();
	void StabilizeRotation(float Strength);
	vec2 VelocityAt(vec2 Point) const;
	bool ResolveObb(vec2 OtherPos, vec2 OtherSize, float OtherAngle, vec2 OtherVel, float OtherAngularVel, CPhysicalBlock *pOtherBlock);
	void ResolveStaticBuilderCollisions();
	void ResolvePhysicalBlockCollisions();
	void ResolveCharacterCollisions();
	void DrawBlock(int SnappingClient);

public:
	CPhysicalBlock(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType);
	CPhysicalBlock(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType, const std::vector<vec2> &vLocalCells);
	~CPhysicalBlock() override;

	void Tick() override;
	void TickDeferred() override;
	void Snap(int SnappingClient) override;
	void Reset() override;
	int GetOwnerId() const override { return m_OwnerId; }

	vec2 GetVelocity() const { return m_Vel; }
	void SetVelocity(vec2 Vel) { m_Vel = Vel; }
	vec2 GetSize() const { return m_Size; }
	float GetAngle() const { return m_Angle; }
	float GetAngularVelocity() const { return m_AngularVel; }
	int GetBlockType() const { return m_BlockType; }
	const std::vector<vec2> &GetLocalCells() const { return m_vLocalCells; }
	bool IsBeingMoved() const { return m_MoveOwnerId >= 0; }
	int GetMoveOwnerId() const { return m_MoveOwnerId; }
	bool ContainsPoint(vec2 Pos) const;
	bool CanMoveTo(vec2 Pos, float Angle, int ClientId);
	void BeginBuilderMove(int ClientId);
	void UpdateBuilderMove(vec2 Pos, float Angle);
	void EndBuilderMove(bool KeepPose);
	bool BlocksFlowAtGrid(int gx, int gy) const;
	bool IntersectRopeSegment(vec2 From, vec2 To, vec2 *pOutHit) const;
	vec2 WorldToLocalAnchor(vec2 Pos) const;
	vec2 LocalAnchorToWorld(vec2 Local) const;
	void ApplyRopeForce(vec2 LocalAnchor, vec2 Force);
	void ApplyThrusterForce(vec2 LocalAnchor, vec2 Direction, float ForceScale);
};

#endif // GAME_SERVER_ENTITIES_PHYSICAL_BLOCK_H
