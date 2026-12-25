# Compare a Profiler recording (--profile-record) with the perf report (--perf-report) of the same run (ISSUE-073).
#
#   & .\Tools\Verify\Invoke-EngineCheck.ps1 -Project Templates/RenderTest -PerfReport C:\tmp\prof\perf.json -ExtraArguments @('--profile-record', 'C:\tmp\prof\recording.json')
#   .\Tools\Verify\Compare-ProfilerRecording.ps1 C:\tmp\prof\recording.json C:\tmp\prof\perf.json
#   .\Tools\Verify\Compare-ProfilerRecording.ps1 C:\tmp\prof\recording.json -Markers 25      CPU time per marker, highest first
#
# The perf report collects, at frame F of its window (warmup+1 .. warmup+perfFrames), the CPU timing of the previous
# frame (serial F-1) and every GPU result that arrived at frame F. The recording keeps each frame's own CPU timing and
# the serial at which its GPU result arrived, so the same samples can be selected from it.
# Exit code: 0 = the sample counts match and every value agrees within -Tolerance, 1 = mismatch, 2 = bad input.
param(
	[Parameter(Mandatory)][string]$Recording,
	[string]$PerfReport = '',
	[double]$Tolerance = 0.001,
	[int]$Markers = 0
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Web.Extensions
function Read-Json([string]$path){
	$serializer = New-Object System.Web.Script.Serialization.JavaScriptSerializer   # ConvertFrom-Json is limited to 2 MB
	$serializer.MaxJsonLength = [int]::MaxValue
	$serializer.DeserializeObject([IO.File]::ReadAllText((Resolve-Path -LiteralPath $path).ProviderPath))
}
function Get-Summary($values){
	$sorted = @($values | Sort-Object)
	$n = $sorted.Count
	if($n -eq 0){ return @{ avg = 0.0; p50 = 0.0; p95 = 0.0; max = 0.0; samples = 0 } }
	$at = { param($p) $sorted[[Math]::Min($n - 1, [int][Math]::Ceiling($p * $n) - 1)] }
	@{ avg = ($sorted | Measure-Object -Average).Average; p50 = & $at 0.5; p95 = & $at 0.95; max = $sorted[-1]; samples = $n }
}
try {
	$document = Read-Json $Recording
	$perf = if($PerfReport){ Read-Json $PerfReport }
} catch {
	Write-Host "[profile-compare] cannot read input: $($_.Exception.Message)"
	exit 2
}
if($document['format'] -ne 'GameEngineProfilerRecording' -or $document['frames'].Count -eq 0){
	Write-Host '[profile-compare] not a profiler recording, or it has no frames'
	exit 2
}
$frames = $document['frames']

if($Markers -gt 0){
	$names = $document['names']
	$total = @{}; $own = @{}; $calls = @{}
	foreach($frame in $frames){
		foreach($thread in $frame['threads']){
			foreach($event in $thread['events']){              # [name, depth, begin ms, end ms]; children precede their parent
				$key = $thread['name'] -replace '\d+$', ''
				$key = "$key | $($names[$event[0]])"
				$time = [double]$event[3] - [double]$event[2]
				$total[$key] += $time; $own[$key] += $time; $calls[$key]++
			}
			foreach($event in $thread['events']){              # self time = total - direct children
				foreach($child in $thread['events']){
					if($child[1] -eq $event[1] + 1 -and $child[2] -ge $event[2] -and $child[3] -le $event[3]){
						$own["$($thread['name'] -replace '\d+$', '') | $($names[$event[0]])"] -= [double]$child[3] - [double]$child[2]
					}
				}
			}
		}
	}
	Write-Host ('{0,9} {1,9} {2,7}  marker (ms per frame, {3} frames)' -f 'total', 'self', 'calls', $frames.Count)
	$total.Keys | Sort-Object { -$own[$_] } | Select-Object -First $Markers | ForEach-Object {
		Write-Host ('{0,9:F3} {1,9:F3} {2,7:F1}  {3}' -f ($total[$_] / $frames.Count), ($own[$_] / $frames.Count), ($calls[$_] / $frames.Count), $_)
	}
}
if(-not $perf){ exit 0 }

$first = [int]$perf['warmupFrames'] + 1
$last = [int]$perf['warmupFrames'] + [int]$perf['measuredFrames']
$cpu = @{ frame = @(); update = @(); render = @(); present = @() }
$gpu = @()
foreach($frame in $frames){
	$serial = [int]$frame['serial']
	if($serial -ge $first -and $serial -lt $last){
		$c = $frame['cpu']
		$cpu.update += [double]$c['update']
		$cpu.frame += [double]$c['update'] + [double]$c['drawTotal'] - [double]$c['framePacingWait']
		$cpu.present += [double]$c['present']
		$render = 0.0
		foreach($part in 'frameSetup', 'imguiBegin', 'renderSchedule', 'debugDraw', 'editorUIBuild', 'imguiRender'){ $render += [double]$c[$part] }
		$cpu.render += $render
	}
	$g = $frame['gpu']
	if($g -and $g['resolved'] -and [int]$g['arrival'] -ge $first -and [int]$g['arrival'] -le $last){ $gpu += [double]$g['frameMs'] }
}
Write-Host "[profile-compare] recording serial $($frames[0]['serial'])..$($frames[-1]['serial']) ($($frames.Count) frames); perf window $first..$last"
$rows = @('frame', 'update', 'render', 'present' | ForEach-Object { , @("cpuMs.$_", (Get-Summary $cpu[$_]), $perf['cpuMs'][$_]) }) + , @('gpuMs.frame', (Get-Summary $gpu), $perf['gpuMs']['frame'])
$failures = @()
foreach($row in $rows){
	$name, $mine, $theirs = $row
	$line = '  {0,-14} samples {1}/{2}' -f $name, $mine.samples, $theirs['samples']
	if($mine.samples -ne $theirs['samples']){ $failures += "${name}: sample count $($mine.samples) != $($theirs['samples'])" }
	foreach($stat in 'avg', 'p50', 'p95', 'max'){
		$line += '  {0} {1:F4}/{2:F4}' -f $stat, $mine[$stat], $theirs[$stat]
		if([Math]::Abs($mine[$stat] - [double]$theirs[$stat]) -gt $Tolerance){ $failures += '{0}.{1}: {2:F4} != {3:F4}' -f $name, $stat, $mine[$stat], $theirs[$stat] }
	}
	Write-Host $line
}
if($failures){
	Write-Host '[profile-compare] MISMATCH'
	$failures | ForEach-Object { Write-Host "  $_" }
	exit 1
}
Write-Host '[profile-compare] OK: the recording agrees with the perf report'
exit 0
