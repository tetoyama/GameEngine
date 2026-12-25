# Pixel Platformer (2D)

ドット絵の横スクロールアクション。コインを集めて旗まで走る。2D のゲームを始める時の出発点にするためのサンプル。

| 操作 | キーボード | ゲームパッド |
|---|---|---|
| 走る | A / D、左右の矢印 | 左スティック |
| ジャンプ (長く押すと高い) | Space / Z | A |
| ポーズ (設定、操作の割り当て) | Esc | Menu |

とげに触れるか落ちると、最初からやり直す (取ったコインはそのまま)。

## 中身

- `Asset/Scene/Main.scene` の "Map": ステージ。`TilemapComponent` に番号で並べてあり、Inspector のパレットから塗れる。
  土や板の輪郭がそのまま当たり判定になる。コイン・とげ・旗・草の番号は `PassThrough` に入れて、すり抜けるようにしてある。
- "Player": `SpriteAnimatorComponent` (立つ・走る・跳ぶ・落ちる) と `CharacterControllerComponent`、スクリプト `PixelPlatformer`。
  速さやジャンプの高さ、足場を離れてからも跳べる時間は Inspector で変えられる。
- "Camera": 平行投影。`OrthographicSize` 5.625 で、縦 720 の画面では絵の 1 ドットがちょうど 4 ドットになる。
- "Backdrop 0" から: 奥の景色。Z が大きいほどカメラに付いて動くので、遠くに見える。
- `Asset/Texture`: `Tools/SurfaceTextures/build_surfaces.ps1 -Pixels` が作る。自分の絵に置き換えてよい。

`Autopilot.scene` は検証用で、ゴールまでひとりで走る。
シーンは `Tools/TemplateScenes/pixel_scene.cpp` が書き出す。エディタで編集してもよいが、書き出し直すと上書きされる。
