<#
.SYNOPSIS
  Tests/*.cpp のスモークテストを、ダイアログ無し・非表示・低優先度・メモリ上限付きでビルドして実行する。

.DESCRIPTION
  - ビルド: CI (.github/workflows/core-smoke-tests.yml) と同じ cl フラグ
      /nologo /utf-8 /std:c++20 /EHsc /W4 /MTd + 同じ /I 群 + d3d11.lib dxgi.lib user32.lib
    に加えて /FI Tools/Verify/NoCrtDialogs.h を強制インクルードする
    (CRT assert / error / abort のダイアログと WER を止め、stderr へ流して終了コードで返す)。
    出力 (.exe / .obj / .pdb) は %LOCALAPPDATA%\GameEngineVerify\smoke\<worktree>\ に置き、リポジトリを汚さない。
    MSVC 環境 (vcvars64) は vswhere で探し、環境変数をキャッシュする。
  - 実行: Invoke-EngineCheck.ps1 と同じネイティブ Runner。CreateProcess(SW_HIDE, CREATE_NO_WINDOW)、
    Job Object (メモリ上限 / BelowNormal / kill-on-close / 未処理例外で即終了)、タイムアウトで Job ごと kill。
    WinEvent フック + ポーリングで、テストのプロセスのウィンドウが表示された / 前面に出たら失敗。
  - テスト同士は名前付き Mutex Global\GameEngineSmokeQueue で直列化 (Engine の検証キューとは別。待たされない)。
  - 結果: テストごとに pass/fail、終了コード、出力の末尾。history.jsonl に kind=smoke で1テスト1行追記。

  終了コード: 0 全テスト合格 / 1 1つ以上失敗 (ビルド失敗含む) / 2 MSVC やテストが見つからない / 125 キュー待ちタイムアウト

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test CullingVisibilitySetSmokeTest
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test Culling* -Label "gpu-culling: cpu path"
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Suite ci
#>
[CmdletBinding()]
param(
    # テスト名 (Tests/<Name>.cpp の <Name>)、ワイルドカード (Culling*)、Tests 相対パス (AgentOS/Foo.cpp)、または .cpp の絶対パス。
    [string[]]$Test = @(),
    # ci: core-smoke-tests.yml のテスト一覧。
    [ValidateSet('', 'ci')]
    [string]$Suite = '',
    [string]$RepositoryRoot = '',
    [int]$TimeoutSeconds = 120,
    [int]$MemoryLimitMB = 1024,
    # 追加の cl 引数 (追加の .cpp、/D、/I、.lib など)。全テストに付く。
    [string[]]$ExtraCompileArgs = @(),
    # 既存の .exe をそのまま実行する (ビルドしない)。
    [switch]$NoBuild,
    # ウィンドウ表示を許す (D3D11 の実ウィンドウを出すテストを目視するとき。ユーザーが頼んだ時だけ)。
    [switch]$AllowVisible,
    [int]$QueueTimeoutSeconds = 1800,
    [int]$TailLines = 20,
    [string]$Label = ''
)

$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $RepositoryRoot) { $RepositoryRoot = (Resolve-Path (Join-Path $scriptDirectory '..\..')).Path }
$testsDirectory = Join-Path $RepositoryRoot 'Tests'
$noDialogsHeader = Join-Path $scriptDirectory 'NoCrtDialogs.h'

$verifyHome = Join-Path $env:LOCALAPPDATA 'GameEngineVerify'
$worktreeName = Split-Path -Leaf $RepositoryRoot
$pathHash = ([BitConverter]::ToString([Security.Cryptography.SHA1]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($RepositoryRoot.ToLowerInvariant())))).Replace('-', '').Substring(0, 8)
$buildDirectory = Join-Path $verifyHome "smoke\$worktreeName-$pathHash"
$logDirectory = Join-Path $verifyHome 'logs'
$binDirectory = Join-Path $verifyHome 'bin'
New-Item -ItemType Directory -Force -Path $buildDirectory, $logDirectory, $binDirectory | Out-Null
$historyPath = Join-Path $verifyHome 'history.jsonl'

# ---- tests to run ----
$sources = New-Object System.Collections.Generic.List[string]
if ($Suite -eq 'ci') {
    $workflow = Get-Content -Raw -Encoding UTF8 (Join-Path $RepositoryRoot '.github\workflows\core-smoke-tests.yml')
    $block = [regex]::Match($workflow, '\$tests\s*=\s*@\(([^)]*)\)').Groups[1].Value
    foreach ($m in [regex]::Matches($block, '"([^"]+)"')) { $Test += $m.Groups[1].Value }
}
# Debug ビルド専用 (ユーザー要件)。ダイアログ抑止は NoCrtDialogs.h の強制インクルードで行い、
# Release CRT や NDEBUG で assert を消して「通ったように見せる」ことはしない。
# cl は最後の /M* を採用するので、構成を変える追加引数は拒否する。
$forbidden = @($ExtraCompileArgs | Where-Object { $_ -match '^[/-](MT|MD|MDd|LD|LDd|O[12xstg]|GL)$' -or $_ -match '^[/-]D\s*"?NDEBUG' -or $_ -match '^[/-]U\s*"?_DEBUG' })
if ($forbidden.Count -gt 0) {
    [Console]::Error.WriteLine("[smoke] Debug-only runner: these compile args are not allowed: $($forbidden -join ' ') (tests always build /MTd with asserts on)")
    exit 2
}

# powershell -File では配列が "a,b,c" の1文字列で届くので分割する。
$Test = @($Test | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
foreach ($entry in $Test) {
    if ([IO.Path]::IsPathRooted($entry)) { $matched = @(Get-Item -Path $entry -ErrorAction SilentlyContinue) }
    else {
        $relative = if ($entry -like '*.cpp') { $entry } else { "$entry.cpp" }
        $matched = @(Get-Item -Path (Join-Path $testsDirectory $relative) -ErrorAction SilentlyContinue)
    }
    if ($matched.Count -eq 0) {
        [Console]::Error.WriteLine("[smoke] test not found: '$entry' (looked in $testsDirectory)")
        exit 2
    }
    foreach ($item in $matched) { if (-not $sources.Contains($item.FullName)) { $sources.Add($item.FullName) } }
}
if ($sources.Count -eq 0) {
    [Console]::Error.WriteLine('[smoke] no tests given. Use -Test <Name|Pattern|Path> or -Suite ci.')
    exit 2
}

# ---- MSVC environment (vcvars64), cached per Visual Studio install ----
function Import-MsvcEnvironment {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; install Visual Studio 2022 with C++.' }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { throw 'Visual Studio with C++ tools not found.' }
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    $cacheKey = ([BitConverter]::ToString([Security.Cryptography.SHA1]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes("$vcvars|$((Get-Item $vcvars).LastWriteTimeUtc.Ticks)")))).Replace('-', '').Substring(0, 12)
    $cache = Join-Path $binDirectory "vcvars64-$cacheKey.env"
    if (-not (Test-Path $cache)) {
        $lines = & cmd.exe /d /c "`"$vcvars`" >nul 2>&1 && set"
        if ($LASTEXITCODE -ne 0 -or -not ($lines -match '^INCLUDE=')) { throw "vcvars64.bat failed: $vcvars" }
        $lines | Set-Content -Encoding UTF8 -Path $cache
    }
    foreach ($line in Get-Content -Encoding UTF8 $cache) {
        $index = $line.IndexOf('=')
        if ($index -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $index), $line.Substring($index + 1), 'Process') }
    }
}

# cl のメッセージを英語に固定する (リダイレクト時に日本語がコードページで化けるため)。
$env:VSLANG = '1033'
if (-not $NoBuild) {
    try { Import-MsvcEnvironment } catch { [Console]::Error.WriteLine("[smoke] $($_.Exception.Message)"); exit 2 }
}

# ---- native runner (shared with Invoke-EngineCheck.ps1) ----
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

$includeArgs = @('Source', 'Source/GameApplication', 'Source/GameApplication/Backends', 'Source/GameApplication/Engine',
    'Source/GameApplication/Engine/Scene', 'Source/GameApplication/Service') | ForEach-Object { '/I'; (Join-Path $RepositoryRoot $_) }

function Invoke-Compile([string]$source, [string]$name, [string]$compileLog) {
    $outDir = Join-Path $buildDirectory $name
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    $exe = Join-Path $outDir "$name.exe"
    if (Test-Path $exe) { Remove-Item -Force $exe }
    $clArgs = @('/nologo', '/utf-8', '/std:c++20', '/EHsc', '/W4', '/MTd', '/FI', $noDialogsHeader) + $includeArgs +
        @($source) + $ExtraCompileArgs + @('d3d11.lib', 'dxgi.lib', 'user32.lib', "/Fe:$exe", "/Fo:$outDir\", "/Fd:$outDir\")
    $quoted = ($clArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = 'cl.exe'
    $info.Arguments = $quoted
    $info.WorkingDirectory = $RepositoryRoot
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($info)
    try { $process.PriorityClass = 'BelowNormal' } catch {}
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $process.WaitForExit()
    ($stdout.Result + $stderr.Result) | Set-Content -Encoding UTF8 -Path $compileLog
    return [pscustomobject]@{ ExitCode = $process.ExitCode; Exe = $exe }
}

$mutex = New-Object System.Threading.Mutex($false, 'Global\GameEngineSmokeQueue')
$acquired = $false
$results = New-Object System.Collections.Generic.List[object]
$overallExit = 0
try {
    try {
        if (-not $mutex.WaitOne(0)) {
            Write-Host '[smoke] Another smoke run is active; waiting in queue...'
            $acquired = $mutex.WaitOne([TimeSpan]::FromSeconds($QueueTimeoutSeconds))
        } else { $acquired = $true }
    } catch [System.Threading.AbandonedMutexException] { $acquired = $true }
    if (-not $acquired) {
        Write-Host "[smoke] Queue wait timed out after $QueueTimeoutSeconds s"
        $overallExit = 125
    } else {
        foreach ($source in $sources) {
            $name = [IO.Path]::GetFileNameWithoutExtension($source)
            $stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
            $runLog = Join-Path $logDirectory "smoke-$stamp-$name.log"
            $compileLog = Join-Path $logDirectory "smoke-$stamp-$name.compile.log"
            $failures = New-Object System.Collections.Generic.List[string]
            $compileSeconds = 0.0
            $exe = Join-Path (Join-Path $buildDirectory $name) "$name.exe"
            $run = $null

            if (-not $NoBuild) {
                $clock = [Diagnostics.Stopwatch]::StartNew()
                $compile = Invoke-Compile $source $name $compileLog
                $compileSeconds = [math]::Round($clock.Elapsed.TotalSeconds, 1)
                if ($compile.ExitCode -ne 0 -or -not (Test-Path $exe)) { $failures.Add("compile: cl exit $($compile.ExitCode)") }
            } elseif (-not (Test-Path $exe)) {
                $failures.Add("missing exe (run without -NoBuild first): $exe")
            }

            if ($failures.Count -eq 0) {
                $options = New-Object GameEngineVerify.RunOptions
                $options.Exe = $exe
                $options.Arguments = ''
                $options.WorkingDirectory = $RepositoryRoot
                $options.LogPath = $runLog
                $options.MemoryLimitBytes = [int64]$MemoryLimitMB * 1MB
                $options.TimeoutMs = $TimeoutSeconds * 1000
                $options.AllowVisible = [bool]$AllowVisible
                $run = [GameEngineVerify.Runner]::Run($options)
                if ($run.MemoryLimitHit) { $failures.Add("memoryLimit: $MemoryLimitMB MB reached, killed") }
                if ($run.TimedOut) { $failures.Add("timeout: exceeded $TimeoutSeconds s, killed") }
                if ($run.FocusViolation) { $failures.Add('focusViolation: a test window took the foreground') }
                if ($run.VisibleWindow -and -not $AllowVisible) { $failures.Add('visibleWindow: a test window became visible (dialog?)') }
                if (-not $run.TimedOut -and -not $run.MemoryLimitHit -and $run.EngineExitCode -ne 0) { $failures.Add(('exit: 0x{0:X8} ({1})' -f [int64]$run.EngineExitCode, [int64]$run.EngineExitCode)) }
            }

            $tailSource = if ($run) { $runLog } else { $compileLog }
            $tail = @()
            if (Test-Path $tailSource) {
                $tail = @(Get-Content -Encoding UTF8 $tailSource -ErrorAction SilentlyContinue |
                    Where-Object { $_ -and ($run -or $_ -match 'error|warning C4|fatal') } | Select-Object -Last $TailLines | ForEach-Object { [string]$_ })
            }
            $exitValue = if ($run) { [int64]$run.EngineExitCode } else { $null }
            if ($null -ne $exitValue -and $exitValue -gt [int]::MaxValue) { $exitValue -= 4294967296 }
            $passed = $failures.Count -eq 0
            if (-not $passed) { $overallExit = 1 }

            $result = [ordered]@{
                kind             = 'smoke'
                time             = (Get-Date).ToString('o')
                label            = $Label
                test             = $name
                source           = $source
                status           = $(if ($passed) { 'pass' } else { 'fail' })
                exitCode         = $exitValue
                failures         = @($failures)
                repository       = $RepositoryRoot
                compileSeconds   = $compileSeconds
                runSeconds       = $(if ($run) { $run.RunSeconds } else { 0 })
                timedOut         = $(if ($run) { $run.TimedOut } else { $false })
                memoryLimitMB    = $MemoryLimitMB
                memoryLimitHit   = $(if ($run) { $run.MemoryLimitHit } else { $false })
                peakWorkingSetMB = $(if ($run) { [math]::Round($run.PeakWorkingSet / 1MB, 1) } else { 0 })
                peakPrivateMB    = $(if ($run) { [math]::Round($run.JobPeakCommit / 1MB, 1) } else { 0 })
                priorityClass    = $(if ($run) { $run.PriorityClass } else { '' })
                visibleWindow    = $(if ($run) { $run.VisibleWindow } else { $false })
                focusViolation   = $(if ($run) { $run.FocusViolation } else { $false })
                violations       = $(if ($run) { @($run.Violations) } else { @() })
                tail             = $tail
                logPath          = $(if ($run) { $runLog } else { '' })
                compileLogPath   = $compileLog
            }
            ($result | ConvertTo-Json -Compress -Depth 4) | Add-Content -Path $historyPath -Encoding UTF8
            $results.Add([pscustomobject]$result)

            $line = if ($passed) { 'PASS' } else { 'FAIL' }
            Write-Host ("[smoke] {0} {1}  exit={2} compile={3}s run={4}s peakWS={5}MB{6}" -f $line, $name, $exitValue, $compileSeconds,
                $result.runSeconds, $result.peakWorkingSetMB, $(if ($passed) { '' } else { "  ($($failures -join '; '))" }))
            if (-not $passed) {
                foreach ($violation in $result.violations) { Write-Host "[smoke]     $violation" }
                $tail | ForEach-Object { Write-Host "    | $_" }
                Write-Host "    log: $(if ($run) { $runLog } else { $compileLog })"
            }
        }
    }
} finally {
    if ($acquired) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}

if ($results.Count -gt 0) {
    $passCount = @($results | Where-Object { $_.status -eq 'pass' }).Count
    Write-Host ("[smoke] {0}/{1} passed" -f $passCount, $results.Count)
    $summary = [ordered]@{ kind = 'smoke-summary'; passed = $passCount; total = $results.Count; failed = @($results | Where-Object { $_.status -ne 'pass' } | ForEach-Object { $_.test }) }
    Write-Host "[smoke] result: $($summary | ConvertTo-Json -Compress)"
}
exit $overallExit
