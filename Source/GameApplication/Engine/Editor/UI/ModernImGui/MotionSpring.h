#pragma once

#include <algorithm>
#include <cmath>

// Damped spring used by the editor's small UI animations. Standard library only (Tests/MotionSpringSmokeTest.cpp).
namespace MImGui {

// Moves value towards target. One explicit step diverges once frequency * dt passes about 0.8 (a 24 Hz
// spring below 30 FPS: toggles and buttons flicker), so long frames are split into short steps.
inline void StepSpring(float& value, float& velocity, float target, float frequency, float dampingRatio, float dt){
	if(!(dt > 0.0f)) return;
	dt = (std::min)(dt, 0.25f);
	const int steps = (std::max)(1, static_cast<int>(std::ceil(frequency * dt / 0.25f)));
	const float step = dt / static_cast<float>(steps);
	for(int i = 0; i < steps; ++i){
		velocity += ((target - value) * frequency * frequency - 2.0f * dampingRatio * frequency * velocity) * step;
		value += velocity * step;
	}
	if(std::fabs(target - value) < 0.0005f && std::fabs(velocity) < 0.0005f * frequency){
		value = target;
		velocity = 0.0f;
	}
}

} // namespace MImGui
