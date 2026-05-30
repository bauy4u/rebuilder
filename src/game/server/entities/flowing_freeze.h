#ifndef GAME_SERVER_ENTITIES_FLOWING_FREEZE_H
#define GAME_SERVER_ENTITIES_FLOWING_FREEZE_H

#include <game/server/entity.h>

class CFlowingFreeze : public CEntity
{
	int m_OwnerId;
	int m_Level;
	int m_NextFlowTick;
	int m_LaserIds[4];
	vec2 m_FlowDir;

	int EnsureLaserId(int Index);
	void Flow();
	void TryFlowTo(int Dx, int Dy, int Level);
	void FreezeCharacters();

public:
	CFlowingFreeze(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Level, vec2 FlowDir = vec2(0.0f, 1.0f));
	~CFlowingFreeze() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void Reset() override { m_MarkedForDestroy = true; }
	int GetOwnerId() const override { return m_OwnerId; }
	int GetLevel() const { return m_Level; }
	vec2 GetFlowDir() const { return m_FlowDir; }
};

#endif // GAME_SERVER_ENTITIES_FLOWING_FREEZE_H
