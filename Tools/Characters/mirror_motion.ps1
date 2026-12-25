# 動きの .glb を左右反転する (mirror_motion.cpp)。左右の骨の名前は ".L" / ".R" で終わること。
#   mirror_motion.ps1 -In <動き.glb> -Out <動き_Left.glb>
param([Parameter(Mandatory)][string]$In, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\characters'
New-Item -ItemType Directory -Force $work | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$exe = Join-Path $work 'mirror_motion.exe'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W4 /Fo`"$work\\`" /Fe`"$exe`" `"$(Join-Path $PSScriptRoot 'mirror_motion.cpp')`""
if($LASTEXITCODE -ne 0){ throw 'mirror_motion did not compile' }
& $exe $In $Out
if($LASTEXITCODE -ne 0){ throw 'mirror_motion failed' }
