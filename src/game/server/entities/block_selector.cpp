#include "block_selector.h"  
#include <game/server/gamecontext.h>  
#include <game/server/player.h>  
#include <game/server/gamemodes/builder.h>  
#include <game/mapitems.h>  
#include "character.h"

const BlockTypeRenderConfig CBlockSelector::s_BlockConfigs[] = {  
    // BlockType 0: NOHOOK方块  
    {LASERTYPE_RIFLE, 0x0000FF, 0x00FF00, 1.0f, 1.0f, "NOHOOK"},  
    // BlockType 1: 示例新方块类型  
    {LASERTYPE_FREEZE, 0xFF0000, 0xFFFF00, 1.5f, 1.2f, "FREEZE"}, 
    // BlockType 2: HOOK方块  
    {LASERTYPE_SHOTGUN, 0x00FF00, 0x00FFFF, 1.0f, 1.0f, "HOOK"},
    {LASERTYPE_RIFLE, 0xFFFF00, 0xFFFFFF, 1.0f, 1.0f, "SPEEDUP"},
    {LASERTYPE_RIFLE, 0x66CCFF, 0xFFFFFF, 1.0f, 1.0f, "BLUEPRINT"},
};  
  
const int CBlockSelector::s_NumBlockTypes = sizeof(s_BlockConfigs) / sizeof(s_BlockConfigs[0]);
  
CBlockSelector::CBlockSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType) :  
    CPreviewableEntity(pGameWorld, CGameWorld::ENTTYPE_PICKUP, Pos, OwnerId, vec2(48, 48)),  
    m_RotationAngle(0.0f),  
    m_Scale(1.0f),  
    m_IsHovered(false),  
    m_BlockType(BlockType),  
    m_LastFireState(false)  
{  
    // 验证方块类型有效性  
    if(m_BlockType < 0 || m_BlockType >= s_NumBlockTypes)  
        m_BlockType = 0; // 默认为第一种类型  
      
    // 根据方块类型设置预览颜色  
    const BlockTypeRenderConfig& config = s_BlockConfigs[m_BlockType];  
    SetPreviewColor(config.normalColor);  
      
    // 设置为只对拥有者显示  
    SetShowToAllClients(false);  
      
    // 设置碰撞半径  
    m_ProximityRadius = 24.0f;  
}

CBlockSelector::~CBlockSelector()  
{  
    // 释放所有激光ID  
    for(int LaserId : m_LaserIds)  
    {  
        Server()->SnapFreeId(LaserId);  
    }  
}
  
void CBlockSelector::Tick()  
{  
    // 获取当前方块类型的配置  
    const BlockTypeRenderConfig* config = GetBlockConfig(m_BlockType);  
    if(!config)  
        return;  
      
    // 使用配置的旋转速度更新旋转角度  
    m_RotationAngle += 0.05f * config->rotationSpeed;  
    if(m_RotationAngle > 2.0f * pi)  
        m_RotationAngle -= 2.0f * pi;  
      
    // 检查鼠标悬停和点击  
    CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];  
    if(pPlayer && pPlayer->GetCharacter())  
    {  
        vec2 MousePos = CalculateMouseWorldPosition(pPlayer->GetCharacter());  
        bool WasHovered = m_IsHovered;  
        m_IsHovered = IsMouseOverEntity(MousePos);  
          
        if(WasHovered != m_IsHovered)  
        {  
            // 悬停状态发生变化，立即更新广播  
            CGameControllerBuilder *pController = (CGameControllerBuilder*)GameServer()->m_pController;  
            if(pController)  
            {  
                pController->SendImmediateBroadcast(m_OwnerId);  
            }  
        }  
          
        // 调整缩放  
        if(m_IsHovered)  
        {  
            m_Scale = minimum(m_Scale + 0.02f, 1.5f);  
              
            // 检测点击选择（使用边沿触发避免重复触发）  
            bool CurrentFireState = (pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1);  
            if(CurrentFireState && !m_LastFireState)  
            {  
                CGameControllerBuilder *pController = (CGameControllerBuilder*)GameServer()->m_pController;  
                if(pController)  
                {  
                    pController->OnBlockTypeSelected(m_OwnerId, m_BlockType);  
                    // 标记为销毁，而不是放置  
                    m_MarkedForDestroy = true;  
                    return;  
                }  
            }  
            m_LastFireState = CurrentFireState;  
        }  
        else  
        {  
            m_Scale = maximum(m_Scale - 0.02f, 1.0f);  
            m_LastFireState = (pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1);  
        }  
    }  
}
  
void CBlockSelector::Snap(int SnappingClient)  
{  
    if(NetworkClipped(SnappingClient))  
        return;  
      
    // 只对拥有者显示  
    if(SnappingClient != m_OwnerId)  
        return;  
      
    if(m_BlockType == 3)
    	DrawRotatingArrow(SnappingClient);
    else if(m_BlockType == 4)
	    DrawBlueprintIcon(SnappingClient);
    else
    	DrawRotatingCube(SnappingClient);
}  
  
void CBlockSelector::DrawRotatingCube(int SnappingClient)  
{  
    // 获取当前方块类型的配置  
    if(m_BlockType < 0 || m_BlockType >= s_NumBlockTypes)  
        return;  
      
    const BlockTypeRenderConfig& config = s_BlockConfigs[m_BlockType];  
      
    // 验证激光类型  
    if(config.laserType < 0 || config.laserType > LASERTYPE_PLASMA)  
    {  
        dbg_msg("block_selector", "Invalid laser type: %d", config.laserType);  
        return;  
    }  
      
    float CubeSize = 32.0f * m_Scale * config.cubeSize;  
    float HalfSize = CubeSize * 0.5f;  
      
    // 使用配置的旋转速度  
    float rotationAngle = m_RotationAngle * config.rotationSpeed;  
    float CosX = cos(rotationAngle);  
    float SinX = sin(rotationAngle);  
    float CosY = cos(rotationAngle * 0.7f);  
    float SinY = sin(rotationAngle * 0.7f);  
      
    // 定义8个顶点的3D坐标  
    struct vec3 { float x, y, z; };  
    vec3 Vertices3D[8] = {  
        {-HalfSize, -HalfSize, -HalfSize}, // 0: 左上前  
        {HalfSize, -HalfSize, -HalfSize},  // 1: 右上前  
        {HalfSize, HalfSize, -HalfSize},   // 2: 右下前  
        {-HalfSize, HalfSize, -HalfSize},  // 3: 左下前  
        {-HalfSize, -HalfSize, HalfSize},  // 4: 左上后  
        {HalfSize, -HalfSize, HalfSize},   // 5: 右上后  
        {HalfSize, HalfSize, HalfSize},    // 6: 右下后  
        {-HalfSize, HalfSize, HalfSize}    // 7: 左下后  
    };  
      
    // 应用旋转并投影到2D  
    vec2 Vertices[8];  
    for(int i = 0; i < 8; i++)  
    {  
        // Y轴旋转  
        float x = Vertices3D[i].x * CosY - Vertices3D[i].z * SinY;  
        float z = Vertices3D[i].x * SinY + Vertices3D[i].z * CosY;  
        float y = Vertices3D[i].y;  
          
        // X轴旋转  
        float y2 = y * CosX - z * SinX;  
        float z2 = y * SinX + z * CosX;  
          
        // 投影到2D（简单的正交投影）  
        Vertices[i] = m_Pos + vec2(x, y2);  
    }  
      
    // 确保有足够的激光ID（12条边）  
    while(m_LaserIds.size() < 12)  
    {  
        m_LaserIds.push_back(Server()->SnapNewId());  
    }  
      
    int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);  
      
    // 绘制正方体的12条边  
    int EdgePairs[12][2] = {  
        // 前面4条边  
        {0, 1}, {1, 2}, {2, 3}, {3, 0},  
        // 后面4条边  
        {4, 5}, {5, 6}, {6, 7}, {7, 4},  
        // 连接前后的4条边  
        {0, 4}, {1, 5}, {2, 6}, {3, 7}  
    };  
      
    for(int i = 0; i < 12; i++)  
    {  
        int StartVertex = EdgePairs[i][0];  
        int EndVertex = EdgePairs[i][1];  
          
        GameServer()->SnapLaserObject(  
            CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),  
            m_LaserIds[i],  
            Vertices[StartVertex],  
            Vertices[EndVertex],  
            Server()->Tick(),  
            -1,  
            config.laserType,  // 使用配置的激光类型  
            0,  
            m_IsHovered ? config.hoverColor : config.normalColor  // 使用配置的颜色  
        );  
    }  
}
void CBlockSelector::DrawRotatingArrow(int SnappingClient)
{
	if(m_BlockType < 0 || m_BlockType >= s_NumBlockTypes)
		return;
	const BlockTypeRenderConfig& config = s_BlockConfigs[m_BlockType];
	float ArrowLen = 20.0f * m_Scale;
	float HalfWing = 14.0f * m_Scale;
	vec2 Dir = direction(m_RotationAngle);
	vec2 Perp = vec2(-Dir.y, Dir.x);

	// 三道激光共享顶点，张角~70度
	vec2 Vertex = m_Pos + Dir * (14.0f * m_Scale);
	vec2 LeftWing = m_Pos + Perp * (12.0f * m_Scale);
	vec2 RightWing = m_Pos - Perp * (12.0f * m_Scale);
	vec2 Back = m_Pos - Dir * (18.0f * m_Scale);

	while(m_LaserIds.size() < 3)
		m_LaserIds.push_back(Server()->SnapNewId());

	int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);

	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserIds[0], Vertex, LeftWing, Server()->Tick(), -1,
		config.laserType, 0, m_IsHovered ? config.hoverColor : config.normalColor);
	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserIds[1], Vertex, RightWing, Server()->Tick(), -1,
		config.laserType, 0, m_IsHovered ? config.hoverColor : config.normalColor);
	GameServer()->SnapLaserObject(
		CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
		m_LaserIds[2], Vertex, Back, Server()->Tick(), -1,
		config.laserType, 0, m_IsHovered ? config.hoverColor : config.normalColor);
}

void CBlockSelector::DrawBlueprintIcon(int SnappingClient)
{
	if(m_BlockType < 0 || m_BlockType >= s_NumBlockTypes)
		return;
	const BlockTypeRenderConfig& config = s_BlockConfigs[m_BlockType];
	const int Color = m_IsHovered ? config.hoverColor : config.normalColor;
	const float S = m_Scale;
	const vec2 aCorners[4] = {
		m_Pos + vec2(-18.0f, -22.0f) * S,
		m_Pos + vec2(12.0f, -22.0f) * S,
		m_Pos + vec2(20.0f, -14.0f) * S,
		m_Pos + vec2(20.0f, 22.0f) * S,
	};
	const vec2 BottomLeft = m_Pos + vec2(-18.0f, 22.0f) * S;
	const vec2 FoldA = m_Pos + vec2(12.0f, -22.0f) * S;
	const vec2 FoldB = m_Pos + vec2(12.0f, -14.0f) * S;
	const vec2 FoldC = m_Pos + vec2(20.0f, -14.0f) * S;

	while(m_LaserIds.size() < 9)
		m_LaserIds.push_back(Server()->SnapNewId());

	int Ver = GameServer()->GetClientVersion(SnappingClient);
	CSnapContext Ctx(Ver, Server()->IsSixup(SnappingClient), SnappingClient);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[0], aCorners[0], aCorners[1], Server()->Tick(), -1, config.laserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[1], aCorners[1], aCorners[2], Server()->Tick(), -1, config.laserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[2], aCorners[2], aCorners[3], Server()->Tick(), -1, config.laserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[3], aCorners[3], BottomLeft, Server()->Tick(), -1, config.laserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[4], BottomLeft, aCorners[0], Server()->Tick(), -1, config.laserType, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[5], FoldA, FoldB, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[6], FoldB, FoldC, Server()->Tick(), -1, LASERTYPE_SHOTGUN, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[7], m_Pos + vec2(-9.0f, -2.0f) * S, m_Pos + vec2(10.0f, -2.0f) * S, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
	GameServer()->SnapLaserObject(Ctx, m_LaserIds[8], m_Pos + vec2(-9.0f, 10.0f) * S, m_Pos + vec2(14.0f, 10.0f) * S, Server()->Tick(), -1, LASERTYPE_RIFLE, 0, Color);
}

void CBlockSelector::OnPreviewUpdate(vec2 MousePos)  
{  
    // 不执行任何操作，保持固定位置  
    // 重写此方法以阻止默认的鼠标跟随行为  
}

const char* CBlockSelector::GetBlockTypeName(int blockType)  
{  
    if(blockType < 0 || blockType >= s_NumBlockTypes)  
        return "Unknown";  
    return s_BlockConfigs[blockType].name;  
}  
  
const BlockTypeRenderConfig* CBlockSelector::GetBlockConfig(int blockType)  
{  
    if(blockType < 0 || blockType >= s_NumBlockTypes)  
        return nullptr;  
    return &s_BlockConfigs[blockType];  
}
