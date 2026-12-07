<#
.SYNOPSIS
  Docs/Reference のスキーマ参照 (ISSUE-100) を Engine で再生成する / 古くなっていないか確認する。

.DESCRIPTION
  Debug x64 の GameEngine.exe を Tools/Verify/Invoke-EngineCheck.ps1 経由 (非表示・検証キュー・メモリ上限) で
  `--export-schema <一時フォルダ>` 付きで起動し、次の 5 ファイルを Docs/Reference と比べる。

    components.schema.json  Component ごとの JSON Schema ($defs/<Component名>, $defs/component)
    scene.schema.json       Scene / Prefab ファイルの JSON Schema (components.schema.json を参照)
    systems.json            既定 Scene の System Task (domain / reads / writes / 順序の辺)
    Components.md           Component リファレンス
    Systems.md              System リファレンス

  - 既定 (更新): 差分があれば Docs/Reference へコピーし、Tools/Schema/schema_sources.py --update で
    CI 用の指紋 (Docs/Reference/schema-sources.sha256) も書き直す。
  - -Check: 何も書き換えず、生成結果と Docs/Reference が違えば (または指紋が古ければ) exit 1。

  Engine の終了コードが 0 以外 (Component 記述の問題: undescribed-field など) なら、その内容を表示して失敗する。
  CI は Engine を動かせないので .github/workflows/schema-reference.yml が指紋だけを確認する。

  終了コード: 0 最新 (または更新した) / 1 古い・記述の問題 / 2 Engine が無い・起動失敗

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Schema/Update-SchemaReference.ps1
.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Schema/Update-SchemaReference.ps1 -Check
#>
[CmdletBinding()]
param(
    [switch]$Check,
    [string]$RepositoryRoot = '',
    [int]$TimeoutSeconds = 300
)

$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $RepositoryRoot) { $RepositoryRoot = (Resolve-Path (Join-Path $scriptDirectory '..\..')).Path }

$referenceDirectory = Join-Path $RepositoryRoot 'Docs\Reference'
$files = @('components.schema.json', 'scene.schema.json', 'systems.json', 'Components.md', 'Systems.md')
$outputDirectory = Join-Path ([IO.Path]::GetTempPath()) ("GameEngineSchema\" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

function Invoke-Python([string[]]$Arguments) {
    $python = Get-Command python -ErrorAction SilentlyContinue
    if (-not $python) { $python = Get-Command py -ErrorAction SilentlyContinue }
    if (-not $python) { throw 'python was not found (needed for Tools/Schema/schema_sources.py)' }
    & $python.Source -I (Join-Path $scriptDirectory 'schema_sources.py') @Arguments | Out-Host
    return $LASTEXITCODE
}

try {
    # Audio は残す (System 一覧を既定の構成と揃えるため)。LLM / AgentOS は Schema に関係しないので外す。
    $engineCheck = Join-Path $RepositoryRoot 'Tools\Verify\Invoke-EngineCheck.ps1'
    & $engineCheck -RepositoryRoot $RepositoryRoot -Label 'schema reference export' -WithAudio `
        -Seconds 120 -TimeoutSeconds $TimeoutSeconds -ExtraArguments @('--export-schema', $outputDirectory)
    $engineExit = $LASTEXITCODE

    $missing = @($files | Where-Object { -not (Test-Path (Join-Path $outputDirectory $_)) })
    if ($missing.Count -gt 0) {
        [Console]::Error.WriteLine("[schema] the engine did not write: $($missing -join ', ') (exit $engineExit)")
        exit 2
    }
    if ($engineExit -ne 0) {
        [Console]::Error.WriteLine("[schema] the engine reported schema problems (exit $engineExit); see 'Schema problems' in $outputDirectory\Components.md")
        exit 1
    }

    $stale = New-Object System.Collections.Generic.List[string]
    foreach ($name in $files) {
        $generated = [IO.File]::ReadAllText((Join-Path $outputDirectory $name)).Replace("`r`n", "`n")
        $committedPath = Join-Path $referenceDirectory $name
        $committed = if (Test-Path $committedPath) { [IO.File]::ReadAllText($committedPath).Replace("`r`n", "`n") } else { $null }
        if ($generated -ne $committed) { $stale.Add($name) }
    }

    if ($Check) {
        $fingerprintExit = Invoke-Python @('--check')
        if ($stale.Count -gt 0) {
            [Console]::Error.WriteLine("[schema] Docs/Reference is stale: $($stale -join ', '). Run Tools/Schema/Update-SchemaReference.ps1 (without -Check) and commit.")
            exit 1
        }
        if ($fingerprintExit -ne 0) { exit 1 }
        Write-Output '[schema] Docs/Reference is up to date'
        exit 0
    }

    New-Item -ItemType Directory -Force -Path $referenceDirectory | Out-Null
    foreach ($name in $stale) {
        $text = [IO.File]::ReadAllText((Join-Path $outputDirectory $name)).Replace("`r`n", "`n")
        [IO.File]::WriteAllText((Join-Path $referenceDirectory $name), $text, (New-Object Text.UTF8Encoding($false)))
        Write-Output "[schema] updated Docs/Reference/$name"
    }
    if ((Invoke-Python @('--update')) -ne 0) { exit 2 }
    if ($stale.Count -eq 0) { Write-Output '[schema] Docs/Reference was already up to date' }
    exit 0
}
finally {
    Remove-Item -Recurse -Force $outputDirectory -ErrorAction SilentlyContinue
}
