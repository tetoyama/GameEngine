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

初回は Engines 画面で `GameEngine.exe` を登録する。テンプレートは登録したエンジンの `Templates/` から読む。

## コマンドライン

```
GameEngineHub.exe                          通常起動
GameEngineHub.exe --modules <projectRoot>  その Project の Modules 画面で起動
GameEngineHub.exe --new-project [template] New Project ダイアログで起動
GameEngineHub.exe --self-test <dir> ...    UI 無しの動作確認
```

設計: `Docs/Design/Hub_Project_Module_Platform.md`
