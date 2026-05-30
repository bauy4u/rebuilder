#ifndef GAME_SERVER_ENTITIES_TOOL_CATEGORY_SELECTOR_H
#define GAME_SERVER_ENTITIES_TOOL_CATEGORY_SELECTOR_H

#include "previewable_entity.h"

#include <vector>

class CToolCategorySelector : public CPreviewableEntity
{
	bool m_IsHovered;
	bool m_LastFireState;
	int m_Category;
	vec2 m_BasePos;
	float m_RotationAngle;
	std::vector<int> m_vLaserIds;

	void EnsureLaserIds(int Count);
	vec2 RotateLocal(vec2 Local) const;
	void DrawIcon(int SnappingClient);

public:
	CToolCategorySelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Category);
	~CToolCategorySelector() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void OnPreviewUpdate(vec2 MousePos) override {}

	bool IsHovered() const { return m_IsHovered; }
	int GetCategory() const { return m_Category; }
};

#endif // GAME_SERVER_ENTITIES_TOOL_CATEGORY_SELECTOR_H
