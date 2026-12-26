# Mixamo の骨組みのモデルを、Parkour の動きの骨組みに合わせる (fit_mixamo.cpp)。動きも、その骨の長さで書き直す。
#   fit_mixamo.ps1 -In 'Asset\Model\Y Bot.fbx' -Motions Templates\Parkour\Asset\Model\YBot\Motion -Out <モデル.glb> -MotionOut <フォルダー>
# モデルの利用条件は、使う人が確かめること。
param([Parameter(Mandatory)][string]$In, [Parameter(Mandatory)][string]$Motions, [Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$MotionOut)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\characters'
New-Item -ItemType Directory -Force $work | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$assimp = Join-Path $repo 'Source\GameApplication\Backends\Assimp'
$exe = Join-Path $work 'fit_mixamo.exe'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /MD /EHsc /utf-8 /I`"$(Split-Path $assimp)`" /I`"$assimp`" /Fo`"$work\\`" /Fe`"$exe`" `"$(Join-Path $PSScriptRoot 'fit_mixamo.cpp')`" `"$assimp\assimp-vc143-mt.lib`""
if($LASTEXITCODE -ne 0){ throw 'fit_mixamo did not compile' }
Copy-Item -Force (Join-Path $repo 'assimp-vc143-mt.dll') $work
& $exe $In $Motions $Out $MotionOut
if($LASTEXITCODE -ne 0){ throw 'fit_mixamo failed' }
