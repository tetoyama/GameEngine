<#
.SYNOPSIS
  GameEngineを非対話・非表示・低メモリで1回起動して結果を返す、検証用の共通入口。

.DESCRIPTION
  マシン全体で共有する名前付きMutex (Global\GameEngineVerifyQueue) で直列化するため、
  複数のworktree / Agentセッションから同時に呼んでもEngineは常に1つしか起動しない。

  - 非表示・非フォーカスを構造的に保証する
      * --hidden 起動 + CreateProcess(SW_HIDE, CREATE_NO_WINDOW, STARTF_FORCEOFFFEEDBACK)
      * 実行中は WinEvent フックと EnumWindows / GetForegroundWindow で監視し、
        表示されたウィンドウ (visibleWindow) や前面化 (focusViolation) は失敗として記録する
      * -Mode Background (ウィンドウを出す) は -AllowVisible が無い限り拒否する
  - 低メモリ
      * -Profile Minimal (既定) で engine.llm.llama / engine.agentos / engine.audio.xaudio2 を
        --disable-module で外す (-WithAudio で Audio は残す)
      * Job Object でメモリ上限 (-MemoryLimitMB) を掛け、超えたら Job ごと強制終了する
      * 優先度は BelowNormal に固定 (Job の制限なので Engine 側の SetPriorityClass でも上がらない)
      * Working Set / Private Bytes をサンプリングし、ピークを history.jsonl に記録。
        -MemoryBudgetMB を超えたら失敗
  - 前回の検証で取り残された GameEngine.exe (--hidden / --quit-after-* 付き) が居たら起動を拒否する (-KillStray で終了させる)
  - Engine の stdout / stderr は %LOCALAPPDATA%\GameEngineVerify\logs\ に保存する
  - 結果を %LOCALAPPDATA%\GameEngineVerify\history.jsonl へ1行JSONで追記し、最後に "[verify] result: {json}" を出力する

  終了コード (詳細は Tools/Verify/README.md):
    0 合格 / 2 exe無し / 3 引数拒否 / 4 残留Engineあり / 120 表示・フォーカス違反 / 121 メモリ予算超過
    122 Jobメモリ上限で強制終了 / 124 タイムアウト / 125 キュー待ちタイムアウト / その他 = Engineの終了コード

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "project-paths blank project" -Project C:\tmp\Blank
#>
[CmdletBinding()]
param(
    # 検証するworktreeのルート。既定はこのスクリプトから見たリポジトリルート。
    [string]$RepositoryRoot = '',
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    # Project Root。空なら従来互換モード (リポジトリ自身)。
    [string]$Project = '',
    [ValidateSet('Hidden', 'Background')]
    [string]$Mode = 'Hidden',
    # ウィンドウ表示を伴う検証 (-Mode Background) を許可する。ユーザーが目視確認を求めた時だけ使う。
    [switch]$AllowVisible,
    # Minimal: LLM / AgentOS / Audio を外す (既定)。Default: Projectの設定通り (Audioは -WithAudio が無ければ外す)。
    # Full: 一切外さない。
    [ValidateSet('Minimal', 'Default', 'Full')]
    [string]$Profile = 'Minimal',
    [switch]$WithAudio,
    # 追加で無効化するModule id。
    [string[]]$DisableModule = @(),
    # Jobのメモリ上限 (commit, MB)。0なら Profile 既定 (Minimal 2048 / Default 4096 / Full 8192)。
    [int]$MemoryLimitMB = 0,
    # ピーク Private Bytes がこれを超えたら失敗 (MB)。0なら判定しない。
    [int]$MemoryBudgetMB = 0,
    # Engine内で何秒走らせてから正常終了させるか。
    [double]$Seconds = 10,
    # 起動からこの秒数を超えたら強制終了して失敗扱いにする。
    [int]$TimeoutSeconds = 180,
    # キューの順番待ちの上限 (秒)。
    [int]$QueueTimeoutSeconds = 1800,
    # 監視のサンプリング間隔 (ms)。
    [int]$SampleIntervalMs = 100,
    # 前回の検証で残った GameEngine.exe を終了させてから実行する。
    [switch]$KillStray,
    # 誰が何のために起動したか (ログ用)。
    [string]$Label = '',
    # Engineへそのまま渡す追加引数。
    [string[]]$ExtraArguments = @()
)

$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $RepositoryRoot) {
    # Windows PowerShell 5.1では非ASCIIパス配下でparam既定値の$PSScriptRootが空になるため本文で解決する。
    $RepositoryRoot = (Resolve-Path (Join-Path $scriptDirectory '..\..')).Path
}

if ($Mode -eq 'Background' -and -not $AllowVisible) {
    [Console]::Error.WriteLine("[verify] -Mode Background shows a window; pass -AllowVisible only when a visual check was requested.")
    exit 3
}

$exe = Join-Path $RepositoryRoot "GameEngine\x64\$Configuration\GameEngine.exe"
if (-not (Test-Path $exe)) {
    [Console]::Error.WriteLine("GameEngine.exe not found: $exe (build $Configuration x64 first)")
    exit 2
}

$verifyHome = Join-Path $env:LOCALAPPDATA 'GameEngineVerify'
$logDirectory = Join-Path $verifyHome 'logs'
$binDirectory = Join-Path $verifyHome 'bin'
New-Item -ItemType Directory -Force -Path $logDirectory, $binDirectory | Out-Null
$historyPath = Join-Path $verifyHome 'history.jsonl'

# ---- native helper (compiled once per source hash) ----
$nativeSource = Join-Path $scriptDirectory 'EngineCheckNative.cs'
$hash = (Get-FileHash -Algorithm SHA256 -Path $nativeSource).Hash.Substring(0, 16)
$nativeDll = Join-Path $binDirectory "EngineCheckNative-$hash.dll"
if (-not ('GameEngineVerify.Runner' -as [type])) {
    if (-not (Test-Path $nativeDll)) {
        $tempDll = "$nativeDll.$PID.tmp"
        Add-Type -Path $nativeSource -OutputAssembly $tempDll -OutputType Library
        Move-Item -Force $tempDll $nativeDll
    }
    Add-Type -Path $nativeDll
}

# ---- module profile ----
$disabled = New-Object System.Collections.Generic.List[string]
switch ($Profile) {
    'Minimal' { $disabled.AddRange([string[]]@('engine.llm.llama', 'engine.agentos')) }
}
if ($Profile -ne 'Full' -and -not $WithAudio) { $disabled.Add('engine.audio.xaudio2') }
foreach ($id in $DisableModule) { if ($id -and -not $disabled.Contains($id)) { $disabled.Add($id) } }
if ($MemoryLimitMB -le 0) {
    $MemoryLimitMB = switch ($Profile) { 'Minimal' { 2048 } 'Default' { 4096 } 'Full' { 8192 } }
}

function Quote-Argument([string]$value) {
    if ($value -notmatch '[\s"]') { return $value }
    return '"' + ($value -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}

$arguments = @()
if ($Project) { $arguments += @('--project', $Project) }
$arguments += @(if ($Mode -eq 'Hidden') { '--hidden' } else { '--background' })
$arguments += @('--quit-after-seconds', [string]$Seconds)
foreach ($id in $disabled) { $arguments += @('--disable-module', $id) }
$arguments += $ExtraArguments
$argumentLine = ($arguments | ForEach-Object { Quote-Argument $_ }) -join ' '

function Get-StrayEngines {
    # 検証用の起動 (--hidden / --quit-after-*) だけを残留とみなす。キューを持っている間に生きているなら前回の取り残し。
    # 人が開いている Editor (通常起動や Hub の「背面で開く」= --background のみ) には触らない。
    Get-CimInstance Win32_Process -Filter "Name='GameEngine.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -match '--hidden|--quit-after-' -and $_.CommandLine -notmatch '--dump-module-catalog' }
}

$mutex = New-Object System.Threading.Mutex($false, 'Global\GameEngineVerifyQueue')
$queued = [Diagnostics.Stopwatch]::StartNew()
$acquired = $false
$script:scriptExit = 1

function Invoke-QueuedCheck {
    # 戻り値ではなく $script:scriptExit に終了コードを入れる (パイプライン出力の混入を避ける)。
    $waitSeconds = [math]::Round($queued.Elapsed.TotalSeconds, 1)

    $strays = @(Get-StrayEngines)
    if ($strays.Count -gt 0) {
        $list = ($strays | ForEach-Object { "pid=$($_.ProcessId)" }) -join ', '
        if (-not $KillStray) {
            Write-Host "[verify] REFUSED: a GameEngine.exe from a previous check is still running ($list). Re-run with -KillStray."
            $script:scriptExit = 4
            return
        }
        Write-Host "[verify] Killing stray engine(s): $list"
        foreach ($stray in $strays) { Stop-Process -Id $stray.ProcessId -Force -ErrorAction SilentlyContinue }
        Start-Sleep -Milliseconds 500
    }

    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
    $logPath = Join-Path $logDirectory "$stamp-$PID.log"
    Get-ChildItem $logDirectory -Filter *.log | Sort-Object LastWriteTime -Descending | Select-Object -Skip 200 | Remove-Item -ErrorAction SilentlyContinue

    # 実行時シェーダーキャッシュ。チェック後に変わっていればキャッシュミス (再コンパイルで起動が遅い)。
    $shaderCachePath = Join-Path $RepositoryRoot 'Source\Shader\AutoGen\ShaderCompileCache.yaml'
    $shaderCacheBefore = if (Test-Path $shaderCachePath) { (Get-FileHash -Algorithm SHA256 $shaderCachePath).Hash } else { '' }

    Write-Host "[verify] Launching ($Mode, profile $Profile, limit $MemoryLimitMB MB, $Seconds s): $exe $argumentLine"
    $options = New-Object GameEngineVerify.RunOptions
    $options.Exe = $exe
    $options.Arguments = $argumentLine
    $options.WorkingDirectory = $RepositoryRoot
    $options.LogPath = $logPath
    $options.MemoryLimitBytes = [int64]$MemoryLimitMB * 1MB
    $options.TimeoutMs = $TimeoutSeconds * 1000
    $options.SampleIntervalMs = $SampleIntervalMs
    $options.AllowVisible = [bool]$AllowVisible
    $run = [GameEngineVerify.Runner]::Run($options)

    $toMB = { param($bytes) [math]::Round($bytes / 1MB, 1) }
    $peakPrivateMB = & $toMB $run.JobPeakCommit
    $engineExit = [int64]$run.EngineExitCode
    if ($engineExit -gt [int]::MaxValue) { $engineExit -= 4294967296 } # NTSTATUS等をexitへ渡せる符号付きへ
    $engineExitHex = '0x{0:X8}' -f [int64]$run.EngineExitCode
    $shaderCacheAfter = if (Test-Path $shaderCachePath) { (Get-FileHash -Algorithm SHA256 $shaderCachePath).Hash } else { '' }
    $shaderCacheMiss = $shaderCacheBefore -ne $shaderCacheAfter
    $logTail = @()
    $activeModules = ''
    if (Test-Path $logPath) {
        $logLines = @(Get-Content -Path $logPath -ErrorAction SilentlyContinue)
        $logTail = @($logLines | Select-Object -Last 15)
        $activeLine = $logLines | Where-Object { $_ -like 'EngineModule active:*' } | Select-Object -Last 1
        if ($activeLine) { $activeModules = $activeLine.Substring('EngineModule active:'.Length).Trim() }
    }

    $failures = New-Object System.Collections.Generic.List[string]
    $budgetExceeded = $MemoryBudgetMB -gt 0 -and $peakPrivateMB -gt $MemoryBudgetMB
    if ($run.MemoryLimitHit) { $failures.Add("memoryLimit: job limit $MemoryLimitMB MB reached, process tree killed") }
    if ($run.TimedOut) { $failures.Add("timeout: exceeded $TimeoutSeconds s") }
    if ($run.FocusViolation) { $failures.Add('focusViolation: an engine window became the foreground window') }
    if ($run.VisibleWindow -and -not $AllowVisible) { $failures.Add('visibleWindow: an engine window became visible') }
    if ($budgetExceeded) { $failures.Add("memoryBudget: peak private $peakPrivateMB MB > budget $MemoryBudgetMB MB") }
    if (-not $run.TimedOut -and -not $run.MemoryLimitHit -and $run.EngineExitCode -ne 0) { $failures.Add("engineExit: $engineExitHex") }

    if ($run.MemoryLimitHit) { $scriptExit = 122 }
    elseif ($run.TimedOut) { $scriptExit = 124 }
    elseif ($run.FocusViolation -or ($run.VisibleWindow -and -not $AllowVisible)) { $scriptExit = 120 }
    elseif ($budgetExceeded) { $scriptExit = 121 }
    else { $scriptExit = [int]$engineExit }

    $result = [ordered]@{
        time              = (Get-Date).ToString('o')
        label             = $Label
        status            = $(if ($scriptExit -eq 0) { 'pass' } else { 'fail' })
        exitCode          = $scriptExit
        engineExitCode    = $engineExitHex
        failures          = @($failures)
        repository        = $RepositoryRoot
        configuration     = $Configuration
        project           = $Project
        mode              = $Mode
        profile           = $Profile
        disabledModules   = @($disabled)
        activeModules     = $activeModules
        seconds           = $Seconds
        queueWait         = $waitSeconds
        runSeconds        = $run.RunSeconds
        firstWindowSeconds = $run.FirstWindowSeconds
        shaderCacheMiss   = $shaderCacheMiss
        cpuSeconds        = $run.CpuSeconds
        timedOut          = $run.TimedOut
        memoryLimitMB     = $MemoryLimitMB
        memoryLimitHit    = $run.MemoryLimitHit
        memoryLimitSource = $run.MemoryLimitSource
        memoryLimitAt     = $run.MemoryLimitSeconds
        memoryBudgetMB    = $MemoryBudgetMB
        budgetExceeded    = $budgetExceeded
        peakWorkingSetMB  = & $toMB $run.PeakWorkingSet
        peakPrivateMB     = $peakPrivateMB
        samples           = $run.Samples
        priorityClass     = $run.PriorityClass
        processes         = $run.TotalProcesses
        focusViolation    = $run.FocusViolation
        visibleWindow     = $run.VisibleWindow
        violations        = @($run.Violations)
        pid               = $run.ProcessId
        logPath           = $logPath
    }
    $json = $result | ConvertTo-Json -Compress -Depth 4
    $json | Add-Content -Path $historyPath -Encoding UTF8

    $statusText = if ($scriptExit -eq 0) { 'OK' } else { "FAILED ($($failures -join '; '))" }
    Write-Host ("[verify] {0} exit={1} run={2}s queue={3}s peakWS={4}MB peakPrivate={5}MB cpu={6}s modules=[{7}]" -f `
        $statusText, $scriptExit, $run.RunSeconds, $waitSeconds, $result.peakWorkingSetMB, $peakPrivateMB, $run.CpuSeconds, $activeModules)
    foreach ($violation in $run.Violations) { Write-Host "[verify]   $violation" }
    if ($shaderCacheMiss) {
        Write-Host "[verify] WARNING: shader cache miss: $shaderCachePath was modified by this check (runtime shader recompile; startup is slow). Do not commit it unless the shader sources changed on purpose."
    }
    if ($scriptExit -ne 0 -and $logTail.Count -gt 0) {
        Write-Host "[verify] last log lines ($logPath):"
        $logTail | ForEach-Object { Write-Host "    $_" }
    }
    Write-Host "[verify] result: $json"
    $script:scriptExit = $scriptExit
}

try {
    try {
        if (-not $mutex.WaitOne(0)) {
            Write-Host "[verify] Another engine check is running; waiting in queue..."
            $acquired = $mutex.WaitOne([TimeSpan]::FromSeconds($QueueTimeoutSeconds))
        } else {
            $acquired = $true
        }
    } catch [System.Threading.AbandonedMutexException] {
        # 前の検証プロセスが異常終了した。所有権は取得できている。
        $acquired = $true
    }
    if (-not $acquired) {
        Write-Host "[verify] Queue wait timed out after $QueueTimeoutSeconds s"
        $script:scriptExit = 125
    } else {
        Invoke-QueuedCheck
    }
} finally {
    if ($acquired) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
exit $scriptExit
