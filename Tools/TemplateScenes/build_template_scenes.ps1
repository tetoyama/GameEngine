# テンプレートのシーンを C++ のツールで書き出す (generate_template_scenes.cpp)。
#   -Name Shardfall,RenderTest   そのテンプレートだけ
#   -AddMenu Asset\Scene\Main.scene   エディタで作ったシーンにポーズ画面を足す
param([string[]]$Name = @(), [string[]]$AddMenu = @())
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\template-scenes'
New-Item -ItemType Directory -Force $work | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$exe = Join-Path $work 'generate_template_scenes.exe'
$sources = (Get-ChildItem $PSScriptRoot -Filter *.cpp | ForEach-Object { "`"$($_.FullName)`"" }) -join ' '
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O1 /EHsc /utf-8 /W4 /MP /Fo`"$work\\`" /Fe`"$exe`" $sources"
if($LASTEXITCODE -ne 0){ throw 'generate_template_scenes did not compile' }
if($AddMenu){ & $exe --add-menu @($AddMenu | ForEach-Object { (Resolve-Path $_).Path }) } else { & $exe (Join-Path $repo 'Templates') @Name }
if($LASTEXITCODE -ne 0){ throw 'generate_template_scenes failed' }
