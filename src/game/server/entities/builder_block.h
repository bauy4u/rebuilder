#ifndef GAME_SERVER_ENTITIES_BUILDER_BLOCK_H
#define GAME_SERVER_ENTITIES_BUILDER_BLOCK_H

#include "previewable_entity.h"
#include <vector>
#include <utility> // 用于 std::pair
#include <functional>  
#include <memory>  
#include "door.h"

class CBuilderBlock; // 前向声明  
class CGameWorld;  
class CCharacter; 

class IBlockBehavior  
{  
public:  
    virtual ~IBlockBehavior() = default;  
    virtual void OnTick(CBuilderBlock* pBlock, CGameWorld* pGameWorld) = 0;  
    virtual void OnPlayerTouch(CBuilderBlock* pBlock, CCharacter* pCharacter) = 0;  
};  
  
// NOHOOK方块行为（无特殊行为）  
class CNohookBlockBehavior : public IBlockBehavior  
{  
public:  
    void OnTick(CBuilderBlock* pBlock, CGameWorld* pGameWorld) override {}  
    void OnPlayerTouch(CBuilderBlock* pBlock, CCharacter* pCharacter) override {}  
};  
  
// FREEZE方块行为  
class CFreezeBlockBehavior : public IBlockBehavior  
{  
public:  
    void OnTick(CBuilderBlock* pBlock, CGameWorld* pGameWorld) override;  
    void OnPlayerTouch(CBuilderBlock* pBlock, CCharacter* pCharacter) override;  
};

// SPEEDUP方块行为
class CSpeedupBlockBehavior : public IBlockBehavior
{
public:
	void OnTick(CBuilderBlock* pBlock, CGameWorld* pGameWorld) override;
	void OnPlayerTouch(CBuilderBlock* pBlock, CCharacter* pCharacter) override;
};

struct BlockTypeConfig {  
    int id;  
    const char* name;  
    const char* description;  
    int tileType;           // 碰撞层瓦片类型  
    bool hasCollision;      // 是否有碰撞  
    int laserType;          // 渲染激光类型  
    int color;              // 方块颜色  
    std::function<std::unique_ptr<IBlockBehavior>()> behaviorFactory; // 行为工厂函数  
};

enum EBuilderBlockType
{
	BUILDER_BLOCK_NOHOOK = 0,
	BUILDER_BLOCK_FREEZE = 1,
	BUILDER_BLOCK_HOOK = 2,
	BUILDER_BLOCK_SPEEDUP = 3,
	BUILDER_BLOCK_WEIGHT_PLATE = 4,
};

struct AdjacentResult {
    CBuilderBlock* Blocks[4];
    int Count;
};

class CBuilderBlock : public CPreviewableEntity
{
public:
    // 渲染状态枚举，决定方块如何渲染
    enum ERenderState
    {
        RENDER_INDIVIDUAL, // 作为一个独立的方块渲染
        RENDER_AS_LEADER,  // 作为组长，负责渲染整个组的轮廓
        RENDER_AS_MEMBER,  // 作为组成员，不渲染（由组长代劳）
    };

private:
    // 添加方块类型成员变量  
    int m_BlockType;  
    std::unique_ptr<IBlockBehavior> m_pBehavior; // 方块行为实例     
    // 添加静态配置数组  
    static const BlockTypeConfig s_BlockConfigs[];  
    static const int s_NumBlockTypes;
    // 碰撞相关
    bool m_HasCollision;
	float m_Angle;
	int m_Force;

    // 状态与缓存
    ERenderState m_RenderState;
    // 用于缓存轮廓边的坐标对，仅在组长(Leader)状态下使用
    std::vector<std::pair<vec2, vec2>> m_OutlineEdgeCache;

    // 内部绘制函数
    void DrawPlacedBlockLasers(int SnappingClient);
	void DrawSpeedupArrows(int SnappingClient);
    void DrawCustomOutline(int SnappingClient, const std::vector<std::pair<vec2, vec2>>& Edges);

public:
    // 动态管理的激光ID，以适应任意数量的边
    std::vector<int> m_LaserIds;

public:
    CBuilderBlock(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int BlockType = 0);  
    ~CBuilderBlock();

    // --- 重写基类方法 ---
    void Tick() override;
    void Snap(int SnappingClient) override;
    void OnPlaced() override;
    bool CanPlaceAt(vec2 Pos) override;
    void OnPreviewUpdate(vec2 MousePos) override;
    void Reset() override { m_MarkedForDestroy = true; }

    // --- 公共方法 ---

    // 查找相邻的方块，由 Controller 调用
    std::vector<CBuilderBlock*> FindAdjacentBlocks();
    AdjacentResult FindAdjacentBlocksFast();

    // 网格对齐与转换
    vec2 SnapToGrid(vec2 Position) const;
    int ConvertToGridX(float x) const;
    int ConvertToGridY(float y) const;
    vec2 ConvertFromGrid(int GridX, int GridY) const;

    // 碰撞检测
    bool CheckCharacterCollision(class CCharacter *pCharacter);

    // 获取器
    bool HasCollision() const { return m_HasCollision; }
    void SetCollision(bool Enable) { m_HasCollision = Enable; }
    bool IsMarkedForDestroy() const { return m_MarkedForDestroy; }

    // --- 状态设置方法 (由 Controller 调用) ---

    // 将方块设置为独立渲染状态
    void SetStateIndividual();
    // 将方块设置为合并组的成员（不渲染）
    void SetStateAsMember();
    // 将方块设置为合并组的组长，并提供要渲染的轮廓边
    void SetStateAsLeader(const std::vector<std::pair<vec2, vec2>>& Edges);

    int GetBlockType() const { return m_BlockType; }  
    static const BlockTypeConfig* GetBlockTypeConfig(int blockType);  
	void SetForce(int Force) { m_Force = Force; }
	int GetForce() const { return m_Force; }
	void SetAngle(float Angle) { m_Angle = Angle; }
	float GetAngle() const { return m_Angle; }
    static int GetNumBlockTypes() { return s_NumBlockTypes; }  
    void OnDoorDestroyed() { m_pDoorEntity = nullptr; }  

    class CDoor* GetDoorEntity();
    

    class CDoor* m_pDoorEntity;
};

#endif // GAME_SERVER_ENTITIES_BUILDER_BLOCK_H
