#include "demolish_preview.h"  
#include "character.h" 
#include "builder_block.h"
#include "builder_winch.h"
#include <game/server/gamecontext.h>  
#include <game/server/player.h>  
#include <game/server/gamemodes/builder.h>  
#include <game/mapitems.h>
  
CDemolishPreview::CDemolishPreview(CGameWorld *pGameWorld, vec2 Pos, int OwnerId) :  
    CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_LASER, Pos, OwnerId, vec2(32, 32)),  
    m_pTargetBlock(nullptr),
    m_pTargetWinch(nullptr)
{  
    // 设置拆除预览颜色为红色  
    SetPreviewColor(0xFF0000);  
      
    // 确保初始位置对齐到网格  
    m_Pos = SnapToGrid(Pos);  
}  
  
CDemolishPreview::~CDemolishPreview()  
{  
    // 清理工作在基类中完成  
}  


  
bool CDemolishPreview::CanPlaceAt(vec2 Pos)  
{  
    // 将位置对齐到网格  
    vec2 GridPos = SnapToGrid(Pos);  
      
    // 检查是否超出地图边界  
    if(GameLayerClipped(GridPos))  
        return false;  
      
    m_pTargetBlock = nullptr;
    m_pTargetWinch = nullptr;

    // 查找该位置是否有已放置的普通方块  
    CBuilderBlock* pBlock = FindBlockAtPosition(GridPos);  
    if(pBlock)
    {
        m_pTargetBlock = pBlock;
        return true;
    }

    // 铰轮不是 CBuilderBlock，不在方块网格里；拆除预览要单独找它。
    CBuilderWinch *pWinch = FindWinchAtPosition(GridPos);
    if(pWinch)
    {
        m_pTargetWinch = pWinch;
        return true;
    }
      
    // 只有在有可拆实体的位置才能显示拆除预览  
    return false;  
}  
  
void CDemolishPreview::OnPreviewUpdate(vec2 MousePos)  
{  
    if(m_State != STATE_PREVIEW)  
        return;  
      
    // 应用网格吸附  
    vec2 SnappedPos = SnapToGrid(MousePos);  
      
    // 检查距离避免频繁更新  
    if(distance(m_Pos, SnappedPos) < 8.0f)  
        return;  
      
    // 检查是否可以在吸附位置显示拆除预览  
    if(CanPlaceAt(SnappedPos))  
        m_Pos = SnappedPos;  
}  
  
void CDemolishPreview::OnPlaced()    
{    
    if(!CanPlaceAt(m_Pos))      
        return;    
  
    if(m_pTargetWinch && m_pTargetWinch->IsPlaced())
    {
        CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
        if(pController && !pController->IsBlockVisibleTo(m_pTargetWinch->GetOwnerId(), m_OwnerId))
            return;

        vec2 WinchPos = m_pTargetWinch->GetAttachPos();
        m_pTargetWinch->Reset();
        GameServer()->CreateHammerHit(WinchPos);
        m_pTargetWinch = nullptr;

        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, WinchPos);
        return;
    }

    if(m_pTargetBlock && m_pTargetBlock->IsPlaced())    
    {
        // 队伍隔离：不能拆除其他队伍方块
        CGameControllerBuilder* pCtrlCheck = (CGameControllerBuilder*)GameServer()->m_pController;
        if(pCtrlCheck && !pCtrlCheck->IsBlockVisibleToSnap(m_OwnerId, m_pTargetBlock->GetPos(), m_pTargetBlock->GetOwnerId()))
            return;

        vec2 BlockPos = m_pTargetBlock->GetPos();

        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        bool bShouldDestroy = pController ? pController->ShouldDestroyBlockOnDemolish() : true;

        if(pController && bShouldDestroy)
        {
            pController->RemoveDoorForBlock(m_pTargetBlock);
            pController->ClearBlockOutline(m_pTargetBlock);
            pController->SetBlockGroupsDirty();
        }

        if(bShouldDestroy)
            m_pTargetBlock->Reset();

        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, BlockPos);

        m_pTargetBlock = nullptr;

        if(bShouldDestroy)
            GameServer()->Collision()->SetDoorCollisionAt(m_Pos.x, m_Pos.y, TILE_AIR, 0, 0);
    }    
}
  
CBuilderBlock* CDemolishPreview::FindBlockAtPosition(vec2 Pos)
{
    // 通过网格索引 O(1) 查找
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    if(pController)
    {
        CBuilderBlock* pBlock = pController->GetBlockAtPos(Pos);
        if(pBlock && pBlock->IsPlaced() && pController->IsBlockVisibleToSnap(m_OwnerId, Pos, pBlock->GetOwnerId()))
        {
            if(!pController->CanDemolishBlockAt(Pos, m_OwnerId))
                return nullptr;
            return pBlock;
        }
    }

    return nullptr;
}

CBuilderWinch* CDemolishPreview::FindWinchAtPosition(vec2 Pos)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderWinch *pWinch = dynamic_cast<CBuilderWinch *>(pEnt);
        if(!pWinch || pWinch->IsMarkedForDestroy() || !pWinch->IsPlaced())
            continue;
        if(pController && !pController->IsBlockVisibleTo(pWinch->GetOwnerId(), m_OwnerId))
            continue;
        if(distance(pWinch->GetAttachPos(), Pos) < 24.0f)
            return pWinch;
    }
    return nullptr;
}  
  
vec2 CDemolishPreview::SnapToGrid(vec2 Position) const  
{  
    // 复用CBuilderBlock的网格对齐逻辑  
    float GridSize = 32.0f;  
    return vec2(  
        floor(Position.x / GridSize) * GridSize + GridSize / 2,  
        floor(Position.y / GridSize) * GridSize + GridSize / 2  
    );  
}

void CDemolishPreview::Snap(int SnappingClient)  
{  
    if(NetworkClipped(SnappingClient))  
        return;  
  
    if(m_State == STATE_PREVIEW)  
    {  
        if(!m_ShowToAllClients && SnappingClient != m_OwnerId)  
            return;  

  
        if(CanPlaceAt(m_Pos))  
        {  
            DrawDiagonalLasers(SnappingClient); // 使用你之前要求的对角线绘制  
        }  
    }  
}  
  
void CDemolishPreview::DrawDiagonalLasers(int SnappingClient)  
{  
    vec2 HalfSize = m_PreviewSize * 0.5f;  
      
    // 计算四个角点  
    vec2 TopLeft = m_Pos + vec2(-HalfSize.x, -HalfSize.y);  
    vec2 TopRight = m_Pos + vec2(HalfSize.x, -HalfSize.y);  
    vec2 BottomLeft = m_Pos + vec2(-HalfSize.x, HalfSize.y);  
    vec2 BottomRight = m_Pos + vec2(HalfSize.x, HalfSize.y);  
  
    int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);  
      
    // 第一条对角线：左上到右下  
    GameServer()->SnapLaserObject(  
        CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),  
        m_LaserIds[0],  
        TopLeft,  
        BottomRight,  
        Server()->Tick(),  
        -1,  
        LASERTYPE_SHOTGUN,  
        0,  
        m_PreviewColor);  
  
    // 第一条对角线：右下到左上（重叠）  
    GameServer()->SnapLaserObject(  
        CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),  
        m_LaserIds[1],  
        BottomRight,  
        TopLeft,  
        Server()->Tick(),  
        -1,  
        LASERTYPE_SHOTGUN,  
        0,  
        m_PreviewColor);  
  
    // 第二条对角线：右上到左下  
    GameServer()->SnapLaserObject(  
        CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),  
        m_LaserIds[2],  
        TopRight,  
        BottomLeft,  
        Server()->Tick(),  
        -1,  
        LASERTYPE_SHOTGUN,  
        0,  
        m_PreviewColor);  
  
    // 第二条对角线：左下到右上（重叠）  
    GameServer()->SnapLaserObject(  
        CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),  
        m_LaserIds[3],  
        BottomLeft,  
        TopRight,  
        Server()->Tick(),  
        -1,  
        LASERTYPE_SHOTGUN,  
        0,  
        m_PreviewColor);  
}