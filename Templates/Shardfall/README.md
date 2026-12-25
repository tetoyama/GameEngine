# Shardfall (Sample game: falling-block puzzle)

クリスタルのブロックを積むオリジナルの落ち物パズル。10x20 の盤面に 7 種のピースが落ち、横一列そろうと
その列は PhysX の破片になって飛び散る。既定は 150 ライン (レベル 15) でゴール。設計は `Docs/Games/DemoGames.md`。

シーンは `Tools/TemplateScenes` の C++ ツールが書き出したものをコミットしている。作り直すとき:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/TemplateScenes/build_template_scenes.ps1 -Name Shardfall
```

`Main.scene` はキーボード操作、`Autopilot.scene` は検証用 (内蔵プランナーがプレイ、40 ライン)、`AutopilotCpu.scene` は破片を
PhysX を使わず CPU で動かす。ゴールのライン数・開始レベル・乱数の種は管理 Component のフィールドで変える。

## 操作

| キー | 動作 |
| --- | --- |
| ← → / A D | 移動 (押し続けると DAS 0.17 s の後 ARR 0.05 s で連続移動) |
| ↑ / X / W | 右回転 |
| Z / Ctrl | 左回転 |
| ↓ / S | ソフトドロップ (20 倍速) |
| Space | ハードドロップ |
| C / Shift | ホールド (1 ピースに 1 回) |
| Enter | スタート / リトライ (リザルトでは R も可) |
| Esc (ゲームパッドは Menu) | ポーズ。設定と操作の割り当てもここから変えられる |

## ルール

- 7 種 1 組の袋から順に出る (シード固定の 7-bag)。NEXT は 5 個表示。
- 回転は壁蹴りテーブル付き (I ピースは別テーブル)。ゴースト表示あり。
- 接地してから 0.5 s でロック。移動・回転で猶予がリセットされる (最大 15 回)。
- 得点: 1/2/3/4 ライン = 100/300/500/800 × レベル。T-スピン、Back-to-Back (×1.5)、コンボ (+50 × コンボ数) あり。
  ソフトドロップ 1 点/段、ハードドロップ 2 点/段。10 ラインごとにレベルが上がり落下が速くなる。

## 中身

ゲーム本体は標準ライブラリだけのコア (Win32 / D3D11 / PhysX / ImGui / ECS に依存しない) で、Web Player
(ISSUE-050 でエンジンが Web で動くようになった後) でもそのまま使える:

- `ShardfallRules.h` ルール本体 (盤面・袋・回転と壁蹴り・DAS/ARR・ロック遅延・得点)。人の入力も
  オートパイロットも同じ `Rules::Step(dt, StepInput)` を通る。
- `ShardfallPlanner.h` 全回転 × 全列を試して盤面 (高さ・穴・凸凹・井戸) を評価し、回転・左右タップ・
  ハードドロップの入力列に変換する。
- `ShardfallSession.h` 状態機械 (タイトル → カウントダウン → プレイ → リザルト) とラウンドの統計。
- `ShardfallDebris.h` ライン消去の破片。打ち出し速度を決め、PhysX が無いときは CPU で落下・床でのバウンドを計算する。
- `Tests/ShardfallRulesSmokeTest.cpp` がコアを単体でビルドして確かめる (回転・壁蹴り・DAS/ARR・ライン消去と得点・
  ロック遅延・重力・7-bag・ホールド・オートパイロットで 20 ライン・破片)。
  `Tools/Verify/Invoke-SmokeTest.ps1 -Test ShardfallRulesSmokeTest`、CI は `game-smoke-tests.yml`。

エンジン側は薄い表示層だけ:

- `ShardfallGame` (シーンの "Shardfall") はキー入力を `SessionInput` にしてコアを進め、盤面を 200 個のキューブの
  プールに写し、消えた列のブロックを 48 個の破片プールで飛ばす。破片は `DebrisMode` が `auto` (既定) なら
  PhysX の動的剛体、物理システムかコライダーが無ければ CPU 計算 (`--debris cpu` で生成すると常に CPU)。Effekseer (粒子・花火・リング)、ブルーム、背景の浮遊クリスタルと
  10 灯の点光源 (Clustered Lighting、レベルで色相が変わる)。HUD とタイトル・リザルトは Runtime UI。
- 効果音は `Asset/Audio/Synth/*.wav` と手続き生成のチャイム、
  BGM は `Asset/Audio/Synth/Focus.wav`。

## 検証

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template Shardfall
```

`autopilot` ケースはプランナーが 40 ラインを消すまで進め、`ExpectLog` で go → ホールド → ライン消去 → レベル 3 →
ゴール → リザルトを確認し、`RejectLog` でトップアウトしないことを確認する。`play` は 25 秒時点のキャプチャ、`cpu-debris` は `--debris cpu` のシーンで破片の CPU 経路を確認する。
ログは `[shardfall] ...` (`go`, `hold piece=`, `clear lines=`, `level N`, `tick`, `goal reached`, `result`)。
