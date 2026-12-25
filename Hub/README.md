# GameEngine Hub

プロジェクトの作成・一覧・起動を行うランチャー (`GameEngineHub.exe`)。
Hub に関するものはこのフォルダにまとまっている。

```
Hub/
  GameEngineHub.vcxproj(.filters)  Visual Studio プロジェクト (GameEngine.sln にも登録済み)
  Source/                          Hub のソース
  Bin/<Configuration>/             ビルド出力 GameEngineHub.exe (git 管理外)
  Obj/<Configuration>/             中間ファイル (git 管理外)
```

ImGui・yaml-cpp・`ProjectManifest` はエンジンと共有しているため `../Source/GameApplication` を参照する。

## ビルドと起動

- Visual Studio: `GameEngine.sln` を開き、`GameEngineHub` をスタートアップにしてビルド/実行。
  または `Hub/GameEngineHub.vcxproj` を単体で開く。
- 起動: `Hub/Bin/Debug/GameEngineHub.exe`

初回は Engines 画面の **Build from source** でエンジンをビルドするか、ビルド済みの `GameEngine.exe` を登録する。テンプレートは登録したエンジンの `Templates/` から読む。

## エンジンのビルド

Engines 画面の **Build from source** は、`GameEngine.sln` のあるフォルダで MSBuild を動かし、`GameEngine.exe` と `Script.dll` を作る。
出来た exe はそのまま Engines に登録される。Visual Studio を開く必要は無いが、Visual Studio 2022 (または Build Tools) の
「C++ によるデスクトップ開発」は要る。無ければ画面に出る。

- **Release** はゲームを作って遊ぶとき、**Debug** はエンジン自体を直すとき。`Script.dll` は構成ごとに分かれているので、両方を並べて使える。
- 変わったファイルだけ作り直す。**Rebuild all** は全部作り直す。
- エラーは画面に一覧で出る。全文は **Open log** (`%APPDATA%/GameEngineHub/Logs/`)。
- エディタを開いたままだと exe を書き換えられないので、始める前に止める。Hub を閉じるとビルドも止まる。

## コマンドライン

```
GameEngineHub.exe                          通常起動
GameEngineHub.exe --modules <projectRoot>  その Project の Modules 画面で起動
GameEngineHub.exe --new-project [template] New Project ダイアログで起動
GameEngineHub.exe --engines                Engines 画面で起動
GameEngineHub.exe --build <Debug|Release>  Engines 画面でエンジンのビルドを始める
GameEngineHub.exe --create <template> <名前>  UI を出さずに、保存先フォルダへ Project を作る
GameEngineHub.exe --capture <bmp> [秒]     窓を出さずに描いて画面を保存する (動作確認用)
GameEngineHub.exe --self-test <dir> ...    UI 無しの動作確認
```

設計: `Docs/Design/Hub_Project_Module_Platform.md`
