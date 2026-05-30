#include "previewable_entity.h"
#include "character.h"
#include <game/server/gamemodes/builder.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

CPreviewableEntity::CPreviewableEntity(CGameWorld *pGameWorld, int ObjType, vec2 Pos, int OwnerId, vec2 PreviewSize) :
	CEntity(pGameWorld, ObjType, Pos),
	m_State(STATE_PREVIEW),
	m_OwnerId(OwnerId),
	m_PreviewSize(PreviewSize),
	m_PreviewColor(0),
	m_ShowToAllClients(false),
	m_AllowReEdit(true),
	m_LastClickTick(0),
	m_IsReEditing(false),
	m_LastPlacedTick(0),
	m_PlaceCooldown(Server()->TickSpeed() * 3), // 3秒冷却
	m_ClickCooldown(Server()->TickSpeed() / 2)
{
	// 为边框激光分配ID
	for(int i = 0; i < 4; i++)
		m_LaserIds[i] = Server()->SnapNewId();

	GameWorld()->InsertEntity(this);
}

CPreviewableEntity::~CPreviewableEntity()
{
	// 释放激光ID
	for(int i = 0; i < 4; i++)
		Server()->SnapFreeId(m_LaserIds[i]);
}

void CPreviewableEntity::Reset()  
{  
    if(this && m_State == STATE_PREVIEW)  
    {  
        CancelPreview();  
    }  
}  

bool CPreviewableEntity::CanPlaceAt(vec2 Pos)
{
	// 检查是否超出地图边界
	if(GameLayerClipped(Pos))
		return false;

	// 检查预览区域是否与固体方块重叠
	vec2 HalfSize = m_PreviewSize * 0.5f;

	// 检查四个角点是否在固体方块中
	vec2 Corners[4] = {
		Pos + vec2(-HalfSize.x, -HalfSize.y),
		Pos + vec2(HalfSize.x, -HalfSize.y),
		Pos + vec2(HalfSize.x, HalfSize.y),
		Pos + vec2(-HalfSize.x, HalfSize.y)};

	for(int i = 0; i < 4; i++)
	{
		if(Collision()->CheckPoint(Corners[i]))
			return false;
	}

	return true;
}

void CPreviewableEntity::OnPreviewUpdate(vec2 MousePos)
{
	if(m_State != STATE_PREVIEW)
		return;

	// 检查位置是否有显著变化（避免微小抖动）
	if(distance(m_Pos, MousePos) < 8.0f)
		return;

	// 限制预览位置不能进入墙壁
	if(CanPlaceAt(MousePos))
		m_Pos = MousePos;
}

void CPreviewableEntity::Tick()  
{  
    if(m_State == STATE_PREVIEW)  
    {  
        // 验证拥有者是否仍然有效  
         if(!IsValidOwner())    
        {    
            CancelPreview();    
            return;    
        }  
  
        CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];  
        if(pPlayer && pPlayer->GetCharacter())  
        {  
            // 获取真实的鼠标位置并更新预览位置  
            vec2 MouseWorldPos = CalculateMouseWorldPosition(pPlayer->GetCharacter());  
            OnPreviewUpdate(MouseWorldPos);  
  
            // 检查放置冷却时间  
            if(Server()->Tick() - m_LastPlacedTick < m_PlaceCooldown)  
                return;  
  
            // 如果是重新编辑状态，需要等待鼠标释放后才能响应新的点击  
            if(m_IsReEditing)  
            {  
                // 检查鼠标是否已经释放  
                if(!(pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1))  
                {  
                    m_IsReEditing = false;  
                }  
                return; // 在重新编辑状态下不处理点击  
            }  
  
            // 检查鼠标左键点击确认放置  
            if(pPlayer->GetCharacter()->GetCore().m_Input.m_Fire & 1)  
            {  
                ConfirmPlacement();  
            }  
        }  
    }  
}

void CPreviewableEntity::DrawPreviewBorder(int SnappingClient)
{
	vec2 HalfSize = m_PreviewSize * 0.5f;
	vec2 Corners[4] = {
		m_Pos + vec2(-HalfSize.x, -HalfSize.y), // 左上
		m_Pos + vec2(HalfSize.x, -HalfSize.y), // 右上
		m_Pos + vec2(HalfSize.x, HalfSize.y), // 右下
		m_Pos + vec2(-HalfSize.x, HalfSize.y) // 左下
	};

	// 绘制4条边的激光 - 修复：使用三参数CSnapContext
	for(int i = 0; i < 4; i++)
	{
		int NextIndex = (i + 1) % 4;
		int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
		GameServer()->SnapLaserObject(
			CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
			m_LaserIds[i],
			Corners[i],
			Corners[NextIndex],
			Server()->Tick(),
			-1,
			LASERTYPE_SHOTGUN,
			0,
			m_PreviewColor);
	}
}

int CPreviewableEntity::PreviewAwareLaserType(bool Preview, int PlacedType) const
{
	if(!Preview)
		return PlacedType;
	if(PlacedType == LASERTYPE_RIFLE)
		return LASERTYPE_SHOTGUN;
	if(PlacedType == LASERTYPE_SHOTGUN)
		return LASERTYPE_RIFLE;
	return PlacedType;
}

void CPreviewableEntity::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient))
		return;

	if(m_State == STATE_PREVIEW)
	{
		if(!m_ShowToAllClients && SnappingClient != m_OwnerId)
			return;

		DrawPreviewBorder(SnappingClient);
	}
}

void CPreviewableEntity::ConfirmPlacement()  
{  
    if(m_State != STATE_PREVIEW)  
        return;  
  
    if(!CanPlaceAt(m_Pos))  
        return;  
  
    // 添加全局冷却检查  
    CGameControllerBuilder* pController = (CGameControllerBuilder*)GameServer()->m_pController;  
    if(pController)  
    {  
        // 检查全局冷却  
        if(Server()->Tick() - pController->GetPlayerSelectionExitTick(m_OwnerId) < Server()->TickSpeed() / 2)  
        {  
            return; // 阻止放置，0.5秒冷却  
        }  
    }  
  
    m_State = STATE_PLACED;  
    m_LastPlacedTick = Server()->Tick(); // 记录放置时间  
    OnPlaced(); // 调用子类的放置回调  
}

void CPreviewableEntity::CancelPreview()  
{  
    if(m_State != STATE_PREVIEW)  
        return;  
  
    // 添加虚函数表有效性检查  
    if(this && !m_MarkedForDestroy)  
    {  
        try   
        {  
            OnPreviewDestroy(); // 调用子类的清理回调  
        }  
        catch(...)  
        {  
            // 捕获任何异常，防止崩溃  
            dbg_msg("previewable_entity", "Exception in OnPreviewDestroy for entity %p", this);  
        }  
    }  
      
    m_MarkedForDestroy = true; // 标记为销毁  
}

bool CPreviewableEntity::IsValidOwner()
{
	if(m_OwnerId < 0 || m_OwnerId >= MAX_CLIENTS)
		return false;

	CPlayer *pPlayer = GameServer()->m_apPlayers[m_OwnerId];
	if(!pPlayer)
		return false;
	if(pPlayer->GetCharacter() && pPlayer->GetCharacter()->IsAlive())
		return true;

	CGameControllerBuilder *pController = (CGameControllerBuilder *)GameServer()->m_pController;
	return pController && pController->IsInSpectatorBuildMode(m_OwnerId);
}

vec2 CPreviewableEntity::CalculateMouseWorldPosition(CCharacter *pCharacter)  
{  
    if(!pCharacter)  
        return vec2(0, 0);  
      
    // 获取角色位置和鼠标目标位置  
    vec2 CharPos = pCharacter->GetPos();  
    vec2 MouseTarget = vec2(pCharacter->GetCore().m_Input.m_TargetX,  
                           pCharacter->GetCore().m_Input.m_TargetY);  
      
    // 获取玩家的相机信息  
    CPlayer *pPlayer = pCharacter->GetPlayer();  
    if(pPlayer && pPlayer->m_CameraInfo.m_HasCameraInfo)  
    {  
        // 使用相机信息转换目标位置到世界坐标  
        return pPlayer->m_CameraInfo.ConvertTargetToWorld(CharPos, MouseTarget);  
    }  
      
    // 回退到简单计算（无缩放补偿）  
    return CharPos + MouseTarget;  
}

bool CPreviewableEntity::IsMouseOverEntity(vec2 MousePos)
{
	vec2 HalfSize = m_PreviewSize * 0.5f;
	return (MousePos.x >= m_Pos.x - HalfSize.x &&
		MousePos.x <= m_Pos.x + HalfSize.x &&
		MousePos.y >= m_Pos.y - HalfSize.y &&
		MousePos.y <= m_Pos.y + HalfSize.y);
}

void CPreviewableEntity::EnterReEditMode()
{
	m_State = STATE_PREVIEW;
	m_IsReEditing = true;
	OnReEditStarted();
}

void CPreviewableEntity::DrawEditableBorder(int SnappingClient)
{
	vec2 HalfSize = m_PreviewSize * 0.5f;
	vec2 Corners[4] = {
		m_Pos + vec2(-HalfSize.x, -HalfSize.y),
		m_Pos + vec2(HalfSize.x, -HalfSize.y),
		m_Pos + vec2(HalfSize.x, HalfSize.y),
		m_Pos + vec2(-HalfSize.x, HalfSize.y)};

	// 使用黄色边框表示可编辑状态 - 修复：使用三参数CSnapContext
	for(int i = 0; i < 4; i++)
	{
		int NextIndex = (i + 1) % 4;
		int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
		GameServer()->SnapLaserObject(
			CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
			m_LaserIds[i],
			Corners[i],
			Corners[NextIndex],
			Server()->Tick(),
			-1,
			LASERTYPE_SHOTGUN,
			0,
			0xFFFF00 // 黄色边框
		);
	}
}

bool CPreviewableEntity::IsEntityValid() 
{  
    // 检查基本有效性  
    if(!this || m_MarkedForDestroy)  
        return false;  
          
    // 检查GameWorld是否还持有这个实体  
    if(!GameWorld())  
        return false;  
          
    return true;  
}
