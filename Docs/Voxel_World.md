# ブロックの世界

Status: **Canonical — 2026-12-25**

`VoxelWorldComponent` を Entity に付けると、1 m のブロックでできた、どこまでも続く世界になる。見本は `Templates/VoxelWorld`。
大陸・山脈・川・湖・気候・24 のバイオーム・洞窟・地下の湖と川・溶岩・鉱石・木・構造物を、`Asset/Voxel/Default` の YAML から作る。

## 1. しくみ

世界は **16 × 16 × 16 の立方体** ごとに作る。高さにも深さにも決まった上限は無い。
深さは `bottomLevel` (奈落の岩) を下げるほど増え、空には何 km でも積める。

| 層 | 場所 | すること |
|---|---|---|
| 地形 | `Engine/Voxel/VoxelTerrain.h` | 大陸・山脈・侵食・川・湖・緯度・気候を、縦の列ごとの高さと気候にする |
| マスの中身 | `VoxelForm.h` | ブロック + 形 + 液体の 2 バイト。形の一覧と、面・光・当たりが使う小さな箱の表 |
| 決まり | `VoxelRules.h` | YAML を読む。間違いは「どのファイルの何が」をコンソールに出し、読めた分で続ける |
| 生成 | `VoxelWorld.h` | 立方体の中身。どの順で、どのスレッドで作っても同じになる |
| 面と光 | `VoxelMesh.h` | 空の光、光るブロックの色つきの光、角の陰。同じ見た目の面はまとめる |
| 視線と設置 | `VoxelEdit.h` | 本当の形に当たる視線、置く場所と形の決定、水の中かの判定 |
| 水の広がり | `VoxelFlow.h` | 変わったマスの周りだけで、水を水源から一段ずつ広げる / 引かせる |
| 切り離された物 | `VoxelBody.h` | 倒れる木を見つけ、質量・重心・慣性を求め、切れた物を分ける |
| 保存 | `VoxelSave.h` | 変更と、生えた物の印と、切り離された物を 1 本のデータにする / 戻す |
| 読み込み | `VoxelStreamer.h` | 見る場所の周りを別スレッドで作る。物理と描画には依存しない |
| 取り置き | `VoxelCache.h` | 作り終えたメッシュ・遠景をディスクに置き、同じ世界を開き直した時は読むだけにする。編集中は `Library/Voxel`、ゲームではプレイヤーごとの場所の `Cache/Voxel`。セーブではないので、いつ消してもよい (合計 1 GB まで。環境変数 `GE_DISABLE_VOXEL_CACHE` で無効) |
| 表示・当たり判定 | `Scene/System/Voxel`、`Scene/System/Render/Features/Voxel` | GPU と PhysX へつなぐ |

読み込むのは次の立方体だけ。

- **外から見える高さ**: 地表、木、崖、空の光が届く穴の底まで。`View Distance` の範囲の、すべての列。
- **カメラの近く** (横 128 m、上下 64 m): 地下の洞窟も。

その先は `Far Distance` まで、高さと色と木だけの遠景になる。空の光は、間がどれだけ離れていても真上の物に遮られる
(高さ 3000 m に屋根を置けば、地上に影が落ちる)。

### マスの中身

1 マスは **ブロックの番号 1 バイト + 状態 1 バイト** (`voxel::Cell`)。状態は形 (6 bit) と、同じマスに入っている液体 (2 bit)。

- 形は、丸ごと / 下のスラブ / 上のスラブ / 階段 (4 方向 × 上下 × 角 5 種)。どれもマスを 2 × 2 × 2 に分けた箱の集まりで、
  面・光・当たり判定・視線は箱の表 (`Octants`) だけを見る。形を足す時は、番号を **後ろへ** 足して表に 1 行書く。
- 形をブロックの番号に混ぜない (「石のスラブ」という別のブロックを作らない) ので、cube のブロックは全部、そのままスラブにも階段にもなる。
- 液体は形と別に持つ。スラブ・階段・草花は水の中へ置けば水に浸かり、壊せば水が残る。使える液体は 3 種類まで (1 番は `water`)。
- 状態がすべて 0 の立方体は、状態の配列を持たない。丸ごとのブロックだけの所は、メモリも面を作る計算も前と同じ道を通る。
- 階段の角 (出っ張り・へこみ) は、隣の階段を見て自動で決まる。
- 液体のブロックは形を持たないので、形の 6 bit を水面に使う: 低さ (3 bit、0 = 満ちている .. 7) と、水源から流れて来た水かどうか (1 bit)。

### 水

- 水源 (もとからある川・海・湖、置いた水、水に浸かったブロック) は減らない。そこから横へ 7 マス、下へは落ちきるまで広がる。
  4 マス以内に落ちられる所があれば、そちらへだけ流れる。水源を断つと引く。水源 2 つに挟まれたマスは水源になる。
- 計算するのは、掘ったり置いたりして変わったマスの周りだけ (0.2 秒に 1 段)。手を付けていない川は計算しない。遊んでいる間だけ動く。
- 水面の角の高さは、角を囲む 4 マスの平均。隣どうしが必ず同じ高さになり、段差が坂になる。
- 自然の川は、次の段へ下りる手前から水面を少しずつ下げてある。海と湖は平ら。
- 液体ごとの広がり方は、`Blocks.yaml` の `flow` に書く。溶岩は 3 マスまで、1 マス 0.8 秒。水源は増えず、スラブや草花とは同じマスに入らない。

```yaml
lava: {shape: liquid, flow: {loss: 2, every: 0.8, soaks: false}, density: 2700, texture: Lava, light: 5.0}
```

| `flow` の項目 | 意味 |
|---|---|
| `loss` | 1 マス進むごとに下がる水位 (8 段のうち)。1 で 7 マス、2 で 3 マス届く |
| `every` | 1 マス進む秒数 (0.2 〜 10) |
| `refill` | 水源 2 つに挟まれたマスが水源になるか。書かなければ `water` だけ |
| `soaks` | スラブ・階段・草花と同じマスに入れるか (3 種類まで) |

- `light` のある液体は透けず、光って流れる絵になる (溶岩)。ほかの液体は、どれも水と同じ見た目になる。

### 液体が触れた時の反応

`Blocks.yaml` の `contacts` に、組み合わせを 1 行ずつ書く。相手は液体でもブロックでもよく、並べてもよい。

```yaml
contacts:
  - {liquid: lava, with: water, source: obsidian, flowing: cobble, under: stone}
  - {liquid: lava, with: [ice, packed_ice], other: water}
  - {liquid: lava, with: snow, other: air}
  - {liquid: lava, with: [grass, podzol, farmland], other: dirt}
```

| 項目 | 変わる物 |
|---|---|
| `source` | 触れた `liquid` が水源だった時、その `liquid` のマス (`with` が横か上にある時) |
| `flowing` | 触れた `liquid` が流れて来た物だった時 |
| `under` | `liquid` が真上から落ちて来た時の、下の `with` (液体) |
| `other` | `with` の方。どの向きから触れても。cube どうしなら、スラブや階段の形は残る |

- 上から順に見て、最初に当てはまった 1 つだけが起きる。書かない所は変わらない。水に浸かったスラブの水も、相手になる。
- 反応は続く。氷のそばに溶岩を置くと、氷が溶けて水になり、その水に触れた溶岩が黒曜石になる。
- 起きるのは、手を加えた所と、液体が動いた所の周りだけ。もとから隣り合っている地下の水と溶岩は、触るまでそのまま。
- スクリプトは、`voxel.Events()` の `kContact` で、起きた場所・できた物・前のブロックを受け取る (音や湯気に使う)。

### 丸太の向きと切り口

- `trunk: true` のブロックは、軸の向き (x・y・z) と、軸の両端が切り口かどうかを、形の番号の続き (43..54) に持つ。
  年輪の絵 (`top`) が出るのは切り口だけで、ほかの面は樹皮 (`side`)。寝ている丸太の樹皮は、軸の向きに通る。
- 自然の木は、読み込む時に、つながっている向きから軸を決める (`GrowLog`)。初めはどの面も樹皮。
- 丸太を取り除くと、そこへ端を向けていた隣の丸太に切り口が付く (`CutLogs`)。自然の木のままなので、その後に倒れるかどうかは変わらない。
- 人が置いた丸太は、置いた面から伸びる向きで、両端が切り口。`oak_wood` などは、切っても年輪の出ないブロック。
- 構造物では `form: log_x` (`log_y`・`log_z`) で両端が切り口、`form: bark_x` などで全面が樹皮になる。

### 倒れる木

- `trunk: true` のブロック (丸太) の下を掘ると、支えを失った部分が物理で動く物になる。葉は一番近い幹に付き、支えにはならない。
- 横へ張り出した枝は、地面や壁に当たらない (幹が枝につっかえて浮かず、地面へ寝るように)。
- 倒れるのは **自然の物だけ**。初めから浮いていた木と、人が置いた丸太は動かない。苗木から育った木は自然の物として扱う。
- 質量は、ブロックの `density` (kg/m³) × 形の体積の合計。重心と慣性もそこから出し、水より軽ければ浮く。
- 動いている物も、ねらって掘れる。幹が切れると 2 つに分かれる。止まれば眠り、セーブに入る。同時に 32 個までで、超えると古い物から素材に戻る。
- 今は木だけ。岩や土の塊は切り離されない。

## 2. 使い方

Component の項目は [Components.md](Reference/Components.md)。

- 世界の座標 0 が Entity の位置に来る。Entity を動かすと、世界の別の場所から始められる (x と z は 16 m 単位)。
  `y` を −112 にすると、海面が Scene の 0 になる。
- 当たり判定は、`CharacterControllerComponent` と Dynamic な Collider の周りだけに、遊んでいる間できる。
- 1 ブロックの段を跳ばずに上がらせるには、`CharacterControllerComponent` の `Step Offset` を 1.05 にする。
- 掘ったり置いたりした変更は、遊び終えると元に戻る。残すには、下の `Save` / `Load` を使う。
- 半分の高さの当たり判定もある。スラブと階段は `Step Offset` 0.55 でも上がれる。
- `ThirdPersonCharacter` の `Fall Height` は、世界の底より低くする (既定の −10 のままだと、谷や洞窟で始めの場所へ戻される)。

### スクリプト

```cpp
#include "Scene/System/Voxel/VoxelScriptAPI.h"

const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
if(const auto hit = voxel.Raycast(eye, forward, 6.0f)){    // スラブや階段の、本当の形に当たる
	voxel.Break(hit.block);                                // 見ているブロックを壊す。中の水は残る
	if(const auto cell = voxel.Aim(hit, forward, voxel.Find("planks"), VoxelBuild::Stairs)) voxel.SetCell(*cell);   // その手前に置く
}
const float ground = voxel.SurfaceHeight(x, z);            // 立てる一番上の高さ (スラブの上なら .5)
const bool swimming = voxel.LiquidAt(chest) != 0;          // 水に浸かったスラブの上の隙間も、水の中
const char* biome = voxel.Biome(x, z);
voxel.Fell(hit.block, forward);                            // Break と同じ。支えを失った木は、forward の向きへ倒れる
if(const auto log = voxel.RaycastBody(eye, forward, 6.0f)) voxel.BreakBody(log);     // 倒れた木を掘る
if(const auto flow = voxel.FlowAt(feet)) Push(flow->velocity);                       // 水の流れ。flow->source = 減らない水源か
```

`Aim` は、置いた後の中身を返すだけで、まだ置かない (置く前の見本を出す時にも使える)。スラブはねらった面と高さで上下が決まり、
同じブロックのスラブ 2 枚は丸ごとの 1 つになる。階段は見ている向きへ上る。水の中なら水に浸かる。
形を自分で決める時は `voxel.SetCell({position, id, voxel::MakeStairs({voxel::Facing::North})})`。

```cpp
game.Save("world", voxel.Save());                              // 変えたマスだけが入る
if(const auto data = game.Load("world")) voxel.Load(*data);    // 今の変更と入れ替わる
```

データはブロックを **名前** で覚えるので、`Blocks.yaml` を並べ替えても壊れない。無くなったブロックのマスは元の地形に戻り、
コンソールに名前が出る。別の種の世界のデータは読まない。形の無かった版 1 のデータも読める。

種から新しい世界を始める:

```cpp
const int32_t seed = voxel.SeedOf(typed);                      // 整数はその数、ほかの文字は文字から決まる数
voxel.Open(seed, {0, -112, 0});                                // この種の、手つかずの世界に替える。海面が Scene の 0
const auto feet = voxel.FindStart(0, 0);                       // 平らで乾いた、頭の上の空いた陸 (1 秒ほど)
```

`Open` の 2 つ目は、世界の座標 0 を Scene のどこに置くか。始める場所が原点に近くなるように、もう 1 度 `Open` で動かすとよい
(同じ種なら、作り直さずに動くだけ)。`Open` は変更を消すので、セーブの続きなら、その後に `Load` する。
埋まったキャラクターを上げるのはシーンの始まりだけで、`Open` の後はしない (洞窟の中のセーブが地表に出ないように)。

見本は `Script/Script/VoxelBuilder.cpp` (掘る・置く) と `VoxelMenu.cpp` (世界の一覧・シード値・セーブ)。読み込んでいない所のブロックは読めず (`IsLoaded`)、変えられない。

### 遊びながら建てて、書き出す

雛形「Voxel World」の「自由に作る」では、P で設計図の道具を出し入れする (`Script/Script/VoxelBlueprint.cpp`)。R で道具を替える。

| 道具 | 左クリック | 右クリック | ほか |
|---|---|---|---|
| 範囲を写す | 箱の 1 つ目の角 | 2 つ目の角 | ホイールで上の面を動かす。Enter で構造物のファイルに書く |
| 置く | 90° 回す | 置く | ホイールで選ぶ。置いた時の姿が先に見える |
| 面を伸ばす | 引っ込める | 伸ばす | 同じブロックでつながった面を、まとめて 1 マスずつ |

どれも Z で戻る。書いた物は `Asset/Voxel/Structures/build_1.yaml` のような 1 つのファイルになり、エディタの Voxel Structures で
名前を付け、直し、世界に出せる。書き出したゲームでは利用者のフォルダに書くので、置けるだけで、世界の生成には出ない。

自分のスクリプトからも呼べる:

```cpp
std::string text;
if(voxel.KeepPlan(corner, other, "my_house", text)) Log(text + " に書いた");      // 失敗なら 0 を返し、text に訳が入る
for(const ScriptVoxelPlan& plan : voxel.Plans()) Log(plan.name);                 // 世界の構造物と、書いた物の全部
const auto ghost = voxel.PlanCells("my_house", at, 1);                           // 置いたらどうなるか。まだ変えない
voxel.PutPlan("my_house", at, 1);                                                // 90° 回して置く
voxel.Extend(hit.block, hit.normal, 1);                                          // ねらった面を 1 マス伸ばす
voxel.UndoPlan();                                                                // PutPlan と Extend を 1 つ戻す
```

## 3. 世界を変える

### エディタで世界を直す (Voxel Structures)

メニューの Window → Voxel Structures。シーンに `VoxelWorldComponent` があり、遊んでいない時に使う。上の段で道具を選び、Editor View で使う。

| 道具 | すること |
|---|---|
| Select | ドラッグで箱を選ぶ。角と面のつまみで直す。Shift で広げる。Ctrl + クリックで、置いた建物を丸ごと選ぶ |
| Place / Remove | 1 マスずつ置く・消す |
| Brush | 引きずって使う。`Add` `Paint` `Erase` `Round off` (物の角を丸める)、地面を動かす `Raise` `Lower` `Smooth` `Flatten` `Roughen land`。形は 4 種類。`[` `]` で大きさ |
| Extrude | つながった面を、まとめて伸ばす・引っ込める |
| Stamp | 写した物か、一覧の構造物を置く。`,` `.` で回す |

- **Blocks**: 何種類でも混ぜられる。混ぜ方は、ばらばら (`Random`)、かたまり (`Patches`)、高さで移り変わる (`Height`)。Alt + クリックで、世界のブロックを拾う。
- **Mask**: 変えてよいマスを絞る。ブロックの種類 (それだけ / それ以外)、表面だけ、置いた物だけ / 地形だけ、選んだ箱の中だけ、高さ。
- **Symmetry**: 左右・前後・その両方の鏡か、90° ずつ 4 つ。階段と丸太の向きも合う。
- **Selection**: 箱を埋める (`Fill`)、壁 (`Walls`)、殻 (`Shell`)、置き換え (`Replace`)、消す (`Clear`)、写す・切り取る、ずらしながら重ねる (`Stack`)、動かす (`Move`)。
- どれも Ctrl+Z / Ctrl+Y で戻り、やり直せる。1 度に 300,000 マスまで。

地面を動かす筆は、草・土・雪などの表面の層を連れて動く。上の草花は付いて来て、木はその場に残る。半分の高さはスラブになる。

シーンを保存すると、変えた所は `Asset/Voxel/Edits/<シーンの名前>.voxels` に書かれ、Component の `Edits` に入る。遊び始めても、
書き出したゲームでも、その状態から始まる。遊んでいる間の変更は、止めると消える。`voxel.Open` で始めた別の世界 (世界の一覧から作る世界) には付かない。

### 構造物を作る (Structures の札)

1. 世界に建てて、Select で箱に選ぶ。
2. `From the world` で名前を付けて書く。人が置いた物だけを取るので、周りの土や草は入らない (地形ごと取ることもできる)。
   屋内の空気は `carve` として書かれ、斜面に置いても部屋が土で埋まらない。
3. 右の 3-D の見本と、段ごとの升目で直す。地形との合わせ方 (`ground`)、埋める段数、出るバイオームと多さを決める。
4. 保存する。1 つが `Asset/Voxel/Structures/<名前>.yaml` の 1 ファイル。`World.yaml` の `include: Asset/Voxel/Structures/*` が、フォルダの全部を読む。


`Asset/Voxel/Default` を丸ごと写し、Component の `World` に新しい `World.yaml` を指定する。`include` で分けたファイルは、
パスも書き換える。同じ `World.yaml` のままでも、`Seed` を変えれば別の世界になる。

### terrain と caves (World.yaml)

| 項目 | 意味 |
|---|---|
| `seed` | 世界の種 |
| `seaLevel`, `topLevel`, `bottomLevel`, `deepLevel` | 海面、山頂の限り、奈落、深い岩に変わる高さ |
| `continentScale`, `landAmount` | 大陸の間隔 (m) と陸の多さ (−0.5 〜 0.5) |
| `poleDistance`, `originLatitude` | 赤道から極まで (m) と、座標 0 の緯度 (度)。+Z が北 |
| `plateScale`, `mountainHeight`, `hillHeight`, `erosion` | 山脈の間隔、山と丘の高さ、侵食の強さ |
| `riverSpacing`, `riverWidth` | 川の間隔 (m) と太さ |
| `climateScale`, `temperature`, `humidity` | 気候の広さと、全体の気温・湿り気 |
| `caves.amount`, `caves.ravines` | 洞窟と地割れの多さ。0 で無し |
| `caves.water`, `caves.lavaLevel` | 地下水の多さと、溶岩で満ちる高さ |

### slabs (World.yaml): 斜面をなだらかにする

自然の斜面の 1 m の段の手前に、半分の段を挟む。地面の本当の高さの端数が 0.5 以上で、すぐ先に高い所がある列に置くので、
立方体の継ぎ目でもずれず、いつ作っても同じになる。地表のブロックはそのバイオームの物になり、水面より下では水に浸かる。

| 項目 | 意味 |
|---|---|
| `slabs.amount` | 0 で無し、1 で挟める所すべて |
| `slabs.maxSlope` | これより急な斜面と崖には置かない (高さ / 距離) |
| `slabs.reach` | 段から何 m 手前まで。大きいほど、なだらかな所にも広がる |

バイオームの `slabs` は、その多さに掛ける数 (0 で無し)。草花はスラブの上に立ち、木と構造物の下では取り除かれる。
階段は自然の地形には出ない。構造物 (`form`) と手で置く時だけ。

地下水は海面の近くより下で 128 m ごとの階に分かれ、階ごとに別の湖と川がある。

### blocks

`stone` と `water` は必須。`deepslate`、`bedrock`、`lava`、`ice` は、あれば使われる。253 種類まで。

```yaml
textures: {Rock: Asset/Texture/Voxel/Rock.png}    # 同じ名前の _normal / _orm / _emissive があれば一緒に使う
blocks:
  stone: {texture: Rock}
  grass: {top: Grass, side: GrassSide, bottom: Dirt, tint: grass}    # tint: 気候で色が変わる (grass / foliage)
  lamp: {texture: Crystal, light: 4.5}
  oak_log: {side: Bark, top: LogTop, bottom: LogTop, trunk: true, density: 600}   # trunk: 支えを失うと倒れる。density: 1 m³ の重さ (kg)
  fern: {shape: cross, texture: PlantFern}                           # shape: cube / leaves / cross / liquid
```

`tile` と `sideTile` は、画像 1 枚を何ブロックに広げるか。広げた画像は、向きを変えた絵と混ぜて繰り返しを隠す。レンガのように向きのある絵では `turn: false` にする。`mapColor` は地図の色。

### テクスチャの接続 (connect)

隣に仲間のブロックがあるかどうかで、出す絵を変える。立方体の継ぎ目をまたいでも正しくつながる。

```yaml
seaweed: {shape: cross, texture: PlantSeaweed, connect: {type: column, bottom: PlantSeaweedRoot, middle: PlantSeaweedMiddle, top: PlantSeaweedTip}}
glow_vine: {shape: cross, texture: PlantGlowVine, connect: {type: column, group: vine, hang: true, bottom: PlantGlowVineEnd}}
framed_brick: {texture: Bricks, connect: {type: frame, texture: Sandstone, width: 0.14}}
grass: {top: Grass, side: GrassSide, bottom: Dirt, tint: grass, connect: {type: slope}}
```

| `type` | すること | 使える形 |
|---|---|---|
| `column` | 縦に続く間、一番下 (`bottom`)・途中 (`middle`)・一番上 (`top`) の絵に分ける。書かない所は `side` の絵。草花では、向き・場所・揺れも根元から先まで 1 本につながり、水の中ではうねる (水面を越えても切れない) | cross, cube |
| `frame` | 仲間のいない側の縁にだけ、`texture` の枠を `width` (m) の太さで付ける。へこんだ角にも付く | cube |
| `slope` | 1 段下の手前にも仲間がいる段では、横の面にも上面の絵を出す。草の斜面に土のしまが出ない。崖には土が見える | cube |

- `group`: 同じ名前のブロックどうしもつながる (つるの途中と、光る先)。書かなければ自分だけ。
- `hang: true`: 上から垂れる物。付け根が動かず、先ほど大きく揺れる。
- `column` の絵は、上下の縁で茎の場所と太さをそろえておく (`Tools/SurfaceTextures/voxel_blocks.inl` の `DrawStrand`)。1 マスだけの時は `texture` の絵になる。
- `column` と `frame` のブロックは面を 1 マスずつ出すので、地形の大部分を占めるブロックには使わない。

### 隣へはみ出す縁 (spill)

草が土へ、雪が草へ、砂が砂利へとかぶさる。`rank` の大きいブロックが、小さいブロックや `spill` の無いブロックの上へ `width` (m、0.0625〜0.5) だけ広がる。

```yaml
grass: {top: Grass, side: GrassSide, bottom: Dirt, spill: {rank: 60, width: 0.28}}
moss: {texture: Moss, spill: {rank: 70, sides: true}}      # sides: 横の面でもかぶさる
```

- 色だけでなく、法線・粗さ・くぼみ・光 (`_normal` / `_orm` / `_emissive`) も一緒にかぶさる。縁はわずかに盛り上がり、下に影が付く。
- 縁の形は場所から決めたぎざぎざで、画像の画素にそろう。専用の画像は要らない。立方体の継ぎ目でも切れない。
- 使えるのは丸ごとのブロック (`cube`) だけ。

### 画素の細かさと光 (pixels)

`World.yaml` の `pixels: {folder: Asset/Voxel/Pixel, size: 16}` は、同じ名前の絵をこの Folder の 16 × 16 の物に替える。消すと、元の細かい絵に戻る。
絵は `Tools/VoxelWorld/generate_pixels.cpp` が作る (色・`_normal`・`_orm`・`_emissive`・画面用の `Asset/Voxel/Icon`)。
`VoxelWorldComponent` の `Pixel Light` は、影・太陽の光・映り込みを 1 画素ごとに区切る。影の縁が絵のマス目にそろい、日が動いても細かくちらつかない。`Rain` は雨、`Wetness` は地面のぬれ具合 (水たまり)。

### 遊ぶための決まり (Items.yaml)

持ち物、掘る速さ・道具・落とす物、レシピ、精錬、燃料。書き方はファイルの初めにある。読むのは `Script/Script/VoxelGame/Items.h`。
遊びの決まりは Engine に頼らないヘッダに分けてある: `Items.h`、`Inventory.h`、`Screen.h` (持ち物の画面の操作)、`Living.h` (体力・一日・かまど)、
`Area.h` (まとめて掘る・置く、明かり)、`Sky.h` (時刻と天気 → 光・空・霧)、`Creatures.h`。`VoxelSurvival` がこれらを世界と画面へつなぐ。
どの便利機能をどこから学んだかは [Voxel_QoL_Research.md](Design/Voxel_QoL_Research.md)。

スクリプトから使える物 (`VoxelAPI`、table 5): `Draw` (落ちている物などの箱と札)、`ImageOf`、`ShapeOf`、`SkyAt`、`GlowOf`、`ReadText`、`SetPicture`、`WeatherAt`、`ViewAspect`。

### 岩の仲間・細工・鉱石 (stones, works, vein, strata)

`Blocks.yaml` の `stones` に岩を 1 つ足すと、`works` の細工 (`granite_bricks` など) と、その岩の中の鉱石 (`granite_iron_ore` など) が自動でできる。
絵は岩の色と鉱脈の絵を重ねて作るので、組み合わせごとの画像は要らない。鉱石は、どの岩の中にも出る。

```yaml
stones: {granite: {}, marble: {}}                 # color: 細工の色。省くと岩の色から決まる
works: {bricks: {texture: WorkBricks}}
```

どの高さにどの岩が出るかは `Caves.yaml` の `strata` (段の厚み `thickness`、土地の広さ `region`、うねり `bend`、岩ごとの `weight` / `minY` / `maxY`)。
ブロックは全部で 253 種類までなので、岩と細工を増やし過ぎると、読み込みの時に間違いとして出る。
掘る速さは `Items.yaml` の `like`、レシピは `each: "#仲間"` で、まとめて書ける。

### 草の葉 (blades)

`grass: {blades: 0.13}` のように高さ (m) を書いたブロックの上面に、1 本ずつの葉が生える。数は GPU で作り、頂点の Buffer は持たない。
葉は画素の大きさ (1/16 m) にそろえた、先の平らな四角い形。根元の画素の色で生え、風でなびき、踏むと倒れ、雪が積もる。
`VoxelWorldComponent` の `Blade Distance` (見える距離) と `Blade Density` (本数) で軽くできる。

### 季節・天気・雲

| 項目 | 意味 |
|---|---|
| `Season` | 0 = 春、0.25 = 夏、0.5 = 秋、0.75 = 冬。草と葉の色、葉の落ち方、気温が変わる。暑い土地は色が変わらず、雨季と乾季になる |
| `Rain` | 荒れ具合。雨は全体に降らず、雲と一緒に流れる所にだけ降る。寒い所では雪になって積もる |
| `Clouds`, `Cloud Height` | 立体の雲の量と高さ。マスごとの塊の角を丸めた形で、中を光が通る。雨の降る所は、雲が厚く暗い。マスの地図は `VoxelCloudMapPS`、形と光は `VoxelCloudPS` |
| `Wind`, `Wind Direction` | 草・葉・雨・雪・雲の全部が同じ風で動く。雨と雪は屋根の下に入らない |

降りやすさは土地の湿り気で変わる。同じ荒れ具合でも、密林と湿地は広く降り、平原は中くらい、砂漠には降らない。
式は `Engine/Voxel/VoxelWeather.h` と `Source/Shader/Voxel/VoxelWeather.hlsli` に同じ物がある。片方を直したら、もう片方も直す。
スクリプトからは `voxel.WeatherAt(x, z)` で、その場の雨・雪・気温が分かる。

### 暮らす遊びの操作と画面

| 操作 | すること |
|---|---|
| F5 | 一人称と三人称の切り替え |
| B | 背負い袋を開く |
| 中ボタン | 見ているブロックを手に持つ |
| T | 合う道具への自動の持ち替えの入 / 切 |
| Shift + X | 手元のマスを補充する |

- **身に着ける物**: 持ち物の画面の左に、`Items.yaml` の `wear` に書いた所 (頭・首・背・手・指 2 つ・腰・足) が並ぶ。背負い袋は「背」に着ける。
  物には `wear: 所` と `gives: {効き目: 量}` を書く。効き目は `speed` `jump` `dig` `damage` `swim` `air` `reach` `magnet` `glide` `fall` `guard` `breath` `heal` `smelt`。
  一部はレシピで作れ、どれも倒した影がまれに落とす (`finds`)。
- **台の上での作業**: 作業台とかまどは、カメラが寄って、材料が台の上に並ぶ。作業台に並べた物は、離れても台に残り、セーブにも入る。
  E・Esc・歩く・跳ぶ、で離れる。「いつもの画面」のボタンで普通の画面に替えられ、選んだ方を覚える。さえぎる物があって寄れない時も普通の画面になる。
- **手**: 一人称では、置く・開ける・収穫する時に手が伸びる。チェストはふたが開く。操作は手の動きを待たない。
  持っている物は、視線に少し遅れて付いて来る。斧やつるはしは大きく遅く、剣は速く払う。着地で沈み、当たった所で一瞬止まる (`Hand Sway` で弱められる)。
- **粒**: 掘ったブロックの絵の 1/16 が飛び散って弾む。ほかに、走った足元、水しぶき、滝つぼ、松明の火の粉、暖かい夜の蛍、洞窟のほこり (`Particles` で量を変える。0 で無し)。
- **倒れた木**: 掘ると分かれ、空の手で「置く」を押すと押せる。動いている幹に当たると、重さと速さに応じて痛い。まとめて掘るキーで、幹を一度に刻める。
- **水と溶岩**: バケツでくめるのは水源だけ。流れは、人と落ちている物を押す。違う液体の面へ向けてバケツを使うと、その上に注ぐ。
- **溶岩**: 触れると大けがをし、出ても 4 秒は燃える。水か雨で消える。落とした物は燃えてなくなる。水で固めると黒曜石や丸石になり、湯気と音が出る。
  黒曜石は結晶のつるはしでだけ掘れる。


### biomes

条件に合う中で、`temperature` (−1 氷 〜 1 砂漠) と `humidity` (0 〜 1) が一番近い物になる。

```yaml
biomes:
  taiga:
    conditions: {temperature: -0.12, humidity: 0.62, maxMountain: 0.85}   # ほかに minHeight / maxHeight、minSlope / maxSlope、minMountain、minHard、water
    size: {average: 220, min: 70, max: 600, distribution: perlin}         # voronoi なら角ばった区切り
    rarity: {weight: 1.3}
    blocks:
      layers: [{block: dirt, thickness: 4}, {block: grass, thickness: 1}] # 下から順。最後が地表
      cliff: {block: stone, slope: 1.05}                                  # 急な斜面に出る岩
    algorithms: [{type: boulders, params: {chance: 0.07, block: stone, moss: mossy_stone}}]
    structures: [{structureName: ruined_tower, algorithm: grid, params: {spacing: 400}}]
    trees: [spruce_a, spruce_b]
    plants: [fern]
    density: {trees: 4.2, plants: 34}                                     # 16 × 16 m あたりの数
```

- `layers` には、決まった高さに混ぜる `{block: packed_ice, fill: {minY: 60, maxY: 65}, randomChance: 0.5}` も書ける。
- 構造物の `algorithm` は `scatter` (`count`)、`grid` (`spacing`, `chance`)、`random_cluster` (`chance`, `radius`, `count`)。

| 地形のアルゴリズム | 数値 |
|---|---|
| `ice_polygons` 凍った割れ目 | `block`, `base_radius`, `radius_variation`, `depth_scaling` |
| `surface_patch` 地表の一部を替える | `block`, `scale`, `amount`, `depth` |
| `strata` 色の違う地層 | `blocks` (空白で区切る), `depth`, `skip`, `bend` |
| `boulders` 大きな岩 | `chance`, `block`, `moss`, `min_radius`, `max_radius` |
| `rock_spires` 岩の柱 | `chance`, `block`, `min_height`, `max_height` |

### structures / trees / plants / decorations

`data` は下の段から上の段へ、段の中は奥行き → 幅の順。1 文字が 1 ブロックで、番号は `blocks` の `id` (0〜9、a〜z、A〜Z)。
`.` は「何もしない」。空気も「何もしない」で、`carve: true` なら地面を消す。`{id: 1, block: planks, form: slab, liquid: water}` のように、水に浸かった物も書ける。
構造物の中の `spawn: [{biome: plains, chance: 0.02}]` は、そのバイオームに出す (バイオームの側に書くのと同じ)。同じ名前がもうあれば間違いになり、`replace: true` なら差し替える。`blocks` に `form: stairs_east` と書けば、その形で置く
(`slab`、`top_slab`、`stairs_east` / `north` / `west` / `south`、逆さは `top_stairs_…`。`rotation` で一緒に回り、角は自動)。48 × 128 × 48 まで。1 ブロックだけなら `block: fern`。

`sink` (埋める段数)、`rotation`、`rarity`、`randomChance`、`minY` / `maxY`、`positionType` (`ground` / `water` / `underground`)、
`biomeConstraints` を書ける。`structures` だけは、置く時に形を変える `algorithms` を持てる:
`hollow` (`minY`, `maxY`)、`add_icicles` (`block`, `count`, `length`)、`weather` (`chance`, `moss`, `mossChance`)。

`spawnEntities` と `lootTables` は名前を読むだけ。敵や宝を出す処理は、まだエンジンに無い。

### 構造物と地形の合わせ方 (ground)

構造物に `ground:` を書く。`ground: blend` のように合わせ方だけでも、下のように細かくでもよい。
バイオームの `structures` の項目にも書けて、書いた物だけが構造物の側の決まりに勝つ (平原では `blend`、山では `raise` など)。

```yaml
ground: {fit: blend, level: average, area: base, margin: 1, blend: 8, maxDifference: 7, footing: cobble, footingDepth: 3}
```

| `fit` | 地形 | 高さ (`level: auto`) | 向く物 |
|---|---|---|---|
| `none` (既定) | 変えない。台座は無い | 中心の地面 | 岩、氷の柱、わざと傾いた所に置く物 |
| `cut` | 高い所を削ってならす。盛らない | 一番低い所 | 斜面に食い込む家、採石場 |
| `raise` | 低い所を盛り、高い方に合わせる。削らない | 一番高い所 | 見張り台、城 |
| `blend` | 平らな敷地を作り、周りをなだらかにつなぐ | 平均 | 塔、村の家 |
| `follow` | 変えない。構造物の縦の列ごとに地面へ合わせる | 列ごと | 石垣、柵、道 |
| `stilts` | 変えない。水平に置き、一番下のブロックを地面まで伸ばす。水の上にも置ける | 一番高い所 (水面も) | 高床、桟橋、立石 |

| 項目 | 意味 |
|---|---|
| `area` | 台座の領域。`base` (一番下の段にブロックのある所。既定)、`all` (上の段の張り出しも)、`box`、`circle`、または `["0110", "1111"]` のような升目 (奥行き × 幅。`0` 以外が台座) |
| `margin` | 領域を外へ広げる幅 (0〜8 m) |
| `blend` | その外で、もとの地形へ戻す幅 (0〜24 m)。0 で切り立つ。書かなければ `blend` は 8、`cut` と `raise` は 3 |
| `level` | `auto` / `low` / `average` / `high` / `centre` (中心の列) |
| `maxDifference` | 領域の中の高低差がこれを超える所には置かない (既定 8)。`none` では見ない |
| `footing` | 台座のブロック。書かなければ、その土地の草や砂のまま |
| `footingDepth` | 台座や脚を地面の下へ埋める深さ (既定 3) |

`cut` / `raise` / `blend` は、地形の列を作る前に自然の高さだけを見て決まる。だから地表の層もスラブも、ならした後の地面に付き、
裾にはスラブの段ができる。敷地に草木は生えない。ならすと水が入る所には置かない。敷地が重なる時は片方だけが残る。
遠景は、もとの地形のまま描く。

### caveBiomes と ores

`Caves.yaml` を見る。洞窟のバイオームは真上の気候と地表からの深さ (`minDepth`, `maxDepth`) で決まり、床・壁・天井の岩と、
`onFloor` / `onCeiling` に生える物を持つ。鉱石は `perChunk` (16 × 16 m の列あたりの数)、`size`、`minY`、`maxY`。

### アルゴリズムを足す

C++ で `voxel::Algorithms::Instance()` の表へ、名前と関数を足す (`VoxelWorld.h` の終わりが見本)。世界を作る前に足すこと。
乱数は渡された `random` か、座標と `seed` の `Hash` だけを使い、書き込みは自分の列と隣 (16 m 以内) に収める。
どちらかを破ると、作る順番で結果が変わる。

## 4. 確かめる

- `Tests/VoxelWorldSmokeTest.cpp`: 決まりの読み込み、作る順番、継ぎ目、設置と掘削、高空、奈落、当たり判定。形の面の過不足、
  水面、視線と設置、保存 (古い版も)、テクスチャの接続、水面を越える草の揺れ、自然のスラブと岸辺、シード値と始める場所、
  構造物と地形の合わせ方 (6 種類)、隣へはみ出す縁、水の広がりと水面、溶岩と液体の反応、丸太の向きと切り口、倒れる木 (24 種類の木・質量・分かれ方・保存)。
  構造物の書き出しと読み直し、エディタの筆・混ぜ方・覆い・対称・面の押し出し・箱の道具もここで確かめる。
- `Tests/VoxelGameSmokeTest.cpp`: 持ち物・レシピ・かまど・体力・まとめて掘る・葉・明かり・空・生き物・粒・手の動きの決まり。
- `Tools/VoxelWorld/world_preview.cpp`: 地図 (`top` / `biomes`) と断面 (`section`) を画像にする。
- `Tools/VoxelWorld/bench.cpp`: 列・立方体・面・当たり判定を作る時間。
- `Templates/VoxelWorld`: 歩いて、掘って、塔を建て、階段とスラブを上り、飛んで降りる自動の確認 (`Autopilot.scene`)。
  木を育てて切り、作って、焼いて、死んで荷物を取り戻す自動の確認 (`Survival.scene`)。
  種から世界を 2 つ作り、保存して開き直し、1 つを消す自動の確認 (`Worlds.scene`)。

## 5. まだ無い物

- 自由に作る世界での泳ぐ動き (暮らす世界では泳げる)。
- 遠景はスラブも、構造物のためにならした敷地も描かない (高さは自然の地面のまま)。
- 溶岩は、木や葉に火をつけない。倒れた木が溶岩に入っても燃えない。水車のように、水で動く物は無い。
- 構造物に、宝箱の中身は書かれない。手で置く時は、地形との合わせ方 (`ground`) も `algorithms` も働かない。
- エディタの筆に、道を引く・文字を書く・好きな角度に回す、は無い。
- 物理で動くのは木だけ。岩・土の塊、船、動く物の上を歩いて運ばれることは、まだ無い。砂が落ちるのは、暮らす世界で手を加えた所だけ。
- ドアとレバー。物の中の物 (背負い袋の中に背負い袋) と、宝箱に入った身に着ける物。
- 防具、経験値、付与、村人、地図、石碑での移動。
- 経路探索 (`NavAgent`) は、この世界の地面をまだ歩けない。
