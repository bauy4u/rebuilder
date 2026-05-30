#include "demolish_preview.h"  
#include "character.h" 
#include "builder_block.h"  
#include "builder_seat.h"
#include "builder_signal.h"
#include "builder_thruster.h"
#include "builder_rope.h"
#include "builder_wheel.h"
#include "builder_wire.h"
#include "builder_winch.h"
#include <game/server/gamecontext.h>  
#include <game/server/player.h>  
#include <game/server/gamemodes/builder.h>  
#include <game/mapitems.h>
  
CDemolishPreview::CDemolishPreview(CGameWorld *pGameWorld, vec2 Pos, int OwnerId) :  
    CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_LASER, Pos, OwnerId, vec2(32, 32)),  
    m_pTargetBlock(nullptr),
    m_pTargetWinch(nullptr),
    m_pTargetSeat(nullptr),
    m_pTargetThruster(nullptr),
    m_pTargetWheel(nullptr),
    m_pTargetSignal(nullptr),
    m_pTargetRope(nullptr),
    m_pTargetWire(nullptr),
    m_MousePos(Pos),
    m_TargetPreviewPos(SnapToGrid(Pos))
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
    m_pTargetWinch = nullptr;
    m_pTargetSeat = nullptr;
    m_pTargetThruster = nullptr;
    m_pTargetWheel = nullptr;
    m_pTargetSignal = nullptr;
    m_pTargetRope = nullptr;
    m_pTargetWire = nullptr;
    m_TargetPreviewPos = GridPos;
    m_pTargetRope = FindRopeAtPosition(m_MousePos, &m_TargetPreviewPos);
    if(!m_pTargetRope)
        m_pTargetWire = FindWireAtPosition(m_MousePos, &m_TargetPreviewPos);
    if(m_pTargetRope || m_pTargetWire)
        return true;

    CBuilderBlock* pBlock = FindBlockAtPosition(GridPos);  
    m_pTargetBlock = pBlock;  
    if(!m_pTargetBlock)
        m_pTargetWinch = FindWinchAtPosition(GridPos);
    if(!m_pTargetBlock && !m_pTargetWinch)
        m_pTargetSeat = FindSeatAtPosition(GridPos);
    if(!m_pTargetBlock && !m_pTargetWinch && !m_pTargetSeat)
        m_pTargetThruster = FindThrusterAtPosition(GridPos);
    if(!m_pTargetBlock && !m_pTargetWinch && !m_pTargetSeat && !m_pTargetThruster)
        m_pTargetWheel = FindWheelAtPosition(GridPos);
    if(!m_pTargetBlock && !m_pTargetWinch && !m_pTargetSeat && !m_pTargetThruster && !m_pTargetWheel)
        m_pTargetSignal = FindSignalAtPosition(GridPos);

    // 只有在有方块的位置才能显示拆除预览  
    return m_pTargetBlock != nullptr || m_pTargetWinch != nullptr || m_pTargetSeat != nullptr || m_pTargetThruster != nullptr || m_pTargetWheel != nullptr || m_pTargetSignal != nullptr || m_pTargetRope != nullptr || m_pTargetWire != nullptr;
}  
  
void CDemolishPreview::OnPreviewUpdate(vec2 MousePos)  
{  
    if(m_State != STATE_PREVIEW)  
        return;  
      
    m_MousePos = MousePos;
    // 应用网格吸附  
    vec2 SnappedPos = SnapToGrid(MousePos);  
      
    // 检查距离避免频繁更新  
    if(distance(m_Pos, SnappedPos) < 8.0f)  
        return;  
      
    m_Pos = SnappedPos;  
}  
  
void CDemolishPreview::OnPlaced()    
{    
    if(!CanPlaceAt(m_Pos))      
        return;    
  
    if(m_pTargetBlock && m_pTargetBlock->IsPlaced())    
    {
        // 队伍隔离：不能拆除其他队伍方块
        CGameControllerBuilder* pCtrlCheck = (CGameControllerBuilder*)GameServer()->m_pController;
        if(pCtrlCheck && !pCtrlCheck->IsBlockVisibleToSnap(m_OwnerId, m_pTargetBlock->GetPos(), m_pTargetBlock->GetOwnerId()))
            return;
        if(pCtrlCheck && pCtrlCheck->IsPhysicalizedHingeAt(m_pTargetBlock->GetPos()))
        {
            GameServer()->SendChatTarget(m_OwnerId, "先反物理化，再拆除铰链方块");
            m_MarkedForDestroy = true;
            return;
        }
        if(pCtrlCheck && pCtrlCheck->DemolishTopHingeLayer(m_OwnerId, m_pTargetBlock->GetPos()))
        {
            m_pTargetBlock = nullptr;
            m_MarkedForDestroy = true;
            return;
        }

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

        m_MarkedForDestroy = true;
    }    
    else if(m_pTargetWinch && m_pTargetWinch->IsPlaced() && !m_pTargetWinch->IsMarkedForDestroy())
    {
        if(m_pTargetWinch->IsAttachedToPhysicalBlock())
        {
            GameServer()->SendChatTarget(m_OwnerId, "先反物理化，再拆除铰轮");
            m_MarkedForDestroy = true;
            return;
        }
        vec2 WinchPos = m_pTargetWinch->GetAttachPos();
        m_pTargetWinch->Reset();
        m_pTargetWinch = nullptr;

        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, WinchPos);
        GameServer()->CreateHammerHit(WinchPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除铰轮");
        m_MarkedForDestroy = true;
    }
    else if(m_pTargetSeat && m_pTargetSeat->IsPlaced() && !m_pTargetSeat->IsMarkedForDestroy())
    {
        if(m_pTargetSeat->IsAttachedToPhysicalBlock())
        {
            GameServer()->SendChatTarget(m_OwnerId, "先反物理化，再拆除驾驶座");
            m_MarkedForDestroy = true;
            return;
        }
        vec2 SeatPos = m_pTargetSeat->GetAttachPos();
        m_pTargetSeat->Reset();
        m_pTargetSeat = nullptr;

        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, SeatPos);
        GameServer()->CreateHammerHit(SeatPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除驾驶座");
        m_MarkedForDestroy = true;
    }
    else if(m_pTargetThruster && m_pTargetThruster->IsPlaced() && !m_pTargetThruster->IsMarkedForDestroy())
    {
        if(m_pTargetThruster->IsAttachedToPhysicalBlock())
        {
            GameServer()->SendChatTarget(m_OwnerId, "先反物理化，再拆除推进器");
            m_MarkedForDestroy = true;
            return;
        }
        vec2 ThrusterPos = m_pTargetThruster->GetAttachPos();
        m_pTargetThruster->Reset();
        m_pTargetThruster = nullptr;

        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, ThrusterPos);
        GameServer()->CreateHammerHit(ThrusterPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除推进器");
        m_MarkedForDestroy = true;
    }
    else if(m_pTargetWheel && m_pTargetWheel->IsPlaced() && !m_pTargetWheel->IsMarkedForDestroy())
    {
        if(m_pTargetWheel->IsAttachedToPhysicalBlock())
        {
            GameServer()->SendChatTarget(m_OwnerId, "先反物理化，再拆除车轮");
            m_MarkedForDestroy = true;
            return;
        }
        vec2 WheelPos = m_pTargetWheel->GetAttachPos();
        m_pTargetWheel->Reset();
        m_pTargetWheel = nullptr;

        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, WheelPos);
        GameServer()->CreateHammerHit(WheelPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除车轮");
        m_MarkedForDestroy = true;
    }
    else if(m_pTargetSignal && m_pTargetSignal->IsPlaced() && !m_pTargetSignal->IsMarkedForDestroy())
    {
        vec2 SignalPos = m_pTargetSignal->GetAttachPos();
        m_pTargetSignal->Reset();
        m_pTargetSignal = nullptr;

        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, SignalPos);
        GameServer()->CreateHammerHit(SignalPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除信号元件");
        m_MarkedForDestroy = true;
    }
    else if(m_pTargetRope && !m_pTargetRope->IsMarkedForDestroy())
    {
        const vec2 HitPos = m_TargetPreviewPos;
        m_pTargetRope->Reset();
        m_pTargetRope = nullptr;
        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, HitPos);
        GameServer()->CreateHammerHit(HitPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除绳索");
        m_MarkedForDestroy = true;
    }
    else if(m_pTargetWire && !m_pTargetWire->IsMarkedForDestroy())
    {
        const vec2 HitPos = m_TargetPreviewPos;
        m_pTargetWire->Reset();
        m_pTargetWire = nullptr;
        CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
        if(pController)
            pController->OnBuilderBlockDemolished(m_OwnerId, HitPos);
        GameServer()->CreateHammerHit(HitPos);
        GameServer()->SendChatTarget(m_OwnerId, "已拆除电线");
        m_MarkedForDestroy = true;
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
        if(!pWinch || !pWinch->IsPlaced() || pWinch->IsMarkedForDestroy())
            continue;
        if(distance(pWinch->GetAttachPos(), Pos) > 24.0f)
            continue;
        if(pController && !pController->IsBlockVisibleTo(pWinch->GetOwnerId(), m_OwnerId))
            continue;
        return pWinch;
    }
    return nullptr;
}

CBuilderSeat* CDemolishPreview::FindSeatAtPosition(vec2 Pos)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderSeat *pSeat = dynamic_cast<CBuilderSeat *>(pEnt);
        if(!pSeat || !pSeat->IsPlaced() || pSeat->IsMarkedForDestroy())
            continue;
        if(distance(pSeat->GetAttachPos(), Pos) > 24.0f)
            continue;
        if(pController && !pController->IsBlockVisibleTo(pSeat->GetOwnerId(), m_OwnerId))
            continue;
        return pSeat;
    }
    return nullptr;
}

CBuilderThruster* CDemolishPreview::FindThrusterAtPosition(vec2 Pos)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderThruster *pThruster = dynamic_cast<CBuilderThruster *>(pEnt);
        if(!pThruster || !pThruster->IsPlaced() || pThruster->IsMarkedForDestroy())
            continue;
        if(distance(pThruster->GetAttachPos(), Pos) > 24.0f)
            continue;
        if(pController && !pController->IsBlockVisibleTo(pThruster->GetOwnerId(), m_OwnerId))
            continue;
        return pThruster;
    }
    return nullptr;
}

CBuilderWheel* CDemolishPreview::FindWheelAtPosition(vec2 Pos)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderWheel *pWheel = dynamic_cast<CBuilderWheel *>(pEnt);
        if(!pWheel || !pWheel->IsPlaced() || pWheel->IsMarkedForDestroy())
            continue;
        if(distance(pWheel->GetAttachPos(), Pos) > 24.0f)
            continue;
        if(pController && !pController->IsBlockVisibleTo(pWheel->GetOwnerId(), m_OwnerId))
            continue;
        return pWheel;
    }
    return nullptr;
}

CBuilderSignal* CDemolishPreview::FindSignalAtPosition(vec2 Pos)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PICKUP);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderSignal *pSignal = dynamic_cast<CBuilderSignal *>(pEnt);
        if(!pSignal || !pSignal->IsPlaced() || pSignal->IsMarkedForDestroy())
            continue;
        if(distance(pSignal->GetAttachPos(), Pos) > 24.0f)
            continue;
        if(pController && !pController->IsBlockVisibleTo(pSignal->GetOwnerId(), m_OwnerId))
            continue;
        return pSignal;
    }
    return nullptr;
}

CBuilderRope* CDemolishPreview::FindRopeAtPosition(vec2 Pos, vec2 *pOutHit)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    CBuilderRope *pBestRope = nullptr;
    vec2 BestHit = Pos;
    float BestDist = 1000000.0f;
    const vec2 ProbeH0 = Pos + vec2(-24.0f, 0.0f);
    const vec2 ProbeH1 = Pos + vec2(24.0f, 0.0f);
    const vec2 ProbeV0 = Pos + vec2(0.0f, -24.0f);
    const vec2 ProbeV1 = Pos + vec2(0.0f, 24.0f);

    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderRope *pRope = dynamic_cast<CBuilderRope *>(pEnt);
        if(!pRope || pRope->IsMarkedForDestroy())
            continue;
        if(pController && pRope->GetOwnerId() >= 0 && !pController->IsBlockVisibleTo(pRope->GetOwnerId(), m_OwnerId))
            continue;

        vec2 Hit;
        if(!pRope->IntersectSegment(ProbeH0, ProbeH1, &Hit) && !pRope->IntersectSegment(ProbeV0, ProbeV1, &Hit))
            continue;
        const float Dist = distance(Pos, Hit);
        if(Dist >= BestDist)
            continue;
        BestDist = Dist;
        BestHit = Hit;
        pBestRope = pRope;
    }

    if(pOutHit)
        *pOutHit = BestHit;
    return pBestRope;
}

CBuilderWire* CDemolishPreview::FindWireAtPosition(vec2 Pos, vec2 *pOutHit)
{
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    CBuilderWire *pBestWire = nullptr;
    vec2 BestHit = Pos;
    float BestDist = 1000000.0f;
    const vec2 ProbeH0 = Pos + vec2(-24.0f, 0.0f);
    const vec2 ProbeH1 = Pos + vec2(24.0f, 0.0f);
    const vec2 ProbeV0 = Pos + vec2(0.0f, -24.0f);
    const vec2 ProbeV1 = Pos + vec2(0.0f, 24.0f);

    for(CEntity *pEnt = GameServer()->m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);
        pEnt; pEnt = pEnt->TypeNext())
    {
        CBuilderWire *pWire = dynamic_cast<CBuilderWire *>(pEnt);
        if(!pWire || pWire->IsMarkedForDestroy())
            continue;
        if(pController && pWire->GetOwnerId() >= 0 && !pController->IsBlockVisibleTo(pWire->GetOwnerId(), m_OwnerId))
            continue;

        vec2 Hit;
        if(!pWire->IntersectSegment(ProbeH0, ProbeH1, &Hit) && !pWire->IntersectSegment(ProbeV0, ProbeV1, &Hit))
            continue;
        const float Dist = distance(Pos, Hit);
        if(Dist >= BestDist)
            continue;
        BestDist = Dist;
        BestHit = Hit;
        pBestWire = pWire;
    }

    if(pOutHit)
        *pOutHit = BestHit;
    return pBestWire;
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
    const vec2 DrawPos = (m_pTargetRope || m_pTargetWire) ? m_TargetPreviewPos : m_Pos;
      
    // 计算四个角点  
    vec2 TopLeft = DrawPos + vec2(-HalfSize.x, -HalfSize.y);  
    vec2 TopRight = DrawPos + vec2(HalfSize.x, -HalfSize.y);  
    vec2 BottomLeft = DrawPos + vec2(-HalfSize.x, HalfSize.y);  
    vec2 BottomRight = DrawPos + vec2(HalfSize.x, HalfSize.y);  
  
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
