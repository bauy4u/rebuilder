#ifndef GAME_SERVER_ENTITIES_PHYSICAL_BLOCK_UTILS_H
#define GAME_SERVER_ENTITIES_PHYSICAL_BLOCK_UTILS_H

#include <base/math.h>
#include <base/vmath.h>
#include <engine/shared/config.h>

#include <algorithm>
#include <cmath>

static constexpr float PHYSICAL_BLOCK_FIXTURE_SKIN = 0.04f;

inline bool ShouldRunBuilderPhysicsTick(int Tick, int TickSpeed)
{
	const int Tps = std::clamp(g_Config.m_SvBuilderPhysicsTps, 1, maximum(TickSpeed, 1));
	if(Tps >= TickSpeed)
		return true;
	const int PrevBucket = ((Tick - 1) * Tps) / TickSpeed;
	const int CurBucket = (Tick * Tps) / TickSpeed;
	return CurBucket != PrevBucket;
}

inline float BuilderPhysicsStepScale(int TickSpeed)
{
	const int Tps = std::clamp(g_Config.m_SvBuilderPhysicsTps, 1, maximum(TickSpeed, 1));
	return Tps >= TickSpeed ? 1.0f : minimum((float)TickSpeed / (float)Tps, 2.0f);
}

inline bool IsFiniteVec(vec2 Value)
{
	return std::isfinite(Value.x) && std::isfinite(Value.y);
}

inline vec2 ClampVectorLength(vec2 Value, float MaxLength)
{
	const float Len = length(Value);
	if(!std::isfinite(Len) || Len <= MaxLength || Len <= 0.0001f)
		return Value;
	return Value * (MaxLength / Len);
}

inline vec2 ClampBuilderPhysicalVelocity(vec2 Vel)
{
	if(!IsFiniteVec(Vel))
		return vec2(0.0f, 0.0f);
	const float MaxSpeed = (float)std::clamp(g_Config.m_SvBuilderPhysicsMaxSpeed, 8, 64);
	const float MaxUpSpeed = (float)std::clamp(g_Config.m_SvBuilderPhysicsMaxUpSpeed, 4, 64);
	Vel = ClampVectorLength(Vel, MaxSpeed);
	Vel.y = maximum(Vel.y, -MaxUpSpeed);
	return Vel;
}

#endif // GAME_SERVER_ENTITIES_PHYSICAL_BLOCK_UTILS_H
