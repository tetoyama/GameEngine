# Scene を組む時の道具

Status: **Canonical — 2026-12-26**

| すること | 操作 | 自動化 (`Tools/MCP`) |
|---|---|---|
| 何でも探して実行する | `Ctrl+P`。`>` 操作、`@` Entity、`+` Component を付ける、`/` 資産 | — |
| 資産を画面へ置く | Assets Browser から Editor View へドラッグ。`Shift` で面の向きに合わせる | `editor.placeAsset` |
| 床に置く | 選んで `End` | `editor.snapToGround` |
| 画面の視点を覚える / 戻る | `Ctrl+1`〜`9` / `1`〜`9` | `editor.camera.get` / `set` |
| Component の値を写す | Inspector の Component を右クリック → Copy / Paste / Reset | `editor.component.copy` / `paste` / `reset` |
| 使っている資産を探す | Inspector の資産の欄を右クリック → Reveal in Assets Browser | — |
| Scene を開く | Assets Browser で `.scene` をダブルクリック。保存していない変更があれば先に聞く | `scene.load` |

- モデルと Prefab は、置いた所の面に底が付く。画像と `.matgraph` は、落とした物の画像や材質になる。
- 「床に置く」は、下にある当たり判定とモデルの面のうち、高い方へ下ろす。停止中は当たり判定が無いので、モデルの面だけを見る。
  骨で動くモデル、地形、Voxel の世界は、停止中は床として扱わない。
- 視点は `<Project>/Library/EditorCameras.yaml`、モデルと Prefab の小さな絵は `<Project>/Library/Thumbnails/` に残る。どちらも消してよい。
- どの操作も Undo で戻せる (視点を除く)。
