Add-Type -AssemblyName System.Drawing

$outputPath = Join-Path $PSScriptRoot "..\resources\icons\adenix.ico"
$pngPath = Join-Path $PSScriptRoot "..\resources\icons\adenix_app.png"

$sizes = @(256, 128, 64, 48, 32, 16)
$bitmaps = @()

foreach ($size in $sizes) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $rect = New-Object System.Drawing.RectangleF 0, 0, $size, $size
    $scale = $size / 512.0

    # Transparent background (no squircle, modern taskbar & window icon)
    # The outer canvas remains 100% transparent alpha.

    # Outer Shield
    $shieldPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $pts = @(
        New-Object System.Drawing.PointF (256 * $scale), (80 * $scale),
        New-Object System.Drawing.PointF (390 * $scale), (145 * $scale),
        New-Object System.Drawing.PointF (360 * $scale), (300 * $scale),
        New-Object System.Drawing.PointF (256 * $scale), (410 * $scale),
        New-Object System.Drawing.PointF (152 * $scale), (300 * $scale),
        New-Object System.Drawing.PointF (122 * $scale), (145 * $scale)
    )
    $shieldPath.AddPolygon($pts)

    $brushShield = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(255, 0, 242, 254)), ([System.Drawing.Color]::FromArgb(255, 124, 58, 237)), 45.0
    $penShield = New-Object System.Drawing.Pen $brushShield, [Math]::Max(2.0, 14.0 * $scale)
    $penShield.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $g.DrawPath($penShield, $shieldPath)

    # Stylized 'A' core
    $aPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $aPtsLeft = @(
        New-Object System.Drawing.PointF (256 * $scale), (135 * $scale),
        New-Object System.Drawing.PointF (175 * $scale), (340 * $scale),
        New-Object System.Drawing.PointF (215 * $scale), (340 * $scale),
        New-Object System.Drawing.PointF (242 * $scale), (265 * $scale),
        New-Object System.Drawing.PointF (270 * $scale), (265 * $scale),
        New-Object System.Drawing.PointF (256 * $scale), (220 * $scale)
    )
    $aPath.AddPolygon($aPtsLeft)
    $brushA = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(255, 0, 242, 254)), ([System.Drawing.Color]::FromArgb(255, 59, 130, 246)), 90.0
    $g.FillPath($brushA, $aPath)

    $aPathRight = New-Object System.Drawing.Drawing2D.GraphicsPath
    $aPtsRight = @(
        New-Object System.Drawing.PointF (256 * $scale), (135 * $scale),
        New-Object System.Drawing.PointF (256 * $scale), (220 * $scale),
        New-Object System.Drawing.PointF (270 * $scale), (265 * $scale),
        New-Object System.Drawing.PointF (298 * $scale), (340 * $scale),
        New-Object System.Drawing.PointF (338 * $scale), (340 * $scale)
    )
    $aPathRight.AddPolygon($aPtsRight)
    $brushARight = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(255, 59, 130, 246)), ([System.Drawing.Color]::FromArgb(255, 124, 58, 237)), 90.0
    $g.FillPath($brushARight, $aPathRight)

    # Crossbar glow
    $crossPts = @(
        New-Object System.Drawing.PointF (205 * $scale), (290 * $scale),
        New-Object System.Drawing.PointF (307 * $scale), (290 * $scale),
        New-Object System.Drawing.PointF (297 * $scale), (310 * $scale),
        New-Object System.Drawing.PointF (215 * $scale), (310 * $scale)
    )
    $crossPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $crossPath.AddPolygon($crossPts)
    $brushCross = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 0, 242, 254))
    $g.FillPath($brushCross, $crossPath)

    # Core Diamond
    $diamondPts = @(
        New-Object System.Drawing.PointF (256 * $scale), (195 * $scale),
        New-Object System.Drawing.PointF (272 * $scale), (240 * $scale),
        New-Object System.Drawing.PointF (256 * $scale), (252 * $scale),
        New-Object System.Drawing.PointF (240 * $scale), (240 * $scale)
    )
    $diamondPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $diamondPath.AddPolygon($diamondPts)
    $brushDiamond = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::White)
    $g.FillPath($brushDiamond, $diamondPath)

    # Bottom chevron
    $penChevron = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 0, 242, 254)), [Math]::Max(1.0, 5.0 * $scale)
    $penChevron.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $penChevron.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $penChevron.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $chvPts = @(
        New-Object System.Drawing.PointF (236 * $scale), (365 * $scale),
        New-Object System.Drawing.PointF (256 * $scale), (385 * $scale),
        New-Object System.Drawing.PointF (276 * $scale), (365 * $scale)
    )
    $g.DrawLines($penChevron, $chvPts)

    if ($size -eq 256) {
        $bmp.Save($pngPath, [System.Drawing.Imaging.ImageFormat]::Png)
    }

    $bitmaps += $bmp
    $g.Dispose()
}

# Write multi-resolution .ico file
$stream = [System.IO.File]::OpenWrite($outputPath)
$writer = New-Object System.IO.BinaryWriter $stream

# ICONDIR header
$writer.Write([uint16]0) # Reserved
$writer.Write([uint16]1) # Type: 1 = Icon
$writer.Write([uint16]$bitmaps.Count) # Image count

$offset = 6 + (16 * $bitmaps.Count)
$pngStreams = @()

foreach ($bmp in $bitmaps) {
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngBytes = $ms.ToArray()
    $pngStreams += $pngBytes

    $w = if ($bmp.Width -ge 256) { [byte]0 } else { [byte]$bmp.Width }
    $h = if ($bmp.Height -ge 256) { [byte]0 } else { [byte]$bmp.Height }

    $writer.Write([byte]$w)
    $writer.Write([byte]$h)
    $writer.Write([byte]0) # Color count
    $writer.Write([byte]0) # Reserved
    $writer.Write([uint16]1) # Color planes
    $writer.Write([uint16]32) # Bit depth
    $writer.Write([uint32]$pngBytes.Length) # Image size in bytes
    $writer.Write([uint32]$offset) # Offset
    $offset += $pngBytes.Length
}

foreach ($bytes in $pngStreams) {
    $writer.Write($bytes)
}

$writer.Close()
$stream.Close()

Write-Host "Adenix logo generated at: $outputPath and $pngPath"

