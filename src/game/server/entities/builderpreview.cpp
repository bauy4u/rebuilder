#include "builderpreview.h"  
#include <game/server/gamecontext.h>  
#include <game/server/player.h>
#include <game/server/entities/character.h>
  
const float CBuilderPreview::PREVIEW_RADIUS = 16.0f;  
  
CBuilderPreview::CBuilderPreview(CGameWorld *pGameWorld, vec2 BaseCenter, int Owner, float InitialAngle) :  
    CEntity(pGameWorld, CGameWorld::ENTTYPE_LASER, BaseCenter)  
{  
    m_Owner = Owner;  
    m_BaseCenter = BaseCenter;  
    m_Angle = InitialAngle;  
    m_ProximityRadius = PREVIEW_RADIUS;  
      
    UpdatePosition(m_Angle);  
}  
  
void CBuilderPreview::Reset()  
{  
    m_MarkedForDestroy = true;  
}  
  
void CBuilderPreview::Tick()  
{  
    // 检查拥有者是否还在建造模式  
    CPlayer *pPlayer = GameServer()->m_apPlayers[m_Owner];  
    if(!pPlayer)  
    {  
        Reset();  
        return;  
    }  
      
    CCharacter *pChr = pPlayer->GetCharacter();  
    if(!pChr || pChr->GetActiveWeapon() != WEAPON_HAMMER)  
    {  
        Reset();  
        return;  
    }  
}  
  
void CBuilderPreview::Snap(int SnappingClient)  
{  
    if(SnappingClient != m_Owner)  
        return;  
          
    CNetObj_Laser *pObj = static_cast<CNetObj_Laser *>(Server()->SnapNewItem(NETOBJTYPE_LASER, GetId(), sizeof(CNetObj_Laser)));  
    if(!pObj)  
        return;  
  
    pObj->m_X = (int)m_Pos.x;  
    pObj->m_Y = (int)m_Pos.y;  
    pObj->m_FromX = (int)m_Pos.x;  
    pObj->m_FromY = (int)m_Pos.y;  
    pObj->m_StartTick = Server()->Tick();  
}  
  
void CBuilderPreview::SwapClients(int Client1, int Client2)  
{  
    m_Owner = m_Owner == Client1 ? Client2 : m_Owner == Client2 ? Client1 : m_Owner;  
}  
  
void CBuilderPreview::UpdatePosition(float Angle)  
{  
    m_Angle = Angle;  
    vec2 NewPos = AlignToGrid(m_BaseCenter);  
    m_Pos = NewPos;  
}  
  
vec2 CBuilderPreview::AlignToGrid(vec2 Pos)  
{  
    float GridSize = BLOCK_SIZE;  
    return vec2(  
        floor(Pos.x / GridSize) * GridSize + GridSize / 2,  
        floor(Pos.y / GridSize) * GridSize + GridSize / 2  
    );  
}