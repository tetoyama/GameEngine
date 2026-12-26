# Demo Games (ISSUE-049)

Status: **設計 → 実装中**

エンジンの機能を「遊べる小さな完成品」で見せるデモ 4 本。どれもオリジナル作品で、既存タイトルの名前・ロゴ・
キャラクター・コース・音楽・見た目は使わない。各ゲームは `Templates/<Name>` (Category: Sample) として Hub の
ギャラリーから作成・起動でき、`--play` の決定的オートパイロットで自動検証する。

| Template | ゲーム | 見せるエンジン機能 |
|---|---|---|
| `NightApex` | 夜のサーキットを走るアーケードレース | PhysX レイキャスト車輪サスペンション + トリガー、TAA + モーションベクトル、数百のコース照明 (Clustered)、樹木の GPU カリング、Bloom / Fog |
| `Shardfall` | 3D の落ち物パズル (10x20) | 決定的ゲームロジック、消去ラインの物理デブリ (PhysX)、Effekseer、Bloom、Runtime UI |
| `PrismRun` | ネオンアリーナを駆けるアクション | 数百色の点光源 (Clustered Lighting)、Effekseer トレイル、トリガー / 接触イベント、シェイプキャスト |
| `ToppleYard` | 大きなブロックの塔を弾で崩す | 約 400 の動的剛体 (ISSUE-030 のため抑えめ)、静的インスタンスの GPU カリング、接触イベント (インパルス)、SSAO |

## 共通の作り (Source/GameApplication/Game/DemoGames/Common)

- **1 ゲーム = 1 つの管理 Component** (`CustomScriptComponent` 派生、header-only、`componentList.h` の X-macro で登録)。
  シーン は見た目と剛体を全部持ち、Component は名前でそれを探して動かす。
  実行中に Entity を生成しない (プールをシーンに用意しておく) ので、生成順や Command Buffer に依存しない。
- **セッション**: `Title → Countdown (3-2-1-GO) → Playing → Result` (`DemoSession`)。Title は Space / Enter で開始、
  Result は R でリトライ。オートパイロット時は Title を 0.5 秒で抜ける。
- **Runtime UI**: `MiniGameRuntimeUi` (D2D の矩形と文字、1280x720 基準の uniform-fit 座標) を `OnDraw` で使う。
  エディタの ImGui は使わない。
- **音**: `Tools/Sounds` が作る曲と効果音 `Asset/Audio/Synth/*.wav` を使い、
  エンジン音やビープなど足りない音は実行時にメモリ上で合成した PCM (`DemoProceduralAudio`) を `AudioComponent` に渡す
  (ファイルは作らない)。シーンに `Sfx 0..N` の AudioComponent を置き、ラウンドロビンで鳴らす。
- **エフェクト**: シーンに Effekseer の `EffectComponent` プール (`PlayOnStart: false`) を置き、Transform を動かして
  `Play` する。トレイルは Transform に追従させる。
- **決定性**: `--play` の非対話起動は 1 Frame = 1 FixedUpdate (1/60 s)。ゲームロジックは FixedUpdate で進め、乱数は
  シード固定の xorshift。オートパイロットは人間と同じ「入力」を生成して同じ経路を通す。
- **ログ**: `[racer] / [shardfall] / [prism] / [topple]` で始まる `LOG_INFO` (非対話起動で stderr の `[log] info ...`)。
  Template.yaml の `ExpectLog` がこれを判定する。

## 1. NIGHT APEX (アーケードレース)

- **車両**: シャシーは動的剛体 (箱コライダー、質量 1200 kg、重心を下げる)。4 輪はそれぞれ `PhysicSystem::Raycast`
  (StaticOnly、自分を Ignore) でサスペンションを求め、ばね + ダンパー力を接地点に、駆動・制動・横グリップ力を重心高さに
  加える (横転しにくいアーケード調整)。速度に応じて舵角を絞る。ドリフトはハンドブレーキ (Space) で後輪グリップを落とし、
  ドリフト中はカウンター補助。ドリフトを続けるとブースト (加速) が溜まる。
- **コース**: Catmull-Rom の閉曲線 (オリジナル、約 0.8 km、ヘアピン・S 字・高速コーナー・ストレート) を生成スクリプトで
  サンプリングし、路面・縁石・左右のバリア (静的箱コライダー) を並べる。中心線の点列は Component の `TrackPoints` に渡す
  (AI・順位・ミニマップ・逆走判定で使う)。
- **コースの表**: `Main.scene` 以外の 3 コースは `NightApexCourses.h` の角の表から `Tools/TemplateScenes/racing_scene.cpp` が
  道・縁石・壁・当たり判定・門・照明・景色を作る。ゲームのミニマップと AI も同じ表を読むので、絵と走る線がずれない。
- **通しの流れ**: 題名 → 種目 (グランプリ / 1 レース / タイムアタック / 友だち) → コース・強さ・車 → レース → 結果 → 表彰 → 題名。
  画面は `NightApexMenu.h`、点数・車の性能・解放・記録は `NightApexCareer.h` (どちらも標準ライブラリだけ)。
  次のコースへは裏で読み込んで移り、選んだ内容は `Flow` が次の Scene へ渡す。記録は Save の `nightapex`、ゴーストは `ghost_<コース>`。
- **チェックポイント**: コースを横切るトリガー箱 8 個 (0 番がコントロールライン)。車の `OnTriggerEnter` で順番に通過を
  数え、全部通ってコントロールラインを越えると 1 周。
- **レース**: プレイヤー + AI ライバル 3 台、3 周。順位は (周回, 進行度) で決める。
- **ゴースト**: 毎 FixedUpdate の姿勢を記録し、ベストラップ更新時に保存、次の周から同じラップ時刻で再生 (半透明の代わりに
  発光するホログラム調の車体)。
- **カメラ**: 追従カメラ。速度で FOV を広げ、距離を伸ばし、路面の振動を少し乗せる。TAA + モーションベクトルはエンジン既定
  (Graphics.TemporalAA)。モーションブラーは入れない (速度は FOV とカメラ挙動で出す)。
- **夜の照明**: 月明かりの CSM (弱) + コース脇の街灯 (点光源、影なし、Ambient 0 → Clustered) 約 180 灯 + 各車の
  ヘッドライト (スポット)。ブルームと薄いフォグ。木 (Lowpoly_tree) と観客席は静的インスタンスで GPU カリング。
- **HUD**: 速度 (km/h) とメーター、周回、ラップタイム / ベスト、順位、ミニマップ、ドリフトブースト、カウントダウン、
  リザルト (順位・合計タイム・ベストラップ)。
- **音**: 合成エンジン音 (回転数でピッチ)、カウントダウンのビープ、チェックポイント / ゴール音。
- **検証**: `autopilot` (プレイヤー車を AI が運転し 2 周、`[racer] lap 1 time=`、`ghost armed`、`ghost playing`、`finish`)、
  `race` (15 秒時点のキャプチャ)、`cup` (メニューから 4 戦と表彰を通して題名に戻るまで。`[racer] cup race=N`、`cup done place=N`)。

## 2. SHARDFALL (落ち物パズル)

- **Web 対応を前提にしたコア**: ルール (`ShardfallRules.h`)、オートパイロット (`ShardfallPlanner.h`)、状態機械
  (`ShardfallSession.h`)、破片 (`ShardfallDebris.h`) は標準ライブラリだけで書き、Win32 / D3D11 / PhysX / ImGui / ECS に
  依存しない。エンジンの `ShardfallGame` は入力の変換と表示だけ。エンジン本体が Web Player で動くようになったら
  (ISSUE-050) このパズルがその最初の検証対象になる。コアは `Tests/ShardfallRulesSmokeTest.cpp` で単体テストする。
  破片は PhysX があれば動的剛体、無ければコアの CPU シミュレーション (床でバウンド) で動かす。
- **ルール** (`ShardfallRules.h`、描画から独立した純粋なモデル): 10x20 (+ 上部の見えない 2 行)、7 種のテトロミノ、
  7-bag ランダマイザ (シード固定)、ホールド (1 回 / ピース)、NEXT 5 個、SRS 型の回転と壁蹴り表 (I は専用表)、
  ゴースト、ソフト / ハードドロップ、ロック遅延 0.5 秒 (移動・回転でリセット、最大 15 回)、ライン消去、
  レベル (10 ライン毎) と落下速度、スコア (1/2/3/4 ライン = 100/300/500/800 × レベル、ソフト 1 / ハード 2 点 / 段)。
- **操作感**: DAS 0.17 秒、ARR 0.05 秒、ソフトドロップ ×20。入力は「押下 / 押しっぱなし」に正規化して同じ経路を通す。
- **3D 表示**: ブロックは面取り風の発光キューブ (ピース別の色)、盤面の枠と奥の様式化された背景 (光る柱と格子)。
  消去ラインのブロックは物理デブリ (動的剛体のプール) として前方へ弾け、Effekseer の花火と Bloom が光る。
  4 ライン消去はカメラシェイクと強い演出。
- **オートパイロット**: 盤面評価 (高さ・穴・凸凹・消去数) で置き場所を決め、回転 / 移動 / ハードドロップの入力列を出す。
  同じ入力経路 (DAS 含む) を通るので、ルールと操作の両方を検証できる。
- **検証**: `autopilot` (40 ラインのゴールまで。`[shardfall] hold`、`clear lines=`、`level 3`、`goal reached`、`result`、
  RejectLog `gameover`)、`play` (25 秒時点のキャプチャ)、`cpu-debris`
  (`--debris cpu` で破片の CPU 経路)。

## 3. PRISM RUN (ネオンアクション)

- 夜のネオンアリーナ (床の発光グリッド、柱、壁) を光る球体の機体で走り、60 秒以内にプリズム (収集物) を集める。
- 光源: 床と柱に色付き点光源 約 400 灯 (Clustered)。音楽に合わせた波のように明滅する。
- 機体: 動的球 (速度制御)。ダッシュ (Space) はシェイプキャストで壁を先読みして止まる。Effekseer のリボンが機体を追う。
- 収集物: トリガー。取ると Effekseer のバースト + 光が弾ける。コンボで得点倍率。
- 危険物: 回転するレーザーバーと往復するスパイク (キネマティック)。接触でシールドを失い、0 で終了。
- **検証**: `autopilot` (内蔵ドライバーが 60 秒プレイ、`[prism] dash n=1`、`collect n=10`、`finish collected=` 10 以上)、
  `arena` (20 秒時点のキャプチャ)。

## 4. TOPPLE YARD (物理崩し)

- 夕暮れの採石場に、ブロック (動的剛体、合計 約 400 個。Debug のエンティティ単価 (ISSUE-030) のため大きめのピースで数を抑える) を積んだ塔が数本。砲台から弾 (重い球) を撃って崩す。
- 弾は 12 発。落ちた / 大きく動いたブロック数がスコア。接触イベントのインパルスで破片エフェクトと音を出す。
- 周囲の街並みは静的インスタンス 数千個 (GPU カリング)。SSAO + Bloom。
- **検証**: `autopilot` (`Target 00..11` を低弾道で順に撃ち、`[topple] impact`、`shot n=12`、`result toppled=` 100 以上)、
  `yard` (1 発目直後のキャプチャ)。

## 未解決 / メモ

- Debug ビルドで数千の動的剛体と描画が何 fps 出るかは実測して数を決める (生成スクリプトの引数)。
- 半透明マテリアルが無いので、ゴーストは発光色で表現する。
