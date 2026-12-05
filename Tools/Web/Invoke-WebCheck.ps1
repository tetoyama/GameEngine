<#
.SYNOPSIS
  Web Player (Emscripten + WebGPU) を headless Chrome で開き、Capture を Portable Player (SDL_GPU) の Capture と比べる。
.DESCRIPTION
  Template ごとに:
    1. Tools/Web/Build-WebPlayer.ps1 で静的サイトを作る (2 つ目以降の Template は wasm を作り直さない)
    2. Tools/Web/web-check.mjs (emsdk 同梱 Node) がサイトを 127.0.0.1 で配信し、Chrome を --headless=new + WebGPU で起動、
       index.html?capture=N で N Frame 目の Output (Player の Readback) を PNG に保存する。Canvas の Screenshot も撮る。
       窓は出さずフォーカスも取らない (headless)。ユーザーのブラウザ Profile は使わない (一時 Profile)。
    3. Tools/Verify/Compare-Capture.ps1 で Portable Player の同じ Template の Capture と比べ、差を報告する
       (別 API / 別 Shader 変換なので一致は要求しない。-MaxDifferentPercent で上限を付けられる)。
       参照: -ReferenceDirectory、無ければ %LOCALAPPDATA%\GameEngineVerify\portable\captures\ の最新の <Template>_vulkan.png。
       D3D11 Baseline (%LOCALAPPDATA%\GameEngineVerify\baselines\<Template>\default\capture.png) があればそれとも比べる。
  出力: %LOCALAPPDATA%\GameEngineVerify\web\captures\<yyyyMMdd-HHmmss>\<Template>_webgpu.png / _canvas.png / _diff*.png / .log
  最後の行は `[web-check] summary: {json}`。
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Web/Invoke-WebCheck.ps1 -Template StarterScene,MaterialGallery,EffectsShowcase
#>
[CmdletBinding()]
param(
    [string[]]$Template = @('StarterScene', 'MaterialGallery', 'EffectsShowcase'),
    [int]$CaptureFrame = 60,
    [string]$Size = '1280x720',
    [string]$Browser = '',
    [string]$ReferenceDirectory = '',
    [int]$TimeoutSeconds = 240,
    [double]$MaxDifferentPercent = 100,
    [switch]$SkipBuild
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $here '..\..')).Path
$Template = @($Template | ForEach-Object { $_ -split ',' } | Where-Object { $_ })

if (-not $Browser) {
    $Browser = @(
        "$env:ProgramFiles\Google\Chrome\Application\chrome.exe",
        "${env:ProgramFiles(x86)}\Google\Chrome\Application\chrome.exe",
        "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe"
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Browser) { throw 'Chrome / Edge not found (-Browser)' }
$node = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\toolchains\emsdk-7.0.3\node\24.19.0_64bit\node.exe'

$out = Join-Path $env:LOCALAPPDATA ('GameEngineVerify\web\captures\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $out | Out-Null

function Compare-To([string]$Reference, [string]$Current, [string]$Diff) {
    $lines = & (Join-Path $repo 'Tools\Verify\Compare-Capture.ps1') -Reference $Reference -Current $Current -DiffImage $Diff `
        -MaxDifferentPercent $MaxDifferentPercent *>&1 | ForEach-Object { "$_" }
    $lines | ForEach-Object { Write-Host "  $_" }
    $entry = [ordered]@{ reference = $Reference; diff = $Diff; ok = ($LASTEXITCODE -eq 0) }
    $line = $lines | Where-Object { $_ -match 'pixels differ' } | Select-Object -First 1
    if ($line -match '= ([0-9.]+)%.*max channel diff ([0-9]+), PSNR ([0-9.]+|inf)') {
        $entry.differentPercent = [double]$Matches[1]; $entry.maxChannelDiff = [int]$Matches[2]; $entry.psnr = $Matches[3]
    } elseif ($lines -match 'size') { $entry.message = ($lines -join ' ') }
    return [pscustomobject]$entry
}

$results = @()
$built = $SkipBuild.IsPresent
foreach ($name in $Template) {
    Write-Host "[web-check] ==== $name"
    $entry = [ordered]@{ template = $name; status = 'error' }
    $buildArgs = @{ Template = $name }
    if ($built) { $buildArgs.SkipBuild = $true }
    $buildLines = & (Join-Path $here 'Build-WebPlayer.ps1') @buildArgs *>&1 | ForEach-Object { "$_" }
    $buildResult = $buildLines | Where-Object { $_ -match '^\[web-build\] result: ' } | Select-Object -Last 1
    if (-not $buildResult) {
        $buildLines | Select-Object -Last 40 | ForEach-Object { Write-Host $_ }
        $entry.status = 'build-failed'; $results += [pscustomobject]$entry; continue
    }
    $built = $true
    $buildLines | Where-Object { $_ -match '^\[web-build\] .*(KB|MB)' } | ForEach-Object { Write-Host $_ }
    $build = ($buildResult -replace '^\[web-build\] result: ', '') | ConvertFrom-Json
    $entry.siteBytes = $build.totalBytes

    # Capture Frame と D3D11 Baseline の Case は Template.yaml の最初の Verification Case (Invoke-PortableCapture.ps1 と同じ)。
    $templateCase = 'default'; $templateFrame = $CaptureFrame
    $templateYaml = Join-Path $repo "Templates\$name\Template.yaml"
    if (Test-Path $templateYaml) {
        $verification = ((Get-Content $templateYaml -Raw -Encoding UTF8) -split '(?m)^Verification:')[1]
        $first = if ($verification) { ($verification -split '(?m)^\s*-\s+Name:')[1] } else { $null }
        if ($first) {
            if ($first -match '^\s*(\S+)') { $templateCase = $Matches[1] }
            if (-not $PSBoundParameters.ContainsKey('CaptureFrame') -and $first -match '(?m)^\s*CaptureFrame:\s*([0-9]+)') { $templateFrame = [int]$Matches[1] }
        }
    }
    $capture = Join-Path $out "${name}_webgpu.png"
    $canvas = Join-Path $out "${name}_canvas.png"
    $log = Join-Path $out "$name.log"
    $ErrorActionPreference = 'Continue'
    $checkLines = & $node (Join-Path $here 'web-check.mjs') --site $build.site --browser $Browser --capture $capture --canvas $canvas `
        --log $log --capture-frame $templateFrame --size $Size --timeout $TimeoutSeconds 2>&1 | ForEach-Object { "$_" }
    $ErrorActionPreference = 'Stop'
    $checkLines | Where-Object { $_ -match 'error|warning|exception|RHI backend|capture|WebGPU' } | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" }
    $checkResult = $checkLines | Where-Object { $_ -match '^\[web-check\] result: ' } | Select-Object -Last 1
    if ($checkResult) {
        $check = ($checkResult -replace '^\[web-check\] result: ', '') | ConvertFrom-Json
        $entry.status = $check.status; $entry.seconds = $check.seconds; $entry.adapter = $check.adapter; $entry.playerErrors = $check.errors
        if ($check.message) { $entry.message = $check.message }
    }
    if ($entry.status -eq 'captured') {
        $entry.capture = $capture
        $reference = ''
        if ($ReferenceDirectory) { $reference = Join-Path $ReferenceDirectory "${name}_vulkan.png" }
        else {
            $reference = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'GameEngineVerify\portable\captures') -Directory -ErrorAction SilentlyContinue |
                Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName "${name}_vulkan.png" } |
                Where-Object { Test-Path $_ } | Select-Object -First 1
        }
        if ($reference -and (Test-Path $reference)) {
            Write-Host "  vs portable (vulkan): $reference"
            $entry.portable = Compare-To $reference $capture (Join-Path $out "${name}_diff_portable.png")
            if (-not $entry.portable.ok) { $entry.status = 'over-limit' }
        } else { $entry.portable = 'no-reference' }
        $baseline = Join-Path $env:LOCALAPPDATA "GameEngineVerify\baselines\$name\$templateCase\capture.png"
        if (Test-Path $baseline) {
            Write-Host "  vs D3D11 baseline: $baseline"
            $entry.d3d11 = Compare-To $baseline $capture (Join-Path $out "${name}_diff_d3d11.png")
        }
    }
    $results += [pscustomobject]$entry
}
Write-Host ''
$results | Format-Table template, status, seconds, siteBytes, @{ n = 'vsPortable%'; e = { $_.portable.differentPercent } },
    @{ n = 'vsD3D11%'; e = { $_.d3d11.differentPercent } }, adapter -AutoSize | Out-Host
$failed = @($results | Where-Object { $_.status -ne 'captured' })
$summary = [ordered]@{ kind = 'web-check'; output = $out; browser = $Browser; results = $results; failed = $failed.Count }
Write-Host ('[web-check] summary: ' + ($summary | ConvertTo-Json -Compress -Depth 5))
exit $(if ($failed.Count) { 1 } else { 0 })
