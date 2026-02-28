#include "demolish_preview.h"  
#include "character.h" 
#include "builder_block.h"  
#include <game/server/gamecontext.h>  
#include <game/server/player.h>  
#include <game/server/gamemodes/builder.h>  
#include <game/mapitems.h>
  
CDemolishPreview::CDemolishPreview(CGameWorld *pGameWorld, vec2 Pos, int OwnerId) :  
    CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_LASER, Pos, OwnerId, vec2(32, 32)),  
    m_pTargetBlock(nullptr)  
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
      
    // 查找该位置是否有已放置的方块  
    CBuilderBlock* pBlock = FindBlockAtPosition(GridPos);  
    m_pTargetBlock = pBlock;  
      
    // 只有在有方块的位置才能显示拆除预览  
    return pBlock != nullptr;  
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
  
    if(m_pTargetBlock && m_pTargetBlock->IsPlaced())    
    {    
        vec2 BlockPos = m_pTargetBlock->GetPos();    
  
        // 1. 通过控制器清理门实体（替换原有的直接清理逻辑）  
        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;    
        if(pController)  
        {  
            // 使用控制器的门实体管理来清理  
            pController->RemoveDoorForBlock(m_pTargetBlock);  
        }  
  
        // 2. 清理轮廓和组    
        if(pController)    
        {    
            pController->ClearBlockOutline(m_pTargetBlock);    
            pController->SetBlockGroupsDirty();    
        }    
  
        // 3. 最后标记方块为销毁    
        m_pTargetBlock->Reset();    
  
        // 4. 调用拆除回调    
        if(pController)    
        {    
            pController->OnBuilderBlockDemolished(m_OwnerId, BlockPos);    
        }    
  
        // 5. 重置目标方块指针    
        m_pTargetBlock = nullptr;    
          
        // 6. 保险措施：用AIR填充当前位置的碰撞  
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
        if(pBlock && pBlock->IsPlaced())
            return pBlock;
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