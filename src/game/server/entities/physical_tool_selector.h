#ifndef GAME_SERVER_ENTITIES_PHYSICAL_TOOL_SELECTOR_H
#define GAME_SERVER_ENTITIES_PHYSICAL_TOOL_SELECTOR_H

#include "previewable_entity.h"

#include <vector>

class CPhysicalToolSelector : public CPreviewableEntity
{
	bool m_IsHovered;
	bool m_LastFireState;
	int m_Tool;
	vec2 m_BasePos;
	float m_RotationAngle;
	std::vector<int> m_vLaserIds;

	void EnsureLaserIds(int Count);
	vec2 RotateLocal(vec2 Local) const;
	void DrawWinchIcon(int SnappingClient);
	void DrawSeatIcon(int SnappingClient);
	void DrawThrusterIcon(int SnappingClient);
	void DrawWheelIcon(int SnappingClient);
	void DrawHingeIcon(int SnappingClient);
	void DrawSliderIcon(int SnappingClient);
	void DrawWeightIcon(int SnappingClient);
	void DrawRotorIcon(int SnappingClient);

public:
	CPhysicalToolSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Tool);
	~CPhysicalToolSelector() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void OnPreviewUpdate(vec2 MousePos) override {}

	bool IsHovered() const { return m_IsHovered; }
	int GetTool() const { return m_Tool; }
};

#endif // GAME_SERVER_ENTITIES_PHYSICAL_TOOL_SELECTOR_H
