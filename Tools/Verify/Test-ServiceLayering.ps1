<#
.SYNOPSIS
  Fails if any file under Source/GameApplication/Service includes a header from a higher layer
  (Engine, Editor, AgentOS, Game, the app files in Source/GameApplication, or Source/Player).

.DESCRIPTION
  Layering: Service (lowest) -> Engine -> Editor / AgentOS / Game. Service code must not include upward.
  Each #include is resolved the way MSVC does for GameEngine.vcxproj: "quoted" includes first look next to
  the including file, then both forms walk the project's include directories in order. Because Engine and
  Engine/Scene come before Service in that list, a short name such as "Project/ProjectPaths.h" can silently
  resolve into Engine; this script reports the file it actually resolves to.
  An include that resolves nowhere is ignored (system / SDK headers), unless its spelling starts with an
  upper-layer folder (Engine/, Editor/, AgentOS/, Game/, Scene/, Resources/, Player/).

  No build, no engine run, a few seconds. Exit 0 = clean, 1 = violations (listed), 2 = Service folder missing.

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Test-ServiceLayering.ps1
#>
[CmdletBinding()]
param(
    [string]$RepositoryRoot = ''
)

$ErrorActionPreference = 'Stop'
if (-not $RepositoryRoot) { $RepositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
$app = Join-Path $RepositoryRoot 'Source\GameApplication'
$service = Join-Path $app 'Service'
if (-not (Test-Path -LiteralPath $service)) {
    Write-Host "[layering] Service folder not found: $service"
    exit 2
}

# Same order as AdditionalIncludeDirectories in GameEngine.vcxproj.
$includeRoots = @(
    'Source\GameApplication\Backends\llama\ggml\include',
    'Source\GameApplication\Backends\llama\include',
    'Source\GameApplication\Backends\llama',
    'Source\GameApplication\Engine\Scene',
    'Source\GameApplication\Engine',
    'Source\GameApplication\Backends',
    'Source\GameApplication\Service',
    'Source\GameApplication',
    'Source',
    '.',
    'Source\GameApplication\Backends\Effekseer\Effekseer',
    'Source\GameApplication\Backends\Effekseer\EffekseerRendererCommon',
    'Source\GameApplication\Backends\Effekseer\EffekseerRendererDX11'
) | ForEach-Object { [System.IO.Path]::GetFullPath((Join-Path $RepositoryRoot $_)) }

$forbiddenDirs = @('Engine', 'AgentOS', 'Game') | ForEach-Object { [System.IO.Path]::GetFullPath((Join-Path $app $_)) + '\' }
$forbiddenDirs += [System.IO.Path]::GetFullPath((Join-Path $RepositoryRoot 'Source\Player')) + '\'
$appDir = [System.IO.Path]::GetFullPath($app)
$upperSpelling = '^(Engine|Editor|AgentOS|Game|Scene|Resources|Player|GameApplication/(Engine|AgentOS|Game))/'

function Get-Layer([string]$fullPath) {
    foreach ($dir in $forbiddenDirs) {
        if ($fullPath.StartsWith($dir, [System.StringComparison]::OrdinalIgnoreCase)) { return $dir.TrimEnd('\') }
    }
    # Files directly in Source/GameApplication (gameApplication.h/.cpp) are the app layer above Engine.
    if ([string]::Equals([System.IO.Path]::GetDirectoryName($fullPath), $appDir, [System.StringComparison]::OrdinalIgnoreCase)) {
        return $appDir
    }
    return $null
}

$violations = New-Object System.Collections.Generic.List[string]
$checkedIncludes = 0
$files = Get-ChildItem -LiteralPath $service -Recurse -File |
    Where-Object { $_.Extension -in '.h', '.hpp', '.inl', '.cpp', '.c', '.cc', '.hlsli' }

foreach ($file in $files) {
    $lineNumber = 0
    foreach ($line in [System.IO.File]::ReadLines($file.FullName)) {
        $lineNumber++
        $m = [regex]::Match($line, '^\s*#\s*include\s*([<"])([^>"]+)[>"]')
        if (-not $m.Success) { continue }
        $checkedIncludes++
        $quoted = $m.Groups[1].Value -eq '"'
        $spelling = $m.Groups[2].Value.Trim()
        $relative = $spelling -replace '/', '\'

        $candidates = @()
        if ($quoted) { $candidates += $file.DirectoryName }
        $candidates += $includeRoots
        $resolved = $null
        foreach ($root in $candidates) {
            $candidate = [System.IO.Path]::GetFullPath((Join-Path $root $relative))
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { $resolved = $candidate; break }
        }

        $where = '{0}:{1}' -f $file.FullName.Substring($RepositoryRoot.TrimEnd('\').Length + 1), $lineNumber
        if ($resolved) {
            $layer = Get-Layer $resolved
            if ($layer) {
                $violations.Add(('{0}: #include {1}{2}{3} -> {4}' -f $where, $m.Groups[1].Value, $spelling,
                    $(if ($quoted) { '"' } else { '>' }), $resolved.Substring($RepositoryRoot.TrimEnd('\').Length + 1)))
            }
        } elseif ($spelling -match $upperSpelling) {
            $violations.Add(('{0}: #include {1} (unresolved, upper-layer spelling)' -f $where, $spelling))
        }
    }
}

if ($violations.Count -gt 0) {
    Write-Host "[layering] FAIL: $($violations.Count) upward include(s) from Service ($($files.Count) files, $checkedIncludes includes checked)"
    $violations | ForEach-Object { Write-Host "  $_" }
    Write-Host '[layering] Service must not include Engine / Editor / AgentOS / Game. Pass a callback or interface from the upper layer, or move the type down into Service.'
    exit 1
}
Write-Host "[layering] OK: no upward includes from Service ($($files.Count) files, $checkedIncludes includes checked)"
exit 0
