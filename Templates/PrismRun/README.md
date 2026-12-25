# Prism Run (Sample game: neon action)

暗いネオンアリーナ (68 m 四方) を光る球で転がり、60 秒でプリズムをできるだけ集めるアクション。床の約 400 灯の
色付き点光源が音楽のように波打つ。設計は `Docs/Games/DemoGames.md`。

`Main.scene` は操作して遊ぶ。`Autopilot.scene` は検証用 (内蔵ドライバーがプレイ)。
どちらもエディタで開いて編集できる。

## 操作

| キー | 動作 |
| --- | --- |
| WASD / 矢印 | 移動 |
| Space / Shift | ダッシュ (クールダウン 1 秒。ダッシュ中はレーザーとスパイクをすり抜ける) |
| Enter | スタート / リトライ (リザルトでは R も可) |
| Esc (ゲームパッドは Menu) | ポーズ。設定と操作の割り当てもここから変えられる |

- プリズム 1 個 100 点。2.5 秒以内に続けて取るとチェインになり、倍率が最大 ×5 まで上がる。
- 赤いレーザーバー (回転) とオレンジのスパイク (往復) に触れるとシールドが 1 減る (1.5 秒無敵)。0 で終了。

## 中身

- `PrismRunGame` (シーンの "Run Manager") がゲーム全体を進める。`PrismRunner` (球) は PhysX のトリガー /
  接触コールバックを貯めるだけ。
- 球は動的剛体。速度を直接制御し、転がりに合わせた角速度を与える。ダッシュは `PhysicSystem::SphereCast`
  (StaticOnly、自分を Ignore) で壁と柱の手前で止まる。
- プリズムとハザードはトリガーコライダー。管理側が Transform を動かす (静的アクタは毎ステップ姿勢が同期される)。
- 床の 20x20 灯 + 柱 12 灯 + 球 1 灯はすべて影なし・Ambient 0 の点光源なので Clustered Lighting に乗る。
  毎フレーム色と強さを書き換えて波・ビート・球の周りの明るさを出す。床の格子・スタッド・壁は静的バッチ。
- Effekseer: 球が通った後に残る光 (`Basic/Trail`)、取得のきらめき、被弾の火花、ダッシュの輪 (`Asset/Effect/Basic`)。ブルーム。
- 音: `Asset/Audio/Synth` の `Coin` / `Impact` / `Clear` / `Landing`、手続き生成の
  ビープとチャイム、BGM は `Asset/Audio/Synth/Drive.wav`。

## 検証

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template PrismRun
```

`autopilot` ケースは内蔵ドライバー (最寄りのプリズムへ向かい、ハザードと柱から離れる力を足し、遠ければダッシュ)
が 60 秒を走り切り、`ExpectLog` で go → ダッシュ → 10 個目の取得 → 終了 (10 個以上) を確認する。`arena` は 20 秒時点の
キャプチャ。ログは `[prism] ...` (`go`, `dash n=`, `collect n=`, `combo chain=`, `hit shields=`, `finish collected=`)。
