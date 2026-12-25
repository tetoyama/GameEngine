# 同梱の素材を作り直す: タイル画像 (Asset/Texture/Surface)、デカール (Asset/Texture/Decal) と基本モデル (Asset/Model/Basic)。
#   -Name Grass,Dirt   その画像だけ
#   -Models            モデルだけ
#   -Pixels            2D の見本のドット絵だけ (Templates/PixelPlatformer)
param([string[]]$Name = @(), [switch]$Models, [switch]$Pixels)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$work = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\surface-textures'
New-Item -ItemType Directory -Force $work | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }

function Invoke-Generator([string]$tool, [string]$outDir, [string[]]$arguments){
	$exe = Join-Path $work "$tool.exe"
	$source = Join-Path $PSScriptRoot "$tool.cpp"
	New-Item -ItemType Directory -Force $outDir | Out-Null
	cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /EHsc /utf-8 /W4 /Fo`"$work\\`" /Fe`"$exe`" `"$source`""
	if($LASTEXITCODE -ne 0){ throw "$tool did not compile" }
	& $exe $outDir @arguments
	if($LASTEXITCODE -ne 0){ throw "$tool failed" }
}

if(-not ($Models -or $Pixels)){ Invoke-Generator 'generate_surfaces' (Join-Path $repo 'Asset\Texture\Surface') $Name }
if(-not ($Models -or $Pixels)){ Invoke-Generator 'generate_surfaces' (Join-Path $repo 'Asset\Texture\Decal') (,'--decals' + $Name) }
if($Models -or ($Name.Count -eq 0 -and -not $Pixels)){ Invoke-Generator 'generate_models' (Join-Path $repo 'Asset\Model\Basic') @() }
if($Pixels -or ($Name.Count -eq 0 -and -not $Models)){ Invoke-Generator 'generate_pixels' (Join-Path $repo 'Templates\PixelPlatformer\Asset\Texture') @() }
