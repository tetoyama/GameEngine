# Assembly Arena (仮称)

Status: **Vertical slice（ISSUE-048）** — Game Layer の検証用 Adapter。最終的な Construct Kernel (R2) ではない。

ブロック単位で車両を組み立て、その場で試走し、撃ち、壊れ、なぜ壊れたかを見て設計し直す。
`Docs/Project_Vision_Robocraft_Roadmap.md` の中心ループ（設計 → 操作 → 破損 → 診断 → 改善）を、
既存エンジン機能だけで一周させるための独自デモ。既存作品の名称・アート・UI・アセットは使わない。

名称案: **Assembly Arena**（現行）／ Gridforge Arena ／ Boltworks。以下、AA と略す。

---

## 1. コアループ（1 周 1〜3 分）

```text
Garage (Build)  ── Tab ──▶  Test Drive (Play)  ── Tab ──▶  Garage
   ▲  部品を置く / 消す / 回す        走る・撃つ・壊れる        │
   │  質量・重心・推力/重量を見る       損傷ログと命中マーカー      │
   └──────── 「何が・何に・なぜ壊れたか」を見て設計を直す ◀────┘
```

1. **Garage**: 格子上に部品を置く。置けない場所はゴーストが赤くなり、理由が出る（例: `muzzle blocked`）。
   総質量・重心・推力重量比・推定最高速が常に更新される。Undo / Redo、左右対称、Blueprint 保存 / 読込。
2. **Test Drive**: `Tab` で即座に走行へ（再ロードなし、同じ Construct データから物理を再生成）。
   コースを走り、標的ダミーを撃ち、レーザーゲートを抜ける。
3. **破損**: 部品ごとに HP。壊れた部品は消え、コックピットから接続グラフを引き直す。
   切り離された部分は別の剛体（デブリ）になって落ちる。残った部品で能力が決まる
   （車輪が減る → 遅い、武器が無い → 撃てない）。
4. **診断**: 命中マーカー（`-34`）、損傷部位の赤い点滅、戦闘ログ（「Laser Gate L が Scout/Pulse Cannon を破壊 → 武器 0」）、
   能力表示の変化。`Tab` で Garage に戻ると機体は Blueprint の状態に戻り、改善できる。

---

## 2. 部品（Part Catalog）

格子 1 セル = 0.5 m。部品はすべて 1 セル。向き（rotation）は Y 軸 90° 刻みの 4 方向で、
`facing` = 部品の前方向（0: +Z, 1: +X, 2: -Z, 3: -X）。

| 部品 | 質量 kg | HP | 機能 | 配置ルール（ゴーストの理由） |
|---|---|---|---|---|
| Cockpit（コア） | 60 | 260 | 操縦・姿勢安定（ジャイロ）。失うと Construct は操縦不能 | 1 機に 1 個 (`cockpit limit`)、削除不可 (`cockpit cannot be removed`) |
| Frame | 12 | 70 | 構造 | — |
| Armor | 40 | 220 | 重い構造 | — |
| Wheel | 25 | 90 | レイキャスト懸架＋駆動＋横グリップ。前輪は操舵 | 車軸側（facing 方向）の隣が空 (`axle blocked`) |
| Hover Pad | 20 | 70 | 浮上（目標高 0.8 m）＋弱い推進 | 下面が空 (`underside blocked`) |
| Thruster | 18 | 80 | Boost 中 facing 方向へ 2600 N | 噴射側（facing の反対）の隣が空 (`exhaust blocked`) |
| Pulse Cannon | 22 | 90 | facing 方向へ弾（70 m/s、34 dmg、半径 0.8 m の 12 dmg 飛散） | 砲口側の隣が空 (`muzzle blocked`) |

共通ルール: 範囲外 (`out of bounds`、x ±6, y 0..6, z ±8)、占有 (`occupied`)、
どの部品とも面で接していない (`not attached`)、部品上限 64 (`part limit`)。
削除で他の部品が孤立する場合は削除不可 (`would detach N parts`)。

プリメイド Blueprint（Template 同梱）:
- **Scout**（プレイヤー、32 部品・約 600 kg）: Frame 3×7 のシャーシ、四輪、前面 Armor バンパー、
  上段に Pulse Cannon ×2（x=±1）と Thruster ×2（後方）。
- **Bulwark**（標的ダミー、26 部品・約 700 kg）: 四輪の台座、その上に 3 セル幅の「首」(Frame)、
  さらに上に Armor 10 個の砲塔ポッド。首を撃ち抜くとポッドが分離する。

---

## 3. 操作

| モード | 操作 |
|---|---|
| 共通 | `Tab` Build / Play 切替（即時） |
| Build | `W/A/S/D` カーソル移動（カメラ基準）、`R/F` 上下、`Space` 配置、`X` 削除、`Q/E` 回転、`1`〜`7` 部品選択、`M` 左右対称、`Ctrl+Z` / `Ctrl+Y` Undo / Redo、`F5` 保存、`F9` 読込、`←/→` カメラ旋回 |
| Play | `W/S` アクセル / ブレーキ・後退、`A/D` 操舵、`Shift` Boost（Thruster）、`Space` 射撃、`C` カメラ距離 |

検証用に `AssemblyArenaGame` の `Autopilot`（走行）と `BuildScript`（Build 操作）を Scene に書ける。
どちらも固定ステップの時刻で進み、`--play` の非対話起動（1 Frame = 1 固定 Step）で毎回同じ結果になる。

---

## 4. Build Mode の UX

- **ゴースト**: カーソルセルに選択部品の半透明風（Unlit 発光）表示。可なら緑、不可なら赤＋HUD に理由。
  左右対称 ON なら鏡像位置にも 2 個目のゴースト。
- **ライブ数値**: 部品数 / 64、総質量、重心 (x, y, z)、推力重量比、推定最高速（車輪駆動力と抗力の釣り合い）、
  車輪 / 浮上 / 推進 / 武器の数。重心は機体上に光る球マーカーで表示。
- **Undo / Redo**: 1 操作（対称配置の 2 個は 1 操作）単位のコマンドスタック。Blueprint だけを書き換える。
- **Blueprint**: YAML（`FormatVersion: 1`、`Name`、`Parts: [{Type, X, Y, Z, Rot}]`）。
  `Asset/Blueprint/<Name>.blueprint.yaml` に保存・読込。読込時に検証し、不正な部品は理由付きで捨てる。

---

## 5. 損傷と分裂のルール

標準破壊パイプライン（Roadmap 5.3）の順で、毎固定ステップ `AssemblyArenaGame::OnFixedUpdate` が実行する:

```text
入力 / Autopilot → 武器（弾の前進・SphereCast） → 命中収集（直撃 + 飛散 + レーザーゲート + 床カッター）
→ ダメージ適用 → 部品破壊 → 接続グラフ再計算（コックピットから BFS） → 分裂（デブリ Construct 生成）
→ 質量・重心・慣性の再計算 → 能力（Capabilities）再計算 → 物理表現の更新（複合 Shape / 質量）
→ 描画・エフェクト・ログ
```

- 命中した Shape の `shapeIndex` → Construct の部品 ID（物理表現の対応表）でどの部品かを特定する。
- 破壊された部品を除いた後、6 近傍の面接続で連結成分を求める。コックピットを含む成分が本体。
  それ以外の成分はそれぞれ新しい Construct（コックピット無し = デブリ）になり、同じローカル座標系・同じ姿勢で
  生成され、元の速度（並進 + 角速度 × r）を引き継ぐ。
- コックピットが壊れたら Construct 全体が操縦不能（車輪は懸架をやめ、ただの球体コライダーになる）。
- デブリも部品 HP を持ち、撃てばさらに砕ける。一定時間（20 秒）後に消える。
- 飛散: 命中点から 0.8 m 以内の同じ Construct の部品に、距離で線形に減衰するダメージ（最大 12）。
- 衝突ダメージはこのスライスでは入れていない（壁接触で自走ルートが不安定になるため。今後の課題）。
- 原因の表示: すべてのダメージは `DamageEvent {cause: pulse cannon | pulse cannon splash | laser gate | ground cutter, target part}` として
  戦闘ログ・命中マーカー・`[arena]` ログ行に流れる。

能力（Capabilities）は残った部品だけから毎回計算する:
- 車輪数 → 総駆動力。最高速は `sqrt(駆動力 / 抗力係数)` で、4 輪 16 m/s → 3 輪 約 13.9 m/s。
- 武器数 0 → 射撃不可（`fire blocked: no weapon` をログと HUD に出す）。
- 推進器数 → Boost 力。浮上パッド数 → 浮上力。

---

## 6. ステージ（1 アリーナ + 1 試走コース）

夜のネオン・アリーナ。+Z 方向に一本のコースが伸び、周囲を観客席（GPU カリングされる静的キューブ群）が囲む。

| 区画 | z | 内容 |
|---|---|---|
| Garage Pad | 0 | 発光グリッドの組立台。Build Mode の機体はここに固定される |
| Slalom | 12〜40 | 左右交互のボラード 5 本。チェックポイント 1（z 20）、2（z 40） |
| Firing Range | 50〜86 | 標的ダミー Bulwark（z 70）。停止して撃つ。z 86 に高さ 2.5 m 以上へ掲げた的（下を通り抜ける）。チェックポイント 3（z 70） |
| Laser Gate | 98 | 高さ 1.0 m（y=2 のセル列の中心 = 砲・推進器の高さ）。左右のエミッタがそれぞれ中央線までのビームで最初に触れた部品を切り、1.5 s 再充電する。チェックポイント 4 |
| Ground Cutter | 109〜111 | 左レーン（x -4〜-2）の床。接地した車輪を切る |
| Finish | 125 | ゴールライン |

自動検証の走行（`Autopilot`）: スラロームを抜ける → 停止してダミーの首を撃つ → ポッドが分離 → ダミーの右を回る →
レーザーゲートを中央線上で通って砲 2 門を失う → 床カッターで左前輪を失う（最高速が落ちる） → ゴールで撃とうとして `fire blocked`。
検証用の自動走行は 1 秒ごとに `[telemetry]`（位置・速度・接地輪数・入力）をログに出すので、止まった走行はログから読める。

---

## 7. ビジュアル方針

- **夜 + ネオン**: 黒に近い半光沢の床（ラフネス 0.5）にシアン / マゼンタ / 琥珀のネオンが映る。
  床をこれ以上光沢にすると、点光源のハイライトが白い大きな斑点になる（最初の撮影で確認）。
  月光の弱い平行光（CSM 影）と、数百の影なし点光源（街灯、コース縁、観客席）。
- **機体**: 部品ごとに素材色を変える（Frame: ガンメタル、Armor: 濃紺、Cockpit: 白 + シアン発光、
  Wheel: ゴム黒 + 発光ハブ、Thruster: 琥珀ノズル、Cannon: 赤い砲口）。損傷で赤く点滅、HP に応じて暗くなる。
- **ポスト**: TAA、SSAO、SSR（床の映り込み）、ブルーム、遠景の霧。
- **HUD**（ランタイム UI。エディタ ImGui は使わない）: 左上に機体名・モード・速度・能力、右上に部品数と質量、
  下に戦闘ログ、画面中央に照準、命中位置に浮かぶダメージ数字。Build ではパレットと配置可否の理由。

---

## 8. エンジン機能のショーケース対応

| 場面 | 使う機能 |
|---|---|
| 機体全体が 1 つの剛体 | PhysX 複合 Shape（ColliderComponent の Shape 群）、部品データから計算した質量・重心・慣性 |
| 車輪・浮上 | Physics Query: Raycast（自 Construct を `Ignore`）、`addForceAtPos` |
| 弾・レーザー | Physics Query: SphereCast / Raycast（Trigger を Include、`shapeIndex` で部品特定、自機を `Ignore`） |
| 分裂 | Scene に用意した剛体プールへの割り当て（実行時に構造変更・リソース読み込みをしない）、新しい動的 Actor、速度の引き継ぎ |
| 夜のアリーナ | Clustered Lighting（数百の点光源）、CSM、TAA、SSAO / SSR / ブルーム / 霧のポストグラフ |
| 観客席 | GPU カリング（StaticBatch。座席は 6 m 単位のブロック） |
| 発砲・命中・爆発・レーザー | Effekseer（`Asset/Effect/` の既存エフェクト） |
| HUD | ランタイム 2D オーバーレイ（Player View に合成） |
| 検証 | `--play` 決定的ロックステップ、`[log]` 行、Template の `ExpectLog` / `RejectLog`、キャプチャ比較 |

**Entity 数の予算**: Debug 実行ではエンジン側（エディタ UI が毎フレーム全 Entity を走査する、ISSUE-030）に
Entity 1 個あたり約 0.15 ms かかる。最初の版（2325 Entity）は CPU render 約 450 ms/フレームだった。
シーンの種類を変えて測ると、静的かどうかに関係なく Entity 数に比例していた（StaticBatch 自体は 0.6 ms）。
そこで座席を 1 席ずつではなく 6 m のブロックにし、点光源とプールを減らして約 1000 Entity にしている。
ゲーム自体の update は約 10 ms。

---

## 9. コード構成（昇格を見据えた境界）

```text
Source/GameApplication/Game/AssemblyArena/
├─ Core/        エンジン非依存（Smoke Test 対象）
│  ├─ PartCatalog.h        部品定義（質量・HP・機能・配置ルール）
│  ├─ Construct.h          正本データ: Stable ID 付き部品、Revision、格子インデックス
│  ├─ StructuralGraph.h    面接続の連結成分、コックピットからの分裂計算
│  ├─ MassProperties.h     質量・重心・慣性テンソル
│  ├─ Capabilities.h       残存部品からの能力
│  ├─ BuildEditor.h        配置検証（理由付き）、対称、Undo / Redo コマンド
│  └─ BlueprintYaml.h      Blueprint の YAML 入出力
└─ Runtime/     エンジン Adapter（Game Layer）
   ├─ AssemblyArenaGame.h   Scene に置く CustomScriptComponent。固定ステップのパイプライン、ガレージ操作、カメラ
   ├─ ArenaSceneAccess.h    エンジン境界: ログ、名前付き Entity プール、四元数、PhysX 変換
   ├─ ArenaConstruct.h      1 台分の実行時状態 + ConstructPhysicsBridge（正本 → 複合 Shape・質量。PhysX 操作はここに閉じる）
   │                        + ConstructRenderBridge（正本 → 部品ごとの描画ピース）
   ├─ ArenaWorld.h          Construct 群、エフェクト / ライトフラッシュのプール
   ├─ VehicleDynamics.h     車輪・浮上・推進・空気抵抗・姿勢安定
   ├─ ArenaCombat.h         発砲・弾・飛散 → ダメージキュー → 破壊・分裂・能力再計算
   ├─ ArenaCourse.h         チェックポイント・ゴール・レーザーゲート・床カッター
   ├─ ArenaHud.h            ランタイム UI
   └─ ArenaAutopilot.h      検証用の走行 / Build 操作スクリプト
```

不変条件: Construct（Core のデータ）だけが正本。Shape・質量・描画 Entity はいつでも捨てて正本から作り直せる。
部品の追加・削除は `BuildEditor`（Build）と `Construct::RemoveParts`（損傷）だけが行い、そのたびに Revision が進む。
Bridge は Revision の変化を見て派生表現を作り直す。

R2（Construct Kernel）へ昇格するときは Core をそのまま Domain Module へ移し、Runtime の Bridge を
Physics / Render Representation System に置き換える。Game 固有なのは部品の数値・ステージ・HUD・Autopilot だけ。

---

## 10. スコープ外（このスライスでは作らない）

マウスでの部品ピック、塗装、コピー&ペースト、複数 Blueprint ライブラリ UI、AI 対戦相手、ネットワーク、
音（既存の効果音資産が合わないため）、部品のメッシュ（立方体・球の組み合わせで表現）。

---

## 11. 検証（Templates/AssemblyArena）

| ケース | 内容 | 主な ExpectLog |
|---|---|---|
| build | Build 操作スクリプト: 対称配置、不正配置の理由、Undo / Redo、保存 → 読込の往復、Play ⇄ Build | `[build] place`、`invalid reason=occupied`、`undo`、`redo`、`roundtrip ok`、`mode=play`、`mode=build` |
| drive | 走行 Autopilot の全行程（キャプチャはゴール後） | `checkpoint 1..3`、`hit Bulwark`、`split construct=Bulwark`、`destroyed construct=Scout part=Pulse Cannon cause=laser`、`fire blocked`、`capability ... wheels=3`、`done` |
| showcase | 撃ち合いの最中のキャプチャ（ネオン・ブルーム・エフェクト・HUD） | `split construct=Bulwark` |
