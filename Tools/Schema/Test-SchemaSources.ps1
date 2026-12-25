<#
.SYNOPSIS
  Docs/Reference を決めるソース行の指紋 (ISSUE-100) を確かめる / 書き直す。

.DESCRIPTION
  Docs/Reference の 5 ファイルは Engine が作る (Update-SchemaReference.ps1)。CI は Engine を動かせないので、
  出力を決める行 (REFLECT_FIELD、encode の Key、DescribeComponentSchema、Component 一覧、System の Access 宣言、
  Exporter 自身) のハッシュを Docs/Reference/schema-sources.sha256 と比べる。
  コンストラクタの既定値の変更のように行に現れない違いは Update-SchemaReference.ps1 -Check が見つける。
  Windows PowerShell 5.1 と PowerShell 7 (CI の Linux) の両方で同じ値になる。

  既定は確認 (古ければ exit 1)。-Update で書き直す (Update-SchemaReference.ps1 が呼ぶ)。
#>
[CmdletBinding()]
param([switch]$Update)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path.TrimEnd('\', '/')
$fingerprint = Join-Path $root 'Docs/Reference/schema-sources.sha256'
$sourceRoots = @(
    'Source/GameApplication/Engine/Scene/Component', 'Source/GameApplication/Engine/Scene/Script',
    'Source/GameApplication/Engine/Scene/System', 'Source/GameApplication/Engine/Scene/Query', 'Source/GameApplication/Game')
# 出力の形と Component 一覧を決めるファイルは全行を使う。
$wholeFiles = @(
    'Source/GameApplication/Engine/Scene/Schema/ComponentSchema.h',
    'Source/GameApplication/Engine/Scene/Schema/ComponentSchemaCatalog.cpp',
    'Source/GameApplication/Engine/Scene/Schema/SchemaExport.cpp',
    'Source/GameApplication/Engine/Scene/Schema/SchemaValidation.cpp',
    'Source/GameApplication/Engine/Scene/Component/componentList.h',
    'Source/GameApplication/AgentOS/EngineTools/SystemIntrospection.cpp')
$relevant = [regex]('REFLECT|ENCODE_FIELDS|DescribeComponentSchema|\bsc::|\bschema::|node\s*\[|item\s*\[|' +
    'ReadComponent|WriteComponent|Read<|Write<|SystemPhase::|SystemTaskDomain::|ThreadAffinity::|' +
    'StructuralAccess::|WorldAccessMode::|AddTask|RegisterTask|\.name\s*=|COMPONENT_LIST|X\(')

$paths = New-Object 'System.Collections.Generic.SortedSet[string]' ([StringComparer]::Ordinal)
foreach ($path in $wholeFiles) { if (Test-Path -LiteralPath (Join-Path $root $path)) { [void]$paths.Add($path) } }
foreach ($sourceRoot in $sourceRoots) {
    $directory = Join-Path $root $sourceRoot
    if (-not (Test-Path -LiteralPath $directory)) { continue }
    foreach ($file in [IO.Directory]::EnumerateFiles($directory, '*', [IO.SearchOption]::AllDirectories)) {
        if ([IO.Path]::GetExtension($file).ToLowerInvariant() -notin '.h', '.hpp', '.cpp', '.inl') { continue }
        [void]$paths.Add($file.Substring($root.Length + 1).Replace('\', '/'))
    }
}

$text = New-Object Text.StringBuilder
$files = 0; $lines = 0
foreach ($path in $paths) {
    $whole = $wholeFiles -ccontains $path
    $selected = New-Object System.Collections.Generic.List[string]
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $root $path))) {
        if (-not $whole -and -not $relevant.IsMatch($line)) { continue }
        $trimmed = $line.Trim()
        if ($trimmed) { $selected.Add($trimmed) }
    }
    if ($selected.Count -eq 0) { continue }
    $files++; $lines += $selected.Count
    [void]$text.Append($path).Append("`n")
    foreach ($line in $selected) { [void]$text.Append($line).Append("`n") }
}
$sha = [Security.Cryptography.SHA256]::Create()
$value = -join ($sha.ComputeHash((New-Object Text.UTF8Encoding($false)).GetBytes($text.ToString())) | ForEach-Object { $_.ToString('x2') })

if ($Update) {
    [IO.File]::WriteAllText($fingerprint, "$value  schema sources ($files files, $lines lines)`n", (New-Object Text.UTF8Encoding($false)))
    Write-Output "[schema] fingerprint updated: $value ($files files, $lines lines)"
    exit 0
}
$stored = if (Test-Path -LiteralPath $fingerprint) { ([IO.File]::ReadAllText($fingerprint) -split '\s+')[0] } else { '(missing)' }
if ($stored -ne $value) {
    [Console]::Error.WriteLine("[schema] Docs/Reference is stale: component / system schema sources changed since the reference was generated.")
    [Console]::Error.WriteLine("         Build Debug x64 and run: powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Schema/Update-SchemaReference.ps1")
    [Console]::Error.WriteLine("         (stored $stored, current $value)")
    exit 1
}
Write-Output "[schema] reference is up to date ($files files, $lines lines)"
exit 0
