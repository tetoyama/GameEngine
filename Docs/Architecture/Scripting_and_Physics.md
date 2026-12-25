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

新しいDLLは検証が済むまで旧DLLに触れない。読み込めなければ旧Scriptのまま動き続ける。

### どの Script.dll を使うか

決まりは `Engine/Build/ScriptLocation.h` の 1 か所にある (読み込み、ビルド、監視、書き出し、Automation が使う)。

- `<Project>/Script` に `.cpp` があれば、そのProject専用の `<Project>/Library/Script/<構成>/Script.dll`。Engineの `Script.vcxproj` にProjectのソースを足して作る (`Script/ProjectScripts.targets`)。同じ相対パスのファイルはProjectのものを使う。
- 無ければ Engine の `Script/Bin/<構成>/Script.dll`。書き出したゲームは `Script/Script.dll`。

Script.dllはEngineと型の並びを共有する。Engineだけ作り直すとProjectのDLLが古くなるので、ビルド時のGameEngine.exeの更新時刻を `Script.engine` に残し、違えば読み込まない (対話起動なら自動で作り直す)。

### 自動ビルド (ISSUE-068)

`ScriptHotReloadService` (`Source/GameApplication/Engine/Build/`、`engine.editor` Moduleが登録) が、Scriptのソースの保存からreloadまでをつなぐ。

1. `FileWatchService` で `<Engine Root>/Script` と、あれば `<Project>/Script` を監視する。対象は `.cpp` / `.h` / `.hpp` / `.inl` / `Script.vcxproj` (`ScriptBuildRules.h`)。
2. MSBuildを裏で走らせる (`jobs::StartScriptBuild`。Automationの `script.build` と共通で、同時に1つだけ)。構成はEngineと同じDebug / Release。
   ビルド中の変更は、終わってからもう一度ビルドする。
3. 成功してDLLが新しくなっていれば `ReloadScriptDLL()`。失敗したらエラー行をConsoleに出し、旧Scriptを使い続ける。
4. 再生中はビルドだけ行い、停止して再生前のSceneへ戻った後にreloadする。

Visual Studioなど外で `Script.dll` をビルドしたときもreloadする。

- 対話起動は既定で有効、非対話起動 (`--hidden` / `--background`) は既定で無効。`--script-auto-build on|off` で上書きする。
- Main Menuの **Scripts** に Auto Build / Build Now / Reload Script DLL と最後の結果がある。Reload Script DLLは再生中でもすぐ読み直す。
- 無効の間の変更は、有効にしたときにビルドする (一度も有効にしていなければ監視していないので、Build Nowを使う)。
- Automation: `script.autoBuild.status` / `script.autoBuild.set`。

制限:

- Engine側のHeaderの変更は監視しない。
- Visual Studioで同じプロジェクトを同時にビルドすると、中間ファイルを取り合ってどちらかが失敗しうる。Visual Studioでビルドするときは Auto Buildを切る。
- `FileWatchService` のまとめは全Root共通なので、ビルドの出力が続く間は資産のHot Reloadが最大2秒遅れる。

型の変わったfieldのstate migrationは将来拡張領域。

過去のStep 20計画は履歴資料としてArchive扱い。

## Script から Engine を使う窓口

Script DLL は Engine の関数表 (API Table) だけを通す。`ComponentRegistry` の template は型番号を Engine 側で振るので、DLL から直接呼ばない。

- `engine.scene` (`SceneScriptAPI.h`): `FindEntity` / `GetComponent<T>` / `LoadScene(path)` (version 2) / `LoadSceneInBackground(path)` と `BackgroundLoadProgress()` (version 3)。再生中の切り替えは全 System の Stop → 読み込み → Start を通る。
- `engine.game` (`GameRuntime/GameScriptAPI.h`): セーブ、設定、言語、実績、振動、終了。
- `engine.navigation` (`Navigation/NavigationScriptAPI.h`): 経路探索。
- UI の購読 (`SubscribeUI`) は、購読の表が DLL の中にあるため export `DispatchScriptUIEvents` が配る。古い Script.dll は作り直す。

使い方は [ゲームを作って配るまで](../Making_A_Game.md)。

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

## Kinematic body と SequenceComponent

- `ColliderComponent::isKinematic`（`isDynamic` と併用）: Transform が正で、`Scene.Upload` が `setKinematicTarget` で渡す。上の物は押され、摩擦で運ばれる。
- `CharacterControllerComponent` は `PhysicsCharacterBehavior` により Kinematic の足場にだけ乗る（横の動きも伝わる）。力で動く Dynamic には乗らない。
- `SequenceSystem.Update` は Frame / Late。Script の Update の後に値を書き、次の `Scene.Upload` で物理へ渡る。時間と値の計算は `Scene/System/Animation/SequenceMath.h`（`Tests/SequenceMathSmokeTest.cpp`）。
- Editor の下見（`sequence::preview`）は元の値を持ち、`Scene::Encode`、Undo / Redo、Scene の破棄、Inspector が閉じた時に必ず戻す。下見の値だけを変えた操作は Undo 履歴に入らない。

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
