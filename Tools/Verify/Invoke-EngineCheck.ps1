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
    122 Jobメモリ上限で強制終了 / 124 タイムアウト / 125 キュー待ちタイムアウト / 126 性能悪化 (-Baseline)
    127 キャプチャ / perf report が書かれなかった / その他 = Engineの終了コード

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "project-paths blank project" -Project C:\tmp\Blank
#>
[CmdletBinding()]
param(
    # 検証するworktreeのルート。既定はこのスクリプトから見たリポジトリルート。
    [string]$RepositoryRoot = '',
    # Debug 専用 (ユーザー要件: 検証を Release にしない)。Debug 以外を渡すと exit 2。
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
    # 開始Sceneの上書き (--scene)。Project相対 (legacyモードならリポジトリ相対) のパス。
    [string]$Scene = '',
    # --capture-frame / --capture-path: n Frame目の描画結果をPNGへ保存する。
    [string]$Capture = '',
    [int]$CaptureFrame = 120,
    [ValidateSet('final', 'editor', 'player')]
    [string]$CaptureView = 'final',
    # --perf-report: warm-up後 PerfFrames Frame の GPU/CPU/メモリをJSONへ。
    [string]$PerfReport = '',
    [int]$PerfFrames = 300,
    [int]$PerfWarmup = 120,
    # 比較対象の過去の perf report。悪化があれば exit 126。
    [string]$Baseline = '',
    [double]$RegressionThresholdPercent = 10,
    # 検証で使う固定の ImGui レイアウト (--imgui-ini)。既定は Tools/Verify/CheckLayout.ini。
    # 'none' なら ImGui の既定レイアウト。非対話起動の Engine は Asset/imgui.ini を読みも書きもしない。
    [string]$ImGuiLayout = '',
    # Scene を生成する時に generate_*.py へ渡す追加引数 (例: --variant SSAO)。出力先 (--out) は -Scene / StartScene。
    [string[]]$GeneratorArguments = @(),
    # Engineへそのまま渡す追加引数。
    [string[]]$ExtraArguments = @(),
    # 既定の GameEngine\x64\Debug\GameEngine.exe の代わりに起動する実行ファイル (Portable Player:
    # Tools/Portable/Build-PortablePlayer.ps1 が作る GameEnginePlayer.exe)。キュー / Job / 窓検出は同じ。
    [string]$Executable = ''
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

if ($Configuration -ne 'Debug') {
    [Console]::Error.WriteLine("[verify] Engine checks are Debug-only: -Configuration '$Configuration' is refused. Build Debug x64 and drop -Configuration. Dialogs are suppressed by the engine's non-interactive mode, not by Release.")
    exit 2
}

$exe = if ($Executable) { [IO.Path]::GetFullPath($Executable) } else { Join-Path $RepositoryRoot "GameEngine\x64\$Configuration\GameEngine.exe" }
if (-not (Test-Path $exe)) {
    [Console]::Error.WriteLine("Executable not found: $exe (build $Configuration x64 first)")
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
foreach ($id in $disabled) { $arguments += @('--disable-module', $id) }
# ---- scene: resolve -Scene / the project's StartScene, generating it when a generator is available ----
$sceneGenerated = $false
$sceneGenerator = ''
$sceneGenerateSeconds = 0
if ($Scene -or $Project) {
    # -Scene は Project Root (legacyモードはリポジトリ) 相対で渡す。
    # 短い名前 ("pointlightscene") や拡張子なしは <AssetDirectory>/Scene/ と .scene / .yaml で補完する。
    # 見つからない / 曖昧なら起動前に exit 2 (Engine は黙って既定Sceneで続行してしまうため)。
    # -Project の Scene (-Scene か manifest の StartScene) が無く、Project Root に generate*.py が1つあれば
    # それで生成してから起動する (例: Templates/RenderTest の Main.scene は git 管理外で生成物)。
    $sceneRoot = if ($Project) { [IO.Path]::GetFullPath($Project) } else { $RepositoryRoot }
    $assetDirectory = 'Asset'
    $startScene = ''
    $manifestPath = Join-Path $sceneRoot 'Project.geproject'
    if ($Project -and (Test-Path $manifestPath)) {
        foreach ($line in Get-Content -Encoding UTF8 $manifestPath) {
            if ($line -match '^\s*AssetDirectory\s*:\s*(.+?)\s*$') { $assetDirectory = $Matches[1].Trim('"', "'") }
            elseif ($line -match '^\s*StartScene\s*:\s*(.+?)\s*$') { $startScene = $Matches[1].Trim('"', "'") }
        }
    }
    $sceneDirectory = Join-Path $sceneRoot (Join-Path $assetDirectory 'Scene')

    $candidates = New-Object System.Collections.Generic.List[string]
    $generateTarget = ''
    if ($Scene) {
        $bases = New-Object System.Collections.Generic.List[string]
        if ([IO.Path]::IsPathRooted($Scene)) { $bases.Add($Scene) }
        else {
            if ($Scene -notmatch '[\\/]') { $bases.Add((Join-Path $sceneDirectory $Scene)) }
            $bases.Add((Join-Path $sceneRoot $Scene))
        }
        foreach ($base in $bases) {
            $candidates.Add($base)
            if (-not [IO.Path]::GetExtension($base)) { $candidates.Add("$base.scene"); $candidates.Add("$base.yaml") }
        }
        $generateTarget = $bases[0] + $(if ([IO.Path]::GetExtension($bases[0])) { '' } else { '.scene' })
    } elseif ($startScene) {
        $generateTarget = Join-Path $sceneRoot $startScene
        $candidates.Add($generateTarget)
    }

    $found = @($candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | ForEach-Object { [IO.Path]::GetFullPath($_) } | Select-Object -Unique)
    if ($found.Count -eq 0 -and $Project -and $generateTarget) {
        $generators = @(Get-ChildItem -Path $sceneRoot -Filter 'generate*.py' -File -ErrorAction SilentlyContinue)
        if ($generators.Count -gt 1) {
            [Console]::Error.WriteLine("[verify] scene missing and several generators in ${sceneRoot}: $(($generators | ForEach-Object Name) -join ', ')")
            exit 2
        }
        if ($generators.Count -eq 1) {
            $generator = $generators[0].FullName
            $python = (Get-Command python -ErrorAction SilentlyContinue).Source
            if (-not $python) { [Console]::Error.WriteLine('[verify] scene generator needs python on PATH'); exit 2 }
            $target = [IO.Path]::GetFullPath($generateTarget)
            # Store 版 Python は AppData 配下の書き込みを仮想化することがあるので、%TEMP% に書かせてから PowerShell 側で移動する。
            $temporary = Join-Path $env:TEMP "ge-scene-$PID-$([guid]::NewGuid().ToString('N').Substring(0, 8))$([IO.Path]::GetExtension($target))"
            Write-Host "[verify] scene missing; generating with $($generators[0].Name) -> $target"
            # 同じ理由で、%LOCALAPPDATA% 配下 (例: 回帰テストの作業コピー) のスクリプトは Store 版 Python から見えないことがある。
            # 生成スクリプトは stdlib のみの単一ファイル (Templates/README.md の契約) なので %TEMP% へ写して実行する。
            $generatorCopy = Join-Path $env:TEMP "ge-gen-$PID-$([guid]::NewGuid().ToString('N').Substring(0, 8))-$($generators[0].Name)"
            Copy-Item -LiteralPath $generator -Destination $generatorCopy
            $clock = [Diagnostics.Stopwatch]::StartNew()
            $previousPreference = $ErrorActionPreference
            $ErrorActionPreference = 'Continue' # python の stderr で PowerShell 5.1 が止まらないように
            $generatorOutput = & $python -I $generatorCopy @GeneratorArguments --out $temporary 2>&1 | ForEach-Object { "$_" }
            $generatorExit = $LASTEXITCODE
            $ErrorActionPreference = $previousPreference
            Remove-Item -LiteralPath $generatorCopy -ErrorAction SilentlyContinue
            $sceneGenerateSeconds = [math]::Round($clock.Elapsed.TotalSeconds, 1)
            $generatorOutput | Select-Object -Last 3 | ForEach-Object { Write-Host "[verify]   $_" }
            if ($generatorExit -ne 0 -or -not (Test-Path -LiteralPath $temporary -PathType Leaf)) {
                [Console]::Error.WriteLine("[verify] scene generator failed (exit $generatorExit): $generator")
                Remove-Item -LiteralPath $temporary -ErrorAction SilentlyContinue
                exit 2
            }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
            Move-Item -Force -LiteralPath $temporary -Destination $target
            $sceneGenerated = $true
            $sceneGenerator = $generator
            $found = @($target)
        }
    }

    if ($found.Count -eq 0 -and ($Scene -or $startScene)) {
        $what = if ($Scene) { "scene not found: '$Scene'" } else { "the project's StartScene '$startScene' does not exist" }
        [Console]::Error.WriteLine("[verify] $what (and no generate*.py in the project root). Tried:")
        $candidates | ForEach-Object { [Console]::Error.WriteLine("    $_") }
        if (Test-Path $sceneDirectory) {
            $available = (Get-ChildItem $sceneDirectory -File | Where-Object { $_.Extension -in '.scene', '.yaml' } | ForEach-Object { $_.BaseName + $_.Extension }) -join ', '
            [Console]::Error.WriteLine("[verify] scenes in ${sceneDirectory}: $available")
        }
        exit 2
    }
    if ($found.Count -gt 1) {
        [Console]::Error.WriteLine("[verify] scene '$Scene' is ambiguous; pass the extension: $($found -join ', ')")
        exit 2
    }
    if ($Scene) {
        $sceneFull = $found[0]
        $rootWithSlash = $sceneRoot.TrimEnd('\') + '\'
        if (-not $sceneFull.StartsWith($rootWithSlash, [StringComparison]::OrdinalIgnoreCase)) {
            [Console]::Error.WriteLine("[verify] scene must be inside $sceneRoot (scene assets resolve from there): $sceneFull")
            exit 2
        }
        $Scene = $sceneFull.Substring($rootWithSlash.Length).Replace('\', '/')
        $arguments += @('--scene', $Scene)
    }
}
if ($Capture) {
    $Capture = [IO.Path]::GetFullPath($Capture)
    $arguments += @('--capture-frame', [string]$CaptureFrame, '--capture-path', $Capture, '--capture-view', $CaptureView)
}
if ($PerfReport) {
    $PerfReport = [IO.Path]::GetFullPath($PerfReport)
    $arguments += @('--perf-report', $PerfReport, '--perf-frames', [string]$PerfFrames, '--perf-warmup', [string]$PerfWarmup)
}
if ($Baseline) {
    if (-not $PerfReport) { [Console]::Error.WriteLine('[verify] -Baseline needs -PerfReport'); exit 3 }
    if (-not (Test-Path $Baseline)) { [Console]::Error.WriteLine("[verify] baseline not found: $Baseline"); exit 3 }
    $Baseline = (Resolve-Path $Baseline).Path
}
if (($Capture -or $PerfReport) -and -not $PSBoundParameters.ContainsKey('Seconds')) {
    # 診断が終わればEngineは自分で終了するので、-Seconds は「それでも終わらない時」の上限でよい。
    # 重いScene (Templates/RenderTest の密シーンは Debug で約5fps) でも要求Frameに届くよう、タイムアウト直前まで待つ。
    $Seconds = [math]::Max($Seconds, $TimeoutSeconds - 5)
}
if ($ImGuiLayout -ne 'none') {
    $layoutPath = if ($ImGuiLayout) { [IO.Path]::GetFullPath($ImGuiLayout) } else { Join-Path $scriptDirectory 'CheckLayout.ini' }
    if (-not (Test-Path -LiteralPath $layoutPath)) { [Console]::Error.WriteLine("[verify] ImGui layout not found: $layoutPath"); exit 2 }
    $arguments += @('--imgui-ini', $layoutPath)
}
$arguments += @('--quit-after-seconds', [string]$Seconds)
$arguments += $ExtraArguments
$argumentLine = ($arguments | ForEach-Object { Quote-Argument $_ }) -join ' '

# ---- tracked-file guard: the check must not modify Asset/ or the project (Asset/Temp, Logs, Library excluded) ----
# Library/ は生成物の Cache (ISSUE-096: Model の Import Cache)。git 管理下では .gitignore で無視されるので、管理外の Project でも同じに扱う。
# git 管理下は `git status` の前後差 (内容ベースで速い)。チェック前から変更済みのファイルは内容ハッシュも比べる。
# git 管理外の Project (例: %TEMP% のコピー) はファイルの (サイズ, 更新時刻) の前後差。
function Get-TreeSnapshot([string]$root, [string[]]$pathspec) {
    # git の stderr (例: "not a git repository") を PowerShell 5.1 が終了エラーにしないよう、この関数内だけ Continue。
    $ErrorActionPreference = 'Continue'
    $snapshot = @{}
    $inGit = $false
    $top = & git -C $root rev-parse --show-toplevel 2>$null
    if ($LASTEXITCODE -eq 0 -and $top) {
        $inGit = $true
        $raw = & git -C $root -c core.quotepath=off status --porcelain=v1 -z --untracked-files=all -- @($pathspec + @(':(exclude)Asset/Temp', ':(exclude)**/Asset/Temp/**', ':(exclude)Logs', ':(exclude)**/Logs/**', ':(exclude)Library', ':(exclude)**/Library/**')) 2>$null
        foreach ($entry in (($raw -join "`0") -split "`0")) {
            if ($entry.Length -lt 4) { continue }
            $relative = $entry.Substring(3)
            $full = Join-Path $root $relative
            $hash = if (Test-Path -LiteralPath $full -PathType Leaf) { (Get-FileHash -Algorithm SHA256 -LiteralPath $full).Hash } else { 'missing' }
            $snapshot[$relative.Replace('\', '/')] = $entry.Substring(0, 2) + ':' + $hash
        }
    }
    if (-not $inGit) {
        foreach ($item in Get-ChildItem -LiteralPath $root -Recurse -File -Force -ErrorAction SilentlyContinue) {
            $relative = $item.FullName.Substring($root.TrimEnd('\').Length + 1).Replace('\', '/')
            if ($relative -match '^(Asset/Temp|Logs|Library)/') { continue }
            $snapshot[$relative] = "$($item.Length):$($item.LastWriteTimeUtc.Ticks)"
        }
    }
    return $snapshot
}
function Compare-TreeSnapshot($before, $after, [string]$prefix) {
    $changed = New-Object System.Collections.Generic.List[string]
    foreach ($key in @($before.Keys) + @($after.Keys) | Select-Object -Unique) {
        if ($before[$key] -ne $after[$key]) { $changed.Add("$prefix$key") }
    }
    return $changed
}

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
    # Engine が imgui.ini を書き換えたら検出する (次の検証のレイアウト = View サイズが変わってしまうため)。
    $iniPaths = @((Join-Path $RepositoryRoot 'Asset\imgui.ini'))
    if ($Project) { $iniPaths += (Join-Path ([IO.Path]::GetFullPath($Project)) 'Asset\imgui.ini') }
    $iniPaths = @($iniPaths | Select-Object -Unique)
    $iniBefore = @{}
    foreach ($ini in $iniPaths) { $iniBefore[$ini] = if (Test-Path -LiteralPath $ini) { (Get-FileHash -Algorithm SHA256 -LiteralPath $ini).Hash } else { '' } }
    $treeRoots = @(@{ Root = $RepositoryRoot; Pathspec = @('Asset'); Prefix = '' })
    if ($Project) {
        $projectFull = [IO.Path]::GetFullPath($Project).TrimEnd('\')
        if ($projectFull -ne $RepositoryRoot.TrimEnd('\')) { $treeRoots += @{ Root = $projectFull; Pathspec = @('.'); Prefix = "$projectFull\" } }
    }
    $treeBefore = @{}
    foreach ($tree in $treeRoots) { $treeBefore[$tree.Root] = Get-TreeSnapshot $tree.Root $tree.Pathspec }
    # 前回の成果物が残っていると成功と誤判定するので消しておく。
    foreach ($artifact in @($Capture, $PerfReport)) { if ($artifact -and (Test-Path $artifact)) { Remove-Item -Force $artifact } }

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
    $trackedFilesChanged = New-Object System.Collections.Generic.List[string]
    foreach ($tree in $treeRoots) {
        $after = Get-TreeSnapshot $tree.Root $tree.Pathspec
        foreach ($file in (Compare-TreeSnapshot $treeBefore[$tree.Root] $after $tree.Prefix)) { $trackedFilesChanged.Add($file) }
    }
    $imguiIniChanged = @($iniPaths | Where-Object {
        $after = if (Test-Path -LiteralPath $_) { (Get-FileHash -Algorithm SHA256 -LiteralPath $_).Hash } else { '' }
        $after -ne $iniBefore[$_] })
    $logTail = @()
    $logLines = @()
    $activeModules = ''
    if (Test-Path $logPath) {
        $logLines = @(Get-Content -Encoding UTF8 -Path $logPath -ErrorAction SilentlyContinue)
        $logTail = @($logLines | Select-Object -Last 15)
        $activeLine = $logLines | Where-Object { $_ -like 'EngineModule active:*' } | Select-Object -Last 1
        if ($activeLine) { $activeModules = $activeLine.Substring('EngineModule active:'.Length).Trim() }
    }

    $diagnosticLines = @($logLines | Where-Object { $_ -like '`[diagnostics`]*' } | ForEach-Object { [string]$_ })
    $failures = New-Object System.Collections.Generic.List[string]

    # ---- capture / perf artifacts ----
    $captureOk = $null
    if ($Capture) {
        $captureOk = (Test-Path $Capture) -and ((Get-Item $Capture).Length -gt 0)
        if (-not $captureOk) { $failures.Add('capture: PNG was not written (see [diagnostics] lines)') }
    }
    $perf = $null
    $perfSummary = $null
    $comparison = $null
    if ($PerfReport) {
        if (Test-Path $PerfReport) {
            $perf = Get-Content -Raw -Encoding UTF8 -Path $PerfReport | ConvertFrom-Json
            $perfSummary = [ordered]@{
                complete       = $perf.complete
                measuredFrames = $perf.measuredFrames
                gpuFrameP50Ms  = $perf.gpuMs.frame.p50
                gpuFrameP95Ms  = $perf.gpuMs.frame.p95
                cpuFrameP50Ms  = $perf.cpuMs.frame.p50
                cpuFrameP95Ms  = $perf.cpuMs.frame.p95
                peakVramMB     = $perf.memoryMB.peakVramLocal
            }
            if (-not $perf.complete) {
                # よくある原因: --quit-after-seconds (-Seconds) が warm-up + 計測より先に切れた。
                $reason = if ($run.RunSeconds -ge $Seconds) { "; -Seconds $Seconds elapsed first (run $($run.RunSeconds)s). Omit -Seconds: the engine quits by itself when the report is written" } else { '' }
                $failures.Add("perf: report incomplete ($($perf.measuredFrames)/$($perf.requestedFrames) frames after $($perf.warmupFrames) warm-up)$reason")
            }
            if ($Baseline) {
                $comparison = & (Join-Path $scriptDirectory 'Compare-PerfReport.ps1') -Baseline $Baseline -Current $PerfReport -ThresholdPercent $RegressionThresholdPercent -PassThru
                foreach ($regression in $comparison.regressions) { $failures.Add("perfRegression: $regression") }
            }
        } else {
            $failures.Add('perf: report was not written (see [diagnostics] lines)')
        }
    }
    $failedDiagnostics = @($diagnosticLines | Where-Object { $_ -match 'FAILED' })
    foreach ($line in $failedDiagnostics) { if ($line -notmatch 'capture FAILED|perf FAILED') { $failures.Add("engine: $line") } }
    $diagnosticsFailed = ($Capture -and -not $captureOk) -or ($PerfReport -and (-not $perf -or -not $perf.complete)) -or $failedDiagnostics.Count -gt 0
    $perfRegressed = $comparison -and $comparison.regressions.Count -gt 0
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
    elseif ($engineExit -ne 0) { $scriptExit = [int]$engineExit }
    elseif ($diagnosticsFailed) { $scriptExit = 127 }
    elseif ($perfRegressed) { $scriptExit = 126 }
    else { $scriptExit = 0 }

    $result = [ordered]@{
        kind              = 'engine'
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
        imguiLayout       = $(if ($ImGuiLayout -eq 'none') { 'none' } else { $layoutPath })
        imguiIniChanged   = @($imguiIniChanged)
        trackedFilesChanged = @($trackedFilesChanged)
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
        scene             = $Scene
        sceneGenerated    = $sceneGenerated
        sceneGenerator    = $sceneGenerator
        generatorArguments = @($GeneratorArguments)
        sceneGenerateSeconds = $sceneGenerateSeconds
        executable        = $exe
        capturePath       = $Capture
        captureView       = $(if ($Capture) { $CaptureView } else { '' })
        captureFrame      = $(if ($Capture) { $CaptureFrame } else { 0 })
        captureOk         = $captureOk
        perfReportPath    = $PerfReport
        perf              = $perfSummary
        baseline          = $Baseline
        perfRegressions   = $(if ($comparison) { @($comparison.regressions) } else { @() })
        diagnostics       = @($diagnosticLines)
    }
    $json = $result | ConvertTo-Json -Compress -Depth 4
    $json | Add-Content -Path $historyPath -Encoding UTF8

    $statusText = if ($scriptExit -eq 0) { 'OK' } else { "FAILED ($($failures -join '; '))" }
    Write-Host ("[verify] {0} exit={1} run={2}s queue={3}s peakWS={4}MB peakPrivate={5}MB cpu={6}s modules=[{7}]" -f `
        $statusText, $scriptExit, $run.RunSeconds, $waitSeconds, $result.peakWorkingSetMB, $peakPrivateMB, $run.CpuSeconds, $activeModules)
    foreach ($violation in $run.Violations) { Write-Host "[verify]   $violation" }
    foreach ($line in $diagnosticLines) { Write-Host "[verify]   $line" }
    if ($comparison) {
        foreach ($warning in $comparison.warnings) { Write-Host "[verify]   baseline WARNING: $warning" }
        $comparison.rows | Where-Object { $_.metric -like '*p50' -or $_.regression } |
            ForEach-Object { Write-Host ("[verify]   {0,-32} {1,10} -> {2,10} {3} {4}{5}" -f $_.metric, $_.baseline, $_.current, $_.unit, $(if ($null -ne $_.deltaPercent) { "($($_.deltaPercent)%)" } else { '' }), $(if ($_.regression) { '  REGRESSION' } else { '' })) }
    }
    if ($trackedFilesChanged.Count -gt 0) {
        Write-Host "[verify] WARNING: this check modified files under Asset/ or the project (Asset/Temp, Logs and Library excluded). Restore them before committing; they can change the next check:"
        $trackedFilesChanged | ForEach-Object { Write-Host "    $_" }
    }
    foreach ($ini in $imguiIniChanged) {
        Write-Host "[verify] WARNING: $ini was modified by this check. The next check's editor layout (and view sizes) would change; restore it (git checkout -- Asset/imgui.ini). An engine built before --imgui-ini support still saves it."
    }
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
