#include "builder_block.h"  
#include "character.h"  
#include <game/server/gamecontext.h>  
#include <game/server/player.h>  
#include <game/server/gamemodes/builder.h>  
#include <game/mapitems.h>
#include <vector>  
#include <algorithm>
#include <functional>  
#include <memory>  
  
#include <set> // 确保包含了这些头文件

const BlockTypeConfig CBuilderBlock::s_BlockConfigs[] = {  
    // BlockType 0: NOHOOK方块  
    {0, "NOHOOK", "垫脚的方块", TILE_STOPA, true, LASERTYPE_RIFLE, 0x0000FF,  
     []() { return std::make_unique<CNohookBlockBehavior>(); }},  
    // BlockType 1: FREEZE方块 - 注意使用TILE_AIR而不是TILE_FREEZE  
    {1, "FREEZE", "冻人的方块", TILE_AIR, false, LASERTYPE_FREEZE, 0xFF0000,  
     []() { return std::make_unique<CFreezeBlockBehavior>(); }},  
    {2, "HOOK", "钩住的方块", TILE_STOPA, true, LASERTYPE_SHOTGUN, 0x00FF00,  
     []() { return std::make_unique<CNohookBlockBehavior>(); }}, 
	{3, "SPEEDUP", "加速箭头", TILE_AIR, false, LASERTYPE_RIFLE, 0xFFFF00,
	 []() { return std::make_unique<CSpeedupBlockBehavior>(); }},
	{4, "WEIGHT", "测量上方重量的压力板", TILE_STOPA, true, LASERTYPE_RIFLE, 0x66CCFF,
	 []() { return std::make_unique<CNohookBlockBehavior>(); }},
};  
  
const int CBuilderBlock::s_NumBlockTypes = sizeof(s_BlockConfigs) / sizeof(s_BlockConfigs[0]);

CBuilderBlock::CBuilderBlock(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType) :  
    CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(32, 32)),  
    m_HasCollision(true),  
    m_RenderState(RENDER_INDIVIDUAL),  
    m_BlockType(BlockType),  
    m_pBehavior(nullptr)  ,
    m_pDoorEntity(nullptr) ,
	m_Angle(0.0f),
	m_Force(0)
{  
    // 验证方块类型有效性  
    if(m_BlockType < 0 || m_BlockType >= s_NumBlockTypes)  
        m_BlockType = 0; // 默认为第一种类型  
      
    // 根据方块类型设置属性  
    const BlockTypeConfig* config = GetBlockTypeConfig(m_BlockType);  
    if(config)  
    {  
        SetPreviewColor(config->color);  
        m_HasCollision = config->hasCollision;  
          
        // 创建对应的行为实例  
        if(config->behaviorFactory)  
        {  
            m_pBehavior = config->behaviorFactory();  
        }  
    }  
    else  
    {  
        SetPreviewColor(0x0000FF);  // 默认蓝色  
    }  
      
    m_ProximityRadius = 16.0f;  
    m_Pos = SnapToGrid(Pos);  

	// SPEEDUP预览状态预分配3条激光ID
	if(m_BlockType == 3)
	{
		for(int i = 0; i < 3; i++)
			m_LaserIds.push_back(Server()->SnapNewId());
	}
}
  
CBuilderBlock::~CBuilderBlock()            
{            
    // 移除门实体相关的清理代码，现在由控制器管理  
    // if(m_pDoorEntity && m_State == STATE_PLACED)            
    // {            
    //     m_pDoorEntity = nullptr;      
    // }       
              
    // 清理激光ID        
    for(int LaserId : m_LaserIds)          
    {          
        Server()->SnapFreeId(LaserId);          
    }          
            
    // 清理轮廓        
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;          
    if(pController)
    {
        pController->ClearBlockOutline(this);
        pController->InvalidateBlockGroup(this);

        // 新增：通知控制器清理门实体
        pController->RemoveDoorForBlock(this);

        // 从网格索引中移除
        pController->UnregisterBlock(this);

        // 已放置方块被销毁时减少玩家方块计数
        if(m_State == STATE_PLACED)
        	pController->DecrementPlayerBlockCount(m_OwnerId);
    }      
}
  
void CBuilderBlock::Tick()  
{  
    if(m_State == STATE_PREVIEW)
    {
        CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
        if(pController && pController->ShouldSuppressPreviewPlacement(m_OwnerId))
            return;
        CPreviewableEntity::Tick();
    }
} 
  
void CBuilderBlock::Snap(int SnappingClient)
{
    CGameControllerBuilder* pCtrl = (CGameControllerBuilder*)GameServer()->m_pController;
    if(pCtrl && pCtrl->IsBlockHiddenByHingeOverlay(this))
        return;
    const bool SkipEntityClip = pCtrl && pCtrl->ShouldSkipEntityClipForBlockSnap(this, SnappingClient);

    if(m_State == STATE_PLACED)
    {
        if(!SkipEntityClip && NetworkClipped(SnappingClient))
            return;

        // 队伍隔离只作用于已放置方块；预览必须始终能让 owner 看见。
        if(pCtrl && !pCtrl->IsBlockVisibleToSnap(SnappingClient, m_Pos, m_OwnerId))
        	return;

        std::vector<std::pair<vec2, vec2>> SnapEdges;
        bool DrawIndividual = false;
        if(pCtrl && pCtrl->GetBlockRenderForSnap(this, SnappingClient, SnapEdges, DrawIndividual))
        {
            if(DrawIndividual)
            {
                if(m_BlockType == 3)
                    DrawSpeedupArrows(SnappingClient);
                else
                    DrawPlacedBlockLasers(SnappingClient);
            }
            else if(!SnapEdges.empty())
            {
                DrawCustomOutline(SnappingClient, SnapEdges);
            }
            return;
        }

        switch(m_RenderState)
        {
        case RENDER_INDIVIDUAL:
            if(m_BlockType == 3)
            	DrawSpeedupArrows(SnappingClient);
            else
            	DrawPlacedBlockLasers(SnappingClient);
            break;
        case RENDER_AS_LEADER:
            // 调用新的轮廓绘制函数，而不是 DrawMergedBlocks
            break;
        case RENDER_AS_MEMBER:
            // 作为成员，不渲染
            break;
        }
    }
    else if(m_State == STATE_PREVIEW)
    {
        if(SnappingClient != m_OwnerId)
            return;
        if(NetworkClipped(SnappingClient))
            return;
        if(!CanPlaceAt(m_Pos))
            return;

    	if(m_BlockType == 3)
    		DrawSpeedupArrows(SnappingClient);
    	else
    		CPreviewableEntity::Snap(SnappingClient);
		}
}

bool CBuilderBlock::CanPlaceAt(vec2 Pos)
{
    // 首先将位置对齐到网格  
    vec2 GridPos = SnapToGrid(Pos);  
      
    // 检查是否超出地图边界  
    if(GameLayerClipped(GridPos))  
        return false;  
      
    // 使用TestBox进行精确的盒子碰撞检测  
    // 稍微缩小检测盒子，避免边界接触问题  
    vec2 TestSize = m_PreviewSize - vec2(4, 4); // 减少4像素避免边界问题  
      

    // 检查玩家方块数量限制
    {
    	CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    	if(pController && !pController->CanPlayerPlaceBlock(m_OwnerId))
    		return false;
    }
    // 检查与其他Builder方块的重叠（网格O(1)查找）
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    const bool IsHingeOverlayPlacement = pController && pController->CanPlaceHingeOverlayBlock(GridPos, m_OwnerId, m_BlockType);
    if(GameServer()->Collision()->TestBox(GridPos, TestSize) && !IsHingeOverlayPlacement)
        return false;

    if(pController)
    {
        CBuilderBlock* pExisting = pController->GetBlockAtPos(GridPos);
        if(pExisting && pExisting != this && pExisting->IsPlaced() && !pExisting->IsMarkedForDestroy()
            && !pController->CanOverrideExistingBlock(GridPos, m_OwnerId)
            && !IsHingeOverlayPlacement)
            return false;

        // Controller-level placement restriction (e.g. Breaking: only on freeze tiles)
        if(!pController->CanPlaceBlockAt(GridPos, m_OwnerId))
            return false;
    }

    return true;  
}
  
void CBuilderBlock::OnPlaced()          
{          
    dbg_msg("builder", "CBuilderBlock::OnPlaced() called for client %d at %f,%f, BlockType=%d",           
            m_OwnerId, m_Pos.x, m_Pos.y, m_BlockType);          
              
    // 移除原有的门实体创建代码  
    // const BlockTypeConfig* config = GetBlockTypeConfig(m_BlockType);          
    // if(config && config->hasCollision)        
    // {          
    //     m_pDoorEntity = new CDoor(GameWorld(), m_Pos, 0.0f, 2, 0);    
    // }          
            
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    if(pController)
    {
        if(pController->OnBuilderBlockPlaced(m_OwnerId, m_Pos, this))
            pController->RegisterBlock(this);
    }          
}
  
bool CBuilderBlock::CheckCharacterCollision(CCharacter *pCharacter)  
{  
    if(!pCharacter || !m_HasCollision)  
        return false;  
      
    float Distance = distance(pCharacter->GetPos(), m_Pos);  
    float CollisionDistance = m_ProximityRadius + pCharacter->GetProximityRadius();  
      
    return Distance < CollisionDistance;  
}  
  
vec2 CBuilderBlock::SnapToGrid(vec2 Position) const  
{  
    const int GridSize = 32;  
      
    // 使用floor确保正确的网格坐标计算  
    int GridX = (int)floor(Position.x / GridSize);  
    int GridY = (int)floor(Position.y / GridSize);  
      
    // 返回网格中心位置（+16像素偏移到中心）  
    return vec2(GridX * GridSize + 16, GridY * GridSize + 16);  
} 
  
void CBuilderBlock::OnPreviewUpdate(vec2 MousePos)  
{  
    if(m_State != STATE_PREVIEW)  
        return;  
      
    // 应用网格吸附  
    vec2 SnappedPos = SnapToGrid(MousePos);  
      
    // 检查距离避免频繁更新  
    if(distance(m_Pos, SnappedPos) < 8.0f)  
        return;  
      
    m_Pos = SnappedPos;  
}  
  
int CBuilderBlock::ConvertToGridX(float x) const  
{  
    return (int)floor(x / 32.0f);  
}  
  

int CBuilderBlock::ConvertToGridY(float y) const  
{  
    return (int)floor(y / 32.0f);  
}  
  
vec2 CBuilderBlock::ConvertFromGrid(int GridX, int GridY) const  
{  
    // 返回网格中心位置  
    return vec2(GridX * 32.0f + 16.0f, GridY * 32.0f + 16.0f);  
}
void CBuilderBlock::DrawSpeedupArrows(int SnappingClient)
{
	if(m_LaserIds.size() < 3)
		return;

	int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	const BlockTypeConfig *pConfig = GetBlockTypeConfig(m_BlockType);
	const int LaserType = m_State == STATE_PREVIEW ? LASERTYPE_SHOTGUN : (pConfig ? pConfig->laserType : LASERTYPE_RIFLE);
	const int Color = pConfig ? pConfig->color : 0xFFFF00;
	vec2 Dir = direction(m_Angle);
	vec2 Perp = vec2(-Dir.y, Dir.x);
	vec2 Center = m_Pos;

	// 三道激光共享顶点，张角~70度
	vec2 Vertex = Center + Dir * 14.0f;
	vec2 LeftWing = Center + Perp * 12.0f;
	vec2 RightWing = Center - Perp * 12.0f;
	vec2 Back = Center - Dir * 18.0f;

	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserIds[0], Vertex, LeftWing,
		Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserIds[1], Vertex, RightWing,
		Server()->Tick(), -1, LaserType, 0, Color);
	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserIds[2], Vertex, Back,
		Server()->Tick(), -1, LaserType, 0, Color);
}

void CBuilderBlock::DrawPlacedBlockLasers(int SnappingClient)  
{  
    // 获取方块类型配置  
    const BlockTypeConfig* config = GetBlockTypeConfig(m_BlockType);  
    int laserType = config ? config->laserType : LASERTYPE_DOOR;
    int color = config ? config->color : 0;

    // 按客户端轮廓逻辑可能会让全局 member 临时独立渲染，按需补齐ID
    while(m_LaserIds.size() < 4)
        m_LaserIds.push_back(Server()->SnapNewId());
  
    vec2 HalfSize = m_PreviewSize * 0.5f;  
    vec2 Corners[4] = {  
        m_Pos + vec2(-HalfSize.x, -HalfSize.y),  
        m_Pos + vec2(HalfSize.x, -HalfSize.y),  
        m_Pos + vec2(HalfSize.x, HalfSize.y),  
        m_Pos + vec2(-HalfSize.x, HalfSize.y)  
    };  
  
    int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);  
  
    for(int i = 0; i < 4; i++)  
    {  
        int NextIndex = (i + 1) % 4;
        if(NetworkClippedLine(SnappingClient, Corners[i], Corners[NextIndex]))
            continue;
        GameServer()->SnapLaserObject(  
            CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),  
            m_LaserIds[i],  
            Corners[i],  
            Corners[NextIndex],  
            Server()->Tick(),  
            -1,  
            laserType,  // 使用配置的激光类型  
            0,  
            color       // 使用配置的颜色  
        );  
    }  
}

std::vector<CBuilderBlock*> CBuilderBlock::FindAdjacentBlocks()
{
    std::vector<CBuilderBlock*> AdjacentBlocks;

    if(!GameWorld() || IsMarkedForDestroy())
        return AdjacentBlocks;

    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    if(!pController)
        return AdjacentBlocks;

    int gx = ConvertToGridX(m_Pos.x);
    int gy = ConvertToGridY(m_Pos.y);
    int selfBlockType = GetBlockType();



    // SPEEDUP不参与方块合并
    if(selfBlockType == 3)
    	return AdjacentBlocks;
    static const int dx[] = {0, 1, 0, -1};
    static const int dy[] = {-1, 0, 1, 0};
    for(int i = 0; i < 4; i++)
    {
        CBuilderBlock* pBlock = pController->GetBlockAtGridForType(gx + dx[i], gy + dy[i], selfBlockType);
        if(pBlock && pBlock->IsPlaced() && pBlock->GetBlockType() == selfBlockType)
            AdjacentBlocks.push_back(pBlock);
    }

    return AdjacentBlocks;
}

AdjacentResult CBuilderBlock::FindAdjacentBlocksFast()
{
    AdjacentResult Result;
    Result.Count = 0;

    if(!GameWorld() || IsMarkedForDestroy())
        return Result;

    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;
    if(!pController)
        return Result;

    int gx = ConvertToGridX(m_Pos.x);
    int gy = ConvertToGridY(m_Pos.y);
    int selfBlockType = GetBlockType();

    // SPEEDUP不参与方块合并
    if(selfBlockType == 3)
    	return Result;

    static const int dx[] = {0, 1, 0, -1};
    static const int dy[] = {-1, 0, 1, 0};
    for(int i = 0; i < 4; i++)
    {
        CBuilderBlock* pBlock = pController->GetBlockAtGridForType(gx + dx[i], gy + dy[i], selfBlockType);
        if(pBlock && pBlock->IsPlaced() && pBlock->GetBlockType() == selfBlockType)
            Result.Blocks[Result.Count++] = pBlock;
    }

    return Result;
}






void CBuilderBlock::SetStateIndividual()
{
    if(IsMarkedForDestroy())
        return;
    m_RenderState = RENDER_INDIVIDUAL;
    // SPEEDUP用3条激光箭头，其他方块用4条边
    int needed = (m_BlockType == 3) ? 3 : 4;
    while(m_LaserIds.size() < needed)
        m_LaserIds.push_back(Server()->SnapNewId());
    while(m_LaserIds.size() > needed)
    {
        Server()->SnapFreeId(m_LaserIds.back());
        m_LaserIds.pop_back();
    }
}

void CBuilderBlock::SetStateAsMember()
{
    if(IsMarkedForDestroy())
        return;

    m_RenderState = RENDER_AS_MEMBER;
    // 成员不渲染，释放所有LaserIds
    for(int id : m_LaserIds)
        Server()->SnapFreeId(id);
    m_LaserIds.clear();
}

void CBuilderBlock::SetStateAsLeader(const std::vector<std::pair<vec2, vec2>>& Edges)
{
    (void)Edges;
    m_RenderState = RENDER_AS_LEADER;
}
void CBuilderBlock::DrawCustomOutline(int SnappingClient, const std::vector<std::pair<vec2, vec2>>& edges)
{    
    if(edges.empty())
        return;

    // 不同队伍可能需要不同轮廓边数，按需扩容
    while(m_LaserIds.size() < edges.size())
        m_LaserIds.push_back(Server()->SnapNewId());
    
    int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);    
  
    // 根据当前方块（组长）的类型获取配置  
    const BlockTypeConfig* config = GetBlockTypeConfig(m_BlockType);  
    int laserType = config ? config->laserType : LASERTYPE_DOOR;  
    int color = config ? config->color : 0;  
    
    for(size_t i = 0; i < edges.size(); ++i)    
    {    
        const auto& edge = edges[i];  
          
        if(NetworkClippedLine(SnappingClient, edge.first, edge.second))
            continue;
        GameServer()->SnapLaserObject(    
            CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),    
            m_LaserIds[i],    
            edge.first,  
            edge.second,  
            Server()->Tick(),    
            -1,    
            laserType,  // 使用组长方块的激光类型  
            0,    
            color       // 使用组长方块的颜色  
        );    
    }    
}

const BlockTypeConfig* CBuilderBlock::GetBlockTypeConfig(int blockType)  
{  
    if(blockType < 0 || blockType >= s_NumBlockTypes)  
        return nullptr;  
    return &s_BlockConfigs[blockType];  
}

void CSpeedupBlockBehavior::OnTick(CBuilderBlock* pBlock, CGameWorld* pGameWorld)
{
	if(!pBlock || !pGameWorld)
		return;
	vec2 Dir = direction(pBlock->GetAngle());
	float Force = pBlock->GetForce() / 50.0f;

	for(CCharacter *pChar = (CCharacter *)pGameWorld->FindFirst(CGameWorld::ENTTYPE_CHARACTER);
		pChar; pChar = (CCharacter *)pChar->TypeNext())
	{
		if(!pChar->IsAlive())
			continue;
		if(distance(pChar->GetPos(), pBlock->GetPos()) < 28.0f)
		{
			// 队伍隔离：只加速同队玩家
			if(pBlock->GetOwnerId() >= 0)
			{
				CGameControllerBuilder* pCtrl = (CGameControllerBuilder*)pGameWorld->GameServer()->m_pController;
				if(pCtrl && !pCtrl->IsBlockVisibleTo(pBlock->GetOwnerId(), pChar->GetPlayer()->GetCid()))
					continue;
			}
			pChar->AddVelocity(Dir * Force);
		}
	}
}

void CSpeedupBlockBehavior::OnPlayerTouch(CBuilderBlock* pBlock, CCharacter* pCharacter)
{
	// 加速通过OnTick持续生效，无需OnPlayerTouch
}

void CFreezeBlockBehavior::OnTick(CBuilderBlock* pBlock, CGameWorld* pGameWorld)
{
    // 冰冻逻辑已移至 CGameControllerBuilder::Tick() 中集中处理
    // 从"每个冰冻方块遍历所有角色"改为"遍历角色一次，查网格附近冰冻方块"
}
  
void CFreezeBlockBehavior::OnPlayerTouch(CBuilderBlock* pBlock, CCharacter* pCharacter)  
{  
    // 冰冻玩家3秒  
    if(pCharacter->Freeze(3))  
    {  
        // 可选：发送冰冻消息给玩家  
        // GameServer()->SendChatTarget(pCharacter->GetPlayer()->GetCid(), "You have been frozen!");  
    }  
}

class CDoor* CBuilderBlock::GetDoorEntity()  
{  
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;  
    if(pController)  
    {  
        return pController->GetDoorForBlock(const_cast<CBuilderBlock*>(this));  
    }  
    return nullptr;  
}


