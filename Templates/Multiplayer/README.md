# Multiplayer

友達と部屋に集まって、制限時間のうちにコインを拾い合う庭。マルチプレイのゲームを始める時の出発点。

1. 1 人が「部屋を開く」。Windows の確認が出たら「許可」。
2. ほかの人は、同じネットワークなら一覧から選ぶ。違うネットワークなら、開いた人のメニューに出る住所を打って「この住所の部屋に入る」。

操作は ThirdPerson と同じ (WASD、Shift で歩く、Space で跳ぶ、E で手を振る、マウスで見回す、Esc でメニュー)。

## 中身

- "Room": `NetworkRoomComponent`。`Asset/Prefab/Player.prefab` を 1 人に 1 つ、"Spawn 1"～"Spawn 8" に出す。
- "Rules": スクリプト `CoinRush`。Host が時間、コイン、点を決め、全員が画面に出す。
- "Menu": スクリプト `NetMenu`。部屋の画面とポーズ、設定。
- 木箱と球は `NetworkComponent` 付きの物理の物。動かすのは Host なので、ほかの人が押すと少し遅れて動く。

仕組みと、速い物の合わせ方は `Docs/Multiplayer.md`。`Check.scene` は検証用 (ひとりで回る)。
Scene と Prefab は `Tools/TemplateScenes/multiplayer_scene.cpp` が書き出す。
