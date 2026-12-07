<#
.SYNOPSIS
  起動時間を N 回ずつ計測し、段階ごとの median / p90 を出して Tools/Verify/startup-budgets.json の予算と比べる (ISSUE-095)。

.DESCRIPTION
  各起動は Invoke-EngineCheck.ps1 (hidden / 直列キュー / Job Object / 窓検出) を通し、Engine の
  `--startup-report <json>` (Source/GameApplication/Engine/Diagnostics/StartupTimeline.h) を集計する。
  Engine は最初の interactive Frame (Scene 読み込み後の最初の Present) の直後に自分で終了する。
  時刻はすべてプロセス生成時刻からの ms (DLL ロードと静的初期化 = "main" を含む)。

  Scenario:
    editor-empty  Templates/BlankProject のコピー (空の Project)
    editor-big    リポジトリ自身 (legacy モード、Asset/ 約 540 ファイル) + Asset/Scene/pointlightscene.scene
    editor-play   Templates/CharacterPhysics のコピー + --play (Script / Physics の再生開始まで)
    player        Portable Player (GameEnginePlayer.exe, D3D12, offscreen) + StarterScene の .gepak
    editor-dense  (任意) Templates/RenderTest のコピー (生成される 4096 Entity の密シーン)。Debug では 1 回 1 分以上

  予算 (startup-budgets.json) は Scenario ごとに 2 種類:
    target  目標 (Godot 相当の起動速度)。median が超えたら "target miss" と表示する。-EnforceTargets で失敗扱い
    guard   現状の Baseline からの悪化検出。median が超えたら "REGRESSION" で exit 1
  指標名は到達点 (main / modulesRegistered / engineInitialized / sceneLoaded / firstFrame / interactive) か
  "stage:<区間名>" (同名区間の合計 ms)。

  終了コード: 0 = guard 内 (target miss は表示のみ) / 1 = guard 超過、起動失敗、-EnforceTargets で target miss / 2 = 引数・環境エラー
  出力: %LOCALAPPDATA%\GameEngineVerify\startup\<yyyyMMdd-HHmmss>\ (各 run の JSON と summary.json)。
  最後の行は `[startup] result: {json}`。Debug ビルドだけを計測する (Invoke-EngineCheck.ps1 と同じ)。

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Measure-Startup.ps1
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Measure-Startup.ps1 -Scenario editor-empty -Runs 3
#>
[CmdletBinding()]
param(
    [string[]]$Scenario = @('editor-empty', 'editor-big', 'editor-play', 'player'),
    [int]$Runs = 5,
    [string]$Budgets = '',
    # Invoke-EngineCheck.ps1 の -Profile。Default = Project の Module 構成 (Audio は外す)。
    [ValidateSet('Minimal', 'Default', 'Full')]
    [string]$Profile = 'Default',
    [int]$TimeoutSeconds = 300,
    [string]$Player = '',
    [string]$Packer = '',
    [ValidateSet('d3d12', 'vulkan')]
    [string]$PlayerBackend = 'd3d12',
    [switch]$EnforceTargets,
    [string]$OutputDirectory = ''
)
$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $scriptDirectory '..\..')).Path
# powershell -File は配列を "a,b" の 1 文字列で渡すので分割する。
$Scenario = @($Scenario | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$known = @('editor-empty', 'editor-big', 'editor-play', 'player', 'editor-dense')
foreach ($name in $Scenario) {
    if ($known -notcontains $name) { [Console]::Error.WriteLine("[startup] unknown scenario '$name' (known: $($known -join ', '))"); exit 2 }
}
if ($Runs -lt 1) { [Console]::Error.WriteLine('[startup] -Runs must be at least 1'); exit 2 }
if (-not $Budgets) { $Budgets = Join-Path $scriptDirectory 'startup-budgets.json' }
$budgetData = $null
if (Test-Path $Budgets) { $budgetData = Get-Content -Raw -Encoding UTF8 $Budgets | ConvertFrom-Json }
else { Write-Host "[startup] no budget file at $Budgets; measuring only" }

$out = if ($OutputDirectory) { [IO.Path]::GetFullPath($OutputDirectory) } else { Join-Path $env:LOCALAPPDATA ('GameEngineVerify\startup\' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Force -Path $out | Out-Null
$check = Join-Path $scriptDirectory 'Invoke-EngineCheck.ps1'
$milestoneNames = @('main', 'modulesRegistered', 'deviceCreated', 'engineInitialized', 'sceneLoaded', 'firstFrame', 'interactive')

# ---- helpers -------------------------------------------------------------
function Copy-Template([string]$name, [string]$target) {
    $source = Join-Path $repo "Templates\$name"
    if (-not (Test-Path (Join-Path $source 'Project.geproject'))) { throw "template not found: $source" }
    if (Test-Path $target) { Remove-Item -Recurse -Force $target }
    Copy-Item -Recurse $source $target
    return $target
}

function Get-Percentile([double[]]$values, [double]$p) {
    if ($null -eq $values -or $values.Count -eq 0) { return $null }
    $sorted = @($values | Sort-Object)
    $index = [math]::Min($sorted.Count - 1, [math]::Max(0, [int][math]::Ceiling($p * $sorted.Count) - 1))
    return [math]::Round($sorted[$index], 1)
}

function Get-Median([double[]]$values) {
    if ($null -eq $values -or $values.Count -eq 0) { return $null }
    $sorted = @($values | Sort-Object)
    $n = $sorted.Count
    if ($n % 2 -eq 1) { return [math]::Round($sorted[($n - 1) / 2], 1) }
    return [math]::Round(($sorted[$n / 2 - 1] + $sorted[$n / 2]) / 2, 1)
}

# Player / Packer: Tools/Portable/Build-PortablePlayer.ps1 の出力 (Invoke-PortableCapture.ps1 と同じ場所)。
function Resolve-PlayerTools {
    if (-not $script:Player -or -not $script:Packer) {
        $sha = [Security.Cryptography.SHA256]::Create()
        $hash = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($repo.ToLowerInvariant()))) -replace '-', '').Substring(0, 8)
        $leaf = (Split-Path $repo -Leaf) -replace '[^A-Za-z0-9_.-]', '_'
        $buildDir = Join-Path $env:LOCALAPPDATA "GameEngineVerify\portable\$leaf-$hash\build\Debug"
        if (-not $script:Player) { $script:Player = Join-Path $buildDir 'GameEnginePlayer.exe' }
        if (-not $script:Packer) { $script:Packer = Join-Path $buildDir 'GameEngineAssetPacker.exe' }
    }
    return (Test-Path $script:Player) -and (Test-Path $script:Packer)
}

# Scenario → Invoke-EngineCheck.ps1 の引数。
function Get-ScenarioArguments([string]$name) {
    $work = Join-Path $out "work\$name"
    switch ($name) {
        'editor-empty' { return @{ Project = (Copy-Template 'BlankProject' $work); Extra = @() } }
        'editor-play' { return @{ Project = (Copy-Template 'CharacterPhysics' $work); Extra = @('--play') } }
        'editor-dense' { return @{ Project = (Copy-Template 'RenderTest' $work); Extra = @() } }
        'editor-big' { return @{ Scene = 'Asset/Scene/pointlightscene.scene'; Extra = @() } }
        'player' {
            if (-not (Resolve-PlayerTools)) { return @{ Skip = "portable player not built ($Player); run Tools/Portable/Build-PortablePlayer.ps1" } }
            $project = Copy-Template 'StarterScene' $work
            $pack = Join-Path $out 'StarterScene.gepak'
            $previous = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            & $Packer --project $project --engine-root $repo --out $pack 2>&1 | Out-Null
            $packExit = $LASTEXITCODE
            $ErrorActionPreference = $previous
            if ($packExit -ne 0 -or -not (Test-Path $pack)) { return @{ Skip = "packing StarterScene failed (exit $packExit)" } }
            return @{ Executable = $Player; Extra = @('--pack', $pack, '--backend', $PlayerBackend) }
        }
    }
}

# 1 回分の report → 指標 (到達点 + "stage:<name>" 合計 + "self:<name>" 合計) と値。
function Read-StartupReport([string]$path) {
    $report = (Get-Content -Raw -Encoding UTF8 $path | ConvertFrom-Json).startup
    $metrics = @{}
    foreach ($m in $report.milestones.PSObject.Properties) { $metrics[$m.Name] = [double]$m.Value }
    foreach ($stage in $report.stages) {
        if ($null -eq $stage.ms) { continue }
        $key = "stage:$($stage.name)"
        $metrics[$key] = $(if ($metrics.ContainsKey($key)) { $metrics[$key] } else { 0.0 }) + [double]$stage.ms
        $selfKey = "self:$($stage.name)"
        $metrics[$selfKey] = $(if ($metrics.ContainsKey($selfKey)) { $metrics[$selfKey] } else { 0.0 }) + [double]$stage.selfMs
    }
    $values = @{}
    foreach ($v in $report.values.PSObject.Properties) { $values[$v.Name] = [double]$v.Value }
    return @{ metrics = $metrics; values = $values; report = $report }
}

# ---- run -----------------------------------------------------------------
$summary = [ordered]@{ kind = 'startup'; time = (Get-Date).ToString('o'); repository = $repo; profile = $Profile; runs = $Runs; output = $out; scenarios = [ordered]@{} }
$exitCode = 0
foreach ($name in $Scenario) {
    Write-Host ''
    Write-Host "[startup] ==== $name ($Runs runs) ===="
    $setup = Get-ScenarioArguments $name
    if ($setup.Skip) {
        Write-Host "[startup] SKIPPED: $($setup.Skip)"
        $summary.scenarios[$name] = [ordered]@{ status = 'skipped'; reason = $setup.Skip }
        continue
    }
    $runResults = New-Object System.Collections.Generic.List[object]
    $failures = New-Object System.Collections.Generic.List[string]
    for ($i = 1; $i -le $Runs; ++$i) {
        $reportPath = Join-Path $out "$name-$i.json"
        $arguments = @{
            Label = "startup: $name #$i"
            Profile = $Profile
            TimeoutSeconds = $TimeoutSeconds
            Seconds = [math]::Max(10, $TimeoutSeconds - 5) # 上限。Engine は report を書いたら自分で終了する
            ExtraArguments = @('--startup-report', $reportPath) + $setup.Extra
        }
        if ($setup.Project) { $arguments.Project = $setup.Project }
        if ($setup.Scene) { $arguments.Scene = $setup.Scene }
        if ($setup.Executable) { $arguments.Executable = $setup.Executable }
        $previous = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        $lines = & $check @arguments *>&1 | ForEach-Object { "$_" }
        $checkExit = $LASTEXITCODE
        $ErrorActionPreference = $previous
        $resultLine = $lines | Where-Object { $_ -like '`[verify`] result: *' } | Select-Object -Last 1
        $runSeconds = $null
        if ($resultLine) { $runSeconds = ($resultLine.Substring('[verify] result: '.Length) | ConvertFrom-Json).runSeconds }
        if ($checkExit -ne 0 -or -not (Test-Path $reportPath)) {
            $why = ($lines | Where-Object { $_ -match '^\[verify\] (FAILED|REFUSED)' } | Select-Object -First 1)
            $failures.Add("run ${i}: check exit $checkExit $why")
            Write-Host "[startup]   run $i FAILED (check exit $checkExit) $why"
            continue
        }
        $parsed = Read-StartupReport $reportPath
        $interactive = $parsed.metrics['interactive']
        $runResults.Add(@{ index = $i; metrics = $parsed.metrics; values = $parsed.values; runSeconds = $runSeconds })
        $shader = $parsed.values['shader.material.compiled']
        Write-Host ("[startup]   run {0}: interactive {1} ms (main {2}, process exit {3} s){4}" -f $i,
            $(if ($null -ne $interactive) { [math]::Round($interactive) } else { 'n/a' }),
            [math]::Round($parsed.metrics['main']), $runSeconds,
            $(if ($shader -gt 0) { ", COLD: $shader material shader(s) recompiled" } else { '' }))
    }

    # ---- aggregate ----
    $keys = @($runResults | ForEach-Object { $_.metrics.Keys } | Select-Object -Unique)
    $stats = [ordered]@{}
    foreach ($key in $keys) {
        $samples = [double[]]@($runResults | Where-Object { $_.metrics.ContainsKey($key) } | ForEach-Object { $_.metrics[$key] })
        $stats[$key] = [ordered]@{ median = (Get-Median $samples); p90 = (Get-Percentile $samples 0.9); min = [math]::Round(($samples | Measure-Object -Minimum).Minimum, 1); samples = $samples.Count }
    }
    $valueKeys = @($runResults | ForEach-Object { $_.values.Keys } | Select-Object -Unique | Sort-Object)
    $valueStats = [ordered]@{}
    foreach ($key in $valueKeys) {
        $samples = [double[]]@($runResults | Where-Object { $_.values.ContainsKey($key) } | ForEach-Object { $_.values[$key] })
        $valueStats[$key] = [ordered]@{ median = (Get-Median $samples); max = ($samples | Measure-Object -Maximum).Maximum }
    }

    if ($runResults.Count -gt 0) {
        Write-Host ''
        Write-Host ("[startup]   {0,-34} {1,10} {2,10}" -f 'milestone (ms since process start)', 'median', 'p90')
        foreach ($m in $milestoneNames) { if ($stats.Contains($m)) { Write-Host ("[startup]   {0,-34} {1,10} {2,10}" -f $m, $stats[$m].median, $stats[$m].p90) } }
        Write-Host ''
        Write-Host ("[startup]   {0,-46} {1,10} {2,10} {3,10}" -f 'top stages by self time', 'self med', 'total med', 'total p90')
        $selfKeys = @($stats.Keys | Where-Object { $_ -like 'self:*' } | Sort-Object { - $stats[$_].median } | Select-Object -First 15)
        foreach ($selfKey in $selfKeys) {
            $stage = $selfKey.Substring(5)
            $total = $stats["stage:$stage"]
            Write-Host ("[startup]   {0,-46} {1,10} {2,10} {3,10}" -f $stage, $stats[$selfKey].median, $total.median, $total.p90)
        }
        $interesting = @($valueStats.Keys | Where-Object { $_ -match '^(shader|assetDatabase|scene|importCache)\.' -or ($_ -like 'resource.*.ms') })
        if ($interesting.Count -gt 0) {
            Write-Host ''
            foreach ($key in $interesting) { Write-Host ("[startup]   {0,-46} median {1}" -f $key, $valueStats[$key].median) }
        }
    }

    # ---- budgets ----
    $judged = @() # PS 5.1 の ConvertTo-Json は List[object] 内の OrderedDictionary で失敗するので配列にする
    $budget = if ($budgetData -and $budgetData.scenarios) { $budgetData.scenarios.$name } else { $null }
    foreach ($kind in @('target', 'guard')) {
        if (-not $budget -or -not $budget.$kind) { continue }
        foreach ($entry in $budget.$kind.PSObject.Properties) {
            $metric = $entry.Name
            $limit = [double]$entry.Value
            $measured = if ($stats.Contains($metric)) { $stats[$metric].median } else { $null }
            $over = ($null -ne $measured) -and ($measured -gt $limit)
            $judged += [pscustomobject]@{ kind = $kind; metric = $metric; limit = $limit; median = $measured; over = $over }
            $label = if (-not $over) { 'ok' } elseif ($kind -eq 'guard') { 'REGRESSION' } else { 'target miss' }
            Write-Host ("[startup]   {0,-6} {1,-40} median {2,9} / limit {3,9}  {4}" -f $kind, $metric, $(if ($null -ne $measured) { $measured } else { 'n/a' }), $limit, $label)
        }
    }
    $guardOver = @($judged | Where-Object { $_.kind -eq 'guard' -and $_.over })
    $targetOver = @($judged | Where-Object { $_.kind -eq 'target' -and $_.over })
    $status = if ($runResults.Count -eq 0 -or $failures.Count -gt 0) { 'error' } elseif ($guardOver.Count -gt 0) { 'regression' } elseif ($targetOver.Count -gt 0) { 'target-miss' } else { 'pass' }
    if ($status -eq 'error' -or $status -eq 'regression' -or ($status -eq 'target-miss' -and $EnforceTargets)) { $exitCode = 1 }
    Write-Host "[startup]   status: $status"
    $first = $runResults | Where-Object { $_.index -eq 1 } | Select-Object -First 1
    $summary.scenarios[$name] = [ordered]@{
        status = $status
        failures = [string[]]$failures.ToArray()
        completedRuns = $runResults.Count
        firstRunInteractive = $(if ($first) { $first.metrics['interactive'] } else { $null })
        stats = $stats
        values = $valueStats
        budgets = @($judged)
    }
}

$summaryPath = Join-Path $out 'summary.json'
$summary | ConvertTo-Json -Depth 6 | Set-Content -Encoding UTF8 $summaryPath
Write-Host ''
Write-Host "[startup] summary: $summaryPath"
$brief = [ordered]@{ kind = 'startup'; output = $out; exitCode = $exitCode; scenarios = [ordered]@{} }
foreach ($key in $summary.scenarios.Keys) {
    $s = $summary.scenarios[$key]
    $brief.scenarios[$key] = [ordered]@{ status = $s.status; interactiveMedian = $(if ($s.stats -and $s.stats.Contains('interactive')) { $s.stats['interactive'].median } else { $null }); interactiveP90 = $(if ($s.stats -and $s.stats.Contains('interactive')) { $s.stats['interactive'].p90 } else { $null }) }
}
Write-Host ('[startup] result: ' + ($brief | ConvertTo-Json -Compress -Depth 4))
exit $exitCode
