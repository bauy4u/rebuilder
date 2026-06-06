#ifndef GAME_SERVER_ENTITIES_BLOCK_SELECTOR_H  
#define GAME_SERVER_ENTITIES_BLOCK_SELECTOR_H  
  
#include "previewable_entity.h"  
  
struct BlockTypeRenderConfig {  
    int laserType;          // 激光类型  
    int normalColor;        // 正常状态颜色  
    int hoverColor;         // 悬停状态颜色  
    float rotationSpeed;    // 旋转速度倍数  
    float cubeSize;         // 正方体大小倍数  
    const char* name;       // 方块类型名称  
}; 

class CBlockSelector : public CPreviewableEntity  
{  
private:  
    float m_RotationAngle;  
    float m_Scale;  
    bool m_IsHovered;  
    int m_BlockType;  
    std::vector<int> m_LaserIds; 
    bool m_LastFireState; 
    static const BlockTypeRenderConfig s_BlockConfigs[];  
    static const int s_NumBlockTypes; 

      
public:  
    CBlockSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType = 0);  
    ~CBlockSelector();

    void Tick() override;  
    void Snap(int SnappingClient) override; 
    void OnPreviewUpdate(vec2 MousePos) override;  
      
    void SetHovered(bool Hovered) { m_IsHovered = Hovered; }  
    bool IsHovered() const { return m_IsHovered; }  
    int GetBlockType() const { return m_BlockType; }  
    static int GetNumBlockTypes() { return s_NumBlockTypes; }  
    static const char* GetBlockTypeName(int blockType);  
    static const BlockTypeRenderConfig* GetBlockConfig(int blockType);  
      
private:  
	void DrawRotatingArrow(int SnappingClient);
	void DrawBlueprintIcon(int SnappingClient);
    void DrawRotatingCube(int SnappingClient);  
    
};  
  
#endif
