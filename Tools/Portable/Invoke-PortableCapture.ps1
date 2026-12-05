<#
.SYNOPSIS
  Portable Player (SDL_GPU) で Template の Scene を .gepak から描画・Capture し、D3D11 の Baseline と比べる。
.DESCRIPTION
  1. Templates/<Template> を作業フォルダへコピーし (リポジトリは触らない)、Scene が無ければ generate_*.py で生成する。
  2. GameEngineAssetPacker で Scene が参照する資産だけを集めた .gepak を作る (Project → Engine Root の順に解決)。
  3. Tools/Verify/Invoke-EngineCheck.ps1 -Executable GameEnginePlayer.exe で起動する
     (hidden / 直列キュー / Job Object のメモリ制限 / 窓検出は Editor の検証と同じ)。
     Template.yaml の Verification の最初の Case (Name / CaptureFrame) を使う (-Case / -CaptureFrame で上書き)。
     EffectsShowcase は showcase / 90 Frame。Effekseer は Editor の --play と同じく 1 Frame = 1/60 秒で進む。
  4. %LOCALAPPDATA%\GameEngineVerify\baselines\<Template>\<Case>\capture.png (D3D11 の Render Regression Baseline) と
     Compare-Capture.ps1 で比べ、差分を報告する。Portable と D3D11 は別実装なので一致は要求しない (-Strict で要求)。
  5. -Gate: 既知の差 (CSM と単一 Shadow Map などの実装差) を上限として、それを超えたら失敗にする (マージ後チェック用)。
     上限は $GateLimits (差分画素 %)。2026-11-30 の実測: StarterScene 0.69%, MaterialGallery 3.86%。
     EffectsShowcase (2026-12-06): Vulkan 5.11%, D3D12 5.88〜6.15% (Custom Material の Turbulence を描かない + 乱数系列の差)。

  出力: %LOCALAPPDATA%\GameEngineVerify\portable\captures\<yyyyMMdd-HHmmss>\<Template>_<backend>.png / _diff.png / .gepak / .txt
  最後の行は `[portable] result: {json}`。
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Portable/Invoke-PortableCapture.ps1 -Template StarterScene,MaterialGallery -Backend vulkan,d3d12
#>
[CmdletBinding()]
param(
    [string[]]$Template = @('StarterScene', 'MaterialGallery'),
    [string[]]$Backend = @('vulkan'),
    [string]$Case = 'default',
    [int]$CaptureFrame = 60,
    [string]$Size = '1280x720',
    [string]$Player = '',
    [string]$Packer = '',
    [switch]$Strict,
    [switch]$Gate,
    # Template ごとの差分画素 % の上限 (-Gate)。実測値 + 余裕。Baseline (D3D11) を取り直したら見直す。
    [hashtable]$GateLimits = @{ StarterScene = 1.0; MaterialGallery = 4.5; EffectsShowcase = 7.0 }
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) '..\..')).Path
# powershell -File は配列を "a,b" の 1 文字列で渡すので分割する。
$Template = @($Template | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Backend = @($Backend | ForEach-Object { $_ -split ',' } | Where-Object { $_ })

if (-not $Player -or -not $Packer) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $hash = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($repo.ToLowerInvariant()))) -replace '-', '').Substring(0, 8)
    $leaf = (Split-Path $repo -Leaf) -replace '[^A-Za-z0-9_.-]', '_'
    $buildDir = Join-Path $env:LOCALAPPDATA "GameEngineVerify\portable\$leaf-$hash\build\Debug"
    if (-not $Player) { $Player = Join-Path $buildDir 'GameEnginePlayer.exe' }
    if (-not $Packer) { $Packer = Join-Path $buildDir 'GameEngineAssetPacker.exe' }
}
foreach ($exe in @($Player, $Packer)) {
    if (-not (Test-Path $exe)) { [Console]::Error.WriteLine("[portable] not found: $exe (run Tools/Portable/Build-PortablePlayer.ps1)"); exit 2 }
}

# 以降はネイティブ exe の stderr (警告) を例外にしない (PS 5.1 は Stop だと NativeCommandError で止まる)。終了コードで判定する。
$ErrorActionPreference = 'Continue'
$out = Join-Path $env:LOCALAPPDATA ("GameEngineVerify\portable\captures\" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $out | Out-Null
$results = @()
foreach ($name in $Template) {
    $source = Join-Path $repo "Templates\$name"
    if (-not (Test-Path (Join-Path $source 'Project.geproject'))) { [Console]::Error.WriteLine("[portable] unknown template: $name"); exit 2 }
    $work = Join-Path $out "work\$name"
    Copy-Item -Recurse $source $work
    $manifest = Get-Content (Join-Path $work 'Project.geproject') -Raw
    $startScene = if ($manifest -match '(?m)^StartScene:\s*(.+?)\s*$') { $Matches[1] } else { 'Asset/Scene/Main.scene' }
    $scenePath = Join-Path $work $startScene
    # Store 版 Python は %LOCALAPPDATA% 配下のスクリプトを読めないことがあるので、リポジトリ側の generator を使う。
    $generator = Get-ChildItem $source -Filter 'generate*.py' | Select-Object -First 1
    if (-not (Test-Path $scenePath) -and $generator) {
        $temp = Join-Path $env:TEMP "ge-portable-$name.scene"
        & python -I $generator.FullName --out $temp | Out-Null
        New-Item -ItemType Directory -Force (Split-Path $scenePath -Parent) | Out-Null
        Move-Item -Force $temp $scenePath
    }
    # Baseline の Case 名と Capture Frame は Template.yaml の最初の Verification Case に合わせる。
    $templateCase = $Case; $templateFrame = $CaptureFrame
    $templateYaml = Join-Path $source 'Template.yaml'
    if (Test-Path $templateYaml) {
        $verification = ((Get-Content $templateYaml -Raw -Encoding UTF8) -split '(?m)^Verification:')[1]
        if ($verification) {
            $first = ($verification -split '(?m)^\s*-\s+Name:')[1]
            if ($first) {
                if (-not $PSBoundParameters.ContainsKey('Case') -and $first -match '^\s*(\S+)') { $templateCase = $Matches[1] }
                if (-not $PSBoundParameters.ContainsKey('CaptureFrame') -and $first -match '(?m)^\s*CaptureFrame:\s*([0-9]+)') { $templateFrame = [int]$Matches[1] }
            }
        }
    }
    $pack = Join-Path $out "$name.gepak"
    $packLog = & $Packer --project $work --engine-root $repo --out $pack --list (Join-Path $out "$name.txt") 2>&1 | ForEach-Object { "$_" }
    $packLog | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) { [Console]::Error.WriteLine("[portable] packing failed: $name"); exit 1 }
    $packBytes = (Get-Item $pack).Length

    foreach ($api in $Backend) {
        $capture = Join-Path $out "${name}_$api.png"
        $diff = Join-Path $out "${name}_${api}_diff.png"
        $checkLines = & (Join-Path $repo 'Tools\Verify\Invoke-EngineCheck.ps1') -Label "portable: $name $api" -Executable $Player `
            -Capture $capture -CaptureFrame $templateFrame -ExtraArguments @('--pack', $pack, '--backend', $api, '--player-view-realtime', $Size) *>&1 |
            ForEach-Object { "$_" }
        $checkExit = $LASTEXITCODE
        $checkLines | Where-Object { $_ -match '^\[verify\] (OK|FAILED)' } | ForEach-Object { Write-Host $_ }
        $entry = [ordered]@{ template = $name; backend = $api; capture = $capture; packBytes = $packBytes; check = $checkExit; status = 'error' }
        if ($checkExit -eq 0 -and (Test-Path $capture)) {
            $baseline = Join-Path $env:LOCALAPPDATA "GameEngineVerify\baselines\$name\$templateCase\capture.png"
            if (Test-Path $baseline) {
                $compare = & (Join-Path $repo 'Tools\Verify\Compare-Capture.ps1') -Reference $baseline -Current $capture -DiffImage $diff *>&1 | ForEach-Object { "$_" }
                $compare | ForEach-Object { Write-Host $_ }
                $line = $compare | Where-Object { $_ -match 'pixels differ' } | Select-Object -First 1
                if ($line -match '= ([0-9.]+)%.*max channel diff ([0-9]+), PSNR ([0-9.]+|inf)') {
                    $entry.differentPercent = [double]$Matches[1]; $entry.maxChannelDiff = [int]$Matches[2]; $entry.psnr = $Matches[3]
                }
                $entry.diff = $diff
                $entry.status = if ($compare -match 'SAME') { 'match' } else { 'differs' }
                if ($Gate -and $entry.status -eq 'differs') {
                    $limit = $GateLimits[$name]
                    $entry.gateLimit = $limit
                    if ($null -eq $limit -or $null -eq $entry.differentPercent -or $entry.differentPercent -gt $limit) { $entry.status = 'gate-exceeded' }
                }
            } else { $entry.status = 'no-baseline' }
        }
        $results += [pscustomobject]$entry
    }
}
Write-Host ''
$results | Format-Table template, backend, status, differentPercent, maxChannelDiff, psnr, packBytes -AutoSize | Out-Host
$failed = @($results | Where-Object { $_.status -eq 'error' -or $_.status -eq 'gate-exceeded' -or ($Gate -and $_.status -eq 'no-baseline') -or ($Strict -and $_.status -ne 'match') })
$summary = [ordered]@{ kind = 'portable-capture'; output = $out; results = $results; failed = $failed.Count }
Write-Host ('[portable] result: ' + ($summary | ConvertTo-Json -Compress -Depth 4))
exit $(if ($failed.Count) { 1 } else { 0 })
