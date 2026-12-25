<#
.SYNOPSIS
  ゲームのメニューとキーの割り当てを、ウィンドウメッセージのキー / マウス入力で通しで確かめる。

.DESCRIPTION
  ゲームモード (--game) のエンジンを画面に出さずに起動し、そのウィンドウだけへ WM_KEYDOWN / WM_MOUSEMOVE などを送る。
  PC のキーボードやマウスは動かさないので、作業中でも使える。結果は自動操作用の接続 (ui.widgets / input.action.read) で読む。

  確かめること:
    1. Esc でポーズが開き、もう一度押すと閉じる
    2. 矢印キーと Enter だけで、ポーズ → 設定 → 操作の割り当てへ進める
    3. 割り当てを変えると一覧の表示が変わり、新しいキーだけが効く
    4. メニューの Enter やキーが、閉じた後のゲームに漏れない
    5. マウスのクリックで「再開」を押せる
    6. ウィンドウが前面でなくなった合図で、押しっぱなしのキーが離れる
    7. Editor の Play View でも、見えている所のボタンが押せて、外を押しても届かない (-EditorTemplate)

  確かめられないこと: 実物のキーボード / マウス / パッドのドライバー、Raw Input の視点操作、前面かどうかの判定。

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Test-GameInput.ps1 -Template Shardfall
#>
[CmdletBinding()]
param(
    [string[]]$Template = @('Shardfall', 'NightApex', 'PrismRun', 'ToppleYard', 'AssemblyArena', 'PixelPlatformer', 'ThirdPerson', 'LanternGarden'),
    [string]$RepositoryRoot = '',
    # Editor の Play View でポーズの「再開」を押してみるゲーム。空なら調べない。
    [string]$EditorTemplate = 'Shardfall',
    # 書き出したゲームのフォルダ (--export-game の出力先)。指定すると -Template の代わりに、その exe を調べる。
    [string]$ExportedGame = '',
    [int]$Port = 47911,
    [int]$TimeoutSeconds = 120
)
$ErrorActionPreference = 'Stop'
if (-not $RepositoryRoot) { $RepositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path }
$Template = @($Template | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$exe = Join-Path $RepositoryRoot 'GameEngine\x64\Debug\GameEngine.exe'
if ($ExportedGame) {
    $ExportedGame = (Resolve-Path -LiteralPath $ExportedGame).Path
    $exe = (Get-ChildItem -LiteralPath $ExportedGame -Filter *.exe | Select-Object -First 1).FullName
    $Template = @([IO.Path]::GetFileNameWithoutExtension($exe))
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class GameInputNative {
    delegate bool Proc(IntPtr window, IntPtr data);
    [DllImport("user32")] static extern bool EnumWindows(Proc proc, IntPtr data);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr window, StringBuilder name, int size);
    [DllImport("user32")] public static extern bool PostMessageW(IntPtr window, uint message, IntPtr w, IntPtr l);
    [DllImport("user32")] static extern uint MapVirtualKeyW(uint code, uint type);
    public static IntPtr Find(uint process) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((window, data) => {
            uint owner; GetWindowThreadProcessId(window, out owner);
            if (owner != process) return true;
            var name = new StringBuilder(64); GetClassNameW(window, name, 64);
            if (name.ToString() != "GameWindowClass") return true;
            found = window; return false;
        }, IntPtr.Zero);
        return found;
    }
    public static void Key(IntPtr window, int key, bool down) {
        long bits = 1 | ((long)MapVirtualKeyW((uint)key, 0) << 16);
        if (key >= 0x21 && key <= 0x28) bits |= 1 << 24;          // 矢印などの拡張キー
        if (!down) bits |= 0xC0000000L;
        PostMessageW(window, down ? 0x100u : 0x101u, (IntPtr)key, (IntPtr)bits);
    }
    public static void Mouse(IntPtr window, uint message, int buttons, int x, int y) {
        PostMessageW(window, message, (IntPtr)buttons, (IntPtr)((y << 16) | (x & 0xFFFF)));
    }
}
'@

$VK = @{ Esc = 0x1B; Enter = 0x0D; Left = 0x25; Up = 0x26; Down = 0x28; J = 0x4A }
$script:failed = 0
$script:id = 0

function Invoke-Rpc([string]$Method, $Params = @{}) {
    $script:id++
    $script:writer.WriteLine((@{ jsonrpc = '2.0'; id = $script:id; method = $Method; params = $Params } | ConvertTo-Json -Compress -Depth 6))
    $reply = $script:reader.ReadLine()
    if ($null -eq $reply) { throw "the engine closed the connection ($Method)" }
    $reply = $reply | ConvertFrom-Json
    if ($reply.PSObject.Properties['error']) { throw "$Method : $($reply.error.message)" }
    return $reply.result
}
function Get-Widgets { return @((Invoke-Rpc 'ui.widgets' @{ visibleOnly = $true }).widgets) }
function Get-Widget([string]$Name) { return Get-Widgets | Where-Object { $_.name -eq $Name } | Select-Object -First 1 }
function Get-Held([string]$Action) { return [bool](Invoke-Rpc 'input.action.read' @{ action = $Action }).state.held }

function Wait-Until([scriptblock]$Condition, [double]$Seconds = 5) {
    $end = (Get-Date).AddSeconds($Seconds)
    do {
        if (& $Condition) { return $true }
        Start-Sleep -Milliseconds 30
    } while ((Get-Date) -lt $end)
    return $false
}
function Test-That([string]$What, [bool]$Ok) {
    Write-Host ("    {0}  {1}" -f $(if ($Ok) { 'ok  ' } else { 'FAIL' }), $What)
    if (-not $Ok) { $script:failed++ }
}
function Send-Key([string]$Name) {
    [GameInputNative]::Key($script:window, $VK[$Name], $true)
    Start-Sleep -Milliseconds 80
    [GameInputNative]::Key($script:window, $VK[$Name], $false)
    Start-Sleep -Milliseconds 120
}
function Get-Selected { $w = Get-Widgets | Where-Object { $_.selected } | Select-Object -First 1; if ($w) { return $w.name }; return '' }
# 矢印キーだけで、目的の項目まで選択を動かす。右の列にいるときは左へ移る。
function Move-To([string]$Target, [string]$Direction = 'Down', [int]$Limit = 45) {
    for ($i = 0; $i -lt $Limit; $i++) {
        $widgets = Get-Widgets
        $now = $widgets | Where-Object { $_.selected } | Select-Object -First 1
        $goal = $widgets | Where-Object { $_.name -eq $Target } | Select-Object -First 1
        if ($now -and $now.name -eq $Target) { return $true }
        $left = $now -and $goal -and $now.name -like 'Control *' -and $now.rect[0] -gt $goal.rect[0] + $goal.rect[2]
        Send-Key $(if ($left) { 'Left' } else { $Direction })
    }
    return $false
}

# Play View の中の位置 (UI の座標) を左クリックする。
function Send-Click([double[]]$View, [double]$X, [double]$Y) {
    $px = [int]($View[0] + $X); $py = [int]($View[1] + $Y)
    [GameInputNative]::Mouse($script:window, 0x200, 0, $px, $py); Start-Sleep -Milliseconds 200
    [GameInputNative]::Mouse($script:window, 0x201, 1, $px, $py); Start-Sleep -Milliseconds 200
    [GameInputNative]::Mouse($script:window, 0x202, 0, $px, $py); Start-Sleep -Milliseconds 300
}
function Test-PlayView {
    $view = $null
    # Panel を出していない設定なら F3 で出し、Play View のタブを手前にする。
    [void](Wait-Until { (Invoke-Rpc 'ui.widgets').widgets.Count -gt 0 } 60)
    Start-Sleep -Milliseconds 1000
    $first = Invoke-Rpc 'ui.widgets'
    if ($first.PSObject.Properties['view'] -and $first.view[1] -eq 0) { [void](Invoke-Rpc 'editor.key' @{ key = 'F3' }) }
    $ready = Wait-Until { $all = Invoke-Rpc 'ui.widgets'; $all.PSObject.Properties['view'] -and $all.view[1] -gt 0 } 30
    if ($ready) { Send-Key 'Esc'; $ready = Wait-Until { Get-Widget 'Pause Resume' } }
    if (-not $ready) { Write-Host ("    on screen: " + ((Get-Widgets | ForEach-Object { "$($_.kind):$($_.name)" }) -join ", ")) }
    Test-That 'the game is on screen in the Play View' $ready
    if (-not $ready) { return }
    Start-Sleep -Milliseconds 1500
    $all = Invoke-Rpc 'ui.widgets'
    $view = [double[]]$all.view
    $scale = $view[2] / $all.screen[0]          # 描いた大きさと、表示した大きさの比
    $name = 'Pause Resume'
    $button = Get-Widget $name
    $x = ($button.rect[0] + $button.rect[2] / 2) * $scale; $y = ($button.rect[1] + $button.rect[3] / 2) * $view[3] / $all.screen[1]
    Write-Host ("    view {0}, button '{1}' at {2:0}, {3:0}" -f ($view -join ' '), $name, $x, $y)
    Test-That 'the Play View does not start at the corner of the window' ($view[0] -gt 0 -or $view[1] -gt 0)
    Send-Click @(0, 0) $x $y                    # 画面の位置を足し忘れると、ここが押せてしまう
    $outside = $x -lt $view[0] -or $y -lt $view[1] -or $x -ge $view[0] + $view[2] -or $y -ge $view[1] + $view[3]
    Test-That "a click beside the button does nothing (outside the view: $outside)" ([bool](Get-Widget $name))
    Send-Click $view $x $y
    Test-That 'a click on the button presses it' (Wait-Until { -not (Get-Widget $name) } 5)
}

function Test-Game([string]$Name, [switch]$InEditor) {
    Write-Host "  $Name$(if ($InEditor) { ' (editor)' })"
    $userData = Join-Path ([IO.Path]::GetTempPath()) "GameInputTest_$PID"
    $project = Join-Path $RepositoryRoot "Templates\$Name"
    $mode = if ($InEditor) { "--play --player-view-realtime 1600x900 --imgui-ini `"$PSScriptRoot\CheckLayout.ini`"" } else { '--game' }
    $place = if ($ExportedGame) { '' } else { "--engine-root `"$RepositoryRoot`" --project `"$project`" $mode " }
    $arguments = "$place--hidden --scene Asset/Scene/Main.scene --language en " +
        "--window-mouse --user-data `"$userData`" --automation-port $Port --quit-after-seconds $TimeoutSeconds " +
        '--disable-module engine.llm.llama --disable-module engine.agentos --disable-module engine.audio.xaudio2'
    $start = New-Object Diagnostics.ProcessStartInfo $exe, $arguments
    $start.WorkingDirectory = $(if ($ExportedGame) { $ExportedGame } else { $RepositoryRoot })
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $process = [Diagnostics.Process]::Start($start)
    $client = $null
    try {
        $connected = Wait-Until {
            if ($process.HasExited) { throw "the engine exited with code $($process.ExitCode)" }
            try { $script:client = New-Object Net.Sockets.TcpClient '127.0.0.1', $Port; $true } catch { $false }
        } 60
        if (-not $connected) { throw 'the engine did not open its automation port' }
        $client = $script:client
        $client.ReceiveTimeout = 20000
        $stream = $client.GetStream()
        $utf8 = New-Object Text.UTF8Encoding $false
        $script:reader = New-Object IO.StreamReader $stream, $utf8
        $script:writer = New-Object IO.StreamWriter $stream, $utf8
        $script:writer.NewLine = "`n"
        $script:writer.AutoFlush = $true
        $script:window = [GameInputNative]::Find([uint32]$process.Id)
        if ($script:window -eq [IntPtr]::Zero) { throw 'the game window was not found' }

        if ($InEditor) {
            Test-PlayView
            try { [void](Invoke-Rpc 'engine.quit') } catch { }
            [void]$process.WaitForExit(20000)
            return
        }

        # 題名の画面がある見本は、最初のボタンを Enter で押して始める。
        [void](Wait-Until { (Invoke-Rpc 'ui.widgets').widgets.Count -gt 0 } 30)
        Start-Sleep -Milliseconds 800
        if ((Get-Selected) -like 'Title*') { Send-Key 'Enter'; Start-Sleep -Milliseconds 1500 }

        # 押してすぐ離す (同じコマに収まる) 一押しも落とさない。
        $missed = 0
        for ($i = 0; $i -lt 10; $i++) {
            $shown = [bool](Get-Widget 'Pause Resume')
            [GameInputNative]::Key($script:window, $VK.Esc, $true)
            [GameInputNative]::Key($script:window, $VK.Esc, $false)
            if (-not (Wait-Until { [bool](Get-Widget 'Pause Resume') -ne $shown } 2)) { $missed++ }
            Start-Sleep -Milliseconds 150
        }
        Test-That "10 instant taps of Esc all count (missed $missed)" ($missed -eq 0)

        Send-Key 'Esc'
        Test-That 'Esc opens the pause menu' (Wait-Until { Get-Widget 'Pause Resume' })
        Send-Key 'Esc'
        Test-That 'Esc closes it' (Wait-Until { -not (Get-Widget 'Pause Resume') })

        Send-Key 'Esc'
        [void](Wait-Until { Get-Widget 'Pause Resume' })
        Test-That 'arrow keys reach Settings' (Move-To 'Pause Settings')
        Send-Key 'Enter'
        Test-That 'Enter opens Settings' (Wait-Until { Get-Widget 'Settings Back' })
        Test-That 'arrow keys reach Controls' (Move-To 'Settings Controls' 'Up')
        Send-Key 'Enter'
        Test-That 'Enter opens Controls' (Wait-Until { Get-Widget 'Controls Back' })

        # 一覧の最初の行 (キーボードの割り当てを持つ操作) を J に変える。
        $before = (Get-Widget 'Control 1 Label').text
        $maps = (Invoke-Rpc 'input.actions').maps | Where-Object { $_.enabled -and $_.name -ne 'UI' }
        $first = $null
        foreach ($map in $maps) {
            foreach ($action in $map.actions) {
                if ($first) { break }
                $keyboard = @($action.bindings | Where-Object {
                    ($_.PSObject.Properties['path'] -and $_.path -like '<Keyboard>*') -or $_.PSObject.Properties['parts'] })
                if ($keyboard.Count -gt 0) { $first = "$($map.name)/$($action.name)" }
            }
        }
        Test-That 'arrow keys reach the first control' (Move-To 'Control 1' 'Up')
        Send-Key 'Enter'
        Start-Sleep -Milliseconds 300
        Send-Key 'J'
        $changed = Wait-Until { (Get-Widget 'Control 1 Label').text -match '^J\b' }
        Test-That "the first control ($first) changes from '$before' to '$((Get-Widget 'Control 1 Label').text)'" $changed

        # 全部閉じてから、新しいキーを押す。
        foreach ($next in 'Settings Back', 'Pause Resume') {
            Send-Key 'Esc'
            Test-That "Esc goes back to $(($next -split ' ')[0])" (Wait-Until { Get-Widget $next })
        }
        Send-Key 'Esc'
        Test-That 'Esc goes back to the game' (Wait-Until { -not (Get-Widgets | Where-Object { $_.name -match '^(Pause|Settings|Controls) ' }) })
        Test-That 'nothing stays pressed after the menu' (-not (Get-Held $first))
        [GameInputNative]::Key($script:window, $VK.J, $true)
        Test-That 'the new key works in the game' (Wait-Until { Get-Held $first })
        # Alt+Tab で離れたとき。
        [void][GameInputNative]::PostMessageW($script:window, 0x1C, [IntPtr]0, [IntPtr]0)
        Test-That 'leaving the window releases the key' (Wait-Until { -not (Get-Held $first) })
        [GameInputNative]::Key($script:window, $VK.J, $false)

        # マウス。
        Send-Key 'Esc'
        $resume = $null
        if (Wait-Until { Get-Widget 'Pause Resume' }) { $resume = Get-Widget 'Pause Resume' }
        if ($resume) {
            $x = [int]($resume.rect[0] + $resume.rect[2] / 2)
            $y = [int]($resume.rect[1] + $resume.rect[3] / 2)
            [GameInputNative]::Mouse($script:window, 0x200, 0, $x, $y); Start-Sleep -Milliseconds 120
            [GameInputNative]::Mouse($script:window, 0x201, 1, $x, $y); Start-Sleep -Milliseconds 120
            [GameInputNative]::Mouse($script:window, 0x202, 0, $x, $y)
        }
        Test-That 'a mouse click presses Resume' ([bool]$resume -and (Wait-Until { -not (Get-Widget 'Pause Resume') }))
        try { [void](Invoke-Rpc 'engine.quit') } catch { }
        [void]$process.WaitForExit(20000)
        Test-That 'the game quits normally' ($process.HasExited -and $process.ExitCode -eq 0)
    } catch {
        Test-That "stopped: $($_.Exception.Message)" $false
    } finally {
        if ($client) { $client.Close() }
        if (-not $process.HasExited) { $process.Kill(); [void]$process.WaitForExit(10000) }
        if (Test-Path -LiteralPath $userData) { Remove-Item -LiteralPath $userData -Recurse -Force }
    }
}

Write-Host '[input] window-message input through the menus'
foreach ($name in $Template) { if ($name -ne 'none') { Test-Game $name } }
if ($EditorTemplate -and -not $ExportedGame) { Test-Game $EditorTemplate -InEditor }
Write-Host "[input] result: $script:failed failed, $($Template.Count) game(s)"
exit $(if ($script:failed) { 1 } else { 0 })
