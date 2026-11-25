<#
.SYNOPSIS
  Generates the clustered-lighting stress scene: pointlightscene.scene plus a grid of
  unshadowed, colored point lights over the field.

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/RenderTest/New-ClusteredLightStressScene.ps1
  # -> Asset/Scene/clustered_lights_stress.scene (512 extra point lights)
#>
param(
    [string]$Source = 'Asset/Scene/pointlightscene.scene',
    [string]$Output = 'Asset/Scene/clustered_lights_stress.scene',
    [int]$Columns = 32,
    [int]$Rows = 16,
    [double]$Range = 4.0,
    [double]$Intensity = 0.6
)

$ErrorActionPreference = 'Stop'
$inv = [Globalization.CultureInfo]::InvariantCulture
$text = [IO.File]::ReadAllText((Resolve-Path $Source))
$ids = [regex]::Matches($text, '(?m)^  - Entity: (\d+)') | ForEach-Object { [int]$_.Groups[1].Value }
$nextId = ([int]($ids | Measure-Object -Maximum).Maximum) + 1

function F([double]$v) { return $v.ToString('0.######', $inv) }

function Hsv([double]$h) {
    # Saturated hue -> RGB (s = 0.75, v = 1)
    $s = 0.75
    $i = [math]::Floor($h * 6.0)
    $f = $h * 6.0 - $i
    $p = 1.0 - $s
    $q = 1.0 - $s * $f
    $t = 1.0 - $s * (1.0 - $f)
    switch ([int]$i % 6) {
        0 { return @(1.0, $t, $p) }
        1 { return @($q, 1.0, $p) }
        2 { return @($p, 1.0, $t) }
        3 { return @($p, $q, 1.0) }
        4 { return @($t, $p, 1.0) }
        default { return @(1.0, $p, $q) }
    }
}

$sb = New-Object Text.StringBuilder
$sb.Append($text.TrimEnd("`r", "`n")) | Out-Null
$nl = "`r`n"
$count = 0
for ($r = 0; $r -lt $Rows; $r++) {
    for ($c = 0; $c -lt $Columns; $c++) {
        $x = -23.25 + 46.5 * $c / [math]::Max($Columns - 1, 1)
        $z = -8.0 + 45.0 * $r / [math]::Max($Rows - 1, 1)
        $y = 0.75 + 1.5 * ((($r * 7 + $c * 3) % 5) / 4.0)
        $rgb = Hsv ((($c * 0.61803398875) + ($r * 0.1)) % 1.0)
        $id = $nextId + $count
        $lines = @(
            "  - Entity: $id",
            "    Components:",
            "      - Component: NameComponent",
            "        Name: StressPointLight_$count",
            "      - Component: TransformComponent",
            "        Position:",
            "          x: $(F $x)",
            "          y: $(F $y)",
            "          z: $(F $z)",
            "        Rotation:",
            "          - 0",
            "          - 0",
            "          - 0",
            "          - 1",
            "        Scale:",
            "          x: 1",
            "          y: 1",
            "          z: 1",
            "        Parent: 0",
            "      - Component: LightComponent",
            "        Enable: 1",
            "        LightType: 2",
            "        CastShadow: 0",
            "        Position:",
            "          x: $(F $x)",
            "          y: $(F $y)",
            "          z: $(F $z)",
            "          w: 0",
            "        Direction:",
            "          x: 0",
            "          y: 0",
            "          z: 1",
            "          w: 0",
            "        Diffuse:",
            "          x: $(F ($rgb[0] * $Intensity))",
            "          y: $(F ($rgb[1] * $Intensity))",
            "          z: $(F ($rgb[2] * $Intensity))",
            "          w: 1",
            "        Ambient:",
            "          x: 0",
            "          y: 0",
            "          z: 0",
            "          w: 0",
            "        Param:",
            "          x: $(F $Range)",
            "          y: 0",
            "          z: 0",
            "          w: 0.005"
        )
        $sb.Append($nl + ($lines -join $nl)) | Out-Null
        $count++
    }
}
$sb.Append($nl) | Out-Null
[IO.File]::WriteAllText((Join-Path (Get-Location) $Output), $sb.ToString(), (New-Object Text.UTF8Encoding($false)))
Write-Host "Wrote $Output with $count stress point lights (entities $nextId..$($nextId + $count - 1))."
