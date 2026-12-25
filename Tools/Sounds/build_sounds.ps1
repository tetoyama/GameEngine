# 見本のゲームの曲と効果音 (Asset/Audio/Synth) を C++ のツールで作り直す (generate_sounds.cpp)。
#   -Name Coin,Meadow   その音だけ
#   -Measure a.wav      作らずに、音の長さと大きさを調べる
param([string[]]$Name = @(), [string[]]$Measure = @())
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\sounds'
$out = Join-Path $repo 'Asset\Audio\Synth'
New-Item -ItemType Directory -Force $work, $out | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$exe = Join-Path $work 'generate_sounds.exe'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W4 /Fo`"$work\\`" /Fe`"$exe`" `"$(Join-Path $PSScriptRoot 'generate_sounds.cpp')`""
if($LASTEXITCODE -ne 0){ throw 'generate_sounds did not compile' }
if($Measure.Count){ & $exe --measure @Measure } else { & $exe $out @Name }
if($LASTEXITCODE -ne 0){ throw 'generate_sounds failed' }
