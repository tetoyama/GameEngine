<#
.SYNOPSIS
  Invoke-EngineCheck.ps1 のウィンドウ検出器そのものの自己テスト (Engineは起動しない)。

.DESCRIPTION
  子プロセス (powershell.exe) に「画面外 (-32000,-32000)・1x1・WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW」の
  可視ウィンドウを作らせ、同じ Runner で監視する。ユーザーの画面には何も出ず、フォーカスも動かない。
  期待値: visibleWindow = true, focusViolation = false。合格なら exit 0。
#>
$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$nativeSource = Join-Path $scriptDirectory 'EngineCheckNative.cs'
$binDirectory = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\bin'
New-Item -ItemType Directory -Force -Path $binDirectory | Out-Null
$hash = (Get-FileHash -Algorithm SHA256 -Path $nativeSource).Hash.Substring(0, 16)
$nativeDll = Join-Path $binDirectory "EngineCheckNative-$hash.dll"
if (-not (Test-Path $nativeDll)) {
    $tempDll = "$nativeDll.$PID.tmp"
    Add-Type -Path $nativeSource -OutputAssembly $tempDll -OutputType Library
    Move-Item -Force $tempDll $nativeDll
}
Add-Type -Path $nativeDll

$child = @'
Add-Type -Namespace W -Name U -MemberDefinition '[DllImport("user32", CharSet=CharSet.Unicode)] public static extern System.IntPtr CreateWindowExW(int ex, string cls, string title, uint style, int x, int y, int w, int h, System.IntPtr p, System.IntPtr m, System.IntPtr i, System.IntPtr l);'
$h = [W.U]::CreateWindowExW(0x08000080, 'STATIC', 'detector-probe', [uint32]2415919104, -32000, -32000, 1, 1, [IntPtr]::Zero, [IntPtr]::Zero, [IntPtr]::Zero, [IntPtr]::Zero)
Add-Type -Namespace W -Name V -MemberDefinition '[DllImport("user32")] public static extern bool IsWindowVisible(System.IntPtr h);'
"probe hwnd=$h visible=$([W.V]::IsWindowVisible($h))"
Start-Sleep -Seconds 2
'@
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($child))

$options = New-Object GameEngineVerify.RunOptions
$options.Exe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$options.Arguments = "-NoProfile -NonInteractive -EncodedCommand $encoded"
$options.WorkingDirectory = $env:TEMP
$options.MemoryLimitBytes = 512MB
$options.LogPath = Join-Path $env:LOCALAPPDATA 'GameEngineVerify\logs\detector-probe.log'
$options.TimeoutMs = 60000
$run = [GameEngineVerify.Runner]::Run($options)

Write-Host ("[detector] visibleWindow={0} focusViolation={1} exit=0x{2:X} run={3}s" -f $run.VisibleWindow, $run.FocusViolation, $run.EngineExitCode, $run.RunSeconds)
Get-Content $options.LogPath -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "[detector] child: $_" }
$run.Violations | ForEach-Object { Write-Host "[detector]   $_" }
if ($run.VisibleWindow -and -not $run.FocusViolation -and ($run.Violations -match 'detector-probe')) {
    Write-Host '[detector] PASS'
    exit 0
}
Write-Host '[detector] FAIL'
exit 1
