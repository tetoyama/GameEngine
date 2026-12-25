// =======================================================================
// PlayerController.h (smooth animation transition version)
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Component/CustomScriptComponent.h"
#include "GameTimeManager.h"
#include "BallController.h"
#include "Component/TransformComponent.h"
#include "Component/modelRendererComponent.h"
#include "Component/ColliderComponent.h"
#include <System/Physic/physicSystem.h>

class PlayerController: public CustomScriptComponent {
	BEGIN_REFLECT(PlayerController)

		// 移動パラメータ
		REFLECT_FIELD(float, moveSpeed, 5.0f)
		REFLECT_FIELD(float, dashMultiplier, 2.5f)
		REFLECT_FIELD(float, jumpPower, 5.0f)
		REFLECT_FIELD(float, accel, 12.0f)
		REFLECT_FIELD(float, rotateSpeed, 8.0f)

		// 接地・坂道判定
		REFLECT_FIELD(float, groundRayLength, 0.3f)
		REFLECT_FIELD(float, slopeLimit, 45.0f)    // 歩行可能な最大斜面角度（度）
		REFLECT_FIELD(float, gravity, 9.0f)         // 重力加速度
		REFLECT_FIELD(Vector3, goalPosition, Vector3(-5.5f, 0.0f, 0.0f))

		// アニメーションファイルパス
		REFLECT_FIELD(std::string, idleAnimFile, std::string("Asset/Model/Characters/Motion/Idle.glb"))
		REFLECT_FIELD(std::string, runAnimFile, std::string("Asset/Model/Characters/Motion/Run.glb"))
		REFLECT_FIELD(std::string, jumpUpAnimFile, std::string("Asset/Model/Characters/Motion/JumpUp.glb"))
		REFLECT_FIELD(std::string, jumpDownAnimFile, std::string("Asset/Model/Characters/Motion/Fall.glb"))

	// ランタイム状態（非シリアライズ）
	float  currentSpeed = 0.0f;
	float  velY = 0.0f;
	bool   isJumpPressed = false;
	bool   isGrounded = false;
	bool   isInJump = false;   // ジャンプ中フラグ（坂道登りの上向き速度と区別するため）
	bool   isJumping = false;
	bool   animsReady = false;

	// RayCast 時に除外する自身のレイヤービット（インスペクターで設定）
	// デフォルトはデフォルトのプレイヤーレイヤー (1u << 1)
	uint32_t selfLayerBit = 1u << 1;

	ComponentRef<TransformComponent>    transform;
	ComponentRef<ModelRendererComponent> model;
	ComponentRef<TransformComponent>    cameraTransform;
	ComponentRef<GameTimeManager> gameTime;
	ComponentRef<TransformComponent> ballTransform;
	ComponentRef<BallController> ballController;

public:

	// =====================================================
	// YAML Encode / Decode
	// =====================================================
	YAML::Node encode() override{
		YAML::Node node;
		ENCODE_FIELDS(node);
		node["SelfLayerBit"] = selfLayerBit;
		return node;
	}

	bool decode(SceneContext* context, const YAML::Node& node) override{
		DECODE_FIELDS(node);
		if(node["SelfLayerBit"]) selfLayerBit = node["SelfLayerBit"].as<uint32_t>();
		return true;
	}

	// =====================================================
	// ImGui Inspector
	// =====================================================
	void inspector(SceneContext* context) override{
		ImGui::Text(scriptName.c_str());
		INSPECTOR_FIELDS();

		// 自身のレイヤー選択（RayCast 除外用）
		auto* phys = context->system->GetSystem<PhysicSystem>();
		if(phys){
			const auto& layers = phys->GetLayers();
			const char* previewLabel = "(none)";
			for(const auto& layer : layers){
				if(selfLayerBit == layer.bit){
					previewLabel = layer.name.c_str(); break;
				}
			}
			ImGui::Text("Self Layer (RayCast exclude)");
			if(ImGui::BeginCombo("##SelfLayer", previewLabel)){
				if(ImGui::Selectable("(none)", selfLayerBit == 0)) selfLayerBit = 0;
				if(selfLayerBit == 0) ImGui::SetItemDefaultFocus();
				for(const auto& layer : layers){
					bool sel = (selfLayerBit == layer.bit);
					if(ImGui::Selectable(layer.name.c_str(), sel)) selfLayerBit = layer.bit;
					if(sel) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}
	}

	// =====================================================
	// ライフサイクル
	// =====================================================
	void OnStart() override{
		velY = 0.0f;
		currentSpeed = 0.0f;
		isJumpPressed = false;
		isGrounded = false;
		isInJump = false;
		animsReady = false;

		transform = GetComponentRef<TransformComponent>();
		model = GetComponentRef<ModelRendererComponent>();

		// シーン内のカメラを探して方向基準に使う
		auto cameraEntities = m_ref.GetScene()->component->FindEntitiesWithComponent<CameraComponent>();
		if(!cameraEntities.empty()){
			cameraTransform = GetComponentRefFor<TransformComponent>(cameraEntities[0]);
		}

		auto timers = m_ref.GetScene()->component->FindEntitiesWithComponent<GameTimeManager>();
		if(!timers.empty()){
			gameTime = GetComponentRefFor<GameTimeManager>(timers[0]);
		}

		auto balls = m_ref.GetScene()->component->FindEntitiesWithComponent<BallController>();
		if(!balls.empty()){
			ballController = GetComponentRefFor<BallController>(balls[0]);
			ballTransform = GetComponentRefFor<TransformComponent>(balls[0]);
		}
	}

	void OnFixedUpdate(float dt) override{
		if(!model || !model->model) return;
		if(!transform || !ballTransform || !gameTime) return;

		// --------------------------------------------------
		// アニメーションブレンド更新
		// --------------------------------------------------
		// アニメーション初期化（モデルロード後に一度だけ実行）
		if(!animsReady){
			InitAnimations();
		}
		UpdateAnimations(isJumping, isGrounded);

		if(gameTime->CountDownTimer > 0.0f){
			isGrounded = true;
			return;
		}
		if(!transform) return;

		// --------------------------------------------------
		// 入力
		// --------------------------------------------------
		Vector3 moveInput(0, 0, 0);
		if(GetKey('W')) moveInput.z += 1.0f;
		if(GetKey('S')) moveInput.z -= 1.0f;
		if(GetKey('A')) moveInput.x -= 1.0f;
		if(GetKey('D')) moveInput.x += 1.0f;

		// LSHIFT でスタミナ無しダッシュ
		bool isDashing = GetKey(VK_LSHIFT);

		// --------------------------------------------------
		// 移動方向（カメラ基準 / 無ければキャラクター基準）
		// --------------------------------------------------
		Vector3 dir(0, 0, 0);
		if(cameraTransform){
			Vector3 camForward = cameraTransform->front();
			Vector3 camRight = cameraTransform->right();
			camForward.y = 0; camRight.y = 0;
			camForward = camForward.normalize();
			camRight = camRight.normalize();
			dir = camForward * moveInput.z + camRight * moveInput.x;
		} else{
			Vector3 charForward = transform->front();
			Vector3 charRight = transform->right();
			charForward.y = 0; charRight.y = 0;
			charForward = charForward.normalize();
			charRight = charRight.normalize();
			dir = charForward * moveInput.z + charRight * moveInput.x;
		}

		bool hasInput = (dir.x != 0.0f || dir.z != 0.0f);
		if(hasInput) dir = dir.normalize();

		// --------------------------------------------------
		// 物理移動
		// --------------------------------------------------
		ColliderComponent* collider = GetComponent<ColliderComponent>();
		isJumping = false;

		if(!collider){
			// コライダー無し：単純位置移動
			float targetSpeed = isDashing ? moveSpeed * dashMultiplier : moveSpeed;
			currentSpeed = targetSpeed;
			transform->position += dir * (currentSpeed * dt);
		} else{
			physx::PxRigidDynamic* rigid = collider->pRigidbodyDynamic;
			if(!rigid) return;

			physx::PxVec3 velocity = rigid->getLinearVelocity();

			// ------------------------------------------------
			// 足元レイキャストで接地・坂道判定
			// ------------------------------------------------
			physx::PxVec3 rayPos(
				transform->position.x,
				transform->position.y + 0.1f,   // 若干上から発射して HeightField でも確実にヒット
				transform->position.z
			);
			physx::PxVec3 rayDir(0.0f, -1.0f, 0.0f);

			// 自身のレイヤーと自身のエンティティを除外し、トリガーは無視してレイキャスト
			PhysicsQueryFilter groundFilter;
			groundFilter.ExcludeLayers(selfLayerBit).Ignore(m_ref);
			const PhysicsQueryHit hit = m_ref.GetScene()->manager
				->systemRegistry
				->GetSystem<PhysicSystem>()
				->Raycast(
					Vector3(rayPos.x, rayPos.y, rayPos.z),
					Vector3(rayDir.x, rayDir.y, rayDir.z),
					groundRayLength + 0.1f,
					groundFilter);

			isGrounded = hit.hit && (hit.distance < (groundRayLength + 0.05f)) && !isInJump;

			// 坂道角度チェック
			bool isWalkable = true;
			physx::PxVec3 surfaceNormal(0.0f, 1.0f, 0.0f);
			if(isGrounded){
				surfaceNormal = physx::PxVec3(hit.normal.x, hit.normal.y, hit.normal.z);
				float cosAngle = surfaceNormal.dot(physx::PxVec3(0.0f, 1.0f, 0.0f));
				float slopeAngle = acosf((std::max)(-1.0f, (std::min)(1.0f, cosAngle)))
					* (180.0f / 3.14159265f);
				isWalkable = (slopeAngle <= slopeLimit);
			}

			// 水平速度計算
			physx::PxVec3 wishDir(dir.x, 0.0f, dir.z);
			physx::PxVec3 horizontalVel = wishDir * currentSpeed;

			if(isGrounded && isWalkable){
				// 坂面に沿った移動（法線成分を除去）
				horizontalVel -= surfaceNormal * horizontalVel.dot(surfaceNormal);

				// ジャンプ（スペースキー：押した瞬間のみ）
				if(GetKey(VK_SPACE) && !isJumpPressed){
					velY = jumpPower;
					transform->position.y += 0.05f;
					isInJump = true;
				} else{
					// 着地確認：ジャンプフラグを確実にリセット
					isInJump = false;
					// 坂面に沿った Y 速度を使い、坂道では接地スナップを加えて
					// 上り坂・下り坂どちらも滑らかに追従する。
					// 平坦面（surfaceNormal.y ≒ 1）ではスナップ不要なのでゼロにする。
					float slopeSnap = (surfaceNormal.y < 0.999f) ? -gravity * dt : 0.0f;
					velY = horizontalVel.y + slopeSnap;
				}
			} else{
				// 空中 or 急斜面：重力適用
				if(!isWalkable && isGrounded){
					// 急斜面では横移動を無効にして滑落を防ぐ
					horizontalVel = physx::PxVec3(0.0f, 0.0f, 0.0f);
				}
				velY -= gravity * dt;
				// 頂点を過ぎて下降に転じたらジャンプフラグを解除
				if(velY <= 0.0f) isInJump = false;
			}

			// 最終速度合成
			velocity.x = horizontalVel.x;
			velocity.y = velY;
			velocity.z = horizontalVel.z;
			rigid->setLinearVelocity(velocity);

			isJumping = (velocity.y > 0.0f);
			isJumpPressed = GetKey(VK_SPACE);
		}

		// --------------------------------------------------
		// 速度更新
		// --------------------------------------------------
		float targetSpeed = isDashing ? moveSpeed * dashMultiplier : moveSpeed;
		if(hasInput){
			currentSpeed += accel * dt;
			if(currentSpeed > targetSpeed) currentSpeed = targetSpeed;
		} else{
			currentSpeed -= accel * dt;
			if(currentSpeed < 0.0f) currentSpeed = 0.0f;
		}

		// --------------------------------------------------
		// キャラクター回転（移動方向へ補間）
		// --------------------------------------------------
		if(hasInput){
			DirectX::XMVECTOR targetQ = DirectX::XMQuaternionRotationRollPitchYaw(
				0.0f, atan2f(dir.x, dir.z), 0.0f
			);
			DirectX::XMVECTOR currentQ = transform->rotationVector();
			DirectX::XMVECTOR newQ = DirectX::XMQuaternionSlerp(currentQ, targetQ, rotateSpeed * dt);
			DirectX::XMFLOAT4 fq;
			DirectX::XMStoreFloat4(&fq, newQ);
			transform->SetRotation(fq);
		}

		Vector3 playerPos = transform->position;
		Vector3 ballPos = ballTransform->position;
		Vector3 goalDir = ballPos - playerPos;
		goalDir.y = 0.0f;
		if(goalDir.length() < 0.01f) return;
		goalDir = goalDir.normalize();

		if(ballController && (ballPos - playerPos).length() < 0.6f){
			ballController->ApplyForce((goalDir + Vector3(0,0.5f,0)) * 5.0f);
		}
	}

	void OnStop() override{}

private:

	// =====================================================
	// アニメーションの初期化（OnStart 後に一度だけ呼ぶ）
	// =====================================================
	void InitAnimations(){
		if(!model->model) return;

		// ClipはFile単位の共有Keyで参照する (同じFBXの別Instanceが別Clipを使えるように)。
		model->blendedAnimations.clear();
		model->blendedAnimations.push_back({model->model->AcquireAnimationClip(runAnimFile.c_str()),         0.0f, 0.0f, true});   // [0] Run
		model->blendedAnimations.push_back({model->model->AcquireAnimationClip(idleAnimFile.c_str()),        1.0f, 0.0f, true});   // [1] Idle
		model->blendedAnimations.push_back({model->model->AcquireAnimationClip(jumpUpAnimFile.c_str()),   0.0f, 0.0f, false});  // [2] JumpUp
		model->blendedAnimations.push_back({model->model->AcquireAnimationClip(jumpDownAnimFile.c_str()), 0.0f, 0.0f, false});  // [3] JumpDown

		animsReady = true;
	}

	// =====================================================
	// アニメーションブレンドウェイト更新
	// =====================================================
	void UpdateAnimations(bool isJumping, bool grounded){
		if(model->blendedAnimations.size() < 4) return;

		float maxSpeed = moveSpeed * dashMultiplier;
		float runWeight = (maxSpeed > 0.0f) ? (currentSpeed / maxSpeed) : 0.0f;
		runWeight = (std::max)(0.0f, (std::min)(1.0f, runWeight));
		float idleWeight = 1.0f - runWeight;

		if(grounded){
			// 着地：ジャンプアニメーションをフェードアウト
			model->blendedAnimations[2].weight -= 0.1f;
			if(model->blendedAnimations[2].weight < 0.0f) model->blendedAnimations[2].weight = 0.0f;

			model->blendedAnimations[3].weight -= 0.1f;
			if(model->blendedAnimations[3].weight < 0.0f) model->blendedAnimations[3].weight = 0.0f;

			float groundBlend = 1.0f - (model->blendedAnimations[2].weight + model->blendedAnimations[3].weight);
			model->blendedAnimations[0].weight = runWeight * groundBlend;
			model->blendedAnimations[1].weight = idleWeight * groundBlend;
		} else{
			// 空中
			if(isJumping){
				// 上昇中：JumpingUp をフェードイン
				// animationStartTime のオフセット 25.0f はジャンプ開始フレームを
				// アニメーション開始付近に合わせるための調整値
				if(model->blendedAnimations[2].weight <= 0.0f)
					model->blendedAnimations[2].animationStartTime = -model->animationTime + 25.0f;

				model->blendedAnimations[2].weight += 0.03f;
				if(model->blendedAnimations[2].weight > 1.0f) model->blendedAnimations[2].weight = 1.0f;
				model->blendedAnimations[3].weight = 0.0f;
			} else{
				// 下降中：JumpingDown をフェードイン
				if(model->blendedAnimations[3].weight <= 0.0f)
					model->blendedAnimations[3].animationStartTime = -model->animationTime;

				model->blendedAnimations[2].weight -= 0.01f;
				if(model->blendedAnimations[2].weight < 0.0f) model->blendedAnimations[2].weight = 0.0f;

				model->blendedAnimations[3].weight += 0.05f;
				float totalJump = model->blendedAnimations[2].weight + model->blendedAnimations[3].weight;
				if(totalJump > 1.0f)
					model->blendedAnimations[3].weight = 1.0f - model->blendedAnimations[2].weight;
			}

			float totalJump = model->blendedAnimations[2].weight + model->blendedAnimations[3].weight;
			float groundBlend = 1.0f - totalJump;
			model->blendedAnimations[0].weight = runWeight * groundBlend;
			model->blendedAnimations[1].weight = idleWeight * groundBlend;
		}
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<PlayerController>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.Add(sc::UInt("SelfLayerBit", "Collision layer bit ignored by this controller's ground probes."));
	desc.Annotate("idleAnimFile", "Animation clip (model file) for this state.").AsAsset("model");
	desc.Annotate("runAnimFile", "Animation clip (model file) for this state.").AsAsset("model");
	desc.Annotate("jumpUpAnimFile", "Animation clip (model file) for this state.").AsAsset("model");
	desc.Annotate("jumpDownAnimFile", "Animation clip (model file) for this state.").AsAsset("model");
}
