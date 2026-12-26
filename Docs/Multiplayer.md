# マルチプレイ

最大 8 人ほどで、1 人が部屋を開き (Host)、ほかの人が入る (Client) 形。専用のサーバーは要らない。
動く見本は `Templates/Multiplayer` (歩いてコインを拾う) と `Templates/NightApex` (車のレース)。

## 始める

Hub で **Multiplayer** から新しいプロジェクトを作るのが早い。自分の Scene に足すなら:

1. どこかの Entity に `NetworkRoomComponent`。`PlayerPrefab` に 1 人分のキャラクターの Prefab、`SpawnPoint` に出る場所の名前の頭 (`Spawn` なら "Spawn 1" "Spawn 2"…)。
2. Prefab の根と、みんなに同じに見えてほしい動く物に `NetworkComponent`。
3. 画面は `Script/Script/NetMenu.h` (部屋を開く、同じ LAN の部屋の一覧、住所を打って入る) をそのまま使うか、`NetAPI` を直接呼ぶ。

1 台で試すには、書き出したゲームを 2 つ起動するか、引数で: `--host` と `--join 127.0.0.1` (`--net-name 名前`、`--net-local` はこの PC の中だけで通信、`--net-lag 100` は往復 100 ミリ秒の回線のまね)。

## 動きの合わせ方を選ぶ

**持ち主** が 1 人いて、その人の PC の計算が正しい、という決まりが共通の土台。Player の持ち主はその人、ほかは Host。

| | なぞる (`NetworkComponent` の `SyncTransform`) | 予測して寄せる |
|---|---|---|
| 仕組み | 届いた姿勢を 0.1 秒ほど前の時刻で滑らかにつなぐ | 相手の操作も送り、手元でも同じ物理を動かし、届いた正解へ少しずつ引く |
| 見え方 | 滑らか。ただし少し過去の位置 | 今の位置。急な操作の瞬間だけ少しずれ、すぐ戻る |
| 向く物 | 歩くキャラクター、箱、扉 | 車、ボールの奪い合いなど、速くてぶつかる物 |
| 手間 | 部品を付けるだけ | Script を書く (見本: `NightApexRace.h` の `PredictCar`) |

予測して寄せる時の要点:

- 送るのは時刻、位置、向き、速度、回転の速さ、操作。1 秒に 30 回、抜けてもよい送り方で。`SyncTransform` は切る。
- 受けた側は、届いた姿を「届くまでの時間」だけ先へ進めた所を正解とする。位置を直接書かず、速度を足して引く。
- ぶつかった直後は引く力を弱める。その時に届くのは、ぶつかる前の姿だから。
- 大きく離れた時 (コースに戻された、通信が途切れた) だけ、置き直す。

全体を巻き戻して計算し直す方式 (ロールバック) は無い。PhysX は接触の途中の状態まで正確には戻せず、毎回何コマも計算し直すのも重い。1 コマの差を争う格闘ゲームには、この土台は向かない。

## Script

```cpp
#include "Net/NetScriptAPI.h"
const NetAPI net(GetModuleTable<ScriptNetAPI>(), ref);

if(!net.IsMine()) return;                         // 自分が動かす物だけ動かす
if(net.IsHost()) net.Spawn("Asset/Prefab/Coin.prefab", position);   // 出す・消すのは Host
net.SetValue("phase", "play");                    // Host が書き、後から入った人にも届く値
net.Send("hit", "3");                             // 1 回きりの知らせ
while(const auto message = net.Receive("hit", m_cursor)) { ... }
net.Time();                                       // 全員で共通の時計。開始の合図は「この時刻に始める」と送る
```

- 点数や勝ち負けは Host だけが決める。Client から来た数字は疑う (範囲を確かめる)。
- 1 人で遊んでいる時は、自分が Host として同じコードが動く。
- 部屋にいる間は `GameMenu` のポーズを開いても時間は止まらない。
- 途中から入った人には、Host が Scene、出ている物、値、持ち主を渡す。Host が Scene を変えると全員が付いて行く。
- Host が抜けると部屋は終わる (次の Host への引き継ぎは無い)。

## つなぐ

UDP の 1 つの口 (`NetworkRoomComponent` の `Port`、既定 27960)。Windows のファイアウォールの確認では「許可」を選んでもらう。
同じ LAN なら一覧に出る。インターネット越しは、部屋を開く人がルーターでその口を開け、外から見える住所を伝える。

同じ時刻に 2 つの画面で見える車の位置のずれ (NightApex、実時間、1 台の PC で回線をまねて測った値):

| 往復の遅れ | 普段 | 最大 |
|---|---|---|
| 60 ミリ秒 | 0.4 m | 0.6 m |
| 120 ミリ秒、2 % の抜け | 0.3 m | 0.8〜2.6 m |

別々の PC や、本物のインターネット越しではまだ測っていない。

## 無い物

- 通信は暗号化しない。部屋の合言葉はそのままでは流れないが、中身は途中で読める。合言葉や個人の情報を `Send` しない。
- 不正の防止。持ち主の計算を信じるので、改造したゲームは自分の車や体を好きに動かせる。知らない人どうしの順位戦には使わない。
- Steam の招待や中継、IPv6、音声。
- 足し読みした Scene の同期、Animator の `Play` / `CrossFade` の直接呼び出しの同期 (Parameter と Trigger は合う)。

## 確かめる

`Tools/Verify/Test-Multiplayer.ps1` がゲームを 2 つ起動し、同じ時刻の位置と点が両方で合うかを比べる。通信の芯は `Tests/NetSmokeTest.cpp` (抜け、入れ替わり、壊れた小包、偽の住所)。
