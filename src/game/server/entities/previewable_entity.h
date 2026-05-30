#ifndef GAME_SERVER_ENTITIES_PREVIEWABLE_ENTITY_H  
#define GAME_SERVER_ENTITIES_PREVIEWABLE_ENTITY_H  
  
#include <game/server/entity.h>  
  
class CPreviewableEntity : public CEntity  
{  
public:  
    enum EPreviewState  
    {  
        STATE_PREVIEW,  
        STATE_PLACED  
    };  
  
protected:  
    EPreviewState m_State;  
    int m_OwnerId;  
    vec2 m_PreviewSize;  
    int m_LaserIds[4]; // 边框激光ID  
      
    // 可配置的预览参数  
    int m_PreviewColor;  
    bool m_ShowToAllClients; // 是否对所有客户端显示预览  
    bool m_AllowReEdit;  
      
    // 冷却和状态管理  
    bool m_IsReEditing;  
    int m_LastClickTick;  
    int m_ClickCooldown;  
    int m_LastPlacedTick;  
    int m_PlaceCooldown;  
  
public:  
    CPreviewableEntity(CGameWorld *pGameWorld, int ObjType, vec2 Pos, int OwnerId, vec2 PreviewSize);  
    virtual ~CPreviewableEntity();  
      
    void Reset() override;  
    void Tick() override;  
    void Snap(int SnappingClient) override;  
      
    // 预览相关虚函数  
    virtual bool CanPlaceAt(vec2 Pos);  
    virtual void OnPlaced() {}  
    virtual void OnPreviewUpdate(vec2 MousePos);  
    virtual void OnPreviewDestroy() {}  
    virtual void OnReEditStarted() {}  
    virtual void SaveCurrentState() {}  
    virtual void RestoreState() {}  
      
    // 状态管理  
    void ConfirmPlacement();  
    void CancelPreview();  
      
    // 获取器  
    bool IsPreview() const { return m_State == STATE_PREVIEW; }  
    bool IsPlaced() const { return m_State == STATE_PLACED; }
	void SetState(EPreviewState State) { m_State = State; }  
    int GetOwnerId() const { return m_OwnerId; }  
    vec2 GetPreviewSize() const { return m_PreviewSize; }  
    void SetPlaceCooldown(int Cooldown) { m_PlaceCooldown = Cooldown; }  
    int GetPlaceCooldown() const { return m_PlaceCooldown; }  
    bool IsEntityValid() ;
      
    // 配置方法  
    void SetPreviewColor(int Color) { m_PreviewColor = Color; }  
    void SetShowToAllClients(bool Show) { m_ShowToAllClients = Show; }  
    void SetAllowReEdit(bool Allow) { m_AllowReEdit = Allow; }  
    bool CanReEdit() const { return m_AllowReEdit; }  
  
protected:  
    // 内部辅助方法  
    void DrawPreviewBorder(int SnappingClient);  
	int PreviewAwareLaserType(bool Preview, int PlacedType) const;
    bool IsValidOwner();  
    vec2 CalculateMouseWorldPosition(class CCharacter *pCharacter);  
    bool IsMouseOverEntity(vec2 MousePos);  
    void EnterReEditMode();  
    void DrawEditableBorder(int SnappingClient);  
};  
  
#endif
