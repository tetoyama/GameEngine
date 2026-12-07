# Asset Database (GUID と `.meta`)

ISSUE-053。資産は **GUID** で識別し、Scene / Prefab は GUID で資産を参照する。
ファイルを移動・リネームしても参照は切れない (Unity の AssetDatabase と同じ考え方)。

| コード | 役割 |
|---|---|
| `Source/GameApplication/Engine/Assets/AssetMeta.*` | GUID、`.meta` の読み書き、Import 設定 |
| `Source/GameApplication/Engine/Assets/AssetDatabase.*` | GUID ⇔ パスの表、`.meta` 生成、移動・リネーム・削除・複製・検索 |
| `Source/GameApplication/Engine/Assets/AssetReferences.*` | Scene / Prefab 文書の参照変換、旧形式の移行、Player 用 GUID 表 |
| `Source/GameApplication/Engine/Assets/AssetDatabaseService.*` | エディタ実行時のサービス (`engine.core.resource` Module が登録) |
| `Tools/AssetPacker/AssetPackerMain.cpp` | `.gepak` 作成 (GUID から依存関係)、`--import [--migrate]` |
| `Tests/AssetDatabaseSmokeTest.cpp` | GUID 解決、移動・リネーム後の参照、旧形式からの移行 |

上の 3 つ (`AssetMeta` / `AssetDatabase` / `AssetReferences`) は OS / Engine Service に依存しない。
エディタ・Packer・Portable Player・Web Player が同じコードを使う (CMake `ge_assets`)。

## 用語

- **Root**: 資産を探すフォルダ。`<Root>/Asset/` 以下を走査する。エディタは **Project Root → Engine Root** の順に持つ
  (Project mode のとき。Legacy mode では 1 つ)。同じ論理パスが両方にあれば Project 側が勝つ (Engine 資産の上書き)。
- **論理パス**: Root からの相対パスで、`/` 区切り。例: `Asset/Model/cube.obj`。
  検索では大文字小文字・`\`・`./` を無視する。Root 配下の絶対パスも受け付ける。
- **資産 (GUID を振る対象)**: `Asset/` 以下にあり、拡張子が次のどれかのもの。
  - 画像: png jpg jpeg tga dds bmp hdr exr
  - モデル: fbx obj gltf glb dae pmx vrm blend
  - マテリアル: mtl mat
  - 音: wav ogg mp3
  - Scene / Prefab / データ: scene prefab yaml
  - Effekseer: efk efkefc efkmodel efkmat efkcurve
  - フォント: ttf otf ttc

  ただし次は除く。
  - `Asset/Temp/` 以下 (Play 用の一時 Scene)
  - `Asset/` 直下の `*.yaml` (EngineConfig / ApplicationConfig)
  - 上の一覧に無い拡張子 (`.cso` / `.hlsl` / `.gguf` / `.ini` など)
  - フォルダ。フォルダには `.meta` を作らない

## `.meta` ファイル

資産の隣に `<資産のファイル名>.meta` を置く。資産と一緒にコミットする。

```yaml
FormatVersion: 1
Guid: 5f1c0d7e9a2b44c18e3f0a6b7c8d9e01
Importer: Texture
Settings:
  sRGB: false
  GenerateMips: false
  Compression: None
```

| キー | 内容 |
|---|---|
| `FormatVersion` | `.meta` の形式。現在 `1` |
| `Guid` | 32 桁の小文字 16 進 (128 bit)。資産の生涯を通じて変わらない |
| `Importer` | `Texture` / `Model` / `Material` / `Audio` / `Scene` / `Prefab` / `Data` / `Effect` / `Font` |
| `Settings` | Importer ごとの設定 (下表)。値はスカラー。無ければ `{}` |

### Import 設定

既定値は ISSUE-053 以前のローダーと同じ。既定のままなら、描画結果は以前と変わらない。

| Importer | キー | 既定 | 意味 |
|---|---|---|---|
| Texture | `sRGB` | `false` | `true` で SRV を `*_SRGB` 形式で作る (サンプリング時にリニア化) |
| Texture | `GenerateMips` | `false` | `true` で読み込み時にミップマップを生成 (2D・非圧縮のみ) |
| Texture | `Compression` | `None` | `None` / `BC1` / `BC3` / `BC7`。BC は予約で、現状は `None` として読む |
| Model | `Scale` | `1` | assimp の GlobalScale。ボーンとアニメーションにも掛かる |
| Model | `UpAxis` | `Auto` | `Auto` は Component の `isBlender` に従う。`Z` は Z-up → Y-up 変換を強制、`Y` は無変換を強制 |

設定はエディタの Asset Browser (資産を選ぶと下に出る) で変えて Apply する。反映されるのは、次にその資産を読み込んだとき。
Portable / Web Player は Import 設定をまだ使わない (`.meta` は GUID 解決のためだけに読む)。

### GUID の決め方

- `.meta` があればその `Guid` を使う。
- `.meta` が無い資産には、論理パスを小文字化した文字列から GUID を **決定的に** 作る (FNV-1a + SplitMix64)。
  同じパスなら、どのマシン・どの worktree でも同じ GUID になる。
  なので、`.meta` をコミットし忘れても、他の環境で作り直した `.meta` は同じ GUID になる。
- すでに使われている GUID になる場合は、種に `#1`、`#2`… を足して作り直す。
  例: 移動した資産の元の場所に、新しいファイルを置いた場合。
- **重複**: `.meta` ごとコピーした資産は GUID が重複する。この場合、前回その GUID を持っていたパスが GUID を保つ。
  初回の走査ではパス順で先の資産が保つ。もう一方には新しい GUID を振り、`.meta` を書き直す。
- 資産の無い `.meta` は消さずに件数だけ報告する (`orphan .meta`)。

### いつ生成されるか

- **エディタ起動時**: `AssetDatabaseService` が全 Root を走査し、`.meta` の無い資産に書き出す (数百ファイルで数十 ms)。
- **Asset Browser の Refresh**: 同じ処理を行う。
- **Packer**: `GameEngineAssetPacker --import --project <root> [--engine-root <dir>]` で、エディタを起動せずに同じ処理を行う。
- **`.gepak` 作成時** は書かない (読み取り専用)。

## Scene / Prefab 文書の形式

ルートに `FormatVersion` を持つ。

| FormatVersion | 資産参照の書き方 |
|---|---|
| 無し (= 1、旧形式) | 生のパス文字列: `FilePath: Asset\Model\cube.obj` |
| `2` | GUID 参照: `FilePath: {guid: 1c3e…, path: Asset\Model\cube.obj}` |

```yaml
FormatVersion: 2
SceneSettings: { ... }
Entities:
  - Entity: 4
    Components:
      - Component: TextureComponent
        FilePath: {guid: 8b0f4c2a51d7e9e3a6c4b2d10f9e8a77, path: Asset\Texture\grass.jpg}
      - Component: ModelRendererComponent
        FilePath: {guid: 2d6a…, path: Asset\Model\cube.obj}
        Animations:
          Run: {guid: 93fe…, path: Asset/Model/Run.fbx}
```

- **GUID 参照** は `guid` (必須) と `path` (任意) を持つ map。
  - `path` は保存した時点のパス。人が読むためのもので、GUID が見つからないときの代わりにもなる。
- **保存** (`Scene::Save`, `PrefabSystem::SavePrefab`):
  - Component を今までどおりパス文字列で encode したあと、`Entities` 以下を一括で変換する。
  - 変換するのは、AssetDatabase が知っている資産パスと一致する値スカラーだけ。
  - キー、`Component` の型名、資産でない文字列 (名前など) は変換しない。
  - なので Component の encode / decode を GUID 対応に書き換える必要はない。マテリアルのテクスチャ参照やゲーム独自の Component も同じ経路で GUID 化される。
- **読込** (`Scene::LoadSceneFromYAML`, Prefab ローダー, Temp Scene):
  - Component に渡す前に、GUID 参照を「今その GUID がある資産のパス」の文字列へ戻す。
  - 移動していなければ、保存時の表記 (`path`) をそのまま使う。Resource cache のキーを変えないため。
  - GUID が見つからなければ `path` を使い、警告ログを出す。
- **旧形式も読める**: パス文字列はそのまま Component に渡る。保存すると `FormatVersion: 2` で GUID 化される (保存時に移行)。
- Play 用の Temp Scene (`Asset/Temp/`, `%TEMP%`) は同じプロセスで読み戻すので、パス文字列のままでよい。

### 旧形式からの一括移行 (書式を保つ)

`AssetDatabase::MigrateLegacyDocuments` と `MigrateSceneText` は、既存のテキストを **書式を保ったまま** 書き換える。
- 参照のスカラーだけを `{guid: …, path: <元の表記>}` に差し替える。
- インデント、flow map、数値表記、コメントは変えない。
- 先頭に `FormatVersion: 2` を足す。
- 何度実行しても同じ結果になる (冪等)。

```powershell
# リポジトリ (Legacy mode の Asset/) とテンプレートに .meta を作り、シーンを移行する
GameEngineAssetPacker --import --project . --migrate
GameEngineAssetPacker --import --project Templates\StarterScene --engine-root . --migrate
```

生成スクリプトが作るシーン (`Templates/*/generate_*.py`、git 管理外) は旧形式のまま。読込時にパスとして扱われる。

## エディタ操作 (Asset Browser)

| 操作 | 動作 |
|---|---|
| ドラッグ & ドロップでフォルダへ移動 | `AssetDatabase::Move`。資産と `.meta` を一緒に動かす。フォルダごとの移動もできる |
| 名前を変更 (ファイル / フォルダ) | `AssetDatabase::Rename` (= 同じフォルダ内の Move) |
| 複製 | `name 1.ext` を作り、新しい GUID と元の Import 設定を持つ `.meta` を書く |
| 削除 | 確認のあと、資産と `.meta` を削除する (元に戻せない)。参照していた Scene は GUID 未解決になり、`path` で代用される |
| 検索 / 種類フィルター | AssetDatabase をプロジェクト全体で検索する。ファイル名・パスの部分一致か、GUID の完全一致 |
| GUID をコピー / Import 設定 | 右クリックメニュー。資産を選ぶと下に Import 設定が出る |

`.meta` は一覧に表示しない。

**参照が保たれる理由**
- GUID 形式の Scene / Prefab: GUID は `.meta` と一緒に動くので、次に読むと新しいパスへ解決される。
- ディスク上の旧形式 Scene / Prefab: Move の直前に、その Root の旧形式文書を GUID 形式へ移行する。
- 開いている Scene (メモリ上の旧パス): Database が「移動前のパス → GUID」の別名をセッション中だけ覚えている。
  - そのまま保存すれば正しい GUID で書かれる。

## 依存関係と配布 (Packer / Portable / Web Player)

- **Packer** (`GameEngineAssetPacker`):
  - Root を読み取り専用で AssetDatabase に登録する。
  - Scene / Prefab の GUID 参照を今のパスへ解決して依存関係を辿る。旧形式のパス文字列は、従来どおり拡張子から推測する。
  - 格納する資産ごとに `.meta` も `.gepak` に入れる。
  - 結果行に `GUID references N (unresolved M)` を出す。
- **Player** (Portable / Web):
  - Mount した Source (`.gepak`、または Project / Engine のディレクトリ) の `.meta` から、GUID → パス表 (`AssetGuidIndex`) を作る。
  - その表で Scene を解決してから描画用データへ読み替える。
  - ログに `asset GUIDs N, scene references resolved=… moved=… unresolved=…` を出す。
  - GUID が見つからない場合は `path` で読む。

## 制限 / 今後

- フォルダには GUID が無い。フォルダの移動は、中の資産の GUID を保つことで追従する。
- エディタ外 (Explorer / git) での移動は、`.meta` も一緒に動かせば参照は保たれる。資産だけを動かすと、新しい GUID が振られて参照が切れる (Unity と同じ)。
- `Compression` (BC 圧縮) は予約。Player は Import 設定をまだ使わない。
- 削除はゴミ箱を経由しない。
- エディタ外での追加 / 移動 / 削除は、ファイル監視 (ISSUE-054、[Asset_Hot_Reload.md](Asset_Hot_Reload.md)) が Database を更新し、読み込み済みの資産は読み直す。
