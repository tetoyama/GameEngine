# ゲームを作って配るまで

Status: **Canonical — 2026-12-24**

## 1. 始める

Hub で **Lantern Garden (Game Foundation)** か **3D Starter** を選んでプロジェクトを作る。Lantern Garden には、製品に必要な外側
(タイトル・ポーズ・設定・結果・セーブ・2 言語・実績) が入っている。コマンドラインなら Engine のルートで
`GameEngine.exe --project <フォルダ>`。

保存していない編集は、手を止めた時と再生を始めた時に `Library/Recovery` へ写しを取ります (最短 60 秒おき)。
エディタが落ちたり固まったりしても、次の起動で復元するかを尋ねます。元のシーンは、保存するまで変わりません。

## 2. スクリプト

プロジェクトの `Script` フォルダに C++ で書く (フォルダを分けてもよい。Automation の `script.create` でも作れる)。開くと Editor がそのプロジェクトだけの
`Script.dll` を作って読み、保存するたびに作り直す。中身は Engine の部品 (`Script/Script` の `GameMenu` など) と自分のスクリプト。
置き場所は `Library/Script/<構成>` で、消しても次に開いた時に作り直される。Editor を使わずに作るなら `Tools/Build-ProjectScripts.ps1 -Project <フォルダ> -Configuration Debug`。
同じ名前のファイルが Engine の `Script/Script` にもあれば、プロジェクトのものを使う。`Script` フォルダが無いプロジェクトは Engine の `Script.dll` を使う。
保存すると裏でビルドされ、読み直される。
Engine の `Script.dll` は構成ごとに `Script/Bin/Debug` と `Script/Bin/Release` へ分かれ、Editor は自分と同じ構成のものを読む。

| したいこと | 書き方 |
|---|---|
| Entity と Component | `FindEntity("Door")`、`GetComponent<TransformComponent>(entity)` (`Scene/System/Script/SceneScriptAPI.h`) |
| 別のシーンへ移る | `LoadScene("Asset/Scene/Stage2.scene")`。Frame の終わりに切り替わり、新しいシーンのスクリプトは `OnStart` から始まる。引き継ぐ値はセーブか `static` に置く (`LanternGarden.cpp`) |
| ロード画面を出して移る | `GameMenu` なら `OpenScene(path)`。自分で作るなら `LoadSceneInBackground(path)` を呼び、`BackgroundLoadProgress()` (0〜1、読んでいなければ -1) を見せる。今のシーンは読み終わるまで動き続ける |
| 入力 | `ReadVector2("Garden/Move")`、`WasPressed("Garden/Jump")`。割り当ては `Asset/Input/*.inputactions` |
| マウスで見回す | 割り当てに `<Mouse>/delta` (この Frame に動かした量、上が +) を書いて `ReadVector2` で読み、`GameAPI` の `SetCursorLocked(true)` でカーソルを隠して留める。メニューを出す時は `false`。エディタでは Esc で放し、Play View のクリックで戻る |
| マウスの位置を知る | 割り当てに `<Mouse>/position` (ゲーム画面の左上からの px、下が +) を書いて `ReadVector2` で読む。ほかの割り当てと混ぜず、位置だけの Action にする |
| 三人称視点のキャラクター | 雛形 `Templates/ThirdPerson` から始めるか、`ThirdPersonCharacter` を付ける (`Script/Script/ThirdPersonCharacter.h`) |
| ブロックでできた世界 | 雛形 `Templates/VoxelWorld` から始めるか、`VoxelWorldComponent` を付ける。掘る・置く・調べるのは `VoxelAPI`。書き方は `Docs/Voxel_World.md` |
| パルクール | 雛形 `Templates/Parkour` から始めるか、`ParkourCharacter` と `Asset/Animator/Parkour.animator` を付ける。壁と縁は自動で見つかる。鉄棒・レール・ワイヤーの場所には `ParkourSpot` を置く |
| UI | `SubscribeUI("Play", ScriptUIEventKind::Click, ...)`、`UISetText`、`UISetVisible` |
| 画面の切り替え | タイトルや結果もあるなら `GameMenu` を継承し、`OnGameStart` と `OnGameUpdate` を書く (`Script/Script/GameMenu.h`)。ポーズと設定だけなら `PauseMenu` を付けた Entity を置く (`Script/Script/PauseMenu.h`、見本は `Templates/ThirdPerson`)。画面一式は `Tools/TemplateScenes/build_template_scenes.ps1 -AddMenu <シーン>` で足せる。文字は `Asset/Localization/en.yaml` を `Templates/PixelPlatformer` から写す。C++ で書いたゲームは、`dt` が 0 の間は入力を読まない |
| 時間を止める・遅くする | `GameAPI` の `SetTimeScale(0)` で止め、`0.3f` などで遅くする。物理・アニメーション・エフェクト・`OnUpdate` の `dt` に効く。音は止まらない。止めている間も進む長さは `UnscaledDeltaTime()`。`GameMenu` はポーズ中だけ自動で止める |
| 操作の割り当てを遊ぶ人が変える | `GameMenu` の "Controls UI" が `.inputactions` から行を作る。自作するなら `GameAPI` の `Controls()`、`StartRebind(id)`、`IsRebinding()`、`ResetControls()`。操作の説明には `ControlText("Player/Jump")` を使うと、今の割り当てと、触っているデバイスに合わせた名前になる |
| 独自の設定を保存する | `SetOption("MouseSensitivity", 1.5f)` と `Option("MouseSensitivity", 1.0f)`。`Vibration` は Engine が振動の強さに掛ける |
| 画質を選ばせる | `SetOption("GraphicsQuality", 0〜3)` (低・中・高・最高)。高が Scene の設定どおり。低と中は 3D だけを小さく描いて広げ、影も粗くする (UI は常に画面の大きさ)。選ぶまでは、書き出したゲームがビデオメモリの量から決める。確かめるには起動引数 `--graphics-quality low` |
| セーブ・設定・言語・実績・振動 | `GameAPI game(GetModuleTable<ScriptGameAPI>())` (`GameRuntime/GameScriptAPI.h`) |
| 経路探索 | `ScriptNavigationAPI` と `NavAgent` (`Navigation/NavigationScriptAPI.h`) |
| 立ち・走りの切り替え | `WalkAnimator` を付ける (`Script/Script/WalkAnimator.h`) |
| 足を坂や階段に合わせる | モデルと同じ Entity に `FootIKComponent` を付ける (Mixamo などの人型は設定不要。原点が足元にあること) |
| 髪・マント・紐を揺らす | モデルと同じ Entity に `SpringBoneComponent` を付け、`Chains` に付け根の骨の名前を書く (`Hair_*` で同じ名前の列をまとめて選べる)。体にめり込むなら `Colliders` に胴や脚の骨を足す。速さと風で後ろへなびく強さは `Drag` |
| 手に武器を持たせる・頭や手に当たり判定を付ける | 武器に `FollowComponent` (相手と `Bone Name`、`Follow Rotation` と `Offset Along Target` を入れて握りを合わせる)。当たり判定は `ColliderComponent` の Bone Name (見本は SkinnedAnimation の `Attach.scene`) |
| 扉・動く足場・カメラの演出 | `SequenceComponent` を付ける (下の「動きを付ける」)。スクリプトからは `if(auto* door = GetComponent<SequenceComponent>(FindEntity("Door"))) door->Play();` |
| 物を調べる・動かす・押す | `const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);` で `Raycast`、`OverlapSphere`、`MoveCharacter`、`AddImpulse`、`Contacts` (触れた相手)。動かす処理と `Contacts` は `OnFixedUpdate` から呼ぶ (`Scene/System/Physic/PhysicsScriptAPI.h`) |
| 2D のステージ | 絵を付けた Entity に `TilemapComponent` を付け、Inspector のパレットで塗る。`ColliderComponent` の形を Mesh にすると、塗った輪郭が当たり判定になる。スクリプトからは `GetTile` / `SetTile` / `CellAt` |
| 2D のキャラクター | `BillBoardRendererComponent` (回転は 3 つともオフ)、`TextureComponent` の `Pixel Art` と `Flip X`、`SpriteAnimatorComponent` の `Play("Run")` |
| 2D や見下ろしのカメラ | `CameraComponent` の `Orthographic`。見本は `Templates/PixelPlatformer` |

`GetComponent` のポインタは Entity や Component の増減で無効になる。保持せず、使う度に取り直す。

- 言語: `Asset/Localization/<言語>.yaml`。UI の文字を `@menu.play` にすると、今の言語で表示される。
- 経路探索: 動かない Collider から格子を作る。`build` は物理が 1 回進んだ後に成功するので、0 が返る間は次の Frame に呼び直す。
  扉のように開閉する物は Collider ではなく `setBlocker` / `removeBlocker` で塞ぐ。
- 実績とセーブは `UserData` に残る。Editor の再生と非表示の起動では、設定ファイルは書き換えない。

### 動きを付ける (タイムライン)

`SequenceComponent` は、時刻と値 (Key) の並びで物を動かす。スクリプトは要らない。見本は CharacterPhysics テンプレートの `Sequence.scene`。

1. 動かす物に `SequenceComponent` を付け、`+ Track` を押す。`Target` は動かす Entity の名前で、空なら自分 (Hierarchy からドラッグもできる)。
2. 目盛りをドラッグすると、その時刻の姿が画面に出る (下見)。物を動かして `Record` を押すと、その姿が Key になる。
   下見は保存されず、下見で動かした分は `Record` しなければ元へ戻る。
3. ひし形をドラッグすると Key の時刻が、選ぶと下に値と次の Key までの変わり方 (`Ease to next`) が出る。カメラの道は `Smooth` にする。
4. 細かい動きは `Curves` で作る。値の曲線が別の画面に出る。Key を選んで `Smooth` を押すと取っ手が出て、曲線を手で曲げられる (`Alt` で片側だけ)。
   ダブルクリックで Key を足し、囲んで選べばまとめて動かせる。ホイールで拡大、中ボタンで移動、`F` で全体を収める。

- 動かせる値: 位置、角度、大きさ、カメラの画角、光と物の色、発光、UI の位置と色、音量。`Relative` なら始めた時の値からの差 (大きさ・色・音量は倍率) になる。
- 始め方: `Play On Start`、`Start when near` (名前の Entity が近づいたら開き、離れたら戻る)、スクリプトの `Play()` / `PlayBackwards()`。
- `+ Event`: 決めた時刻に音・エフェクト・別の Sequence を始める。`Signal` はスクリプトが `OnUpdate` で `sequence->Signaled("opened")` として受け取る (その Frame だけ true)。
- 人や物を載せる足場は、Collider の `Dynamic` と `Kinematic` を両方入れる。載った物は押され、運ばれる。プレイヤーは `CharacterControllerComponent` で動かす
  (Dynamic のカプセルを毎 Frame 自分の速度で動かすプレイヤーは、横には運ばれない)。
- 再生中はスクリプトの後に値を書くので、同じ値をスクリプトが書いても Sequence が勝つ。

### 動きを直す (骨のアニメーション)

`Window` → `Clip Editor`。元の FBX / GLB は触らず、上に足した分だけを `.clip` に保存する。

1. Scene に、その骨格のモデルを置いて選ぶ (下見に使う)。
2. 一番上の欄に、直したい動きのファイル (`.glb` / `.fbx`) を Assets Browser から落とす。Animator の State にある `Edit Motion` からでも開ける。
3. 骨を選ぶ (一覧か、Editor View の丸をクリック)。輪を回すと、赤い線の時刻に Key ができる。数字で入れてもよい。
4. 手や足は `W` で移動に切り替えて引っぱる。`IK` が入っていれば、肘と膝が付いて来る。`E` で回転へ戻る。
5. `Play` で確かめて `Save`。Animator の Clip に `.clip` を指定すると、普通のモーションと同じに使える。

- 値は元の動きへの上乗せ。Key が 1 つだけなら、動きの最初から最後まで同じだけずれる。一瞬だけ直すなら `Only around here`。
- `Start` / `End` で使う範囲を切り出し、`Speed` で速さを変え、`Loop blend` で終わりを初めへつなぐ。
- `New` は、立ち姿から全部を自分で作る。長さは `Length`。
- 元の動きが変わっても、上乗せはそのまま残る。

### 友達と遊ぶ (マルチプレイ)

Hub の **Multiplayer** から始める。部屋、持ち主、位置の同期、車のような速い物の合わせ方は [マルチプレイ](Multiplayer.md)。

## 3. 見た目

- 同梱のモデルは `Asset/Model/Basic`: 木、岩、茂み、生け垣の 1 区画 (`hedge_a.obj` と `hedge_b.obj`、1 x 1.3 x 1 m)。
  生け垣は少し重ねて並べ、当たり判定は箱 1 つで付ける。葉の色は Material の BaseColor を掛けて変える (見本は LanternGarden テンプレート)。
- 人型のキャラクターは `Asset/Model/Characters`: `Keeper` `Guard` `Explorer` `Robot` の 4 体 (Scale 1、原点は足元、正面は +Z)。骨が同じなので、動き
  (`Motion/Idle` `Walk` `Run` `JumpUp` `Fall` `Wave`) と `Asset/Animator/Character.animator` を共有する。Material は `Metallic` と `Roughness` を 1、
  `UseDiffuseTexture` を true にすると、モデルの中の色と質感がそのまま出る。`Tools/Characters/build_characters.ps1` が計算だけで作るので、素材の権利を気にせず使える。
  `Asset/Model` 直下の Akai と Y Bot、その動きは出どころを確かめていないので、売る前に確認するか置き換える。
- 手持ちの VRM 1.0 は `Tools/Characters/import_vrm.ps1 -In モデル.vrm -Out プロジェクト\Asset\Model\名前.glb -Height 1.7` で、同じ動きが使える `.glb` になる。表情と揺れものは写さない。利用条件はモデルごとに確かめること。
  元の骨組みと体型のまま使うなら、`.vrm` を `.glb` に変えて置くだけでよい。その時は動きも、その骨の名前で書き出した物を使う。Mixamo のモデルを別の骨組みの動きに合わせるなら `Tools/Characters/fit_mixamo.ps1` (見本は `Templates/Parkour` の YBot)。glTF のモーションのうち動かない骨は、モデル自身の骨の長さを使う。
- Animator の State に `TimeParameter` (Float) を書くと、時間ではなくその値 (0〜1) が再生位置になる。よじ登りや壁走りのように、体の動きと絵を合わせたい時に使う。抜けていく State も、次の State が同じ値を使わなければ動き続ける。
- モーションに後から骨の動きを足すには、モデルと同じ Entity に `PoseAdjustComponent` を付け、Script から値を変える。`Turns` は骨をその場で回し (頭を向ける、腕を広げる)、`Reaches` は手や足を World の点へ伸ばす (`Bend` で肘や膝の向き、`Forward` / `Up` と `TurnWeight` で手のひらや足の向きも決められる)。`Shift` は見た目だけをずらす。`Sway` は胸などの骨を支点に、そこから下の体を振る (ぶら下がった体の揺れ)。`FootIKComponent` の `LockFeet` は着いた足を留めて滑りを隠し、`Drop` は足を残して腰を下げる。見本は `Script/Script/ParkourCharacter.cpp` の `AdjustBody`。
- アニメ調の人物は `MaterialComponent` の `ShaderID` を 5 (`MToonShader`) にする。VRM の MToon と同じ 2 色塗りで、`Metallic` が影の色の濃さ (標準 0.36)、`Roughness` が境目のぼかし (標準 0.1)。古いプロジェクトでは `Asset/EngineConfig.yaml` の `ShaderMaterial` に `MToonShader.hlsli: ShadeMaterial_MToon` を足す。
- 太陽 (`Directional CSM`) の影は、`CSM.ShadowDistance` を 0 にしておくと手前 160 m に付く。広く見せたい時だけ増やす (増やすほど手前の影は粗くなる)。
- 頂点カラーで塗られたモデル (OBJ / glTF / FBX) は、その色が `BaseColor` とテクスチャに掛かって出る。設定は不要。
- カメラの `Look`: 露出、トーンマップ、Bloom、AO、周辺減光、アンチエイリアス。
- `EnvironmentMapComponent` の `Sky: Procedural`: 太陽の向きから空・環境光・反射を作る。霧もここ。
- 表面: `Asset/Texture/Surface/` に 15 種類 (ビルの窓、雪も)。`<名前>.png` の隣に `<名前>_normal.png`、`<名前>_orm.png` (AO / Roughness / Metallic)、`<名前>_emissive.png` (発光)
  があれば自動で使う。自分のテクスチャも同じ名前の付け方でよい。`TextureComponent` の **Surface Maps** で 1 枚ずつ選んでもよい。
- 重ね貼り: `TextureComponent` の **Layers** で最大 3 枚。岩に雪 (`UpFacing`)、草地に土の道 (`MaskTexture`)、壁に汚れ (`Multiply`)、近くで見る面の細かい模様 (`Overlay`)。
- 材質グラフ: 溶岩、苔、溶けて消える敵、光る膜などは、`MaterialComponent` の **Material Graph** で **New** を押してノードで作る。`Templates/MaterialGallery/Asset/MaterialGraph` の 8 つを写して始めるとよい。
- ガラス・陽炎・レンズ: 材質グラフの `Scene Color` で後ろの画面を読み、ずらしてぼかす。`Emissive` につなぎ、`BaseColor` は黒にする。
- 半透明: `BaseColor` の A を 1 未満にする。
- UI の板: `UIImageComponent` の `Radius` で角丸、`Blur` で後ろのゲーム画面をぼかす (すりガラス。`Color` の A を下げる)、`Image` で絵。枠の付いた絵は `Slice` に枠の幅を入れると、大きさを変えても枠が伸びない。
- 触った手応え: Button / Toggle / Slider は、乗せると膨らみ、押すと沈み、離すと弾む。状態の色、選択の枠、Toggle の印も滑らかに動く。量は `HoverScale` / `PressScale` (1 で動かない)、色は `HighlightedColor` / `PressedColor`。文字や絵は Button の子に置くと一緒に動く。
  見た目だけの動きで、当たり判定と並びは変わらない。3D の物などを同じ動きにするには、Script で `GetComponent<UIButtonComponent>(e)->selectable.feel` の `scale.value` / `hover` / `press` / `focus` を読む。
- 車: `Asset/Model/Vehicle/sports_car_*.obj` (車体・窓・黒い部品・前照灯・帯・車輪)。車体の色は `BaseColor` で変える。組み方は `Templates/NightApex` を見る。
- 汚れ・ひび・水たまり・標示: `DecalComponent` を付けた Entity の箱 (Scale が大きさ) の中の面に、下 (-Y) へ向けて絵を貼る。
  `Asset/Texture/Decal/` に 6 種類。床に貼る時は Y を薄く (0.1〜0.3) して、動く物に付かないようにする。
- 草: 地面の Entity に `GrassComponent` を付ける。道や建物は上に置くだけで避ける。夜や高い所から見るゲームでは、色を暗く、高さを低くする。
- エフェクト: `Asset/Effect/Basic` に 10 種類。1 回だけのもの (`Spark` 命中、`Burst` 爆発、`Firework` 花火、`Sparkle` 獲得、`Dust` 土ぼこり、`Muzzle` 発射、`Ring` 広がる輪) と、出続けるもの (`Trail` 軌跡、`Fire` 炎、`Smoke` 煙)。`EffectComponent` の `FilePath` に入れ、大きさは `Scale` で変える。`Tools/Effects/build_effects.ps1` が計算だけで作るので、売るゲームにもそのまま使える。`Asset/Effect` の直下にある `Simple_*` と `Laser*` は出どころが分からないので、売る物には使わない。
- 音: `Asset/Audio/Synth` に曲 4 つ (`Night` `Meadow` `Drive` `Focus`、つながるので `Loop` で使う) と効果音 13 個。`Tools/Sounds/build_sounds.ps1` が計算だけで作るので、
  素材の権利を気にせず使える。`Asset/Audio` の直下と `Asset/Game/Platformer/Sound` の音は出どころを確かめていないので、売る前に確認するか置き換える。
  読めるのは PCM の `.wav` だけ。
- 音の重なり: 最後の出力に音割れ防止が付いているので、爆発などが重なっても割れない。いつも効いていると音が潰れて聞こえるので、曲は 0.4〜0.5、効果音は 0.5〜0.8 くらいの `Volume` から始める。

詳しくは [Rendering](Architecture/Rendering.md)。

## 4. 書き出す

Editor の **File > Export Game...**、または:

```
GameEngine.exe --project <フォルダ> --export-game <出力先> [--export-configuration Release|Debug]
```

出力先のフォルダをそのまま配る。隣の `<出力先>.symbols` はクラッシュ解析用なので配らない。

書き出しは最後に次を確かめ、だめなら失敗で終わる。

1. すべての exe / dll が必要とする DLL が、フォルダの中か Windows 標準にあること。
2. 書き出したゲームが非表示で起動し、数秒動くこと。Engine のフォルダの DLL は見えない状態で試す。

同梱素材のうち、出どころを `ASSET_ORIGINS.yaml` に記録していない画像・音・モデルなどを使っていると、1 つずつ警告が出る。売る前に権利を確かめるか、置き換えること。
Project に自分で入れた素材は調べない。

起動中に出た警告とエラー (見つからないモーションや音など) も、書き出しの警告として並ぶ。失敗にはならないので、必ず読むこと。

スクリプトのコードだけに名前が出てくる Engine の音や絵は、自動では入らない。`Project.geproject` に書く (見本は `Templates/ToppleYard`)。自分のプロジェクトの `Asset` は全部入る。

```yaml
Game:
  IncludeAssets:
    - Asset/Audio/Synth/Shot.wav
```

遊ぶ人の PC では、設定・セーブ・ログ・クラッシュダンプが `UserData` に書かれる。

## 5. Steam

Steamworks SDK は再配布できないので含まれない。SDK の `steam_api64.dll` を書き出したフォルダに置くと、実績と統計が Steam に送られる。
無ければ手元に記録し、次に Steam で起動したときに送る。ストアの登録、App ID、審査は開発者が行う。
**この Engine は実際の Steam 環境ではまだ試していない。**
