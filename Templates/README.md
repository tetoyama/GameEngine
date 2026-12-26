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
└─ Asset/...
```

シーンはコミットする。検証用と Shardfall / AssemblyArena のシーンは `Tools/TemplateScenes` (C++) が書き出し、ほかはエディタで編集する。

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

## 収録テンプレート (検証スイート)

| Template | Category | Cases | 何を見るか |
|---|---|---|---|
| StarterScene | Starter | default | 新規プロジェクトの標準シーン (地面・空・太陽・小物)。シーンはコミット済み |
| ThirdPerson | Starter | start, run | 三人称視点のキャラクターとカメラ。階段・坂・跳び移り・段差での押し付け、同梱の人型モデルと Animator |
| Multiplayer | Starter | title, host | 友達と集まる部屋の画面と、コインを拾い合う庭。2 つ起動しての同期は `Tools/Verify/Test-Multiplayer.ps1` |
| VoxelWorld | Starter | view, far, walk, worlds | ブロックの世界。遠景・水・影、段差を歩く当たり判定、掘る・置く Script、光るブロック、シード値から作る世界とそのセーブ、飛行 |
| Parkour | Starter | run | 屋上を走り抜けるパルクール。乗り越え・滑り・壁走り・鉄棒・ぶら下がり・レール・ワイヤーの自動走行 |
| LanternGarden | Sample | title, autopilot, garden | メニュー・設定・セーブ・言語・実績・経路探索がそろった小さなゲーム。Script DLL の UI 購読と Component 操作もここで確かめる |
| PixelPlatformer | Sample | start, run, goal | ドット絵の 2D アクション。タイルマップ、コマ送りのアニメーション、平行投影のカメラ |
| MaterialGallery | Test | default | PBR metallic × roughness、Toon / RimToon / PBRToon / Unlit、IBL |
| ShadowCascades | Test | default (+perf) | CSM 4 カスケード、点光源 / スポットの影、アクネ・ピーターパン |
| TemporalMotion | Test | taa-on-motion, taa-off-motion, taa-on-static | TAA と速度 (細い形状、移動・回転物体、`--taa-verify-motion`) |
| PostEffects | Test | all | SSAO → SSR → Bloom → Fog → DOF のグラフ |
| ClusteredLightsStress | Test | gpu (+perf), bruteforce, heatmap | 512 灯のクラスタードライティング |
| RenderTest | Test | gpu, cpu | StaticBatch の GPU / CPU カリング |
| LodProbes | Test | lod, lod-off (+perf), lod-force2, lod-static-gpu (+perf), lod-static-cpu, probes, probes-off, probes-bake | LOD Group (画面サイズ閾値・ディザ Cross-fade・StaticBatch CPU/GPU) と Bake 済み Light Probe (L2 SH Grid) / Reflection Probe (Box Projection) |
| CharacterPhysics | Test | autopilot, joints, cct, script-api | `--play` でキャラクターを固定入力で走らせ、接地・接触・トリガーをログで判定 (`ExpectLog`)。joints はジョイント (振り子・ロープ・鎖・モーター・D6・破断)、cct は PhysX キャラクターコントローラ (段差・坂・押し出し) |
| SkinnedAnimation | Test | play, bind-pose, animator | GPU スキニングとクリップ / ブレンド、Animator (State Machine / Blend Tree / Event / Layer / Root Motion) |
| EffectsShowcase | Test | showcase, perf (+perf) | Effekseer の全描画タイプ（`--play`）と、画面内外の多数インスタンス |
| AssemblyArena | Sample | build, drive, showcase | 組み立て式車両のデモ。ガレージ編集・部位破壊・構造分離・重心再計算を `--play` のオートパイロットとログ (`ExpectLog`) で判定し、ネオンのアリーナを撮影 |

- 動きのあるケースは `--play` を使う。非対話起動では 1 Frame = 固定 1 Step になり、同じフレームは同じ時刻になる
  (`Tools/Verify/README.md` の「Play mode and engine log lines」)。
- `ExpectLog: ['<regex>', ...]` はケースの追加キー。エンジンのログ (stderr の `[log] ...` 行) に各正規表現が現れることを要求する。
  カンマと角括弧は含めない。
