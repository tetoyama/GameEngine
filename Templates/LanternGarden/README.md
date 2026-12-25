# Lantern Garden (Game Foundation)

夜の庭で、見回りを避けながら 8 つの灯籠をともす小さなゲーム。庭は 5 つあり、クリアすると次が開く。自分のゲームの出発点にするためのサンプルで、
タイトル・ポーズ・設定・結果画面、セーブ、日本語と英語、実績、経路探索が入っている。

| 操作 | キーボード | ゲームパッド |
|---|---|---|
| 歩く | WASD / 矢印 | 左スティック |
| しのび足 (気づかれる距離が半分) | Shift | LT |
| ポーズ | Esc | Menu |
| 戻る (メニュー) | Esc | B |
| 決定 | Enter | A |

6 つともすと門が開き、奥の 2 つへ行ける。3 回捕まると終わり。
見回りに見えるのは、ランプの光が届く所だけ。すぐ後ろに近づくと、しのび足でなければ気づかれる。

## 中身

- `Script/Script/GameMenu.*`: 画面の切り替えと設定。中身のゲームに依存しない。
- `Script/Script/LanternGarden.*`: ゲーム本体。シーンの "Garden Game" に付いていて、速さや残り回数は Inspector で変えられる。
- `Script/Script/WalkAnimator.*`: 動いた速さで立ちと走りを混ぜる。
- `Asset/Scene/Main.scene` と `Stage2`〜`Stage5.scene`: 庭 1 つが 1 シーン。クリアするとロード画面を出し、裏で読み込んでから次へ移る。
- `Asset/Localization/ja.yaml` / `en.yaml`: 画面の文字。
- `Asset/Input/Garden.inputactions`: 操作の割り当て。

`Autopilot.scene` は検証用で、人と同じボタンを押して 5 つの庭をクリアするまで進む。
シーンは `Tools/TemplateScenes/garden_scene.cpp` が書き出す。エディタで編集してもよいが、書き出し直すと上書きされる。
作り方と配り方は `Docs/Making_A_Game.md`。
