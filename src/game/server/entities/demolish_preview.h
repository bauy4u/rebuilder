#ifndef GAME_SERVER_ENTITIES_DEMOLISH_PREVIEW_H  
#define GAME_SERVER_ENTITIES_DEMOLISH_PREVIEW_H  
  
#include "previewable_entity.h"  
  
class CDemolishPreview : public CPreviewableEntity  
{  
private:  
    class CBuilderBlock* m_pTargetBlock; // 当前瞄准的方块  
    class CBuilderWinch* m_pTargetWinch;
    class CBuilderSeat* m_pTargetSeat;
    class CBuilderThruster* m_pTargetThruster;
    class CBuilderWheel* m_pTargetWheel;
    class CBuilderSignal* m_pTargetSignal;
    class CBuilderRope* m_pTargetRope;
    class CBuilderWire* m_pTargetWire;
    vec2 m_MousePos;
    vec2 m_TargetPreviewPos;
    void DrawDiagonalLasers(int SnappingClient); 
  
public:  
    CDemolishPreview(CGameWorld *pGameWorld, vec2 Pos, int OwnerId);  
    ~CDemolishPreview();  
  
    // 重写基类方法  

    bool CanPlaceAt(vec2 Pos) override;  
    void OnPreviewUpdate(vec2 MousePos) override;  
    void OnPlaced() override; // 执行拆除操作  
    void Snap(int SnappingClient) override;
      
    // 拆除相关方法  
    CBuilderBlock* FindBlockAtPosition(vec2 Pos);  
    CBuilderWinch* FindWinchAtPosition(vec2 Pos);
    CBuilderSeat* FindSeatAtPosition(vec2 Pos);
    CBuilderThruster* FindThrusterAtPosition(vec2 Pos);
    CBuilderWheel* FindWheelAtPosition(vec2 Pos);
    CBuilderSignal* FindSignalAtPosition(vec2 Pos);
    CBuilderRope* FindRopeAtPosition(vec2 Pos, vec2 *pOutHit = nullptr);
    CBuilderWire* FindWireAtPosition(vec2 Pos, vec2 *pOutHit = nullptr);
    vec2 SnapToGrid(vec2 Position) const;  
};  
  
#endif
