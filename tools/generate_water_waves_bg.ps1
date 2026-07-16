Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
$inputPath = Join-Path $root "water_waves.jpg"
$outputPath = Join-Path $root "src\ui\water_waves_bg.cpp"
$targetW = 800
$targetH = 426
$dataSize = $targetW * $targetH * 2

if (-not (Test-Path $inputPath)) {
    throw "Missing image: $inputPath"
}

$src = [System.Drawing.Bitmap]::new($inputPath)
$dst = [System.Drawing.Bitmap]::new($targetW, $targetH, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$graphics = [System.Drawing.Graphics]::FromImage($dst)
$graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
$graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality

$scale = [Math]::Max($targetW / $src.Width, $targetH / $src.Height)
$srcW = [int][Math]::Round($targetW / $scale)
$srcH = [int][Math]::Round($targetH / $scale)
$srcX = [int][Math]::Floor(($src.Width - $srcW) / 2)
$srcY = [int][Math]::Floor(($src.Height - $srcH) / 2)

$destRect = [System.Drawing.Rectangle]::new(0, 0, $targetW, $targetH)
$srcRect = [System.Drawing.Rectangle]::new($srcX, $srcY, $srcW, $srcH)
$graphics.DrawImage($src, $destRect, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)
$graphics.Dispose()
$src.Dispose()

$sb = [System.Text.StringBuilder]::new()
[void]$sb.AppendLine("#include <lvgl.h>")
[void]$sb.AppendLine("")
[void]$sb.AppendLine("#ifndef LV_ATTRIBUTE_IMG_WATER_WAVES_BG")
[void]$sb.AppendLine("#define LV_ATTRIBUTE_IMG_WATER_WAVES_BG")
[void]$sb.AppendLine("#endif")
[void]$sb.AppendLine("")
[void]$sb.AppendLine("const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST LV_ATTRIBUTE_IMG_WATER_WAVES_BG uint8_t water_waves_bg_map[] = {")

for ($y = 0; $y -lt $targetH; $y++) {
    for ($x = 0; $x -lt $targetW; $x += 8) {
        [void]$sb.Append("  ")
        for ($i = 0; $i -lt 8; $i++) {
            $pixel = $dst.GetPixel($x + $i, $y)
            $rgb565 = (($pixel.R -shr 3) -shl 11) -bor (($pixel.G -shr 2) -shl 5) -bor ($pixel.B -shr 3)
            $lo = $rgb565 -band 0xFF
            $hi = ($rgb565 -shr 8) -band 0xFF
            [void]$sb.AppendFormat("0x{0:x2}, 0x{1:x2}, ", $lo, $hi)
        }
        [void]$sb.AppendLine()
    }
}

$dst.Dispose()

[void]$sb.AppendLine("};")
[void]$sb.AppendLine("")
[void]$sb.AppendLine("extern const lv_img_dsc_t water_waves_bg = {")
[void]$sb.AppendLine("    { LV_IMG_CF_TRUE_COLOR, 0, 0, $targetW, $targetH },")
[void]$sb.AppendLine("    $dataSize,")
[void]$sb.AppendLine("    water_waves_bg_map,")
[void]$sb.AppendLine("};")

[System.IO.File]::WriteAllText($outputPath, $sb.ToString())
Write-Host "Generated $outputPath ($targetW x $targetH, $dataSize bytes)"
