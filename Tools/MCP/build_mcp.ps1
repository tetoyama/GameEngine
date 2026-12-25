# MCP サーバー (gameengine_mcp.cpp) をビルドする。出力: Tools/MCP/Bin/gameengine_mcp.exe
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if(-not $OutputDirectory){ $OutputDirectory = Join-Path $PSScriptRoot 'Bin' }
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){ throw 'Visual Studio C++ tools not found' }
$vendor = Join-Path $repo 'Source\GameApplication\Backends\llama\vendor'
$exe = Join-Path $OutputDirectory 'gameengine_mcp.exe'
$object = Join-Path $OutputDirectory 'gameengine_mcp.obj'
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cl /nologo /std:c++20 /O2 /MT /EHsc /utf-8 /W4 /I `"$vendor`" /Fo`"$object`" /Fe`"$exe`" `"$PSScriptRoot\gameengine_mcp.cpp`" ws2_32.lib"
if($LASTEXITCODE -ne 0){ throw 'gameengine_mcp did not compile' }
Remove-Item $object
Write-Output "built $exe"
