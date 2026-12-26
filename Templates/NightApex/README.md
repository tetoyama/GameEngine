# Night Apex (Sample game: arcade racing)

題名の画面から表彰まで通して遊べるアーケードレース。設計は `Docs/Games/DemoGames.md`。

## 遊び方

| 項目 | 内容 |
| --- | --- |
| グランプリ | 4 コースを続けて走り、順位の点 (10 / 6 / 4 / 2) の合計で優勝を決める |
| 1 レース | コース、強さ、車を選んで 1 回だけ走る |
| タイムアタック | 1 台だけで走る。コースごとの自己ベストのゴーストが並走する |
| 友だちと走る | 最大 4 人の通信対戦 |
| 記録 | コースごとのベストラップと優勝の回数 |

| コース | Scene | 特徴 |
| --- | --- | --- |
| ベイサーキット | `Main.scene` | 夜の湾岸。題名の画面もここ |
| ドックサイド | `Dockside.scene` | 雨の港。直角が多く、滑りやすい |
| パインリッジ | `PineRidge.scene` | 朝の山。曲がりが続く |
| スカイライン | `Skyline.scene` | 夕暮れの都心。長く、速い |

車は 4 台で、加速・最高速・グリップ・ドリフトが違う。強さは 3 段階。文字は日本語と英語 (`Asset/Localization`)。

検証用の Scene は 2 つ。`Autopilot.scene` は湾岸を 2 周、`CupCheck.scene` はメニューから大会の表彰までを、どちらも AI だけで進める。

### コースを足す

1. `Source/GameApplication/Game/DemoGames/NightApex/NightApexCourses.h` に角の位置と半径を書く。ゲームと生成器が同じ表を使う。
2. `Tools/TemplateScenes/racing_scene.cpp` で景色を選ぶ。
3. `Tools/TemplateScenes/build_template_scenes.ps1 -Name NightApex` で道・縁石・壁・当たり判定・門・照明が入った Scene ができる。重なる道や急すぎる角はここで失敗になる。

生成器は `Main.scene` から車・UI・音を写す。`Main.scene` 自体は書き換えない。

## 操作

| キー | 動作 |
| --- | --- |
| W / ↑ | アクセル |
| S / ↓ | ブレーキ / バック |
| A D / ← → | ステアリング |
| Space / Shift | ハンドブレーキ (ドリフトのきっかけ)。ドリフトを抜けると溜めたメーター分のブーストが出る |
| R | リスポーン (レース後はリスタート) |
| 矢印 / WASD、Enter、Backspace、マウス | メニューを選ぶ、決定、戻る。ゲームパッドも使える |
| Esc (ゲームパッドは Menu) | ポーズ。設定と操作の割り当てもここから変えられる |

## 友達と走る

メニューの **友だちと走る** で部屋を開くか、同じネットワークの部屋を選んで入る。違うネットワークなら、開いた人の画面に出ている住所を打って入る。
最大 4 人で、空いた車は AI が走らせる。レースの途中で入ると、AI の車をその場で引き継ぐ。コースを選んでスタートするのは部屋を開いた人で、入った人の画面も同じコースへ移る。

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
`cup` は `CupCheck.scene` で 4 戦 (それぞれ 2 つ目のチェックポイントまで) と表彰を通し、題名に戻るまでを確認する。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template NightApex
```

ログは `[racer] ...` (`go`, `checkpoint car=0 cp=N`, `lap N time=`, `ghost armed`, `ghost playing`, `finish pos=`)。
