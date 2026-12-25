# Third Person

三人称視点のキャラクターが走り回れる庭。3D アクションや探索のゲームを始める時の出発点。

| 操作 | キーボード / マウス | ゲームパッド |
|---|---|---|
| 走る | WASD、矢印 | 左スティック |
| 歩く | Shift を押している間 | LB |
| 見回す | マウス | 右スティック |
| 跳ぶ | Space | A |
| 手を振る | E | Y |
| ポーズ | Esc | Menu |

エディタでは Esc を押すとカーソルが戻り、Play View をクリックするとまた操作に戻る。

## 中身

- "Player": `CharacterControllerComponent` (段差・坂・木箱を押す力)、`AnimatorComponent` (`Asset/Animator/Character.animator`)、
  スクリプト `ThirdPersonCharacter`。速さ、ジャンプの高さ、カメラの距離やマウスの感度は Inspector で変えられる。
- 見た目を変えるには "Player" の `ModelRendererComponent` の FilePath を `Asset/Model/Characters` の Keeper / Guard / Robot に差し替える。
  骨が同じなので動きはそのまま使える。
- "Camera": 位置と向きはスクリプトが決める。間に壁があれば手前へ寄る。
- 入力の割り当ては `Asset/Input/Player.inputactions`。`Look` はマウスを動かした量 (`<Mouse>/delta`)、`LookStick` はスティックの傾き。

"Menu" の `PauseMenu` が、ポーズ・設定 (音量、振動、マウスの速さ、上下の反転、全画面、垂直同期、大きさ、言語)・操作の割り当ての画面を動かす。
配置や色は "Pause UI" "Settings UI" "Controls UI" を編集する。文字は `Asset/Localization`。
タイトルや結果の画面も要る場合は、代わりに `Script/Script/GameMenu.h` を継承する (見本は `Templates/LanternGarden`)。

`Autopilot.scene` は検証用で、階段・坂・足場をひとりで回る。`CheckSettings.scene` と `CheckControls.scene` も検証用。
シーンは `Tools/TemplateScenes/third_person_scene.cpp` が書き出す。エディタで編集してもよいが、書き出し直すと上書きされる。
