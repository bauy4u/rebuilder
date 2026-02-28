#ifndef GAME_SERVER_ENTITIES_BUILDERPREVIEW_H  
#define GAME_SERVER_ENTITIES_BUILDERPREVIEW_H  
  
#include <game/server/entity.h>  
  
class CBuilderPreview : public CEntity  
{  
public:  
    CBuilderPreview(CGameWorld *pGameWorld, vec2 BaseCenter, int Owner, float InitialAngle);  
  
    void Reset() override;  
    void Tick() override;  
    void Snap(int SnappingClient) override;  
    void SwapClients(int Client1, int Client2) override;  
  
    void UpdatePosition(float Angle);  
    vec2 m_BaseCenter;  
  
private:  
    int m_Owner;  
    
    float m_Angle;  
    static const float PREVIEW_RADIUS;  
    static const int BLOCK_SIZE = 32;  
      
    vec2 AlignToGrid(vec2 Pos);  
};  
  
#endif