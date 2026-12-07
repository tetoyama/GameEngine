<#
.SYNOPSIS
  Templates/*/Template.yaml の Verification ケースを実行し、期待画像と性能ベースラインに対する回帰を判定する
  (Unity Graphics Test Framework 風)。

.DESCRIPTION
  ケースごとに:
    1. Template フォルダを作業ディレクトリへコピー (リポジトリの Template は汚さない)。
    2. Invoke-EngineCheck.ps1 で実行 (Debug 専用・非表示・直列キュー・低メモリ)。
       Scene / CaptureView / CaptureFrame / Arguments / PerfFrames はケースから。生成シーンは generate_*.py で自動生成。
    3. %LOCALAPPDATA%\GameEngineVerify\baselines\<Template>\<Case>\ と比較:
         capture.png  … Compare-Capture.ps1 (PixelTolerance、異なる画素が -MaxDifferentPercent を超えたら回帰)
         perf.json    … Compare-PerfReport.ps1 -Judge PassP50 (Pass 別 GPU p50 だけで判定)
       ベースラインが無ければ status=new (失敗にしない)。-Accept で今回の結果をベースラインにする。
  出力: コンソールの表と、%LOCALAPPDATA%\GameEngineVerify\regression\<timestamp>\report.html
        (ベースライン / 今回 / 差分の画像を横並び、Pass 別タイミング表)。summary.json も書く。

  ケースの追加キー: ExpectLog [regex...] (各正規表現がエンジンの [log] 行のどれかに一致すること)、RejectLog [regex...]
  (どれにも一致しないこと)、GeneratorArguments [...] (generate_*.py へ渡す。生成先はケースの Scene)。
  ログ判定の失敗は status=fail (-Accept でもベースラインにしない)。

  終了コード: 0 全ケース pass / new / accepted、1 回帰 / 失敗 / エラーがある、2 使い方の誤り (Template / ケースが見つからない等)

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template ClusteredLightsStress -Case default
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template RenderTest -Accept
#>
[CmdletBinding()]
param(
    # Template 名 (カンマ区切り可)。省略時は Templates/*/Template.yaml のうち Verification を持つもの全部。
    [string[]]$Template = @(),
    # ケース名 (カンマ区切り可)。"Case" か "Template/Case"。
    [string[]]$Case = @(),
    # 今回の結果をベースラインとして保存する (エンジンが正常終了したケースのみ)。
    [switch]$Accept,
    [string]$RepositoryRoot = '',
    [string]$TemplatesRoot = '',
    [string]$BaselineRoot = '',
    [string]$OutputDirectory = '',
    # 異なる画素の割合 (%) がこれを超えたら画像の回帰。
    [double]$MaxDifferentPercent = 0.1,
    # Pass 別 GPU p50 の悪化閾値 (%)。
    [double]$PerfThresholdPercent = 10,
    # 性能回帰が出たら、この回数まで perf だけ再計測し、再現した時だけ回帰とする (共有GPUのノイズ対策)。
    [int]$PerfRetries = 1,
    # ケースに TimeoutSeconds が無い時の、ケースごとのエンジン実行タイムアウト (秒)。
    [int]$TimeoutSeconds = 300,
    # 全ケースのエンジン引数の後ろに足す (例: --render-change-tracking,verify)。
    [string[]]$ExtraArguments = @(),
    # エンジンのログ全行 (stdout / stderr) のどれかに一致したら status=fail にする正規表現 (例: '\[change-tracking\] mismatch')。
    [string[]]$RejectOutput = @(),
    [string]$Label = ''
)

$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $RepositoryRoot) { $RepositoryRoot = (Resolve-Path (Join-Path $scriptDirectory '..\..')).Path }
if (-not $TemplatesRoot) { $TemplatesRoot = Join-Path $RepositoryRoot 'Templates' }
$verifyHome = Join-Path $env:LOCALAPPDATA 'GameEngineVerify'
if (-not $BaselineRoot) { $BaselineRoot = Join-Path $verifyHome 'baselines' }
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $verifyHome "regression\$stamp" }

function Fail-Usage([string]$message) { [Console]::Error.WriteLine("[regression] $message"); exit 2 }

# powershell -File では配列が "a,b" の1文字列で届く。
$Template = @($Template | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$Case = @($Case | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })

# ---------------------------------------------------------------- minimal YAML (Template.yaml subset)
# 対応: map / ブロックリスト ("- ")、リスト要素の map、フローリスト [a, b]、'..' / ".." 文字列、# コメント、未知キーは無視。
function Remove-YamlComment([string]$line) {
    $quote = $null
    for ($i = 0; $i -lt $line.Length; ++$i) {
        $c = $line[$i]
        if ($quote) { if ($c -eq $quote) { $quote = $null }; continue }
        if ($c -eq '"' -or $c -eq "'") { $quote = $c; continue }
        if ($c -eq '#' -and ($i -eq 0 -or [char]::IsWhiteSpace($line[$i - 1]))) { return $line.Substring(0, $i) }
    }
    return $line
}
function ConvertFrom-YamlScalar([string]$text) {
    $t = $text.Trim()
    if ($t.Length -ge 2 -and (($t[0] -eq '"' -and $t[-1] -eq '"') -or ($t[0] -eq "'" -and $t[-1] -eq "'"))) { return $t.Substring(1, $t.Length - 2) }
    if ($t.StartsWith('[') -and $t.EndsWith(']')) {
        $inner = $t.Substring(1, $t.Length - 2)
        $items = New-Object System.Collections.Generic.List[object]
        $current = ''; $quote = $null
        foreach ($c in $inner.ToCharArray()) {
            if ($quote) { $current += $c; if ($c -eq $quote) { $quote = $null }; continue }
            if ($c -eq '"' -or $c -eq "'") { $quote = $c; $current += $c; continue }
            if ($c -eq ',') { if ($current.Trim()) { $items.Add((ConvertFrom-YamlScalar $current)) }; $current = ''; continue }
            $current += $c
        }
        if ($current.Trim()) { $items.Add((ConvertFrom-YamlScalar $current)) }
        return , $items.ToArray()
    }
    return $t
}
function ConvertFrom-TemplateYaml([string]$path) {
    $lines = New-Object System.Collections.Generic.List[object]
    foreach ($raw in [IO.File]::ReadAllLines($path, [Text.Encoding]::UTF8)) {
        $line = (Remove-YamlComment $raw).TrimEnd()
        if (-not $line.Trim()) { continue }
        $lines.Add([pscustomobject]@{ Indent = $line.Length - $line.TrimStart().Length; Text = $line.Trim() })
    }
    $script:yamlIndex = 0
    return Read-YamlBlock $lines 0
}
function Read-YamlBlock($lines, [int]$indent) {
    if ($script:yamlIndex -ge $lines.Count) { return $null }
    if ($lines[$script:yamlIndex].Text.StartsWith('- ') -or $lines[$script:yamlIndex].Text -eq '-') {
        $list = New-Object System.Collections.Generic.List[object]
        while ($script:yamlIndex -lt $lines.Count -and $lines[$script:yamlIndex].Indent -eq $indent -and ($lines[$script:yamlIndex].Text.StartsWith('- ') -or $lines[$script:yamlIndex].Text -eq '-')) {
            $item = $lines[$script:yamlIndex]
            $rest = if ($item.Text -eq '-') { '' } else { $item.Text.Substring(2).Trim() }
            if ($rest -match '^[A-Za-z_][\w\-]*\s*:') {
                # "- Key: value" で始まる map 要素: 残りのキーは "- " の後ろの桁に揃う。
                $childIndent = $indent + 2
                $lines[$script:yamlIndex] = [pscustomobject]@{ Indent = $childIndent; Text = $rest }
                $list.Add((Read-YamlMap $lines $childIndent))
            } elseif ($rest) {
                $list.Add((ConvertFrom-YamlScalar $rest)); $script:yamlIndex++
            } else {
                $script:yamlIndex++
                if ($script:yamlIndex -lt $lines.Count -and $lines[$script:yamlIndex].Indent -gt $indent) { $list.Add((Read-YamlBlock $lines $lines[$script:yamlIndex].Indent)) }
            }
        }
        return , $list.ToArray()
    }
    return Read-YamlMap $lines $indent
}
function Read-YamlMap($lines, [int]$indent) {
    $map = [ordered]@{}
    while ($script:yamlIndex -lt $lines.Count -and $lines[$script:yamlIndex].Indent -eq $indent -and -not $lines[$script:yamlIndex].Text.StartsWith('- ')) {
        $text = $lines[$script:yamlIndex].Text
        $m = [regex]::Match($text, '^([A-Za-z_][\w\-]*)\s*:\s*(.*)$')
        $script:yamlIndex++
        if (-not $m.Success) { continue }
        $key = $m.Groups[1].Value; $value = $m.Groups[2].Value
        if ($value.Trim()) { $map[$key] = ConvertFrom-YamlScalar $value }
        elseif ($script:yamlIndex -lt $lines.Count -and ($lines[$script:yamlIndex].Indent -gt $indent -or
                ($lines[$script:yamlIndex].Indent -eq $indent -and $lines[$script:yamlIndex].Text.StartsWith('- ')))) {
            $map[$key] = Read-YamlBlock $lines $lines[$script:yamlIndex].Indent
        } else { $map[$key] = $null }
    }
    return $map
}
function Get-Value($map, [string]$key, $default) {
    if ($map -and $map.Contains($key) -and $null -ne $map[$key] -and "$($map[$key])" -ne '') { return $map[$key] }
    return $default
}

# ---------------------------------------------------------------- discover cases
if (-not (Test-Path -LiteralPath $TemplatesRoot)) { Fail-Usage "templates folder not found: $TemplatesRoot" }
$templateDirs = @(Get-ChildItem -LiteralPath $TemplatesRoot -Directory | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'Template.yaml') })
if ($Template.Count -gt 0) {
    foreach ($name in $Template) {
        if (-not ($templateDirs | Where-Object { $_.Name -eq $name })) {
            $reason = if (Test-Path -LiteralPath (Join-Path $TemplatesRoot $name)) { 'has no Template.yaml' } else { 'does not exist' }
            Fail-Usage "template '$name' $reason (in $TemplatesRoot)"
        }
    }
    $templateDirs = @($templateDirs | Where-Object { $Template -contains $_.Name })
}

$cases = New-Object System.Collections.Generic.List[object]
foreach ($dir in $templateDirs) {
    try { $yaml = ConvertFrom-TemplateYaml (Join-Path $dir.FullName 'Template.yaml') }
    catch { Fail-Usage "cannot parse $($dir.Name)/Template.yaml: $($_.Exception.Message)" }
    $verification = @(Get-Value $yaml 'Verification' @())
    if ($verification.Count -eq 0) {
        if ($Template -contains $dir.Name) { Fail-Usage "template '$($dir.Name)' has no Verification cases" }
        continue
    }
    $names = @{}
    foreach ($entry in $verification) {
        if ($entry -isnot [System.Collections.IDictionary]) { Fail-Usage "$($dir.Name)/Template.yaml: each Verification item must be a map" }
        $caseName = [string](Get-Value $entry 'Name' '')
        if (-not $caseName) { Fail-Usage "$($dir.Name)/Template.yaml: a Verification case has no Name" }
        if ($names.ContainsKey($caseName)) { Fail-Usage "$($dir.Name)/Template.yaml: duplicate case name '$caseName'" }
        $names[$caseName] = $true
        $view = [string](Get-Value $entry 'CaptureView' 'player')
        if ($view -notin 'player', 'editor', 'final') { Fail-Usage "$($dir.Name)/${caseName}: CaptureView must be player|editor|final (got '$view')" }
        function Get-ListValue([string]$key) {
            $value = Get-Value $entry $key @()
            if ($value -is [string]) { return @($value -split '\s+' | Where-Object { $_ }) }
            return @($value | ForEach-Object { [string]$_ })
        }
        $arguments = Get-ListValue 'Arguments'
        $generatorArguments = Get-ListValue 'GeneratorArguments'
        if ($generatorArguments.Count -gt 0 -and -not (Get-Value $entry 'Scene' '')) {
            Fail-Usage "$($dir.Name)/${caseName}: GeneratorArguments needs Scene (each variant is generated into its own scene file)"
        }
        # ExpectLog / RejectLog は1要素でも文字列として読まれるので、そのまま正規表現として扱う (空白で分割しない)。
        $expectLog = @(Get-Value $entry 'ExpectLog' @() | ForEach-Object { [string]$_ } | Where-Object { $_ })
        $rejectLog = @(Get-Value $entry 'RejectLog' @() | ForEach-Object { [string]$_ } | Where-Object { $_ })
        foreach ($pattern in $expectLog + $rejectLog) {
            try { [void][regex]::new($pattern) } catch { Fail-Usage "$($dir.Name)/${caseName}: invalid log regex '$pattern': $($_.Exception.InnerException.Message)" }
        }
        $cases.Add([pscustomobject]@{
            GeneratorArguments = $generatorArguments
            # ケースごとのタイムアウト (秒)。省略時は -TimeoutSeconds (既定 300)。長い --play ケース用。
            TimeoutSeconds = [int](Get-Value $entry 'TimeoutSeconds' $TimeoutSeconds)
            ExpectLog      = $expectLog
            RejectLog      = $rejectLog
            Template       = $dir.Name
            TemplateDir    = $dir.FullName
            DisplayName    = [string](Get-Value $yaml 'DisplayName' $dir.Name)
            Name           = $caseName
            Scene          = [string](Get-Value $entry 'Scene' '')
            CaptureView    = $view
            CaptureFrame   = [int](Get-Value $entry 'CaptureFrame' 120)
            Arguments      = @($arguments | ForEach-Object { [string]$_ })
            PerfFrames     = [int](Get-Value $entry 'PerfFrames' 0)
            PixelTolerance = [int](Get-Value $entry 'PixelTolerance' 2)
        })
    }
}
if ($Case.Count -gt 0) {
    $selected = @($cases | Where-Object { $c = $_; $Case | Where-Object { $_ -eq $c.Name -or $_ -eq "$($c.Template)/$($c.Name)" } })
    foreach ($filter in $Case) {
        if (-not ($cases | Where-Object { $filter -eq $_.Name -or $filter -eq "$($_.Template)/$($_.Name)" })) { Fail-Usage "case not found: '$filter'" }
    }
    $cases = $selected
}
if ($cases.Count -eq 0) { Fail-Usage "no Verification cases found under $TemplatesRoot (add Template.yaml with a Verification list; see Templates/README.md)" }

New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
$commit = (& git -C $RepositoryRoot rev-parse --short HEAD 2>$null)
Write-Host "[regression] $($cases.Count) case(s) from $(@($cases | Select-Object -ExpandProperty Template -Unique).Count) template(s); commit $commit; output $OutputDirectory$(if ($Accept) { '; ACCEPT mode' })"

# ---------------------------------------------------------------- run
function Format-PsArg([string]$value) { "'" + $value.Replace("'", "''") + "'" }
$engineCheck = Join-Path $scriptDirectory 'Invoke-EngineCheck.ps1'
$compareCapture = Join-Path $scriptDirectory 'Compare-Capture.ps1'
$comparePerf = Join-Path $scriptDirectory 'Compare-PerfReport.ps1'
$results = New-Object System.Collections.Generic.List[object]

foreach ($c in $cases) {
    $id = "$($c.Template)/$($c.Name)"
    $caseOut = Join-Path $OutputDirectory "$($c.Template)\$($c.Name)"
    $work = Join-Path $OutputDirectory "work\$($c.Template)-$($c.Name)"
    New-Item -ItemType Directory -Force -Path $caseOut | Out-Null
    if (Test-Path -LiteralPath $work) { Remove-Item -Recurse -Force -LiteralPath $work }
    Copy-Item -Recurse -LiteralPath $c.TemplateDir -Destination $work
    foreach ($volatile in 'Logs', 'Asset\Temp') { $p = Join-Path $work $volatile; if (Test-Path -LiteralPath $p) { Get-ChildItem -LiteralPath $p -Force | Where-Object Name -ne '.gitkeep' | Remove-Item -Recurse -Force } }

    $capture = Join-Path $caseOut 'current.png'
    $perfJson = Join-Path $caseOut 'perf.json'
    function New-CheckCommand([string]$capturePath, [string]$perfPath, [string]$suffix) {
        $parts = @('&', (Format-PsArg $engineCheck), '-Project', (Format-PsArg $work), '-Label', (Format-PsArg "regression $id$suffix$(if ($Label) { " ($Label)" })"),
            '-TimeoutSeconds', $c.TimeoutSeconds)
        if ($capturePath) { $parts += @('-Capture', (Format-PsArg $capturePath), '-CaptureView', $c.CaptureView, '-CaptureFrame', $c.CaptureFrame) }
        if ($c.Scene) { $parts += @('-Scene', (Format-PsArg $c.Scene)) }
        if ($perfPath) { $parts += @('-PerfReport', (Format-PsArg $perfPath), '-PerfFrames', $c.PerfFrames) }
        $engineArguments = @($c.Arguments) + @($ExtraArguments)
        if ($engineArguments.Count -gt 0) { $parts += @('-ExtraArguments', ('@(' + (($engineArguments | ForEach-Object { Format-PsArg $_ }) -join ',') + ')')) }
        if ($c.GeneratorArguments.Count -gt 0) { $parts += @('-GeneratorArguments', ('@(' + (($c.GeneratorArguments | ForEach-Object { Format-PsArg $_ }) -join ',') + ')')) }
        return ($parts -join ' ') + '; exit $LASTEXITCODE'
    }
    function Invoke-Check([string]$command) {
        $ErrorActionPreference = 'Continue' # 子の stderr で PowerShell 5.1 が止まらないように
        $out = @(& powershell -NoProfile -ExecutionPolicy Bypass -Command $command 2>&1 | ForEach-Object { "$_" })
        $exitCode = $LASTEXITCODE
        $parsed = $null
        $line = $out | Where-Object { $_ -match '\[verify\] result: \{' } | Select-Object -Last 1
        if ($line) { try { $parsed = ($line -replace '^.*\[verify\] result: ', '') | ConvertFrom-Json } catch {} }
        return [pscustomobject]@{ Output = $out; Exit = $exitCode; Result = $parsed }
    }
    $command = New-CheckCommand $capture $(if ($c.PerfFrames -gt 0) { $perfJson } else { '' }) ''
    if ($c.GeneratorArguments.Count -gt 0) {
        # ケース固有のバリアント: コピー元に生成済みのシーンがあっても使わず、このケースの引数で生成し直させる。
        $variantScene = Join-Path $work ($c.Scene -replace '/', '\')
        if (Test-Path -LiteralPath $variantScene) { Remove-Item -Force -LiteralPath $variantScene }
    }

    Write-Host "[regression] $id ..."
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $run = Invoke-Check $command
    $output = $run.Output; $checkExit = $run.Exit; $check = $run.Result
    # キュー待ち (他の検証の後ろで待った時間) を実行時間と分けて見せる。再計測分も合算する。
    $queueSeconds = if ($check) { [double]$check.queueWait } else { 0.0 }
    $engineSeconds = if ($check) { [double]$check.runSeconds } else { 0.0 }
    $output | Set-Content -Encoding UTF8 -Path (Join-Path $caseOut 'check.log')

    $notes = New-Object System.Collections.Generic.List[string]
    $engineOk = $check -and $check.captureOk -and ($c.PerfFrames -eq 0 -or ($check.perf -and $check.perf.complete))
    if (-not $engineOk) {
        $why = if ($check) { ($check.failures -join '; ') } else { ($output | Select-Object -Last 3) -join ' | ' }
        $notes.Add("engine check failed (exit $checkExit): $why")
    }
    if ($check -and @($check.trackedFilesChanged).Count -gt 0) { $notes.Add("WARNING tracked files changed: $(@($check.trackedFilesChanged) -join ', ')") }

    # ---- log assertions: ExpectLog (each must match a [log] line) / RejectLog (none may match) ----
    $logStatus = if ($c.ExpectLog.Count + $c.RejectLog.Count -gt 0) { 'skipped' } else { 'off' }
    $logMissing = @(); $logRejected = @()
    if ($logStatus -ne 'off' -and $check -and $check.logPath -and (Test-Path -LiteralPath $check.logPath)) {
        $engineLog = Join-Path $caseOut 'engine.log'
        Copy-Item -Force -LiteralPath $check.logPath -Destination $engineLog
        $logLines = @([IO.File]::ReadAllLines($engineLog, [Text.Encoding]::UTF8) | Where-Object { $_.StartsWith('[log] ') })
        foreach ($pattern in $c.ExpectLog) {
            $regex = [regex]::new($pattern)
            if (-not ($logLines | Where-Object { $regex.IsMatch($_) } | Select-Object -First 1)) { $logMissing += $pattern }
        }
        foreach ($pattern in $c.RejectLog) {
            $regex = [regex]::new($pattern)
            $hit = $logLines | Where-Object { $regex.IsMatch($_) } | Select-Object -First 1
            if ($hit) { $logRejected += "'$pattern' matched: $hit" }
        }
        $logStatus = if ($logMissing.Count + $logRejected.Count -eq 0) { 'pass' } else { 'fail' }
        foreach ($m in $logMissing) { $notes.Add("ExpectLog not found in $($logLines.Count) [log] lines: '$m'") }
        foreach ($m in $logRejected) { $notes.Add("RejectLog $m") }
    } elseif ($logStatus -ne 'off') {
        $notes.Add('log assertions skipped: engine log not available')
    }

    # ---- -RejectOutput: エンジンのログ全行 (stdout / stderr) に対して ----
    if ($RejectOutput.Count -gt 0) {
        if ($check -and $check.logPath -and (Test-Path -LiteralPath $check.logPath)) {
            $allLines = @([IO.File]::ReadAllLines($check.logPath, [Text.Encoding]::UTF8))
            foreach ($pattern in $RejectOutput) {
                $regex = [regex]::new($pattern)
                $hits = @($allLines | Where-Object { $regex.IsMatch($_) })
                if ($hits.Count -gt 0) { $logRejected += "'$pattern' matched $($hits.Count) line(s), first: $($hits[0])" }
            }
            if ($logRejected.Count -gt 0) {
                $logStatus = 'fail'
                $notes.Add("RejectOutput $($logRejected[-1])")
            } elseif ($logStatus -eq 'off') { $logStatus = 'pass' }
        } else {
            $notes.Add('RejectOutput skipped: engine log not available')
        }
    }

    $baseDir = Join-Path $BaselineRoot "$($c.Template)\$($c.Name)"
    $baseCapture = Join-Path $baseDir 'capture.png'
    $basePerf = Join-Path $baseDir 'perf.json'
    $imageStatus = 'skipped'; $imageSummary = ''; $diffPath = ''
    $perfStatus = if ($c.PerfFrames -gt 0) { 'skipped' } else { 'off' }; $perfRows = @(); $perfRegressions = @()

    if ($engineOk) {
        if (Test-Path -LiteralPath $baseCapture) {
            $diffPath = Join-Path $caseOut 'diff.png'
            $ErrorActionPreference = 'Continue'
            $cmp = @(& powershell -NoProfile -ExecutionPolicy Bypass -File $compareCapture -Reference $baseCapture -Current $capture -DiffImage $diffPath -Tolerance $c.PixelTolerance -MaxDifferentPercent $MaxDifferentPercent 2>&1 | ForEach-Object { "$_" })
            $compareExit = $LASTEXITCODE
            $ErrorActionPreference = 'Stop'
            $imageStatus = if ($compareExit -eq 0) { 'pass' } else { 'regression' }
            $imageSummary = (($cmp | Where-Object { $_ -match '^\[capture\] \d+x\d+|size differs' } | Select-Object -First 1) -replace '^\[capture\] ', '')
            if (-not (Test-Path -LiteralPath $diffPath)) { $diffPath = '' }
        } else { $imageStatus = 'new' }

        if ($c.PerfFrames -gt 0) {
            if (Test-Path -LiteralPath $basePerf) {
                $cmpPerf = & $comparePerf -Baseline $basePerf -Current $perfJson -Judge PassP50 -ThresholdPercent $PerfThresholdPercent -PassThru
                $perfRows = @($cmpPerf.rows | Where-Object { $_.metric -like 'gpu * p50' })
                $perfRegressions = @($cmpPerf.regressions)
                $perfStatus = if ($perfRegressions.Count -gt 0) { 'regression' } else { 'pass' }
                foreach ($w in $cmpPerf.warnings) { $notes.Add("perf: $w") }
                # 共有GPU (他プロセス) の一時的な負荷で p50 が跳ねることがある。再計測で再現した時だけ回帰とする。
                $attempt = 1
                while ($perfStatus -eq 'regression' -and $attempt -le $PerfRetries) {
                    $attempt++
                    $first = $perfRegressions -join '; '
                    $retryJson = Join-Path $caseOut "perf.retry$attempt.json"
                    Write-Host "[regression]   perf regression on attempt $($attempt - 1); re-measuring ($first)"
                    $retry = Invoke-Check (New-CheckCommand '' $retryJson " perf-retry$attempt")
                    $retry.Output | Set-Content -Encoding UTF8 -Path (Join-Path $caseOut "check.retry$attempt.log")
                    if ($retry.Result) { $queueSeconds += [double]$retry.Result.queueWait; $engineSeconds += [double]$retry.Result.runSeconds }
                    if (-not ($retry.Result -and $retry.Result.perf -and $retry.Result.perf.complete)) {
                        $notes.Add("perf retry $attempt failed to produce a complete report; keeping the first result")
                        break
                    }
                    $cmpPerf = & $comparePerf -Baseline $basePerf -Current $retryJson -Judge PassP50 -ThresholdPercent $PerfThresholdPercent -PassThru
                    $perfRows = @($cmpPerf.rows | Where-Object { $_.metric -like 'gpu * p50' })
                    $perfRegressions = @($cmpPerf.regressions)
                    $perfJson = $retryJson
                    if ($perfRegressions.Count -eq 0) {
                        $perfStatus = 'pass'
                        $notes.Add("perf regression did not reproduce on re-measure $attempt (attempt 1: $first); treated as noise")
                    } else {
                        $notes.Add("perf regression reproduced on re-measure $attempt")
                    }
                }
            } else {
                $perfStatus = 'new'
                $current = Get-Content -Raw -Encoding UTF8 $perfJson | ConvertFrom-Json
                $perfRows = @($current.gpuMs.PSObject.Properties | ForEach-Object { [pscustomobject]@{ metric = "gpu $($_.Name) p50"; baseline = $null; current = [math]::Round([double]$_.Value.p50, 3); deltaPercent = $null; regression = $false } })
            }
        }
    }

    $status = if (-not $engineOk) { 'error' }
        elseif ($logStatus -eq 'fail') { 'fail' }
        elseif ($imageStatus -eq 'regression' -or $perfStatus -eq 'regression') { 'regression' }
        elseif ($imageStatus -eq 'new' -or $perfStatus -eq 'new') { 'new' }
        else { 'pass' }

    # ログ判定 (ExpectLog / RejectLog) の失敗はロジックの失敗なので、-Accept でもベースラインにしない。
    if ($Accept -and $engineOk -and $logStatus -eq 'fail') { $notes.Add('not accepted: log assertions failed') }
    if ($Accept -and $engineOk -and $logStatus -ne 'fail') {
        New-Item -ItemType Directory -Force -Path $baseDir | Out-Null
        Copy-Item -Force -LiteralPath $capture -Destination $baseCapture
        if ($c.PerfFrames -gt 0) { Copy-Item -Force -LiteralPath $perfJson -Destination $basePerf }
        [ordered]@{ acceptedAt = (Get-Date).ToString('o'); commit = $commit; repository = $RepositoryRoot; case = $id; arguments = $c.Arguments; generatorArguments = $c.GeneratorArguments; captureView = $c.CaptureView; captureFrame = $c.CaptureFrame } |
            ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 -Path (Join-Path $baseDir 'baseline.json')
        $notes.Add("accepted as baseline (was: $status)")
        $status = 'accepted'
    }

    # report images live next to report.html so the report is self-contained
    $baselineCopy = ''
    if (Test-Path -LiteralPath $baseCapture) { $baselineCopy = Join-Path $caseOut 'baseline.png'; Copy-Item -Force -LiteralPath $baseCapture -Destination $baselineCopy }
    $results.Add([pscustomobject]@{
        id = $id; template = $c.Template; case = $c.Name; displayName = $c.DisplayName; status = $status
        image = $imageStatus; imageSummary = $imageSummary; perf = $perfStatus; perfRegressions = $perfRegressions; perfRows = $perfRows
        log = $logStatus; logMissing = $logMissing; logRejected = $logRejected; generatorArguments = $c.GeneratorArguments
        notes = @($notes); seconds = [math]::Round($clock.Elapsed.TotalSeconds, 1); checkExit = $checkExit
        capture = $(if (Test-Path -LiteralPath $capture) { $capture } else { '' }); baseline = $baselineCopy; diff = $diffPath
        arguments = $c.Arguments; captureView = $c.CaptureView; captureFrame = $c.CaptureFrame; perfFrames = $c.PerfFrames
        peakPrivateMB = $(if ($check) { $check.peakPrivateMB } else { $null }); runSeconds = $(if ($check) { $check.runSeconds } else { $null })
        queueSeconds = [math]::Round($queueSeconds, 1); engineSeconds = [math]::Round($engineSeconds, 1)
    })
    Write-Host ("[regression]   {0,-10} image={1,-10} perf={2,-10} log={3,-7} total={4}s (queue {5}s, engine {6}s) {7}" -f $status.ToUpper(), $imageStatus, $perfStatus, $logStatus,
        [math]::Round($clock.Elapsed.TotalSeconds, 1), [math]::Round($queueSeconds, 1), [math]::Round($engineSeconds, 1), $imageSummary)
    foreach ($n in $notes) { Write-Host "[regression]     $n" }
    foreach ($r in $perfRegressions) { Write-Host "[regression]     perf regression: $r" }
}

# ---------------------------------------------------------------- report
Add-Type -AssemblyName System.Web
# 'H' は Get-History の組み込みエイリアスで関数より優先されるので、Verb-Noun の名前にする。
function ConvertTo-HtmlText([string]$s) { [System.Web.HttpUtility]::HtmlEncode($s) }
function Rel([string]$path) { if (-not $path) { return '' }; $path.Substring($OutputDirectory.TrimEnd('\').Length + 1).Replace('\', '/') }
$counts = $results | Group-Object status | ForEach-Object { "$($_.Count) $($_.Name)" }
$html = New-Object System.Text.StringBuilder
[void]$html.Append(@"
<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Render regression $stamp</title>
<style>
:root{--bg:#f6f7f9;--fg:#1c1f24;--muted:#5d6570;--card:#fff;--line:#dde1e6;--pass:#1f7a3a;--new:#2f5fb3;--reg:#b42318;--err:#8a2be2;--acc:#7a5b00}
@media (prefers-color-scheme:dark){:root{--bg:#15171a;--fg:#e8eaed;--muted:#a0a7b1;--card:#1e2125;--line:#2e333a;--pass:#4cc276;--new:#7aa7ff;--reg:#ff7b72;--err:#c79bff;--acc:#e3b341}}
body{margin:0;padding:24px 16px;background:var(--bg);color:var(--fg);font:14px/1.45 system-ui,"Segoe UI",sans-serif}
h1{font-size:20px;margin:0 0 4px} .muted{color:var(--muted)} table{border-collapse:collapse;width:100%}
th,td{text-align:left;padding:6px 8px;border-bottom:1px solid var(--line);vertical-align:top} th{font-weight:600}
.badge{display:inline-block;padding:1px 8px;border-radius:10px;font-weight:600;font-size:12px;color:#fff}
.pass{background:var(--pass)} .new{background:var(--new)} .regression,.fail{background:var(--reg)} .error{background:var(--err)} .accepted{background:var(--acc)}
.card{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:16px;margin:16px 0}
.imgs{display:grid;grid-template-columns:repeat(auto-fit,minmax(260px,1fr));gap:12px;margin-top:12px}
.imgs figure{margin:0} .imgs img{width:100%;border:1px solid var(--line);border-radius:4px;background:#000;image-rendering:pixelated}
figcaption{font-size:12px;color:var(--muted);margin-top:4px} .num{text-align:right;font-variant-numeric:tabular-nums}
.bad{color:var(--reg);font-weight:600} code{font-size:12px}
</style></head><body>
<h1>Render regression</h1>
<div class="muted">$(ConvertTo-HtmlText $stamp) · commit $(ConvertTo-HtmlText $commit) · $(ConvertTo-HtmlText ($counts -join ', '))$(if ($Accept) { ' · ACCEPT mode' })$(if ($Label) { ' · ' + (ConvertTo-HtmlText $Label) })</div>
<div class="card"><table><tr><th>Case</th><th>Status</th><th>Image</th><th>Perf (pass p50)</th><th>Log</th><th class="num">Queue</th><th class="num">Engine</th><th class="num">Total</th></tr>
"@)
foreach ($r in $results) {
    [void]$html.Append("<tr><td><a href=""#$(ConvertTo-HtmlText $r.id)"">$(ConvertTo-HtmlText $r.id)</a></td><td><span class=""badge $($r.status)"">$(ConvertTo-HtmlText $r.status)</span></td><td>$(ConvertTo-HtmlText $r.image) <span class=""muted"">$(ConvertTo-HtmlText $r.imageSummary)</span></td><td>$(ConvertTo-HtmlText $r.perf)</td><td>$(ConvertTo-HtmlText $r.log)</td><td class=""num"">$($r.queueSeconds)s</td><td class=""num"">$($r.engineSeconds)s</td><td class=""num"">$($r.seconds)s</td></tr>")
}
[void]$html.Append('</table></div>')
foreach ($r in $results) {
    [void]$html.Append("<div class=""card"" id=""$(ConvertTo-HtmlText $r.id)""><h2 style=""font-size:16px;margin:0"">$(ConvertTo-HtmlText $r.id) <span class=""badge $($r.status)"">$(ConvertTo-HtmlText $r.status)</span></h2>")
    [void]$html.Append("<div class=""muted"">$(ConvertTo-HtmlText $r.displayName) · view <code>$(ConvertTo-HtmlText $r.captureView)</code> · frame $($r.captureFrame) · args <code>$(ConvertTo-HtmlText ($r.arguments -join ' '))</code>$(if (@($r.generatorArguments).Count) { " · generator <code>$(ConvertTo-HtmlText ($r.generatorArguments -join ' '))</code>" })$(if ($r.perfFrames) { " · perf $($r.perfFrames) frames" }) · engine run $($r.runSeconds)s · peak private $($r.peakPrivateMB) MB</div>")
    foreach ($n in $r.notes) { [void]$html.Append("<div class=""bad"">$(ConvertTo-HtmlText $n)</div>") }
    [void]$html.Append('<div class="imgs">')
    foreach ($pair in @(@('Baseline', $r.baseline), @('Current', $r.capture), @('Diff (red = differs)', $r.diff))) {
        if ($pair[1]) { [void]$html.Append("<figure><a href=""$(Rel $pair[1])""><img src=""$(Rel $pair[1])"" alt=""$($pair[0])""></a><figcaption>$($pair[0])</figcaption></figure>") }
        else { [void]$html.Append("<figure><div class=""muted"" style=""padding:40px 0;text-align:center;border:1px dashed var(--line);border-radius:4px"">no $($pair[0].ToLower())</div><figcaption>$($pair[0])</figcaption></figure>") }
    }
    [void]$html.Append('</div>')
    if ($r.imageSummary) { [void]$html.Append("<p class=""muted"">$(ConvertTo-HtmlText $r.imageSummary)</p>") }
    if (@($r.perfRows).Count -gt 0) {
        [void]$html.Append('<table style="margin-top:8px"><tr><th>GPU pass (p50)</th><th class="num">Baseline ms</th><th class="num">Current ms</th><th class="num">Δ %</th></tr>')
        foreach ($row in $r.perfRows) {
            $name = ($row.metric -replace '^gpu ', '' -replace ' p50$', '')
            $cls = if ($row.regression) { ' class="bad"' } else { '' }
            [void]$html.Append("<tr$cls><td>$(ConvertTo-HtmlText $name)</td><td class=""num"">$($row.baseline)</td><td class=""num"">$($row.current)</td><td class=""num"">$($row.deltaPercent)</td></tr>")
        }
        [void]$html.Append('</table>')
    }
    [void]$html.Append("<p class=""muted"">Log: <code>$(ConvertTo-HtmlText (Rel (Join-Path $OutputDirectory "$($r.template)\$($r.case)\check.log")))</code></p></div>")
}
[void]$html.Append('</body></html>')
$reportPath = Join-Path $OutputDirectory 'report.html'
[IO.File]::WriteAllText($reportPath, $html.ToString(), (New-Object Text.UTF8Encoding($false)))
$results | Select-Object id, status, image, imageSummary, perf, perfRegressions, log, logMissing, logRejected, generatorArguments, notes, seconds, queueSeconds, engineSeconds, checkExit, capture, baseline, diff |
    ConvertTo-Json -Depth 5 | Set-Content -Encoding UTF8 -Path (Join-Path $OutputDirectory 'summary.json')
Remove-Item -Recurse -Force -LiteralPath (Join-Path $OutputDirectory 'work') -ErrorAction SilentlyContinue

Write-Host ''
$results | Format-Table @{ n = 'Case'; e = { $_.id } }, @{ n = 'Status'; e = { $_.status } }, @{ n = 'Image'; e = { $_.image } }, @{ n = 'Perf'; e = { $_.perf } }, @{ n = 'Log'; e = { $_.log } }, @{ n = 'Queue'; e = { "$($_.queueSeconds)s" } }, @{ n = 'Engine'; e = { "$($_.engineSeconds)s" } }, @{ n = 'Total'; e = { "$($_.seconds)s" } } -AutoSize | Out-String -Width 200 | Write-Host
Write-Host "[regression] report: $reportPath"
$failed = @($results | Where-Object { $_.status -in 'regression', 'error', 'fail' })
Write-Host "[regression] result: $(@{ total = $results.Count; failed = $failed.Count; report = $reportPath } | ConvertTo-Json -Compress)"
exit $(if ($failed.Count -gt 0) { 1 } else { 0 })
