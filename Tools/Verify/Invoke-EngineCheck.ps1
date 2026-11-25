<#
.SYNOPSIS
  GameEngineを非対話モードで1回起動して結果を返す、検証用の共通入口。

.DESCRIPTION
  マシン全体で共有する名前付きMutexで直列化するため、複数のworktree / 複数のAgentセッションから
  同時に呼んでもEngineインスタンスは常に1つしか起動しない。後から来た呼び出しは順番待ちになる。

  - 既定で --hidden 起動 (画面に出ない / フォーカスを奪わない)
  - --quit-after-seconds で自動終了させ、TimeoutSeconds を超えたら強制終了する
  - 結果を %LOCALAPPDATA%\GameEngineVerify\history.jsonl へ1行JSONで追記する
  - 終了コード: Engineの終了コード。タイムアウトは 124、キュー待ちタイムアウトは 125

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "project-paths blank project" -Project C:\tmp\Blank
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
    # Engine内で何秒走らせてから正常終了させるか。
    [double]$Seconds = 10,
    # 起動からこの秒数を超えたら強制終了して失敗扱いにする。
    [int]$TimeoutSeconds = 180,
    # キューの順番待ちの上限 (秒)。
    [int]$QueueTimeoutSeconds = 1800,
    # 誰が何のために起動したか (ログ用)。
    [string]$Label = '',
    # Engineへそのまま渡す追加引数。
    [string[]]$ExtraArguments = @()
)

$ErrorActionPreference = 'Stop'

if (-not $RepositoryRoot) {
    # Windows PowerShell 5.1では非ASCIIパス配下でparam既定値の$PSScriptRootが空になるため本文で解決する。
    $scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
    $RepositoryRoot = (Resolve-Path (Join-Path $scriptDirectory '..\..')).Path
}

$exe = Join-Path $RepositoryRoot "GameEngine\x64\$Configuration\GameEngine.exe"
if (-not (Test-Path $exe)) {
    Write-Error "GameEngine.exe not found: $exe (build $Configuration x64 first)"
    exit 2
}

$historyDirectory = Join-Path $env:LOCALAPPDATA 'GameEngineVerify'
New-Item -ItemType Directory -Force -Path $historyDirectory | Out-Null
$historyPath = Join-Path $historyDirectory 'history.jsonl'

$arguments = @()
if ($Project) { $arguments += @('--project', "`"$Project`"") }
$arguments += @(if ($Mode -eq 'Hidden') { '--hidden' } else { '--background' })
$arguments += @('--quit-after-seconds', [string]$Seconds)
$arguments += $ExtraArguments

$mutex = New-Object System.Threading.Mutex($false, 'Global\GameEngineVerifyQueue')
$queued = [Diagnostics.Stopwatch]::StartNew()
$acquired = $false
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
        Write-Error "[verify] Queue wait timed out after $QueueTimeoutSeconds s"
        exit 125
    }

    $waitSeconds = [math]::Round($queued.Elapsed.TotalSeconds, 1)
    Write-Host "[verify] Launching ($Mode, $Seconds s): $exe $($arguments -join ' ')"
    $run = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $RepositoryRoot -PassThru
    $timedOut = -not $process.WaitForExit($TimeoutSeconds * 1000)
    if ($timedOut) {
        try { $process.Kill() } catch {}
        $process.WaitForExit()
        $exitCode = 124
    } else {
        $exitCode = $process.ExitCode
    }

    $result = [ordered]@{
        time          = (Get-Date).ToString('o')
        label         = $Label
        repository    = $RepositoryRoot
        configuration = $Configuration
        project       = $Project
        mode          = $Mode
        seconds       = $Seconds
        queueWait     = $waitSeconds
        runSeconds    = [math]::Round($run.Elapsed.TotalSeconds, 1)
        exitCode      = $exitCode
        timedOut      = $timedOut
    }
    ($result | ConvertTo-Json -Compress) | Add-Content -Path $historyPath -Encoding UTF8

    $status = if ($exitCode -eq 0) { 'OK' } elseif ($timedOut) { 'TIMEOUT' } else { ('FAILED 0x{0:X8}' -f $exitCode) }
    Write-Host "[verify] $status exit=$exitCode run=$($result.runSeconds)s queue=$waitSeconds s"
    exit $exitCode
} finally {
    if ($acquired) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
