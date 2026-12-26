# Night Apex (Sample game: arcade racing)

夜のオリジナル周回コース (約 650 m、8 チェックポイント) を 4 台で 3 周するアーケードレース。設計は
`Docs/Games/DemoGames.md`。

`Main.scene` は 3 周で操作して遊ぶ。`Autopilot.scene` は検証用 (プレイヤー車も AI が運転、2 周)。
どちらもエディタで開いて編集できる。

## 操作

| キー | 動作 |
| --- | --- |
| W / ↑ | アクセル |
| S / ↓ | ブレーキ / バック |
| A D / ← → | ステアリング |
| Space / Shift | ハンドブレーキ (ドリフトのきっかけ)。ドリフトを抜けると溜めたメーター分のブーストが出る |
| R | リスポーン (レース後はリスタート) |
| Enter / Space | タイトルでスタート |
| Esc (ゲームパッドは Menu) | ポーズ。設定と操作の割り当てもここから変えられる |

## 友達と走る

タイトルで **N** を押すと部屋を開く。同じネットワークの部屋はタイトルに並び、**1～3** で入る。違うネットワークなら **J** を押し、開いた人の画面に出ている住所を打って Enter。
最大 4 人で、空いた車は AI が走らせる。レースの途中で入ると、AI の車をその場で引き継ぐ。スタートは部屋を開いた人が押す。もう一度 **N** で部屋を出る。

自分の車はいつも自分の PC が計算するので、ハンドルに遅れは出ない。相手の車は、送られて来た操作で手元でも同じ物理を動かし、届いた位置へ少しずつ寄せる
(`NightApexRace::PredictCar`、考え方は `Docs/Multiplayer.md`)。通信が悪い時にぶつかると、2 人の画面で弾かれ方が少し違うことがある。

## 中身

- `NightApexRace` (シーンの "Race Manager") が全車を固定順に FixedUpdate で進める。車体は PhysX の動的剛体
  1 個で、4 輪はレイキャスト (`PhysicSystem::Raycast`) のばね・ダンパ + タイヤ横力 + 駆動/制動力を
  `addForceAtPos` で与える。後輪の横グリップを落とすとドリフトになり、ドリフトメーターがブーストを溜める。
- AI 3 台はコース曲率から作った速度プロファイルと先読み追従。スキルとレーンが違う。
- チェックポイントはトリガー (`NightApexCar::OnTriggerEnter`)。順番どおり全部通るとラップ。
- ベストラップを取るとゴースト (半透明の車) が次の周から並走する。
- コース照明 (街灯・ゲート・投光器) は影なしの点/スポット光で Clustered Lighting に乗る。木と街並みは
  `StaticEntityComponent` の静的バッチ (GPU カリング)。TAA は EngineConfig で有効。
- **規模**: 現在のエンジンは Debug でエンティティ 1 個あたりの CPU コストが大きい (ISSUE-030、静的バッチでも同じ)。
  そのため路面・縁石・バリアは 2〜8 区間ぶんを 1 個の箱にまとめ、観客席は列ごとに 1 個、木 90 本・ビル 40 棟に
  抑えて、シーン全体を約 1100 エンティティにしている。`--trees` / `--skyline` で増やすと Debug では重くなる。
- HUD・タイトル・カウントダウン・リザルトは Runtime UI (`MiniGameRuntimeUi`)。エンジン音とスキール音は
  手続き生成 PCM、BGM は `Asset/Audio/Synth/Drive.wav`。

## 検証

`Template.yaml` の `autopilot` ケースは AI が 2 周を走り切るまで進め、`ExpectLog` で go → チェックポイント →
1 周目ラップ → ゴースト記録 → 2 周目ゴースト再生 → フィニッシュを確認する。`race` は 15 秒時点のキャプチャ。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template NightApex
```

ログは `[racer] ...` (`go`, `checkpoint car=0 cp=N`, `lap N time=`, `ghost armed`, `ghost playing`, `finish pos=`)。
