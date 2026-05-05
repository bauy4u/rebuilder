/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#include "door.h"
#include "character.h"
#include "builder_block.h"
#include <game/server/gamemodes/builder.h>

#include <game/generated/protocol.h>
#include <game/mapitems.h>
#include <game/teamscore.h>

#include <game/server/gamecontext.h>
#include <game/server/player.h>

CDoor::CDoor(CGameWorld *pGameWorld, vec2 Pos, float Rotation, int Length, int Number, bool Hookable) :  
    CEntity(pGameWorld, CGameWorld::ENTTYPE_LASER),  
    m_pOwner(nullptr) , // 初始化拥有者指针  
    m_Hookable(Hookable)
{  
    m_Number = Number;  
    m_Pos = Pos;  
    m_Length = Length;  
    m_Direction = vec2(std::sin(Rotation), std::cos(Rotation));  
    vec2 To = Pos + normalize(m_Direction) * m_Length;  
  
    GameServer()->Collision()->IntersectNoLaser(Pos, To, &this->m_To, nullptr);  
    ResetCollision();  
    GameWorld()->InsertEntity(this);  
}  

void CDoor::ResetCollision()
{
	if(GameServer()->Collision()->GetTile(m_Pos.x, m_Pos.y) || GameServer()->Collision()->GetFrontTile(m_Pos.x, m_Pos.y))
		return;

	for(int i = 0; i < m_Length - 1; i++)
	{
		vec2 CurrentPos = m_Pos + m_Direction * i;
		if(GameServer()->Collision()->CheckPoint(CurrentPos))
			break;
		else
			GameServer()->Collision()->SetDoorCollisionAt(CurrentPos.x, CurrentPos.y, TILE_STOPA, m_Hookable ? 1 : 0, m_Number);
	}
}

void CDoor::Reset()
{
	if(m_pOwner)  
    {  
        m_pOwner->OnDoorDestroyed();  
    }  
    m_MarkedForDestroy = true;  
}

void CDoor::Snap(int SnappingClient)
{
	


	if(NetworkClipped(SnappingClient, m_Pos) && NetworkClipped(SnappingClient, m_To))
	{
		return;
	}

	// 队伍隔离：门的可见性与所属方块一致
	if(m_pOwner)
	{
		CGameControllerBuilder* pCtrl = (CGameControllerBuilder*)GameServer()->m_pController;
		if(pCtrl && !pCtrl->IsBlockVisibleToSnap(SnappingClient, m_Pos, m_pOwner->GetOwnerId()))
			return;
	}

	int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);

	vec2 From;
	int StartTick;

	if(SnappingClientVersion >= VERSION_DDNET_ENTITY_NETOBJS)
	{
		From = m_To;
		StartTick = -1;
	}
	else
	{
		CCharacter *pChr = GameServer()->GetPlayerChar(SnappingClient);

		if(SnappingClient != SERVER_DEMO_CLIENT && (GameServer()->m_apPlayers[SnappingClient]->GetTeam() == TEAM_SPECTATORS || GameServer()->m_apPlayers[SnappingClient]->IsPaused()) && GameServer()->m_apPlayers[SnappingClient]->SpectatorId() != SPEC_FREEVIEW)
			pChr = GameServer()->GetPlayerChar(GameServer()->m_apPlayers[SnappingClient]->SpectatorId());

		if(pChr && pChr->Team() != TEAM_SUPER && pChr->IsAlive() && !Switchers().empty() && Switchers()[m_Number].m_aStatus[pChr->Team()])
		{
			From = m_To;
		}
		else
		{
			From = m_Pos;
		}
		StartTick = Server()->Tick();
	}

	GameServer()->SnapLaserObject(CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient), GetId(),
		m_Pos, From, StartTick, -1, LASERTYPE_DOOR, 0, m_Number);
}
