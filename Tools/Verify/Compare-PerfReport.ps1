<#
.SYNOPSIS
  2つの --perf-report JSON を比較し、閾値を超えた悪化 (regression) を返す。

.DESCRIPTION
  比較する指標: gpuMs.* と cpuMs.frame、memoryMB.peakVramLocal / peakPrivateSampled。
  判定対象は Pass 別 GPU 時間 (gpuMs の frame 以外) とメモリ。Frame全体 (gpu frame / cpu frame) は
  Debug ビルドでは CPU のコマンド発行待ちと他プロセスの割り込みが支配的で、同一コードでも ±20% 以上
  ぶれるため表示のみ (-JudgeFrameTotals で判定に含める)。
  時間の悪化とみなす条件: p10 (速い側) と p50 (中央値) の両方で
    current > baseline * (1 + ThresholdPercent/100) かつ 差 >= MinDeltaMs。
  GPU は他プロセス (Unity, ブラウザ等) と共有され、割り込みは時間を「足す」方向にしか働かないので、
  速い側の p10 が真のコストに近い。p95 は参考表示のみ (判定に使わない)。
  メモリは peak 値の差 >= MinDeltaMB かつ閾値超えで悪化。

  単体実行: 表を表示し、悪化があれば exit 1。
  Invoke-EngineCheck.ps1 からは -PassThru で結果オブジェクトを受け取る。

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Compare-PerfReport.ps1 -Baseline base.json -Current new.json
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Baseline,
    [Parameter(Mandatory = $true)][string]$Current,
    [double]$ThresholdPercent = 10,
    [double]$MinDeltaMs = 0.02,
    # Frame全体 (gpu frame / cpu frame) も判定に含める。共有マシンではノイズが大きいので既定は表示のみ。
    [switch]$JudgeFrameTotals,
    [double]$MinDeltaMB = 32,
    # Default: Pass別 p10+p50 とメモリを判定。PassP50: Pass別 GPU の p50 だけを判定 (Invoke-RenderRegression.ps1 が使う)。
    [ValidateSet('Default', 'PassP50')]
    [string]$Judge = 'Default',
    [switch]$PassThru
)

$ErrorActionPreference = 'Stop'
$base = Get-Content -Raw -Encoding UTF8 -Path $Baseline | ConvertFrom-Json
$cur = Get-Content -Raw -Encoding UTF8 -Path $Current | ConvertFrom-Json

$rows = New-Object System.Collections.Generic.List[object]
function Test-Worse([double]$b, [double]$c, [double]$minDelta) {
    return ($c - $b) -ge $minDelta -and $c -gt $b * (1 + $ThresholdPercent / 100)
}
function Add-Row([string]$metric, $baseValue, $curValue, [double]$minDelta, [string]$unit, [bool]$judge = $true) {
    if ($null -eq $baseValue -or $null -eq $curValue) {
        $rows.Add([pscustomobject]@{ metric = $metric; unit = $unit; baseline = $baseValue; current = $curValue; deltaPercent = $null; regression = $false; note = 'missing on one side' })
        return
    }
    $b = [double]$baseValue; $c = [double]$curValue
    $deltaPercent = if ($b -gt 0) { [math]::Round(($c - $b) / $b * 100, 1) } else { $null }
    $regression = $judge -and (Test-Worse $b $c $minDelta)
    $rows.Add([pscustomobject]@{ metric = $metric; unit = $unit; baseline = [math]::Round($b, 3); current = [math]::Round($c, 3); deltaPercent = $deltaPercent; regression = $regression; note = '' })
}

function Add-TimeRows([string]$metric, $b, $c, [bool]$judge = $true) {
    if ($null -eq $b -or $null -eq $c) { Add-Row "$metric p50" $(if ($b) { $b.p50 }) $(if ($c) { $c.p50 }) $MinDeltaMs 'ms'; return }
    # Default: p10 と p50 の両方が悪化した時だけ regression (共有GPUの割り込みノイズ対策)。PassP50: p50 だけで判定。
    $worse = if ($Judge -eq 'PassP50') {
        Test-Worse ([double]$b.p50) ([double]$c.p50) $MinDeltaMs
    } else {
        ($null -ne $b.p10) -and ($null -ne $c.p10) -and
            (Test-Worse ([double]$b.p10) ([double]$c.p10) $MinDeltaMs) -and (Test-Worse ([double]$b.p50) ([double]$c.p50) $MinDeltaMs)
    }
    Add-Row "$metric p10" $b.p10 $c.p10 $MinDeltaMs 'ms' $false
    Add-Row "$metric p50" $b.p50 $c.p50 $MinDeltaMs 'ms' $false
    Add-Row "$metric p95" $b.p95 $c.p95 $MinDeltaMs 'ms' $false
    if ($worse -and $judge) { ($rows | Where-Object { $_.metric -eq "$metric p50" }) | ForEach-Object { $_.regression = $true; $_.note = $(if ($Judge -eq 'PassP50') { 'p50 worse' } else { 'p10 and p50 both worse' }) } }
}

$names = @()
if ($base.gpuMs) { $names += $base.gpuMs.PSObject.Properties.Name }
if ($cur.gpuMs) { $names += $cur.gpuMs.PSObject.Properties.Name }
foreach ($name in ($names | Select-Object -Unique)) {
    Add-TimeRows "gpu $name" $base.gpuMs.$name $cur.gpuMs.$name ($name -ne 'frame' -or ([bool]$JudgeFrameTotals -and $Judge -ne 'PassP50'))
}
Add-TimeRows 'cpu frame' $base.cpuMs.frame $cur.cpuMs.frame ([bool]$JudgeFrameTotals -and $Judge -ne 'PassP50')
Add-Row 'vram peak' $base.memoryMB.peakVramLocal $cur.memoryMB.peakVramLocal $MinDeltaMB 'MB' ($Judge -ne 'PassP50')
Add-Row 'private peak' $base.memoryMB.peakPrivateSampled $cur.memoryMB.peakPrivateSampled $MinDeltaMB 'MB' ($Judge -ne 'PassP50')

$warnings = @()
if ($base.backBuffer -and $cur.backBuffer -and ($base.backBuffer.width -ne $cur.backBuffer.width -or $base.backBuffer.height -ne $cur.backBuffer.height)) {
    $warnings += "back buffer size differs ($($base.backBuffer.width)x$($base.backBuffer.height) vs $($cur.backBuffer.width)x$($cur.backBuffer.height))"
}
if ($base.scene -ne $cur.scene) { $warnings += "scene differs ('$($base.scene)' vs '$($cur.scene)')" }
if ($base.adapter -ne $cur.adapter) { $warnings += "adapter differs" }
if (-not $cur.complete) { $warnings += 'current report is incomplete' }

$regressions = @($rows | Where-Object { $_.regression })
$summary = [pscustomobject]@{
    thresholdPercent = $ThresholdPercent
    regressions      = @($regressions | ForEach-Object { '{0}: {1} -> {2} {3} (+{4}%)' -f $_.metric, $_.baseline, $_.current, $_.unit, $_.deltaPercent })
    warnings         = $warnings
    rows             = $rows
}

if ($PassThru) { return $summary }

$rows | Format-Table metric, baseline, current, unit, deltaPercent, regression -AutoSize | Out-String -Width 200 | Write-Host
foreach ($warning in $warnings) { Write-Host "[perf] WARNING: $warning" }
if ($regressions.Count -gt 0) {
    Write-Host "[perf] REGRESSION ($($regressions.Count) over +$ThresholdPercent%):"
    $summary.regressions | ForEach-Object { Write-Host "    $_" }
    exit 1
}
Write-Host "[perf] no regression over +$ThresholdPercent%"
exit 0
