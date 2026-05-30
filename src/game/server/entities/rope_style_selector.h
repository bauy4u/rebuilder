#ifndef GAME_SERVER_ENTITIES_ROPE_STYLE_SELECTOR_H
#define GAME_SERVER_ENTITIES_ROPE_STYLE_SELECTOR_H

#include "previewable_entity.h"

#include <vector>

class CRopeStyleSelector : public CPreviewableEntity
{
	float m_RotationAngle;
	float m_Scale;
	bool m_IsHovered;
	bool m_LastFireState;
	int m_Style;
	std::vector<int> m_LaserIds;

public:
	CRopeStyleSelector(CGameWorld *pGameWorld, vec2 Pos, int OwnerId, int Style);
	~CRopeStyleSelector() override;

	void Tick() override;
	void Snap(int SnappingClient) override;
	void OnPreviewUpdate(vec2 MousePos) override {}

	void SetHovered(bool Hovered) { m_IsHovered = Hovered; }
	bool IsHovered() const { return m_IsHovered; }
	int GetStyle() const { return m_Style; }

private:
	int GetLaserType() const;
	int GetColor() const;
	void DrawPreview(int SnappingClient);
};

#endif // GAME_SERVER_ENTITIES_ROPE_STYLE_SELECTOR_H
