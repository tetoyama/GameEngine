# Topple Yard (Sample game: physics demolition)

夕暮れの採石場に、動的剛体のブロック約 400 個で組んだ塔 12 本・レンガ壁 2 枚・石のピラミッド 2 基。
砲台から重い弾を 12 発撃ち、倒れたブロックの数を競う。設計は `Docs/Games/DemoGames.md`。

`Asset/Scene/Main.scene` は生成物 (既定で約 1000 エンティティ) でコミットしない。Hub の「New Project」は作成時に自動で生成する。手動なら:

```powershell
python Templates/ToppleYard/generate_topple_yard.py --out Templates/ToppleYard/Asset/Scene/Main.scene
```

Options: `--autopilot` (決まった照準計画で撃つ。検証用)、`--city N` (街の建物数。1 棟 = 静的インスタンス 2 個、
既定 220)、`--shots N` (弾数、既定 12)、`--out <path>`。

## 操作

| キー | 動作 |
| --- | --- |
| A D / ← → | 砲台の向き |
| W S / ↑ ↓ | 仰角 (弾道の予測点が出る) |
| Space | 発射 (装填 1.2 秒) |
| Enter | スタート (塔が落ち着くまで約 1 秒待つ) / リザルトで R か Enter: 塔を組み直して再挑戦 |

- 落ちた・滑った・傾いたブロック (落ち着いた姿勢から 0.6 m 下がる / 1.2 m ずれる / 約 35° 傾く) が 1 個 10 点。
- 12 発撃ち終わって揺れが収まるとリザルト (倒した割合で星 0〜3)。

## 中身

- `ToppleYardGame` (シーンの "Yard Manager") が照準・弾道予測・弾のプール・採点・カメラ・HUD を持つ。
  `ToppleBall` (各弾) は PhysX の接触コールバックのインパルスを貯め、強さに応じて土煙 (Effekseer) と音を出す。
- ブロックは個別の動的剛体 (autoMass)。弾は 40 kg の球。採点は毎ステップ全ブロックの姿勢を開始時と比べる。
- ブロックは最初 kinematic (凍結) で、弾や動いているブロックが近づいた分だけ動的剛体に戻す。
  ソルバーが毎ステップ 400 個を解かずに済み、高い塔が勝手にずれて崩れることもない。
- **規模の上限**: 現在のエンジンは Debug でエンティティ 1 個あたり約 0.15 ms の CPU コストがある (ISSUE-030)。
  そのため塔は「1 層 2 本の大きな梁」、壁とピラミッドも大きめの石で組み、動的ブロックを約 400 個、シーン全体を
  約 1000 エンティティに抑えている。ブロックを数千個に増やす (`tower()` の段数を上げる等) と Debug では
  フレームレートが大きく落ちる。インスタンス描画やバッチ化された剛体 (1 エンティティで多数の破片) がエンジンに
  入るまではこの規模が目安。
- 崖・瓦礫・街 (建物と窓) は `StaticEntityComponent` + `CullingComponent` の静的バッチで GPU カリング。
- 光: 低い夕日の CSM + 砲台まわりの点光源 4 灯。SSAO + ブルーム。
- 音: `Asset/Audio/Shot.wav` / `Bone.wav`、`Asset/Game/Platformer/Sound/Impact.wav` / `Clear.wav`、手続き生成の
  砲声・崩落音、BGM は `Asset/Audio/BGM.wav`。

## 検証

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template ToppleYard
```

`autopilot` ケースは `Target 00..11` の順に低い弾道を計算して撃ち、`ExpectLog` で発射・着弾・12 発目・
250 個ごとの倒壊ログ・リザルト (10 個以上) を確認する (Debug で間に合うよう autopilot は 3 秒間隔で撃つ)。`yard` は 1 発目の直後のキャプチャ。
ログは `[topple] ...` (`go`, `shot n=`, `impact shot=`, `toppled=`, `tick`, `result toppled=`)。
