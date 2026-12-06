# Night Apex (Sample game: arcade racing)

夜のオリジナル周回コース (約 650 m、8 チェックポイント) を 4 台で 3 周するアーケードレース。設計は
`Docs/Games/DemoGames.md`。

`Asset/Scene/Main.scene` は生成物でコミットしない。Hub の「New Project」は作成時に自動で生成する。手動なら:

```powershell
python Templates/NightApex/generate_night_apex.py --out Templates/NightApex/Asset/Scene/Main.scene
```

Options: `--autopilot` (プレイヤー車も AI が運転。検証用)、`--laps N` (既定 3)、`--trees N` (既定 90)、
`--skyline N` (既定 40)、`--out <path>`。

## 操作

| キー | 動作 |
| --- | --- |
| W / ↑ | アクセル |
| S / ↓ | ブレーキ / バック |
| A D / ← → | ステアリング |
| Space / Shift | ハンドブレーキ (ドリフトのきっかけ)。ドリフトを抜けると溜めたメーター分のブーストが出る |
| R | リスポーン (レース後はリスタート) |
| Enter / Space | タイトルでスタート |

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
  手続き生成 PCM、BGM は `Asset/Audio/BGM.wav`。

## 検証

`Template.yaml` の `autopilot` ケースは AI が 2 周を走り切るまで進め、`ExpectLog` で go → チェックポイント →
1 周目ラップ → ゴースト記録 → 2 周目ゴースト再生 → フィニッシュを確認する。`race` は 15 秒時点のキャプチャ。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template NightApex
```

ログは `[racer] ...` (`go`, `checkpoint car=0 cp=N`, `lap N time=`, `ghost armed`, `ghost playing`, `finish pos=`)。
