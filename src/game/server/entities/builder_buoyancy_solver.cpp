#include "builder_buoyancy_solver.h"

#include <algorithm>
#include <cmath>

static float NormalizeBuoyancyAngle(float Angle)
{
	constexpr float TwoPi = 6.28318530718f;
	while(Angle > 3.14159265359f)
		Angle -= TwoPi;
	while(Angle < -3.14159265359f)
		Angle += TwoPi;
	return Angle;
}

SBuilderBuoyancyResult CBuilderBuoyancySolver::Solve(const SBuilderBuoyancyState &State, const std::vector<SBuilderBuoyancyProbe> &vProbes, const SBuilderBuoyancyConfig &Config)
{
	SBuilderBuoyancyResult Result;
	Result.m_Vel = State.m_Vel;
	Result.m_AngularVel = State.m_AngularVel;
	if(vProbes.empty())
		return Result;

	float SampleWeight = 0.0f;
	float SubmergedWeight = 0.0f;
	float SurfaceWeight = 0.0f;
	float DragWeight = 0.0f;
	vec2 FlowForce(0.0f, 0.0f);
	float FlowWeight = 0.0f;

	for(const SBuilderBuoyancyProbe &Probe : vProbes)
	{
		const float Weight = std::max(Probe.m_Weight, 0.0f);
		if(Weight <= 0.0f)
			continue;

		const float CellFill = std::clamp(Probe.m_CellFill, 0.0f, 1.0f);
		const float BelowFill = std::clamp(Probe.m_BelowFill, 0.0f, 1.0f);
		const float SurfaceSupport = BelowFill * (1.0f - CellFill);
		SubmergedWeight += CellFill * Weight;
		SurfaceWeight += SurfaceSupport * Weight;
		DragWeight += std::max(CellFill, SurfaceSupport * 0.65f) * Weight;
		SampleWeight += Weight;

		const float ProbeFlowWeight = std::max(Probe.m_FlowWeight, 0.0f);
		if(ProbeFlowWeight > 0.0f)
		{
			const float FlowFill = std::clamp(Probe.m_FlowFill, 0.0f, 1.0f);
			FlowForce += Probe.m_FlowDir * (0.18f + 0.18f * FlowFill) * ProbeFlowWeight;
			FlowWeight += ProbeFlowWeight;
		}
	}

	if(SampleWeight <= 0.0f)
		return Result;

	const float SupportCoverage = std::clamp(SurfaceWeight / SampleWeight, 0.0f, 1.0f);
	const float SubmergedCoverage = std::clamp(SubmergedWeight / SampleWeight, 0.0f, 1.0f);
	const float Coverage = std::clamp(DragWeight / SampleWeight, 0.0f, 1.0f);
	if(Coverage <= 0.0f && FlowWeight <= 0.0f)
		return Result;

	Result.m_Active = true;
	Result.m_Coverage = Coverage;

	if(FlowWeight > 0.0f)
		Result.m_Vel += FlowForce / FlowWeight * std::max(Config.m_FlowScale, 0.0f);

	const float LiftScale = std::max(Config.m_LiftScale, 0.0f);
	// A full freeze tile is treated as water, so both surface support and true
	// submersion must beat gravity. Otherwise blocks only fall more slowly.
	const float Buoyancy = std::clamp((SubmergedCoverage * 1.24f + SupportCoverage * 1.18f) * LiftScale, 0.0f, 1.38f);
	if(Buoyancy > 0.0f)
	{
		Result.m_Vel.y -= Config.m_Gravity * Buoyancy;
		const float MaxRiseSpeed = std::max(Config.m_MaxRiseSpeed, 0.0f);
		if(MaxRiseSpeed > 0.0f && Result.m_Vel.y < -MaxRiseSpeed)
			Result.m_Vel.y = -MaxRiseSpeed;
	}

	const float DragScale = std::max(Config.m_DragScale, 0.0f);
	Result.m_Vel.x *= std::clamp(1.0f - 0.052f * Coverage * DragScale, 0.88f, 1.0f);
	Result.m_Vel.y *= std::clamp(1.0f - 0.10f * Coverage * DragScale, 0.78f, 1.0f);
	if(Result.m_Vel.y < 0.0f)
		Result.m_Vel.y *= std::clamp(1.0f - 0.06f * Coverage * DragScale, 0.86f, 1.0f);

	if(Coverage > 0.12f && Config.m_LevelStrength > 0.0f)
	{
		constexpr float Pi = 3.14159265359f;
		const float LevelTarget = std::round(State.m_Angle / Pi) * Pi;
		const float LevelDelta = NormalizeBuoyancyAngle(LevelTarget - State.m_Angle);
		Result.m_AngularVel += std::clamp(LevelDelta * 0.0022f * Coverage * Config.m_LevelStrength, -0.0055f, 0.0055f);
	}
	Result.m_AngularVel *= std::clamp(1.0f - (0.24f * Coverage + 0.08f * SupportCoverage) * DragScale, 0.60f, 1.0f);
	return Result;
}
