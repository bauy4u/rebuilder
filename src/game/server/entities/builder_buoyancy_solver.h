#ifndef GAME_SERVER_ENTITIES_BUILDER_BUOYANCY_SOLVER_H
#define GAME_SERVER_ENTITIES_BUILDER_BUOYANCY_SOLVER_H

#include <base/vmath.h>

#include <vector>

struct SBuilderBuoyancyProbe
{
	vec2 m_Local;
	float m_Weight = 1.0f;
	float m_CellFill = 0.0f;
	float m_BelowFill = 0.0f;
	vec2 m_FlowDir = vec2(0.0f, 0.0f);
	float m_FlowFill = 0.0f;
	float m_FlowWeight = 0.0f;
};

struct SBuilderBuoyancyConfig
{
	float m_Gravity = 0.5f;
	float m_LiftScale = 1.0f;
	float m_DragScale = 1.0f;
	float m_MaxRiseSpeed = 3.2f;
	float m_LevelStrength = 1.0f;
	float m_FlowScale = 1.0f;
};

struct SBuilderBuoyancyState
{
	vec2 m_Vel = vec2(0.0f, 0.0f);
	float m_Angle = 0.0f;
	float m_AngularVel = 0.0f;
};

struct SBuilderBuoyancyResult
{
	bool m_Active = false;
	vec2 m_Vel = vec2(0.0f, 0.0f);
	float m_AngularVel = 0.0f;
	float m_Coverage = 0.0f;
};

class CBuilderBuoyancySolver
{
public:
	static SBuilderBuoyancyResult Solve(const SBuilderBuoyancyState &State, const std::vector<SBuilderBuoyancyProbe> &vProbes, const SBuilderBuoyancyConfig &Config);
};

#endif // GAME_SERVER_ENTITIES_BUILDER_BUOYANCY_SOLVER_H
