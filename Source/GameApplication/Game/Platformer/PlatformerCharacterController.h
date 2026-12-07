#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include "Engine/Scene/Component/CustomScriptComponent.h"
#include "Engine/Scene/Component/TransformComponent.h"
#include "Engine/Scene/Component/ColliderComponent.h"
#include "Engine/Scene/Component/CharacterControllerComponent.h"
#include "Engine/Scene/Component/CameraComponent.h"
#include "Game/Platformer/PlatformerMovementSettings.h"
#include "Game/Platformer/PlatformerSceneAccess.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

class PlatformerCharacterController : public CustomScriptComponent {
	BEGIN_REFLECT(PlatformerCharacterController)
		REFLECT_FIELD(float, maxGroundSpeed, 7.0f)
		REFLECT_FIELD(float, groundAcceleration, 36.0f)
		REFLECT_FIELD(float, groundDeceleration, 44.0f)
		REFLECT_FIELD(float, airAcceleration, 14.0f)
		REFLECT_FIELD(float, airTurnAcceleration, 24.0f)
		REFLECT_FIELD(float, rotationSpeed, 14.0f)
		REFLECT_FIELD(float, firstJumpVelocity, 7.6f)
		REFLECT_FIELD(float, secondJumpVelocity, 8.4f)
		REFLECT_FIELD(float, thirdJumpVelocity, 10.0f)
		REFLECT_FIELD(float, stompBounceVelocity, 8.2f)
		REFLECT_FIELD(float, coyoteTime, 0.12f)
		REFLECT_FIELD(float, jumpBufferTime, 0.14f)
		REFLECT_FIELD(float, gravityAscending, 20.0f)
		REFLECT_FIELD(float, gravityDescending, 31.0f)
		REFLECT_FIELD(float, apexGravityScale, 0.55f)
		REFLECT_FIELD(float, maxSlopeDegrees, 50.0f)
		REFLECT_FIELD(float, tripleJumpMinimumSpeed, 4.2f)
		REFLECT_FIELD(float, tripleJumpChainWindow, 0.32f)
		REFLECT_FIELD(float, wallProbeDistance, 0.62f)
		REFLECT_FIELD(float, wallContactGrace, 0.14f)
		REFLECT_FIELD(float, wallKickHorizontalVelocity, 7.2f)
		REFLECT_FIELD(float, wallKickVerticalVelocity, 8.8f)
		REFLECT_FIELD(float, killY, -14.0f)
		REFLECT_FIELD(int, maxHealth, 3)

public:
	YAML::Node encode() override {
		YAML::Node node;
		ENCODE_FIELDS(node);
		node["SelfLayerBit"] = selfLayerBit;
		node["Checkpoint"] = checkpointPosition;
		for(const auto& key : autopilot) node["Autopilot"].push_back(std::vector<float>(key.begin(), key.end()));
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override {
		DECODE_FIELDS(node);
		if(node["SelfLayerBit"]) selfLayerBit = node["SelfLayerBit"].as<uint32_t>();
		if(node["Checkpoint"]) checkpointPosition = node["Checkpoint"].as<Vector3>();
		// 検証用オートパイロット: [[time, x, z, jump], ...] (time は FixedUpdate 累積秒、x/z はカメラ相対入力)。
		autopilot.clear();
		if(node["Autopilot"] && node["Autopilot"].IsSequence()) {
			for(const auto& key : node["Autopilot"]) autopilot.push_back(key.as<std::array<float, 4>>());
		}
		ApplyReflectedSettings();
		return true;
	}

	void inspector(SceneContext* context) override {
		ImGui::Text("Platformer Character Controller");
		INSPECTOR_FIELDS();
		ImGui::Text("Input: %.2f, %.2f", capturedInputX, capturedInputZ);
		ImGui::Text("Grounded: %s", grounded ? "true" : "false");
		ImGui::Text("Jump Stage: %d", jumpStage);
		ImGui::Text("Vertical Velocity: %.2f", verticalVelocity);
		ImGui::Text("Health: %d / %d", health, maxHealth);
	}

	void OnStart() override {
		ApplyReflectedSettings();
		transform = GetComponentRef<TransformComponent>();
		collider = GetComponentRef<ColliderComponent>();
		ResolveCamera();

		if(auto* t = transform.TryGet()) {
			if(checkpointPosition.length() <= 0.0001f) checkpointPosition = t->position;
		}

		health = (std::max)(1, maxHealth);
		controlEnabled = true;
		cleared = false;
		grounded = false;
		wasGrounded = false;
		verticalVelocity = 0.0f;
		fallbackVelocity = Vector3();
		jumpStage = 0;
		jumpBufferTimer = 0.0f;
		coyoteTimer = 0.0f;
		wallGraceTimer = 0.0f;
		invulnerabilityTimer = 0.0f;
		controlLockTimer = 0.0f;
		fallRecoveryTimer = 0.0f;
		capturedInputX = 0.0f;
		capturedInputZ = 0.0f;
		previousJumpHeld = false;
		jumpReleaseQueued = false;
		respawning = false;
		autopilotTime = 0.0f;
		autopilotDone = false;
		autopilotAirborneChanges = 0;
		ConfigureRigidbody();
	}

	void OnUpdate(float dt) override {
		CaptureFrameInput();
	}

	void OnFixedUpdate(float dt) override {
		if(dt <= 0.0f) return;
		ApplyReflectedSettings();
		TickTimers(dt);

		auto* pose = transform.TryGet();
		if(!pose) return;

		if(pose->position.y < killY && !respawning) BeginFallRecovery();
		if(respawning) {
			fallRecoveryTimer -= dt;
			StopRigidbodyMotion();
			if(fallRecoveryTimer <= 0.0f) FinishFallRecovery();
			return;
		}

		if(!collider.IsValid()) collider = GetComponentRef<ColliderComponent>();
		auto* colliderComponent = collider.TryGet();
		physx::PxRigidDynamic* rigid = colliderComponent ? colliderComponent->pRigidbodyDynamic : nullptr;
		if(rigid) rigid->setActorFlag(physx::PxActorFlag::eDISABLE_GRAVITY, true);
		// ISSUE-062: an entity with a CharacterControllerComponent (and no dynamic capsule)
		// is moved by the PhysX character controller instead of a rigid body.
		CharacterControllerComponent* character = nullptr;
		if(!rigid) {
			if(!characterController.IsValid()) characterController = GetComponentRef<CharacterControllerComponent>();
			character = characterController.TryGet();
			if(character && !character->IsReady()) character = nullptr;
		}

		Vector3 velocity = fallbackVelocity;
		if(rigid) {
			const physx::PxVec3 current = rigid->getLinearVelocity();
			velocity = Vector3(current.x, current.y, current.z);
		}
		verticalVelocity = velocity.y;

		const Vector3 inputDirection = BuildCameraRelativeDirection();
		const bool hasInput = inputDirection.length() > 0.0001f;

		UpdateGroundProbe(*pose, velocity);
		UpdateWallProbe(*pose, inputDirection, velocity);
		UpdateTripleJumpLanding(inputDirection, velocity);

		if(jumpBufferTimer > 0.0f && controlEnabled && controlLockTimer <= 0.0f) {
			if(!grounded && wallGraceTimer > 0.0f && TryWallKick(inputDirection, velocity)) {
				jumpBufferTimer = 0.0f;
			} else if(coyoteTimer > 0.0f) {
				PerformGroundJump(inputDirection, velocity);
				jumpBufferTimer = 0.0f;
				if(!autopilot.empty()) LogAutopilot("jump", *pose);
			}
		}

		if(jumpReleaseQueued) {
			if(verticalVelocity > 0.0f && canCutJump) {
				verticalVelocity *= settings.variableJumpCut;
				canCutJump = false;
			}
			jumpReleaseQueued = false;
		}

		if(controlEnabled && controlLockTimer <= 0.0f) {
			UpdateHorizontalVelocity(inputDirection, hasInput, velocity, dt);
		} else {
			velocity.x = MoveTowards(velocity.x, 0.0f, settings.groundDeceleration * dt);
			velocity.z = MoveTowards(velocity.z, 0.0f, settings.groundDeceleration * dt);
		}

		if(grounded && groundDetachTimer <= 0.0f) {
			// Preserve the complete slope-tangent velocity. The previous min(projected.y,
			// -snap) always replaced a positive uphill component with a negative value,
			// so the capsule was driven into the ramp instead of travelling up it.
			const Vector3 projected = ProjectOnPlane(
				Vector3(velocity.x, 0.0f, velocity.z), groundNormal);
			velocity.x = projected.x;
			velocity.z = projected.z;
			verticalVelocity = projected.y - settings.groundSnapSpeed;
			// Ground snap: close a gap left by a crest or a step edge within one
			// fixed step, instead of letting gravity open an airborne window.
			if(groundGap > kGroundSnapMinimumGap) {
				verticalVelocity = (std::min)(verticalVelocity, -groundGap / dt);
			}
		} else {
			ApplyGravity(dt);
		}

		velocity.y = verticalVelocity;
		fallbackVelocity = velocity;
		if(rigid) {
			rigid->setLinearVelocity(physx::PxVec3(velocity.x, velocity.y, velocity.z));
			rigid->wakeUp();
		} else if(character) {
			// Move sweeps the capsule (steps, slopes, pushes) and writes the Transform.
			const uint8_t flags = character->Move(velocity * dt, dt);
			if((flags & PhysicsCharacterCollision_Above) && velocity.y > 0.0f) velocity.y = 0.0f;
			if(flags & PhysicsCharacterCollision_Sides) {
				// Keep only the horizontal speed the capsule could actually travel (walls).
				velocity.x = character->GetVelocity().x;
				velocity.z = character->GetVelocity().z;
			}
			fallbackVelocity = velocity;
		} else {
			// Scene start can precede PhysX actor creation by one or more ticks.
			// Preserve responsive controls until the actor becomes available.
			pose->position += velocity * dt;
		}

		if(hasInput && controlEnabled && controlLockTimer <= 0.0f) RotateToward(*pose, inputDirection, dt);
		if(!autopilot.empty()) TickAutopilot(*pose, dt);
		wasGrounded = grounded;
	}

	void OnStop() override {
		if(auto* component = collider.TryGet()) {
			if(component->pRigidbodyDynamic) {
				component->pRigidbodyDynamic->setActorFlag(physx::PxActorFlag::eDISABLE_GRAVITY, false);
			}
		}
	}

	void SetCheckpoint(const Vector3& position) { checkpointPosition = position; }
	const Vector3& GetCheckpoint() const { return checkpointPosition; }
	bool IsGrounded() const { return grounded; }
	bool IsDescending() const { return !grounded && verticalVelocity < -0.05f; }
	bool IsControlEnabled() const { return controlEnabled && controlLockTimer <= 0.0f && !respawning; }
	bool IsInvulnerable() const { return invulnerabilityTimer > 0.0f; }
	bool IsCleared() const { return cleared; }
	float GetVerticalVelocity() const { return verticalVelocity; }
	float GetHorizontalSpeed() const { return horizontalSpeed; }
	int GetJumpStage() const { return jumpStage; }
	int GetHealth() const { return health; }
	int GetMaxHealth() const { return (std::max)(1, maxHealth); }
	const Vector3& GetLastWallNormal() const { return lastWallNormal; }

	uint32_t GetJumpEventRevision() const { return jumpEventRevision; }
	uint32_t GetLandEventRevision() const { return landEventRevision; }
	uint32_t GetWallKickEventRevision() const { return wallKickEventRevision; }
	uint32_t GetStompEventRevision() const { return stompEventRevision; }
	uint32_t GetDamageEventRevision() const { return damageEventRevision; }
	uint32_t GetRespawnEventRevision() const { return respawnEventRevision; }

	void SetControlEnabled(bool enabled) {
		controlEnabled = enabled;
		if(!enabled) StopHorizontalMotion();
	}

	void BeginClear() {
		cleared = true;
		controlEnabled = false;
		controlLockTimer = 9999.0f;
		StopHorizontalMotion();
	}

	void ApplyStompBounce(float velocity = -1.0f) {
		verticalVelocity = velocity > 0.0f ? velocity : settings.stompBounceVelocity;
		fallbackVelocity.y = verticalVelocity;
		grounded = false;
		groundDetachTimer = 0.08f;
		canCutJump = false;
		jumpStage = 0;
		++stompEventRevision;
	}

	bool ApplyDamage(const Vector3& damageSource) {
		if(IsInvulnerable() || respawning || cleared) return false;
		auto* pose = transform.TryGet();
		if(!pose) return false;

		--health;
		invulnerabilityTimer = settings.invulnerabilityTime;
		controlLockTimer = settings.damageControlLock;
		controlEnabled = true;
		grounded = false;
		jumpStage = 0;

		Vector3 away = pose->position - damageSource;
		away.y = 0.0f;
		if(away.length() <= 0.0001f) away = Vector3(0.0f, 0.0f, -1.0f);
		away = away.normalize();
		fallbackVelocity = Vector3(
			away.x * settings.damageKnockbackHorizontal,
			settings.damageKnockbackVertical,
			away.z * settings.damageKnockbackHorizontal);
		if(auto* component = collider.TryGet()) {
			if(auto* rigid = component->pRigidbodyDynamic) {
				rigid->setLinearVelocity(physx::PxVec3(
					fallbackVelocity.x, fallbackVelocity.y, fallbackVelocity.z));
				rigid->wakeUp();
			}
		}
		verticalVelocity = settings.damageKnockbackVertical;
		++damageEventRevision;

		if(health <= 0) {
			health = (std::max)(1, maxHealth);
			BeginFallRecovery();
		}
		return true;
	}

private:
	void ApplyReflectedSettings() {
		settings.maxGroundSpeed = maxGroundSpeed;
		settings.groundAcceleration = groundAcceleration;
		settings.groundDeceleration = groundDeceleration;
		settings.airAcceleration = airAcceleration;
		settings.airTurnAcceleration = airTurnAcceleration;
		settings.rotationSpeed = rotationSpeed;
		settings.firstJumpVelocity = firstJumpVelocity;
		settings.secondJumpVelocity = secondJumpVelocity;
		settings.thirdJumpVelocity = thirdJumpVelocity;
		settings.stompBounceVelocity = stompBounceVelocity;
		settings.coyoteTime = coyoteTime;
		settings.jumpBufferTime = jumpBufferTime;
		settings.gravityAscending = gravityAscending;
		settings.gravityDescending = gravityDescending;
		settings.apexGravityScale = apexGravityScale;
		settings.maxSlopeDegrees = maxSlopeDegrees;
		settings.tripleJumpMinimumSpeed = tripleJumpMinimumSpeed;
		settings.tripleJumpChainWindow = tripleJumpChainWindow;
		settings.wallProbeDistance = wallProbeDistance;
		settings.wallContactGrace = wallContactGrace;
		settings.wallKickHorizontalVelocity = wallKickHorizontalVelocity;
		settings.wallKickVerticalVelocity = wallKickVerticalVelocity;
	}

	// 検証用: Autopilot の時刻 / 接地の変化 / 最終位置を "[autopilot] ..." でログへ出す (--play + 非対話起動で stderr に出る)。
	void TickAutopilot(const TransformComponent& pose, float dt) {
		if(grounded != wasGrounded) {
			if(!grounded) ++autopilotAirborneChanges;
			LogAutopilot(grounded ? "grounded" : "airborne", pose);
		}
		const float previous = autopilotTime;
		autopilotTime += dt;
		if(static_cast<int>(previous * 2.0f) != static_cast<int>(autopilotTime * 2.0f)) LogAutopilot("tick", pose);
		if(!autopilotDone && autopilotTime >= autopilot.back()[0]) {
			autopilotDone = true;
			// Summary for ExpectLog: how often support was lost over the whole timeline.
			// Grounding flicker (ISSUE-006) shows up as extra changes.
			char what[48];
			std::snprintf(what, sizeof(what), "done airborneChanges=%d", autopilotAirborneChanges);
			LogAutopilot(what, pose);
		}
	}

	void LogAutopilot(const char* what, const TransformComponent& pose) const {
		SceneContext* context = m_ref.GetScene();
		if(!context || !context->manager || !context->manager->debug) return;
		char line[192];
		std::snprintf(line, sizeof(line), "[autopilot] t=%.2f %s grounded=%d pos=(%.2f,%.2f,%.2f) n=(%.2f,%.2f,%.2f)",
			autopilotTime, what, grounded ? 1 : 0, pose.position.x, pose.position.y, pose.position.z,
			groundNormal.x, groundNormal.y, groundNormal.z);
		context->manager->debug->LOG_INFO(line);
	}

	void CaptureFrameInput() {
		capturedInputX = 0.0f;
		capturedInputZ = 0.0f;
		if(!autopilot.empty()) {
			const std::array<float, 4>* active = nullptr;
			for(const auto& key : autopilot) if(key[0] <= autopilotTime) active = &key;
			const bool jumpNow = active && (*active)[3] > 0.5f;
			if(active && !autopilotDone) {
				capturedInputX = (*active)[1];
				capturedInputZ = (*active)[2];
			}
			if(jumpNow && !previousJumpHeld) jumpBufferTimer = settings.jumpBufferTime;
			if(!jumpNow && previousJumpHeld) jumpReleaseQueued = true;
			previousJumpHeld = jumpNow;
			return;
		}
		if(IsKeyHeld('W') || IsKeyHeld(VK_UP)) capturedInputZ += 1.0f;
		if(IsKeyHeld('S') || IsKeyHeld(VK_DOWN)) capturedInputZ -= 1.0f;
		if(IsKeyHeld('D') || IsKeyHeld(VK_RIGHT)) capturedInputX += 1.0f;
		if(IsKeyHeld('A') || IsKeyHeld(VK_LEFT)) capturedInputX -= 1.0f;

		const bool jumpNow = IsKeyHeld(VK_SPACE);
		if(jumpNow && !previousJumpHeld) jumpBufferTimer = settings.jumpBufferTime;
		if(!jumpNow && previousJumpHeld) jumpReleaseQueued = true;
		previousJumpHeld = jumpNow;
	}

	bool IsKeyHeld(int keyCode) const {
		if(GetKey(keyCode)) return true;
		SceneContext* context = m_ref.GetScene();
		if(!context || !context->manager || !context->manager->hwnd) return false;
		HWND foreground = GetForegroundWindow();
		if(foreground != context->manager->hwnd && !IsChild(context->manager->hwnd, foreground)) return false;
		return (GetAsyncKeyState(keyCode) & 0x8000) != 0;
	}

	void ResolveCamera() {
		auto camera = PlatformerSceneAccess::FindFirst<CameraComponent>(m_ref.GetScene());
		cameraTransform = camera.IsValid()
			? ComponentRef<TransformComponent>(camera.GetEntityRef())
			: ComponentRef<TransformComponent>{};
	}

	Vector3 BuildCameraRelativeDirection() {
		Vector3 raw(capturedInputX, 0.0f, capturedInputZ);
		if(raw.length() <= 0.0001f) return {};
		raw = raw.normalize();

		if(!cameraTransform.IsValid()) ResolveCamera();
		if(auto* cameraPose = cameraTransform.TryGet()) {
			Vector3 forward = cameraPose->front();
			Vector3 right = cameraPose->right();
			forward.y = 0.0f;
			right.y = 0.0f;
			if(forward.length() > 0.0001f) forward = forward.normalize();
			if(right.length() > 0.0001f) right = right.normalize();
			const Vector3 result = forward * raw.z + right * raw.x;
			if(result.length() > 0.0001f) return result.normalize();
		}
		return raw;
	}

	void ConfigureRigidbody() {
		if(!collider.IsValid()) collider = GetComponentRef<ColliderComponent>();
		if(auto* component = collider.TryGet()) {
			if(component->pRigidbodyDynamic) {
				component->pRigidbodyDynamic->setActorFlag(physx::PxActorFlag::eDISABLE_GRAVITY, true);
				component->pRigidbodyDynamic->wakeUp();
			}
		}
	}

	void TickTimers(float dt) {
		jumpBufferTimer = (std::max)(0.0f, jumpBufferTimer - dt);
		coyoteTimer = (std::max)(0.0f, coyoteTimer - dt);
		wallGraceTimer = (std::max)(0.0f, wallGraceTimer - dt);
		tripleChainTimer = (std::max)(0.0f, tripleChainTimer - dt);
		invulnerabilityTimer = (std::max)(0.0f, invulnerabilityTimer - dt);
		controlLockTimer = (std::max)(0.0f, controlLockTimer - dt);
		groundDetachTimer = (std::max)(0.0f, groundDetachTimer - dt);
		sameWallBlockTimer = (std::max)(0.0f, sameWallBlockTimer - dt);
	}

	void UpdateGroundProbe(const TransformComponent& pose, const Vector3& velocity) {
		auto* physics = PlatformerSceneAccess::Physics(m_ref.GetScene());
		if(!physics) {
			grounded = false;
			return;
		}
		// `grounded` still holds the previous step's result here. Jumps, stomp
		// bounces and damage knockback clear it (or arm groundDetachTimer), so
		// "keep support" only applies to ordinary walking / slope following.
		const bool keepSupport = grounded && groundDetachTimer <= 0.0f;
		const float reach = keepSupport
			? (std::max)(settings.groundProbeDistance, settings.groundSnapDistance)
			: settings.groundProbeDistance;
		const PhysicsQueryHit hit = physics->Raycast(
			Vector3(pose.position.x, pose.position.y + settings.groundProbeStart, pose.position.z),
			Vector3(0.0f, -1.0f, 0.0f),
			settings.groundProbeStart + reach,
			selfLayerBit,
			m_ref);
		const float minNormalY = std::cos(settings.maxSlopeDegrees * DirectX::XM_PI / 180.0f);
		const bool validGround = hit.hit && hit.normal.y >= minNormalY;
		groundNormal = validGround
			? Vector3(hit.normal.x, hit.normal.y, hit.normal.z)
			: Vector3(0.0f, 1.0f, 0.0f);
		// Positive: the surface is below the foot by this much.
		groundGap = validGround ? hit.distance - settings.groundProbeStart : 0.0f;
		const bool withinContactReach = validGround && groundGap <= settings.groundProbeDistance;

		// Uphill locomotion legitimately has positive world-Y velocity. Compare the
		// measured velocity against the slope tangent expected from the current X/Z
		// motion instead of using a flat, fixed +1.0 threshold.
		const Vector3 horizontalVelocity(velocity.x, 0.0f, velocity.z);
		const Vector3 expectedTangent = validGround
			? ProjectOnPlane(horizontalVelocity, groundNormal)
			: Vector3();
		const float groundedUpwardLimit = (std::max)(1.0f, expectedTangent.y + 0.75f);
		if(keepSupport) {
			// Already supported: the upward velocity is our own slope-following
			// motion (e.g. arriving at a crest from a ramp), not a launch, so the
			// upward-velocity test would wrongly fling the character off the crest.
			// Within snap reach the character stays grounded and is pulled down.
			grounded = validGround;
		} else {
			grounded = withinContactReach &&
				groundDetachTimer <= 0.0f &&
				verticalVelocity <= groundedUpwardLimit;
		}
		if(!grounded) groundGap = 0.0f;
		if(grounded) coyoteTimer = settings.coyoteTime;
	}

	void UpdateWallProbe(const TransformComponent& pose, const Vector3& inputDirection, const Vector3& velocity) {
		if(grounded) {
			wallGraceTimer = 0.0f;
			lastWallNormal = Vector3();
			sameWallBlockTimer = 0.0f;
			return;
		}
		auto* physics = PlatformerSceneAccess::Physics(m_ref.GetScene());
		if(!physics) return;

		Vector3 velocityDirection(velocity.x, 0.0f, velocity.z);
		if(velocityDirection.length() > 0.0001f) velocityDirection = velocityDirection.normalize();
		const Vector3 candidates[6] = {
			inputDirection,
			velocityDirection,
			Vector3(1.0f, 0.0f, 0.0f),
			Vector3(-1.0f, 0.0f, 0.0f),
			Vector3(0.0f, 0.0f, 1.0f),
			Vector3(0.0f, 0.0f, -1.0f)
		};

		float bestDistance = settings.wallProbeDistance + 1.0f;
		Vector3 bestNormal;
		for(const Vector3& candidate : candidates) {
			if(candidate.length() <= 0.0001f) continue;
			const Vector3 direction = candidate.normalize();
			const PhysicsQueryHit hit = physics->Raycast(
				Vector3(pose.position.x, pose.position.y + settings.wallProbeHeight, pose.position.z),
				Vector3(direction.x, 0.0f, direction.z),
				settings.wallProbeDistance,
				selfLayerBit,
				m_ref);
			if(!hit.hit || std::abs(hit.normal.y) > 0.35f || hit.distance >= bestDistance) continue;
			bestDistance = hit.distance;
			bestNormal = Vector3(hit.normal.x, 0.0f, hit.normal.z).normalize();
		}
		if(bestNormal.length() > 0.0001f) {
			lastWallNormal = bestNormal;
			wallGraceTimer = settings.wallContactGrace;
		}
	}

	void UpdateTripleJumpLanding(const Vector3& inputDirection, const Vector3& velocity) {
		horizontalSpeed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
		if(grounded && !wasGrounded) {
			++landEventRevision;
			Vector3 currentDirection = inputDirection;
			if(currentDirection.length() <= 0.0001f) currentDirection = Vector3(velocity.x, 0.0f, velocity.z).normalize();
			const bool speedOkay = horizontalSpeed >= settings.tripleJumpMinimumSpeed;
			const bool directionOkay = lastJumpDirection.length() <= 0.0001f ||
				currentDirection.length() <= 0.0001f ||
				lastJumpDirection.dot(currentDirection) >= settings.tripleJumpDirectionDot;
			if(jumpStage > 0 && speedOkay && directionOkay) {
				tripleChainTimer = settings.tripleJumpChainWindow;
			} else {
				jumpStage = 0;
				tripleChainTimer = 0.0f;
			}
		} else if(grounded && tripleChainTimer <= 0.0f) {
			jumpStage = 0;
		}
	}

	void PerformGroundJump(const Vector3& inputDirection, Vector3& velocity) {
		Vector3 currentDirection = inputDirection;
		if(currentDirection.length() <= 0.0001f) currentDirection = Vector3(velocity.x, 0.0f, velocity.z).normalize();
		const float speed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
		const bool chained = tripleChainTimer > 0.0f &&
			speed >= settings.tripleJumpMinimumSpeed &&
			(lastJumpDirection.length() <= 0.0001f || currentDirection.length() <= 0.0001f ||
			 lastJumpDirection.dot(currentDirection) >= settings.tripleJumpDirectionDot);
		jumpStage = chained ? (std::min)(3, jumpStage + 1) : 1;
		verticalVelocity = jumpStage == 3 ? settings.thirdJumpVelocity
			: jumpStage == 2 ? settings.secondJumpVelocity
			: settings.firstJumpVelocity;
		lastJumpDirection = currentDirection;
		tripleChainTimer = 0.0f;
		coyoteTimer = 0.0f;
		grounded = false;
		groundDetachTimer = 0.08f;
		canCutJump = true;
		++jumpEventRevision;
	}

	bool TryWallKick(const Vector3& inputDirection, Vector3& velocity) {
		if(lastWallNormal.length() <= 0.0001f) return false;
		const bool sameWall = lastWallKickNormal.length() > 0.0001f &&
			lastWallKickNormal.dot(lastWallNormal) > 0.92f;
		if(sameWall && sameWallBlockTimer > 0.0f) return false;

		Vector3 kick = lastWallNormal * settings.wallKickHorizontalVelocity;
		if(inputDirection.length() > 0.0001f) kick += inputDirection * settings.wallKickInputInfluence;
		const float awaySpeed = kick.dot(lastWallNormal);
		if(awaySpeed < settings.wallKickHorizontalVelocity * 0.65f) {
			kick += lastWallNormal * (settings.wallKickHorizontalVelocity * 0.65f - awaySpeed);
		}
		velocity.x = kick.x;
		velocity.z = kick.z;
		verticalVelocity = settings.wallKickVerticalVelocity;
		lastWallKickNormal = lastWallNormal;
		wallGraceTimer = 0.0f;
		sameWallBlockTimer = settings.sameWallBlockTime;
		controlLockTimer = settings.wallKickControlLock;
		groundDetachTimer = 0.08f;
		grounded = false;
		jumpStage = 0;
		canCutJump = true;
		++wallKickEventRevision;
		return true;
	}

	void UpdateHorizontalVelocity(const Vector3& inputDirection, bool hasInput, Vector3& velocity, float dt) {
		const Vector3 current(velocity.x, 0.0f, velocity.z);
		const Vector3 target = hasInput ? inputDirection * settings.maxGroundSpeed : Vector3{};
		float acceleration = grounded
			? (hasInput ? settings.groundAcceleration : settings.groundDeceleration)
			: settings.airAcceleration;
		if(!grounded && hasInput && current.length() > 0.0001f && current.normalize().dot(inputDirection) < 0.0f) {
			acceleration = settings.airTurnAcceleration;
		}
		const Vector3 changed = MoveTowards(current, target, acceleration * dt);
		velocity.x = changed.x;
		velocity.z = changed.z;
		horizontalSpeed = changed.length();
	}

	void ApplyGravity(float dt) {
		float gravity = verticalVelocity > 0.0f ? settings.gravityAscending : settings.gravityDescending;
		if(std::abs(verticalVelocity) < settings.apexVelocityThreshold) gravity *= settings.apexGravityScale;
		verticalVelocity -= gravity * dt;
	}

	void RotateToward(TransformComponent& pose, const Vector3& direction, float dt) {
		const float targetYaw = std::atan2(direction.x, direction.z);
		const DirectX::XMVECTOR target = DirectX::XMQuaternionRotationRollPitchYaw(0.0f, targetYaw, 0.0f);
		const float blend = 1.0f - std::exp(-settings.rotationSpeed * dt);
		const DirectX::XMVECTOR result = DirectX::XMQuaternionSlerp(pose.rotationVector(), target, blend);
		DirectX::XMFLOAT4 rotation;
		DirectX::XMStoreFloat4(&rotation, result);
		pose.SetRotation(rotation);
	}

	void BeginFallRecovery() {
		if(respawning || cleared) return;
		respawning = true;
		controlEnabled = false;
		fallRecoveryTimer = settings.fallRecoveryDelay;
		jumpBufferTimer = 0.0f;
		jumpStage = 0;
		StopRigidbodyMotion();
	}

	void FinishFallRecovery() {
		auto* pose = transform.TryGet();
		if(!pose) return;
		pose->position = checkpointPosition;
		if(auto* component = collider.TryGet()) {
			if(auto* rigid = component->pRigidbodyDynamic) {
				rigid->setGlobalPose(physx::PxTransform(checkpointPosition.x, checkpointPosition.y, checkpointPosition.z));
				rigid->setLinearVelocity(physx::PxVec3(0.0f));
				rigid->setAngularVelocity(physx::PxVec3(0.0f));
				rigid->wakeUp();
			}
		}
		fallbackVelocity = Vector3();
		verticalVelocity = 0.0f;
		respawning = false;
		controlEnabled = true;
		controlLockTimer = settings.respawnControlLock;
		invulnerabilityTimer = settings.respawnInvulnerability;
		groundDetachTimer = 0.0f;
		++respawnEventRevision;
	}

	void StopHorizontalMotion() {
		fallbackVelocity.x = 0.0f;
		fallbackVelocity.z = 0.0f;
		if(auto* component = collider.TryGet()) {
			if(auto* rigid = component->pRigidbodyDynamic) {
				const physx::PxVec3 current = rigid->getLinearVelocity();
				rigid->setLinearVelocity(physx::PxVec3(0.0f, current.y, 0.0f));
			}
		}
	}

	void StopRigidbodyMotion() {
		fallbackVelocity = Vector3();
		verticalVelocity = 0.0f;
		if(auto* component = collider.TryGet()) {
			if(auto* rigid = component->pRigidbodyDynamic) {
				rigid->setLinearVelocity(physx::PxVec3(0.0f));
				rigid->setAngularVelocity(physx::PxVec3(0.0f));
			}
		}
	}

	static Vector3 ProjectOnPlane(const Vector3& value, const Vector3& normal) {
		return value - normal * value.dot(normal);
	}

	static float MoveTowards(float current, float target, float maxDelta) {
		if(std::abs(target - current) <= maxDelta) return target;
		return current + (target > current ? maxDelta : -maxDelta);
	}

	static Vector3 MoveTowards(const Vector3& current, const Vector3& target, float maxDelta) {
		const Vector3 delta = target - current;
		const float distance = delta.length();
		if(distance <= maxDelta || distance <= 0.0001f) return target;
		return current + delta * (maxDelta / distance);
	}

	PlatformerMovementSettings settings;
	ComponentRef<TransformComponent> transform;
	ComponentRef<ColliderComponent> collider;
	ComponentRef<CharacterControllerComponent> characterController;
	ComponentRef<TransformComponent> cameraTransform;
	Vector3 checkpointPosition;
	Vector3 groundNormal = Vector3(0.0f, 1.0f, 0.0f);
	Vector3 lastWallNormal;
	Vector3 lastWallKickNormal;
	Vector3 lastJumpDirection;
	Vector3 fallbackVelocity;
	float capturedInputX = 0.0f;
	float capturedInputZ = 0.0f;
	std::vector<std::array<float, 4>> autopilot;
	float autopilotTime = 0.0f;
	bool autopilotDone = false;
	int autopilotAirborneChanges = 0;
	float verticalVelocity = 0.0f;
	// Distance from the foot down to the supporting surface found by the probe.
	float groundGap = 0.0f;
	// Below this the capsule is treated as resting (slope rounding, solver slop).
	static constexpr float kGroundSnapMinimumGap = 0.04f;
	float horizontalSpeed = 0.0f;
	float jumpBufferTimer = 0.0f;
	float coyoteTimer = 0.0f;
	float wallGraceTimer = 0.0f;
	float tripleChainTimer = 0.0f;
	float invulnerabilityTimer = 0.0f;
	float controlLockTimer = 0.0f;
	float groundDetachTimer = 0.0f;
	float sameWallBlockTimer = 0.0f;
	float fallRecoveryTimer = 0.0f;
	int health = 3;
	int jumpStage = 0;
	bool grounded = false;
	bool wasGrounded = false;
	bool previousJumpHeld = false;
	bool jumpReleaseQueued = false;
	bool canCutJump = false;
	bool controlEnabled = true;
	bool respawning = false;
	bool cleared = false;
	uint32_t selfLayerBit = 1u << 1;
	uint32_t jumpEventRevision = 0;
	uint32_t landEventRevision = 0;
	uint32_t wallKickEventRevision = 0;
	uint32_t stompEventRevision = 0;
	uint32_t damageEventRevision = 0;
	uint32_t respawnEventRevision = 0;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<PlatformerCharacterController>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.Add({
		sc::UInt("SelfLayerBit", "Collision layer bit ignored by ground probes."),
		sc::Vec3("Checkpoint", "Respawn position (zero = start position)."),
		sc::Array("Autopilot", sc::FloatArray({}, 4), "Verification autopilot keys [time, x, z, jump].").Conditional(),
	});
}
