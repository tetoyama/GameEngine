# VRM 1.0 のモデルを、見本のキャラクターの動きが使える .glb に直す (import_vrm.cpp)。
#   import_vrm.ps1 -In <モデル.vrm> -Out <プロジェクト>\Asset\Model\<名前>.glb [-Height 1.7]
# モデルの利用条件 (改変・再配布の可否) は、使う人が確かめること。書き込まれている条件は実行時に表示する。
param([Parameter(Mandatory)][string]$In, [Parameter(Mandatory)][string]$Out, [double]$Height = 0)
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\characters'
New-Item -ItemType Directory -Force $work, (Split-Path -Parent $Out) | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$exe = Join-Path $work 'import_vrm.exe'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W4 /Fo`"$work\\`" /Fe`"$exe`" `"$(Join-Path $PSScriptRoot 'import_vrm.cpp')`""
if($LASTEXITCODE -ne 0){ throw 'import_vrm did not compile' }
[Console]::OutputEncoding = [Text.Encoding]::UTF8
& $exe $In $Out $Height
if($LASTEXITCODE -ne 0){ throw 'import_vrm failed' }
