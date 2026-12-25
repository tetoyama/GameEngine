// The editor's UI spring must settle without overshooting at any frame rate.
#include "../Source/GameApplication/Engine/Editor/UI/ModernImGui/MotionSpring.h"

#include <cstdio>

int main(){
	int failed = 0;
	for(const float frequency : { 18.0f, 20.0f, 24.0f, 26.0f }){
		for(const float fps : { 5.0f, 12.0f, 20.0f, 25.0f, 30.0f, 60.0f, 144.0f, 1000.0f }){
			float value = 0.0f, velocity = 0.0f, previous = 0.0f;
			bool ok = true;
			for(float time = 0.0f; time < 1.5f; time += 1.0f / fps){
				MImGui::StepSpring(value, velocity, 1.0f, frequency, 1.0f, 1.0f / fps);
				ok = ok && value >= previous - 0.001f && value <= 1.001f;
				previous = value;
			}
			ok = ok && value == 1.0f && velocity == 0.0f;
			if(!ok){ ++failed; std::printf("FAILED: %g Hz at %g FPS ends at %g\n", frequency, fps, value); }
		}
	}
	std::printf(failed ? "MotionSpringSmokeTest: %d failed\n" : "MotionSpringSmokeTest: passed\n", failed);
	return failed ? 1 : 0;
}
