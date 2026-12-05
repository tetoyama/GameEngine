<#
.SYNOPSIS
  GameEnginePlayer を Emscripten + WebGPU で Debug ビルドし、1 つの Template を静的サイト (index.html / .js / .wasm / .gepak) にする。
.DESCRIPTION
  ツールチェーン (固定版、リポジトリの外: %LOCALAPPDATA%\GameEngineVerify\toolchains\。無ければ取得する):
    emsdk 7.0.3 (emscripten 7.0.3, node 24.19.0, python 3.13.3) — 内蔵 Port: emdawnwebgpu v20261105.214757 / sdl3 3.4.2
    Tint (Dawn v20261105.214757 の Windows Release, SPIR-V → WGSL)
    Ninja 1.13.2
  ビルド:
    - emcmake cmake -G Ninja、Debug (wasm は -O1 -g2。CMakeLists.txt の EMSCRIPTEN 分岐)。並列は -j 2 (メモリ節約)。
    - 非 ASCII パス (OneDrive の "ドキュメント") で CMake が落ちるので ASCII の Junction 経由 (Build-PortablePlayer.ps1 と同じ)。
    - MSIX 版 Claude などで %LOCALAPPDATA% が仮想化されると Store 版 Python から emsdk の .py が見えないので、
      EMSDK_PYTHON を emsdk 同梱の Python に固定する。
  Pack:
    - Templates/<Template> を作業フォルダへコピーし (Scene が無ければ generate*.py で生成)、
      ネイティブの GameEngineAssetPacker で .gepak を作る。WGSL Shader は --shaders で Pack に入れる。
    - Packer は -Packer か、この worktree の Portable ビルド。無ければ Build-PortablePlayer.ps1 を呼ぶ。
  出力 (コミットしない): %LOCALAPPDATA%\GameEngineVerify\web\<worktree>-<hash>\site\<Template>\
  最後の行は `[web-build] result: {json}` (サイトのパスと各ファイルのサイズ)。
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Web/Build-WebPlayer.ps1 -Template StarterScene
#>
[CmdletBinding()]
param(
    [string]$Template = 'StarterScene',
    [string]$OutputDirectory = '',
    [string]$Packer = '',
    [int]$Jobs = 2,
    [switch]$SkipBuild,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) '..\..')).Path
$toolchains = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\toolchains'

# ---- 固定版 (Docs/Design/Portable_And_Web_Plan.md に記録) ----------------------------------
$EmsdkVersion = '7.0.3'
$EmsdkCommit = '6f5f24bb9f054458008a460357f4c012f5808513'
$DawnTag = 'v20261105.214757'
$DawnArchive = 'Dawn-dfc836b2dea35488fd0488302b27cd47f0ffcec1-windows-latest-Release.tar.gz'
$DawnSha256 = 'de26b4ec845662e1e2d2d6053e570f2442eb8b1cbcb0ac4ac35c6a44f366dec5'
$NinjaVersion = '1.13.2'
$NinjaSha256 = '07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65'

function Invoke-Checked([string]$Label, [scriptblock]$Block) {
    & $Block
    if ($LASTEXITCODE -ne 0) { throw "$Label failed ($LASTEXITCODE)" }
}

function Get-VerifiedDownload([string]$Url, [string]$Path, [string]$Sha256) {
    if (-not (Test-Path $Path)) {
        New-Item -ItemType Directory -Force (Split-Path $Path -Parent) | Out-Null
        Write-Host "[web-build] download $Url"
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile "$Path.partial"
        Move-Item -Force "$Path.partial" $Path
    }
    $actual = (Get-FileHash -Algorithm SHA256 $Path).Hash.ToLowerInvariant()
    if ($actual -ne $Sha256) { Remove-Item -Force $Path; throw "SHA-256 mismatch for $Path ($actual)" }
}

# ---- Toolchains ---------------------------------------------------------------------------
$emsdk = Join-Path $toolchains "emsdk-$EmsdkVersion"
$emsdkPython = Join-Path $emsdk 'python\3.13.3_64bit\python.exe'
if (-not (Test-Path (Join-Path $emsdk 'upstream\emscripten\emcc.py'))) {
    if (-not (Test-Path (Join-Path $emsdk 'emsdk.py'))) {
        Invoke-Checked 'git clone emsdk' { git clone --quiet --branch $EmsdkVersion --depth 1 https://github.com/emscripten-core/emsdk.git $emsdk }
    }
    $head = (git -C $emsdk rev-parse HEAD).Trim()
    if ($head -ne $EmsdkCommit) { throw "emsdk checkout is $head, expected $EmsdkCommit" }
    Invoke-Checked 'emsdk install' { & (Join-Path $emsdk 'emsdk.bat') install $EmsdkVersion }
    Invoke-Checked 'emsdk activate' { & (Join-Path $emsdk 'emsdk.bat') activate $EmsdkVersion }
}
$dawn = Join-Path $toolchains "dawn-$DawnTag"
$tint = Join-Path $dawn 'bin\tint.exe'
if (-not (Test-Path $tint)) {
    $archive = Join-Path $dawn "archive\$DawnArchive"
    Get-VerifiedDownload "https://github.com/google/dawn/releases/download/$DawnTag/$DawnArchive" $archive $DawnSha256
    $extract = Join-Path $dawn 'extract'
    New-Item -ItemType Directory -Force $extract | Out-Null
    # Windows の tar.exe は "C:\..." の ':' をホスト指定と解釈するので、作業ディレクトリ相対で展開する。
    Push-Location $extract
    try { Invoke-Checked 'tar' { tar -xzf "..\archive\$DawnArchive" '*/bin/tint.exe' } } finally { Pop-Location }
    New-Item -ItemType Directory -Force (Join-Path $dawn 'bin') | Out-Null
    Move-Item -Force (Get-ChildItem -Recurse $extract -Filter tint.exe | Select-Object -First 1).FullName $tint
    Remove-Item -Recurse -Force $extract
}
$ninjaDir = Join-Path $toolchains "ninja-$NinjaVersion"
$ninja = Join-Path $ninjaDir 'ninja.exe'
if (-not (Test-Path $ninja)) {
    $zip = Join-Path $ninjaDir 'ninja-win.zip'
    Get-VerifiedDownload "https://github.com/ninja-build/ninja/releases/download/v$NinjaVersion/ninja-win.zip" $zip $NinjaSha256
    Expand-Archive -Force $zip $ninjaDir
}
if (-not $env:VULKAN_SDK -or -not (Test-Path (Join-Path $env:VULKAN_SDK 'Bin\dxc.exe'))) { throw 'VULKAN_SDK (dxc for SPIR-V) is required' }

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { $cmake = 'C:\Program Files\CMake\bin\cmake.exe' }
if (-not (Test-Path $cmake)) { throw 'cmake not found' }

# ---- 環境 (このプロセスだけ) -----------------------------------------------------------------
$env:EMSDK = $emsdk
$env:EM_CONFIG = Join-Path $emsdk '.emscripten'
$env:EMSDK_PYTHON = $emsdkPython
$env:EMSDK_NODE = Join-Path $emsdk 'node\24.19.0_64bit\node.exe'
# 非 ASCII の PATH 要素は CMake の find_program を落とすので外す。
$env:Path = ((@($ninjaDir, (Join-Path $emsdk 'upstream\emscripten'), (Join-Path $emsdk 'node\24.19.0_64bit'), $emsdk) +
    ($env:Path -split ';')) | Where-Object { $_ -and $_ -notmatch '[^\x00-\x7F]' }) -join ';'

$sha = [Security.Cryptography.SHA256]::Create()
$hash = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($repo.ToLowerInvariant()))) -replace '-', '').Substring(0, 8)
$leaf = (Split-Path $repo -Leaf) -replace '[^A-Za-z0-9_.-]', '_'
$root = Join-Path $env:LOCALAPPDATA "GameEngineVerify\web\$leaf-$hash"
$link = Join-Path $root 'src'
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force $root | Out-Null
if (Test-Path $link) {
    $item = Get-Item $link
    if ($item.LinkType -ne 'Junction' -or ($item.Target | Select-Object -First 1) -ne $repo) { cmd /c rmdir "$link" | Out-Null }
}
if (-not (Test-Path $link)) { cmd /c mklink /J "$link" "$repo" | Out-Null }

# ---- Build (wasm) -------------------------------------------------------------------------
if (-not $SkipBuild) {
    if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
    $emcmake = Join-Path $emsdk 'upstream\emscripten\emcmake.exe'
    Write-Host "[web-build] configure: $build"
    $ErrorActionPreference = 'Continue'
    # CMake は作業ディレクトリが非 ASCII でも落ちるので ASCII 側へ移る。
    Push-Location $root
    & $emcmake $cmake -S $link -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" -DCMAKE_BUILD_TYPE=Debug "-DGE_TINT=$tint" 2>&1 | ForEach-Object { "$_" } | Out-Host
    if ($LASTEXITCODE -ne 0) { Pop-Location; throw "emcmake configure failed ($LASTEXITCODE)" }
    # Ninja は Junction 経由でもヘッダ依存を depfile で追うので --clean-first は不要。
    & $cmake --build $build --target GameEnginePlayer -j $Jobs 2>&1 | ForEach-Object { "$_" } | Out-Host
    $buildExit = $LASTEXITCODE
    Pop-Location
    if ($buildExit -ne 0) { throw "web build failed ($buildExit)" }
    $ErrorActionPreference = 'Stop'
}
foreach ($file in @('GameEnginePlayer.js', 'GameEnginePlayer.wasm')) {
    if (-not (Test-Path (Join-Path $build $file))) { throw "missing build output: $file" }
}

# ---- Packer (native) ----------------------------------------------------------------------
if (-not $Packer) {
    $Packer = Join-Path $env:LOCALAPPDATA "GameEngineVerify\portable\$leaf-$hash\build\Debug\GameEngineAssetPacker.exe"
    if (-not (Test-Path $Packer)) {
        Write-Host '[web-build] building the native packer (Tools/Portable/Build-PortablePlayer.ps1)'
        # cl.exe の /MP を 2 並列に抑える (_CL_ はコマンドラインの後ろに付く)。
        $env:_CL_ = '/MP2'
        & (Join-Path $repo 'Tools\Portable\Build-PortablePlayer.ps1') | Out-Host
        Remove-Item Env:_CL_
    }
}
if (-not (Test-Path $Packer)) { throw "packer not found: $Packer" }

$source = Join-Path $repo "Templates\$Template"
if (-not (Test-Path (Join-Path $source 'Project.geproject'))) { throw "unknown template: $Template" }
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $root "site\$Template" }
$work = Join-Path $root "work\$Template"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force (Split-Path $work -Parent) | Out-Null
Copy-Item -Recurse $source $work
$manifest = Get-Content (Join-Path $work 'Project.geproject') -Raw
$startScene = if ($manifest -match '(?m)^StartScene:\s*(.+?)\s*$') { $Matches[1] } else { 'Asset/Scene/Main.scene' }
$scenePath = Join-Path $work $startScene
$generator = Get-ChildItem $source -Filter 'generate*.py' | Select-Object -First 1
if (-not (Test-Path $scenePath) -and $generator) {
    $temp = Join-Path $env:TEMP "ge-web-$Template.scene"
    & python -I $generator.FullName --out $temp | Out-Null
    New-Item -ItemType Directory -Force (Split-Path $scenePath -Parent) | Out-Null
    Move-Item -Force $temp $scenePath
}

if (Test-Path $OutputDirectory) { Remove-Item -Recurse -Force $OutputDirectory }
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$packName = "$Template.gepak"
$ErrorActionPreference = 'Continue'
& $Packer --project $work --engine-root $repo --shaders (Join-Path $build 'shaders') --out (Join-Path $OutputDirectory $packName) `
    --list (Join-Path $root "$Template.pack.txt") 2>&1 | ForEach-Object { "$_" } | Out-Host
if ($LASTEXITCODE -ne 0) { throw "packing failed ($LASTEXITCODE)" }
$ErrorActionPreference = 'Stop'

# ---- Site ---------------------------------------------------------------------------------
Copy-Item (Join-Path $build 'GameEnginePlayer.js') $OutputDirectory
Copy-Item (Join-Path $build 'GameEnginePlayer.wasm') $OutputDirectory
$html = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'index.html'))
$html = $html.Replace('__GE_PACK__', $packName).Replace('__GE_TITLE__', $Template)
[IO.File]::WriteAllText((Join-Path $OutputDirectory 'index.html'), $html, (New-Object Text.UTF8Encoding $false))

$files = [ordered]@{}
$total = 0
foreach ($file in Get-ChildItem $OutputDirectory -File) { $files[$file.Name] = $file.Length; $total += $file.Length }
foreach ($name in $files.Keys) { Write-Host ('[web-build] {0,-24} {1,10:N1} KB' -f $name, ($files[$name] / 1KB)) }
Write-Host ('[web-build] total {0:N1} MB in {1}' -f ($total / 1MB), $OutputDirectory)
$result = [ordered]@{ kind = 'web-build'; configuration = 'Debug'; template = $Template; site = $OutputDirectory; totalBytes = $total; files = $files }
Write-Host ('[web-build] result: ' + ($result | ConvertTo-Json -Compress))
