# Scripting and Physics

Status: **Canonical current architecture — 2026-09-27**

## Script System

ScriptはEngine本体と分離したDLLとして読み込める。

`ScriptSystem` はModule APIを介してScript instanceを生成・破棄し、Engine Component typeをScript側へ登録する。

主なlifecycle:

- Start
- Update
- FixedUpdate
- EditorUpdate
- Draw
- Stop

## Hot reload

`ReloadScriptDLL()` がScript moduleの差し替え境界。

Hot reloadでは、古いmodule由来instanceやcallbackを保持したままDLLをUnloadしないことが重要。

現在はreload基盤が存在するが、Build Service・state migration・完全自動rollbackなどの高度なworkflowは将来拡張領域。

過去のStep 20計画は履歴資料としてArchive扱い。

## ScriptとECS

ScriptからのComponent操作もECSのstructural-changeルールに従う。

Schedule実行中に即時Storage mutationを行わず、必要に応じてCommand buffer経由へ寄せる。

## Physics

Physics backendはPhysX。

`PhysicSystem` はsimulation lifecycleを複数Taskへ分ける。

現在の主要段階:

1. `PhysicsUpload`
2. `PhysicsBegin`
3. `PhysicsFetch`
4. `PhysicsDownload`
5. `CollisionEventDispatch`

これにより、PhysX simulate/fetch境界とECS updateをScheduler上で明示できる。

## Collider runtime

Collider / Shapeのnative runtime resourceはPhysicSystemが管理する。

Mesh colliderなどはModel geometryから構築される。

Physics layer / collision matrixもSystem設定として管理する。

## Scene queries

Public header: `System/Physic/PhysicsQuery.h`（PhysX型を含まない）。Filter契約は `PhysicsQueryFilter.h`（Entityのみ依存）。

`PhysicSystem` が所有するquery API:

- `Raycast` / `RaycastAll`（距離順）
- `ShapeCast` / `ShapeCastAll`、簡易版 `SphereCast` / `BoxCast` / `CapsuleCast`（capsuleは +Y 軸）
- `Overlap` / `OverlapAny`

結果 `PhysicsQueryHit` は `EntityRef`、point、normal、distance、`startedPenetrating`、`PhysicsColliderInfo`（layer bits、`ColliderComponent::colliders` のshape index、trigger、Static/Dynamic/Kinematic）を返す。

`PhysicsQueryFilter` はすべてANDで評価する:

- `layerMask`（既存layer bit。collision layer word 0 は collision matrix と同じく Default bit として扱う）
- `bodyMask`（Static / Dynamic / Kinematic）
- `triggers`（Ignore = 既定 / Include / Only）
- ignore list（`Ignore(entityRef)`、最大8件。Entity index + generation + SceneContext id で照合）

Gameplay codeは `PxScene::raycast/sweep/overlap` を直接呼ばない。`RayHit` / `RaycastWithMask` は削除済み。

Thread-safety:

- 各queryはPhysX scene read lockを取るため任意threadから呼べる。
- Queryを発行するSystemTaskは `ReadResource<PhysicsSceneQueryResource>()` を宣言する。`Scene.Upload` と `Simulation.Fetch` がWriteする。
- Simulate〜Fetch間のqueryは有効で、step前のsceneを観測する。
- Script（LegacyExclusive）からのqueryはphysics taskと並行しない。

## Collision events

PhysX callback（`fetchResults` 内、Fetch taskのthread）はECS / Scriptへ触れず、`PhysicsContactEvent` へ変換してstagingへ積むだけ。

`PhysicSystem.Collision.Dispatch`（Fixed、main thread）が:

1. stagingを公開バッファへ移す（`GetContactEvents()` / `GetLastStepContactEvents()`）
2. 同じデータからScriptの `OnCollisionEnter/Stay/Exit`、`OnTriggerEnter/Exit` を呼ぶ

`PhysicsContactEvent`: phase（Begin / Stay / End）、isTrigger、entityA / entityB、colliderA / colliderB、平均normal（B→A）、totalImpulse、contactCount、最大4点の point / normal / impulse / separation、step serial。

Triggerは Begin / End のみ（接触点なし）、entityAがtrigger側。

`HitInfo` は従来の `other` / `layer` に加え、`self`、collider info、phase、point、normal、impulse、contacts を持つ。normal / impulse は other→self 向き。

公開バッファの寿命:

- `GetContactEvents()`: 現在frameの全fixed stepぶん。Frame domain中は不変（`PhysicSystem.Contact.FrameMark` がframe境界を記録し、次のDispatchでclear）。
- `GetLastStepContactEvents()`: 直近fixed stepのみ。Dispatch後のFixed taskで使う。
- 読む側は `ReadResource<PhysicsContactEventResource>()` を宣言する。

Debug: PhysicSystemのSystem Setting「Contact Events」で Begin / End をengine logへ出力でき、step / frameごとのevent数を表示する。

## Scene loading boundary

Additive Scene LoadのようにStorage登録を伴う処理は、Scheduler実行中に直接実行しない。

`SceneManager::QueueAdditiveSceneLoadFromFilePath()`
で予約し、安全なframe boundaryで処理する。

## Validation

常時CIでPhysics内部すべてを固定しない。

Simulation lifecycleやScheduler契約の変更時は、Physics専用Smoke / overlap analysisを手動で利用する。

`Tests/PhysicsQueryFilterSmokeTest.cpp` はPhysX不要のfilter契約（layer 0 = Default、trigger mode、body mask、ignore list）を検証する。
