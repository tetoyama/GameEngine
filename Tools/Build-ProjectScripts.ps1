# Project 専用の Script.dll を作る (Project の Script/ + Engine の Script)。
# Editor で開けば自動で作られるので、ふだんは要らない。Editor を使わない検証や、--game で直接起動する前に使う。
#   -Project        Project.geproject があるフォルダ
#   -Configuration  使う GameEngine.exe と同じ Debug か Release
param(
    [Parameter(Mandatory)][string]$Project,
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release'
)
$ErrorActionPreference = 'Stop'
$engine = Split-Path -Parent $PSScriptRoot
$root = (Resolve-Path -LiteralPath $Project).Path.TrimEnd('\')
$scripts = Join-Path $root 'Script'
if (-not (Test-Path -LiteralPath $scripts) -or -not (Get-ChildItem -LiteralPath $scripts -Recurse -Filter *.cpp | Select-Object -First 1)) {
    Write-Host "$root has no scripts of its own; it uses the engine's Script.dll."
    exit 0
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -prerelease -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild not found (install Visual Studio 2022 with the C++ workload)' }
$output = Join-Path $root 'Library\Script'
# 末尾の \ は 2 つにする (引用符を閉じるため)。
& $msbuild (Join-Path $engine 'Script\Script.vcxproj') "/p:Configuration=$Configuration" /p:Platform=x64 "/p:SolutionDir=$engine\\" `
    "/p:ProjectScriptDir=$scripts" "/p:OutDir=$output\$Configuration\\" "/p:IntDir=$output\obj\$Configuration\\" /m:1 /nologo /v:minimal
exit $LASTEXITCODE
