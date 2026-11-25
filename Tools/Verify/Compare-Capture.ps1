<#
.SYNOPSIS
  2枚のキャプチャPNGを画素比較し、差分画像を書き出す。

.DESCRIPTION
  -Tolerance (0-255) を超えるチャンネル差のある画素を「異なる」と数える。
  -DiffImage を指定すると、異なる画素を赤、同じ画素を暗くしたグレーで描いた PNG を書く。
  サイズが違えば即失敗。異なる画素の割合が -MaxDifferentPercent を超えたら exit 1。

  Player View (`-CaptureView player`) は同じ Scene / Frame / imgui.ini なら画素単位で再現する
  (確認済み: 0 / 197190 画素差)。final は Editor UI のログ時刻などを含むので比較には向かない。

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Compare-Capture.ps1 -Reference before.png -Current after.png -DiffImage diff.png
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Reference,
    [Parameter(Mandatory = $true)][string]$Current,
    [string]$DiffImage = '',
    [int]$Tolerance = 2,
    [double]$MaxDifferentPercent = 0.1
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function Read-Pixels([string]$path) {
    $bitmap = New-Object System.Drawing.Bitmap (Resolve-Path $path).Path
    try {
        $rect = New-Object System.Drawing.Rectangle 0, 0, $bitmap.Width, $bitmap.Height
        $data = $bitmap.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        try {
            $bytes = New-Object byte[] ($data.Stride * $bitmap.Height)
            [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
            return [pscustomobject]@{ Width = $bitmap.Width; Height = $bitmap.Height; Stride = $data.Stride; Bytes = $bytes }
        } finally { $bitmap.UnlockBits($data) }
    } finally { $bitmap.Dispose() }
}

$a = Read-Pixels $Reference
$b = Read-Pixels $Current
if ($a.Width -ne $b.Width -or $a.Height -ne $b.Height) {
    Write-Host "[capture] FAIL: size differs ($($a.Width)x$($a.Height) vs $($b.Width)x$($b.Height))"
    exit 1
}

# 画素ループは C# で (PowerShell のループは 1M 画素で遅すぎる)。
if (-not ('GameEngineVerify.PixelDiff' -as [type])) {
    Add-Type -TypeDefinition @'
namespace GameEngineVerify {
    public static class PixelDiff {
        // returns { differentPixels, maxChannelDiff, sumSquaredError }; fills diff (BGRA) when not null
        public static double[] Compare(byte[] a, byte[] b, int width, int height, int stride, int tolerance, byte[] diff) {
            long different = 0; int max = 0; double sse = 0;
            for (int y = 0; y < height; ++y) {
                int row = y * stride;
                for (int x = 0; x < width; ++x) {
                    int i = row + x * 4;
                    int d = 0;
                    for (int c = 0; c < 3; ++c) {
                        int e = a[i + c] - b[i + c]; if (e < 0) e = -e;
                        if (e > d) d = e;
                        sse += e * e;
                    }
                    if (d > max) max = d;
                    bool isDifferent = d > tolerance;
                    if (isDifferent) different++;
                    if (diff != null) {
                        byte gray = (byte)((a[i] + a[i + 1] + a[i + 2]) / 12);
                        diff[i] = isDifferent ? (byte)0 : gray;
                        diff[i + 1] = isDifferent ? (byte)0 : gray;
                        diff[i + 2] = isDifferent ? (byte)255 : gray;
                        diff[i + 3] = 255;
                    }
                }
            }
            return new double[] { different, max, sse };
        }
    }
}
'@
}

$diffBytes = if ($DiffImage) { New-Object byte[] $a.Bytes.Length } else { $null }
$stats = [GameEngineVerify.PixelDiff]::Compare($a.Bytes, $b.Bytes, $a.Width, $a.Height, $a.Stride, $Tolerance, $diffBytes)
$total = $a.Width * $a.Height
$percent = [math]::Round($stats[0] / $total * 100, 4)
$mse = $stats[2] / ($total * 3)
$psnr = if ($mse -gt 0) { [math]::Round(10 * [math]::Log10(255 * 255 / $mse), 2) } else { 'inf' }

if ($DiffImage) {
    $bitmap = New-Object System.Drawing.Bitmap $a.Width, $a.Height, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $rect = New-Object System.Drawing.Rectangle 0, 0, $a.Width, $a.Height
    $data = $bitmap.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::WriteOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    [System.Runtime.InteropServices.Marshal]::Copy($diffBytes, 0, $data.Scan0, $diffBytes.Length)
    $bitmap.UnlockBits($data)
    $bitmap.Save([IO.Path]::GetFullPath($DiffImage), [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}

Write-Host ("[capture] {0}x{1}: {2} pixels differ (> {3}) = {4}%, max channel diff {5}, PSNR {6} dB{7}" -f `
    $a.Width, $a.Height, [int64]$stats[0], $Tolerance, $percent, [int]$stats[1], $psnr, $(if ($DiffImage) { ", diff -> $DiffImage" } else { '' }))
if ($percent -gt $MaxDifferentPercent) {
    Write-Host "[capture] DIFFERENT (over $MaxDifferentPercent%)"
    exit 1
}
Write-Host '[capture] SAME (within tolerance)'
exit 0
