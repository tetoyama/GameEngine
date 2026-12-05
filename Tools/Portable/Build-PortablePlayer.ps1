<#
.SYNOPSIS
  Portable Player (GameEnginePlayer) と GameEngineAssetPacker を CMake で Debug ビルドする。
.DESCRIPTION
  - ビルドディレクトリはリポジトリの外: %LOCALAPPDATA%\GameEngineVerify\portable\<worktree>-<hash>\build
  - このマシンの CMake は、ソース / ビルドのパスに非 ASCII 文字 (OneDrive の "ドキュメント") があると
    0xC0000409 で落ちる。そのため ASCII パスの Directory Junction 経由で configure する。
  - Debug のみ (Tools/Verify と同じ方針)。
  - SDL3: -Sdl3Dir (SDL3 VC devel の cmake ディレクトリ) を渡すか、既定の場所
    (<main checkout>\build-portable-dependencies\SDL3-*\cmake) を探す。無ければ CMake が取得して静的ビルドする。
  最後の行は `[portable-build] result: {json}` (exe / packer / shaders のパス)。
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Portable/Build-PortablePlayer.ps1
#>
[CmdletBinding()]
param(
    [string]$RepositoryRoot = '',
    [string]$Sdl3Dir = '',
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { $cmake = 'C:\Program Files\CMake\bin\cmake.exe' }
if (-not (Test-Path $cmake)) { throw 'cmake not found' }

if (-not $RepositoryRoot) { $RepositoryRoot = Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) '..\..' }
$repo = (Resolve-Path $RepositoryRoot).Path
# find_program() も PATH 上の非 ASCII ディレクトリで同じクラッシュを起こすので、このプロセスの PATH から外す。
$env:Path = (($env:Path -split ';') | Where-Object { $_ -and $_ -notmatch '[^\x00-\x7F]' }) -join ';'
$sha = [Security.Cryptography.SHA256]::Create()
$hash = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($repo.ToLowerInvariant()))) -replace '-', '').Substring(0, 8)
$leaf = (Split-Path $repo -Leaf) -replace '[^A-Za-z0-9_.-]', '_'
$root = Join-Path $env:LOCALAPPDATA "GameEngineVerify\portable\$leaf-$hash"
$link = Join-Path $root 'src'
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force $root | Out-Null
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

if (Test-Path $link) {
    $item = Get-Item $link
    if ($item.LinkType -ne 'Junction' -or ($item.Target | Select-Object -First 1) -ne $repo) {
        cmd /c rmdir "$link" | Out-Null
    }
}
if (-not (Test-Path $link)) { cmd /c mklink /J "$link" "$repo" | Out-Null }

if (-not $Sdl3Dir) {
    # git worktree なら main checkout (= .git の親) の build-portable-dependencies を探す。
    $common = (& git -C $repo rev-parse --path-format=absolute --git-common-dir 2>$null)
    $candidates = @()
    if ($common) { $candidates += Join-Path (Split-Path $common -Parent) 'build-portable-dependencies' }
    $candidates += Join-Path $repo 'build-portable-dependencies'
    foreach ($candidate in $candidates) {
        $found = Get-ChildItem -Path $candidate -Directory -Filter 'SDL3-*' -ErrorAction SilentlyContinue |
            Where-Object { Test-Path (Join-Path $_.FullName 'cmake\SDL3Config.cmake') } | Select-Object -First 1
        if ($found) { $Sdl3Dir = Join-Path $found.FullName 'cmake'; break }
    }
}

$configure = @('-S', $link, '-B', $build, '-G', 'Visual Studio 17 2022', '-A', 'x64')
# メモリ節約: cl.exe /MP2 と MSBuild /m:2 (Effekseer の翻訳単位が多く、全 Core 並列だと RAM が足りない)。
$configure += '-DGE_MSVC_PARALLEL=2'
if ($Sdl3Dir) {
    # SDL3 も非 ASCII パス (main checkout) にあることが多いので ASCII の Junction 経由で渡す。
    $sdlPackage = Split-Path (Resolve-Path $Sdl3Dir).Path -Parent
    $sdlLink = Join-Path $root 'sdl3'
    if (Test-Path $sdlLink) { cmd /c rmdir "$sdlLink" | Out-Null }
    cmd /c mklink /J "$sdlLink" "$sdlPackage" | Out-Null
    $configure += "-DSDL3_DIR=$(Join-Path $sdlLink 'cmake')"
}
Write-Host "[portable-build] configure: $build (SDL3: $(if ($Sdl3Dir) { $Sdl3Dir } else { 'fetch' }))"
& $cmake @configure | Out-Host
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed ($LASTEXITCODE)" }
# Junction 経由のビルドでは MSBuild のヘッダ依存追跡が実パスと噛み合わず、ヘッダ変更で再コンパイルされない
# (古い構造体 Layout のまま Link されて Stack 破壊が出た)。常に --clean-first で作り直す (数十秒)。
& $cmake --build $build --config Debug --clean-first --target GameEnginePlayer GameEngineAssetPacker -- /nologo /v:minimal /m:2 /p:BuildInParallel=true | Out-Host
if ($LASTEXITCODE -ne 0) { throw "cmake build failed ($LASTEXITCODE)" }

$result = [ordered]@{
    kind = 'portable-build'
    configuration = 'Debug'
    player = Join-Path $build 'Debug\GameEnginePlayer.exe'
    packer = Join-Path $build 'Debug\GameEngineAssetPacker.exe'
    shaders = Join-Path $build 'Debug\shaders'
    sdl3 = $Sdl3Dir
}
Write-Host ('[portable-build] result: ' + ($result | ConvertTo-Json -Compress))
