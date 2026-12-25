# 同梱のエフェクト (Asset/Effect/Basic) を C++ のツールで作り直す (generate_effects.cpp)。
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\effects'
$out = Join-Path $repo 'Asset\Effect\Basic'
New-Item -ItemType Directory -Force $work, $out | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$exe = Join-Path $work 'generate_effects.exe'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W4 /Fo`"$work\\`" /Fe`"$exe`" `"$(Join-Path $PSScriptRoot 'generate_effects.cpp')`""
if($LASTEXITCODE -ne 0){ throw 'generate_effects did not compile' }
& $exe $out
if($LASTEXITCODE -ne 0){ throw 'generate_effects failed' }
