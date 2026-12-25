# Voxel World

1 m のブロックでできた、どこまでも続く世界。歩き回って、飛んで、掘って、積める。

始めると世界の一覧が出る。「新しい世界」でシード値 (数字か英字。空ならおまかせ) を入れると、その種の世界の、歩き始めやすい陸に立つ。
同じシード値からは、いつも同じ世界ができる。一覧では、最後に遊んだ世界が後ろに見えている。

| 操作 | キーボード / マウス | ゲームパッド |
|---|---|---|
| 走る | WASD、矢印 | 左スティック |
| 歩く | Shift を押している間 | LB |
| 見回す | マウス | 右スティック |
| 跳ぶ | Space | A |
| 掘る / 置く | 左クリック / 右クリック | RT / LT |
| ブロックを選ぶ | ホイール | 十字キーの左右 |
| 形を変える (ブロック / スラブ / 階段) | R | 十字キーの上 |
| 飛ぶ / やめる | F か、Space を 2 回続けて | 十字キーの下か、A を 2 回続けて |
| 飛んでいる間: 上 / 下 | Space / Shift | A / LB |
| 飛んでいる間: 速く | Ctrl | 左スティックを押し込む |
| ポーズ | Esc | Menu |

## 中身

- "World": `VoxelWorldComponent`。位置を動かすと、世界の別の場所から始められる。`Seed` を変えると別の世界になる。
- "Menu": `VoxelMenu` (`Script/Script/VoxelMenu.cpp`)。世界の一覧、新しい世界、ポーズ、セーブ。1 つの世界が 1 つのセーブ (`world-1` 〜) で、
  種、変えたブロック、居場所と向き、飛んでいるか、選んだブロックと形、遊んだ時間が入る。
- "Player": `ThirdPersonCharacter` (`flySpeed` を 0 にすると飛べなくなる) と `VoxelBuilder` (`Script/Script/VoxelBuilder.cpp`)。置けるブロックは `VoxelBuilder` の `blocks`。
  スラブはねらった高さで上下が決まり、2 枚で丸ごとになる。階段は見ている向きへ上る。水の中へ置くと、水に浸かったブロックになる。
- 地形・バイオーム・ブロック・構造物の決まりは `Asset/Voxel/Default` の YAML。書き方は `Docs/Voxel_World.md`。

保存は自動。ブロックを変えて手が止まった時、30 秒ごと、ポーズした時、一覧へ戻る時に書く。
一覧の要らないゲームにするなら、"Menu" を `PauseMenu` に替え、`VoxelBuilder` の `saveSlot` に名前を入れる (ブロックの変更だけが残る)。

`Autopilot.scene`、`Worlds.scene`、`View.scene`、`FarView.scene` は検証用。シーンは `Tools/TemplateScenes/voxel_scene.cpp` が書き出す。
