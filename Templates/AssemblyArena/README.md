# Assembly Arena

ブロック状のパーツ（コックピット・フレーム・装甲・ホイール・ホバーパッド・スラスター・パルスキャノン）を
0.5 m グリッドに組み立てて乗り物を作り、夜のネオンアリーナで試走・射撃するデモ。
設計は [Docs/Games/AssemblyArena.md](../../Docs/Games/AssemblyArena.md)、コードは
`Source/GameApplication/Game/AssemblyArena/`（`Core/` はエンジン非依存、`Runtime/` がエンジンへのアダプタ）。

## 使い方

シーンは `Tools/TemplateScenes` の C++ ツールが書き出したものをコミットしている。作り直すとき:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/TemplateScenes/build_template_scenes.ps1 -Name AssemblyArena
```

`Main.scene` はキーボード操作、`Drive.scene` と `Build.scene` は検証用のオートパイロット (試走 / ガレージ操作)。

| モード | キー |
|---|---|
| ガレージ (Build) | WASD / 矢印: カーソル移動、R / F: 上下、Q / E: 向き、1〜7: パーツ選択、Space: 配置、X: 削除、M: 左右対称 ON/OFF、Ctrl+Z / Ctrl+Y: Undo / Redo、F5: `Asset/Blueprint/Custom.blueprint.yaml` に保存、F9: 読み込み、`,` `.`: カメラ旋回、Tab: 試走へ |
| 試走 (Play) | W / S: 前後、A / D: 操舵、Shift: スラスター、Space: 射撃、B: ハンドブレーキ、C: カメラ切替、Tab: ガレージへ（車両は修理される） |
| ポーズ | Esc (ゲームパッドは Menu)。設定と操作の割り当てもここから変えられる |

- 配置できない理由（未接続・干渉・ホイールの向き・銃口や排気口の遮蔽など）はゴースト（赤）と HUD に出る。
- 右パネルに質量・重心・最高速度の見積もりが常に出る。重心はガレージで黄色の球として見える。
- 部品は個別の HP を持つ。壊れた部品は外れ、コックピットから切り離された塊は別の剛体（残骸）として落ちる。
  ホイールが減ると遅くなり、キャノンが無くなると撃てない（HUD に `WEAPONS OFFLINE`）。

## コース

| z | 内容 |
|---|---|
| 0 | ガレージ（リフト） |
| 12〜40 | スラローム、チェックポイント z=20 / 40 |
| 50〜86 | 射撃場。標的ダミー「Bulwark」は首（3 セル）だけで装甲ポッドを支えている。奥の的は柱の上（下を通れる） |
| 98 | レーザーゲート（高さ 1.0 m、左右のエミッタがそれぞれ最初に触れた部品を切る、1.5 s で再充填） |
| 109〜111 | 左レーンの床カッター（接地したホイールを切る） |
| 125 | ゴール |

## 検証

`Tools/Verify/Invoke-RenderRegression.ps1 -Template AssemblyArena`

| ケース | 内容 |
|---|---|
| build | ガレージ操作（対称配置、無効理由、Undo / Redo、削除、保存→読み込みの往復、試走へ切替→ガレージへ）。ログで確認し、ガレージ HUD とゴーストを撮影 |
| drive | 試走全体: チェックポイント、ダミーの首を撃って分離、レーザーゲートで両キャノン喪失、床カッターでホイール喪失、ゴール、武器なしで射撃不可。ログで確認 |
| showcase | 同じ走行の射撃中を TAA 有効で撮影 |

プロジェクトのアセットは YAML のブループリントだけで、モデル・テクスチャ・エフェクトはエンジン同梱の
`Asset/`（cube / ball / white.tga / Effekseer サンプル）を参照する。
