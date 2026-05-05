/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#ifndef GAME_SERVER_ENTITIES_DOOR_H
#define GAME_SERVER_ENTITIES_DOOR_H

#include <game/server/entity.h>

class CGameWorld;

class CDoor : public CEntity
{
	vec2 m_To;
	void ResetCollision();

	

public:
	CDoor(CGameWorld *pGameWorld, vec2 Pos, float Rotation, int Length,
			int Number, bool Hookable = false);

	void Reset() override;
	void Snap(int SnappingClient) override;
	class CBuilderBlock* m_pOwner;  
	int m_Length;
	vec2 m_Direction;
	bool m_Hookable;
};

#endif // GAME_SERVER_ENTITIES_DOOR_H
