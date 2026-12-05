<#
.SYNOPSIS
  マージ後チェック: Portable Player を Debug でビルドし、StarterScene / MaterialGallery / EffectsShowcase を .gepak から描画して
  D3D11 Baseline との差が既知の範囲に収まるか確かめる。
.DESCRIPTION
  RHI インターフェースの変更 (例: IRHICommandList::UpdateBuffer の引数追加) は Editor (D3D11) では通っても
  SDL_GPU Backend (CMake ビルドのみ) を壊す。統合ブランチへマージしたら Editor の検証に加えてこれを流す。

  1. Tools/Portable/Build-PortablePlayer.ps1 (Debug, --clean-first)
  2. Tools/Portable/Invoke-PortableCapture.ps1 -Gate (hidden / 直列キュー / Job / 窓検出は Invoke-EngineCheck と同じ)

  Exit 0 = Build 成功かつ全 Capture が上限内。1 = 失敗 (Build / 起動 / 上限超過 / Baseline なし)。
  最後の行は `[portable-check] result: {json}`。所要 約 2〜3 分 (Build 数分 + Capture 6 回)。
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Portable/Invoke-PortableCheck.ps1
#>
[CmdletBinding()]
param(
    [string[]]$Backend = @('vulkan', 'd3d12')
)
$ErrorActionPreference = 'Continue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Backend = @($Backend | ForEach-Object { $_ -split ',' } | Where-Object { $_ })

$buildLines = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'Build-PortablePlayer.ps1') *>&1 | ForEach-Object { "$_" }
$buildExit = $LASTEXITCODE
if ($buildExit -ne 0) {
    $buildLines | Where-Object { $_ -match 'error|failed' } | Select-Object -First 30 | ForEach-Object { Write-Host $_ }
    Write-Host ('[portable-check] result: ' + ([ordered]@{ kind = 'portable-check'; status = 'build-failed'; buildExit = $buildExit } | ConvertTo-Json -Compress))
    exit 1
}
$buildLines | Where-Object { $_ -match 'warning C|warning LNK' } | Select-Object -First 10 | ForEach-Object { Write-Host $_ }

$captureLines = & (Join-Path $here 'Invoke-PortableCapture.ps1') -Template StarterScene, MaterialGallery, EffectsShowcase -Backend $Backend -Gate *>&1 | ForEach-Object { "$_" }
$captureExit = $LASTEXITCODE
$captureLines | Where-Object { $_ -match '^\[verify\] FAILED|^template|^-----|^(StarterScene|MaterialGallery|EffectsShowcase) ' } | ForEach-Object { Write-Host $_ }
$status = if ($captureExit -eq 0) { 'pass' } else { 'capture-failed' }
$summary = $captureLines | Where-Object { $_ -match '^\[portable\] result:' } | Select-Object -Last 1
Write-Host ('[portable-check] result: ' + ([ordered]@{ kind = 'portable-check'; status = $status; captures = $summary } | ConvertTo-Json -Compress))
exit $(if ($captureExit -eq 0) { 0 } else { 1 })
