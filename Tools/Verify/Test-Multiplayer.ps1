<#
.SYNOPSIS
    ゲームを 2 つ起動し、片方が部屋を開き、もう片方が入って、両方で同じ姿が見えるかを確かめる。

.DESCRIPTION
    通信はこの PC の中だけ (--net-local)。ファイアウォールの確認は出ない。
    ログの「t=秒 p1(x y z)=点 p2(x y z)=点」を同じ秒どうしで比べる。

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Test-Multiplayer.ps1

.EXAMPLE
    # レース。-JoinAfter 32 なら、始まっているレースへ途中から入る。Debug は実時間に追い付かず、速い車ほど見かけのずれが増えるので、
    # 許す距離を広げる。実際のずれは -Configuration Release -MaxDistance 2 で測る。
    powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Test-Multiplayer.ps1 -Project Templates/NightApex -Scene Asset/Scene/Autopilot.scene -LogTag racer-net -Seconds 80 -MaxDistance 12
#>
param(
    [string]$Project = 'Templates/Multiplayer',
    [string]$Scene = 'Asset/Scene/Check.scene',
    [string]$LogTag = 'coin-rush',
    [int]$Seconds = 40,
    [int]$JoinAfter = 6,
    # 相手の姿は、なめらかに見せるために約 0.1 秒遅らせて描く。歩く人 (秒速 5 m) で約 0.5 m、コマの遅い Debug ではさらに増えるので 2 m まで許す。
    # 実際のずれは -Configuration Release で測る (1.2 m 以下)。
    [double]$MaxDistance = 2.0,
    # 往復がこのミリ秒掛かる回線のまね (揺れと 2 % の抜け付き)。
    [int]$Lag = 0,
    # Release は速さを含めた実測用。合否は Debug で見る。
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [string]$OutputDirectory = (Join-Path $env:LOCALAPPDATA 'GameEngineVerify/multiplayer')
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$exe = Join-Path $root "GameEngine/x64/$Configuration/GameEngine.exe"
if(-not (Test-Path -LiteralPath $exe)){ throw "$Configuration の GameEngine.exe がありません: $exe" }
$projectPath = if([IO.Path]::IsPathRooted($Project)){ $Project } else { Join-Path $root $Project }
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null

function Start-Player([string]$name, [string]$net, [int]$life){
    $log = Join-Path $OutputDirectory "$name.log"
    $user = Join-Path $OutputDirectory "$name-user"
    $picture = Join-Path $OutputDirectory "$name.png"
    $arguments = "--engine-root `"$root`" --project `"$projectPath`" --scene $Scene --hidden --game --net-local --net-lag $Lag --net-name $name $net --user-data `"$user`" " +
        "--capture-frame $([int]($life * 60 * 0.3)) --capture-path `"$picture`" --capture-view final --disable-module engine.audio.xaudio2 --disable-module engine.llm.llama"
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $root -WindowStyle Hidden -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $null = $process.Handle        # これが無いと ExitCode が読めない
    $process
}
function Read-Positions([string]$name){
    $all = @{}
    $number = '(-?\d+\.\d+)'
    $files = @("$name.log", "$name.log.err") | ForEach-Object { Join-Path $OutputDirectory $_ }      # Debug のログは標準エラーへ出る
    foreach($line in Get-Content -LiteralPath $files -Encoding UTF8){
        if($line -notmatch "\[$LogTag\] t=(\d+\.\d+)(.*)"){ continue }
        $second = [int][math]::Floor([double]$Matches[1])
        if([double]$Matches[1] - $second -gt 0.3){ continue }       # PC が固まっていた間の記録
        $players = @{}
        foreach($m in [regex]::Matches($Matches[2], "p(\d+)\($number $number $number\)=(-?\d+)")){
            $players[$m.Groups[1].Value] = @([double]$m.Groups[2].Value, [double]$m.Groups[3].Value, [double]$m.Groups[4].Value, [int]$m.Groups[5].Value)
        }
        $all[$second] = $players
    }
    $all
}

$hostGame = Start-Player 'Alice' '--host' $Seconds
$guest = $null
try{
    Start-Sleep -Seconds $JoinAfter
    $guest = Start-Player 'Bob' '--join 127.0.0.1' ($Seconds - $JoinAfter)
    Start-Sleep -Seconds ($Seconds - $JoinAfter)
    # 絵を撮り終えた方は自分で終わる。異常な終わり方だけを失敗にする。
    $crashed = @($hostGame, $guest | Where-Object { $_.HasExited -and $_.ExitCode -ne 0 }).Count
} finally {
    foreach($process in $guest, $hostGame){ if($process -and -not $process.HasExited){ $process.Kill(); $process.WaitForExit() } }
}

$a = Read-Positions 'Alice'
$b = Read-Positions 'Bob'
$compared = 0; $worst = 0.0; $scores = 0; $moved = 0.0; $previous = $null
$all = @()
$settled = ($b.Keys | Measure-Object -Minimum).Minimum + 3      # 入った直後の、まだ最初の姿が届いていない間は比べない
foreach($second in ($a.Keys | Sort-Object)){
    if($second -lt $settled -or -not $b.ContainsKey($second)){ continue }
    foreach($player in $a[$second].Keys){
        if(-not $b[$second].ContainsKey($player)){ continue }
        $p = $a[$second][$player]; $q = $b[$second][$player]
        $distance = [math]::Sqrt([math]::Pow($p[0] - $q[0], 2) + [math]::Pow($p[1] - $q[1], 2) + [math]::Pow($p[2] - $q[2], 2))
        $all += $distance
        if($distance -gt $worst){ $worst = $distance; $worstAt = "t=$second p$player" }
        if([math]::Abs($p[3] - $q[3]) -gt 1){ $scores++ }
        if($player -eq '2'){ if($previous){ $moved += [math]::Sqrt([math]::Pow($p[0] - $previous[0], 2) + [math]::Pow($p[2] - $previous[2], 2)) }; $previous = $p }
        $compared++
    }
}
$failures = @()
if($crashed){ $failures += 'one of the games ended with an error' }
if($compared -lt 10){ $failures += "only $compared positions could be compared" }
if($worst -gt $MaxDistance){ $failures += "the two pictures differ by $([math]::Round($worst, 2)) m" }
if($scores -gt $compared * 0.05){       # 点が変わる瞬間をまたいだ 1 秒は食い違ってよい
     $failures += "$scores scores differ" }
if($moved -lt 5){ $failures += "the host saw the guest move only $([math]::Round($moved, 1)) m" }
$typical = if($all.Count){ ($all | Sort-Object)[[int][math]::Floor($all.Count / 2)] } else { 0 }
"[multiplayer] compared=$compared typical=$([math]::Round($typical, 2))m worst=$([math]::Round($worst, 2))m ($worstAt) guest moved=$([math]::Round($moved, 1))m logs=$OutputDirectory"
if($failures.Count){ $failures | ForEach-Object { "[multiplayer] FAIL: $_" }; exit 1 }
'[multiplayer] PASS'
