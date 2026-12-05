# Shardfall (Sample game: falling-block puzzle)

クリスタルのブロックを積むオリジナルの落ち物パズル。10x20 の盤面に 7 種のピースが落ち、横一列そろうと
その列は PhysX の破片になって飛び散る。既定は 150 ライン (レベル 15) でゴール。設計は `Docs/Games/DemoGames.md`。

`Asset/Scene/Main.scene` は生成物でコミットしない。Hub の「New Project」は作成時に自動で生成する。手動なら:

```powershell
python Templates/Shardfall/generate_shardfall.py --out Templates/Shardfall/Asset/Scene/Main.scene
```

Options: `--autopilot` (内蔵プランナーがプレイ。検証用)、`--goal N` (ゴールのライン数、0 = 無限)、`--level N`
(開始レベル)、`--seed N`、`--out <path>`。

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

## ルール

- 7 種 1 組の袋から順に出る (シード固定の 7-bag)。NEXT は 5 個表示。
- 回転は壁蹴りテーブル付き (I ピースは別テーブル)。ゴースト表示あり。
- 接地してから 0.5 s でロック。移動・回転で猶予がリセットされる (最大 15 回)。
- 得点: 1/2/3/4 ライン = 100/300/500/800 × レベル。T-スピン、Back-to-Back (×1.5)、コンボ (+50 × コンボ数) あり。
  ソフトドロップ 1 点/段、ハードドロップ 2 点/段。10 ラインごとにレベルが上がり落下が速くなる。

## 中身

- `ShardfallRules.h` は描画と無関係なルール本体 (盤面・袋・回転・DAS/ARR・ロック遅延・得点)。人の入力も
  オートパイロットも同じ `Rules::Step(dt, StepInput)` を通る。
- `ShardfallPlanner.h` は全回転 × 全列を試して盤面 (高さ・穴・凸凹・井戸) を評価し、回転・左右タップ・
  ハードドロップの入力列に変換する。
- `ShardfallGame` (シーンの "Shardfall") は盤面を 200 個のキューブのプールに写し、消えた列のブロックを
  48 個の動的剛体プールから投げる。Effekseer (粒子・花火・リング)、ブルーム、背景の浮遊クリスタルと
  10 灯の点光源 (Clustered Lighting、レベルで色相が変わる)。HUD とタイトル・リザルトは Runtime UI。
- 効果音は `Asset/Audio/Landing.wav` / `Bone.wav`、`Asset/Game/Platformer/Sound/*.wav` と手続き生成のチャイム、
  BGM は `Asset/Audio/BGM.wav`。

## 検証

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template Shardfall
```

`autopilot` ケースはプランナーが 40 ラインを消すまで進め、`ExpectLog` で go → ホールド → ライン消去 → レベル 3 →
ゴール → リザルトを確認し、`RejectLog` でトップアウトしないことを確認する。`play` は 25 秒時点のキャプチャ。
ログは `[shardfall] ...` (`go`, `hold piece=`, `clear lines=`, `level N`, `tick`, `goal reached`, `result`)。
