# Project Templates

`Templates/<Name>/` は Hub の「New Project」と自動検証の両方が使うプロジェクト雛形。
Unity Hub のテンプレート / Graphics Test Framework のような使い勝手を目指す。

## フォルダ構成

```text
Templates/<Name>/
├─ Template.yaml          # このファイルの契約（下記）。必須
├─ Project.geproject      # 通常のProject manifest
├─ thumbnail.png          # Hub表示用 (任意、16:9、推奨 640x360)
├─ README.md              # 目的と使い方 (任意)
├─ generate_*.py          # 生成シーンがある場合のみ。stdlibのみ、`--out <path>` を受ける。高々1つ
└─ Asset/...
```

生成されるシーンは `.gitignore` で除外し、コミットしない。

## Template.yaml

```yaml
FormatVersion: 1
DisplayName: Material Gallery           # Hub に表示する名前
Description: PBR の metallic / roughness を格子状に並べた比較用シーン。
Category: Test                          # Starter | Sample | Test
Tags: [rendering, pbr, ibl]
Thumbnail: thumbnail.png                # Template フォルダからの相対パス。無ければ Hub は既定画像
Order: 20                               # 一覧の並び順 (昇順)

# 自動検証 (Tools/Verify/Invoke-RenderRegression.ps1) の定義。Category: Test では必須。
Verification:
  - Name: default                       # ケース名 (Template 内で一意)
    Scene: Asset/Scene/Main.scene       # 省略時は Project.geproject の StartScene
    CaptureView: player                 # player | editor | final
    CaptureFrame: 120
    Arguments: [--player-view-realtime, 1280x720]   # Engine へ追加で渡す引数
    PerfFrames: 300                     # 0 なら性能計測しない
    PixelTolerance: 2                   # Compare-Capture の許容差
  - Name: taa-motion
    Arguments: [--player-view-realtime, 1280x720, --taa, on, --taa-verify-motion]
    CaptureFrame: 240
```

- `Verification` の各ケースは Debug x64 で、`Invoke-EngineCheck.ps1` 経由 (非表示・直列・低メモリ) で実行する。
- 期待画像と性能ベースラインはリポジトリに入れない。`%LOCALAPPDATA%\GameEngineVerify\baselines\<Template>\<Case>\` に保存し、
  `-Accept` で更新する。
- 決定的であること: 固定カメラ、固定時刻、乱数シードは生成スクリプト内で固定する。
