# Draws the four original icons: flat colour, one simple shape each. Writes Assets\app.ico and Assets\app.png (256 px).
Add-Type -AssemblyName System.Drawing
$root = Split-Path $PSScriptRoot
function Pt($x, $y) { New-Object System.Drawing.PointF ([single]$x), ([single]$y) }
function Round($g, $brush, $x, $y, $w, $h, $r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath; $d = [single](2 * $r)
    $p.AddArc([single]$x, [single]$y, $d, $d, 180, 90); $p.AddArc([single]($x + $w - $d), [single]$y, $d, $d, 270, 90)
    $p.AddArc([single]($x + $w - $d), [single]($y + $h - $d), $d, $d, 0, 90); $p.AddArc([single]$x, [single]($y + $h - $d), $d, $d, 90, 90)
    $p.CloseFigure(); $g.FillPath($brush, $p); $p.Dispose()
}
function C($hex) { [System.Drawing.ColorTranslator]::FromHtml($hex) }
function B($hex) { New-Object System.Drawing.SolidBrush (C $hex) }
$white = B '#FFFFFF'
$draw = @{
    LummyVisual = { param($g, $s)   # a screen with a play mark
        Round $g (B '#F2762E') ($s*.04) ($s*.04) ($s*.92) ($s*.92) ($s*.22)
        Round $g (B '#2A1408') ($s*.17) ($s*.27) ($s*.66) ($s*.46) ($s*.09)
        $pen = New-Object System.Drawing.Pen (C '#FFFFFF'), ([single]($s*.05)); $pen.LineJoin = 'Round'
        $pts = [System.Drawing.PointF[]]@((Pt ($s*.44) ($s*.39)), (Pt ($s*.61) ($s*.5)), (Pt ($s*.44) ($s*.61)))
        $g.DrawPolygon($pen, $pts); $g.FillPolygon($white, $pts) }
    SonataVisual = { param($g, $s)  # five sound bars
        Round $g (B '#D9447B') ($s*.04) ($s*.04) ($s*.92) ($s*.92) ($s*.22)
        $h = .22, .46, .62, .38, .18
        for ($i = 0; $i -lt 5; $i++) { Round $g $white ($s*(.2 + $i*.13)) ($s*(.5 - $h[$i]/2)) ($s*.08) ($s*$h[$i]) ($s*.04) } }
    FramedVisual = { param($g, $s)  # a frame with a horizon
        Round $g (B '#159C8C') ($s*.04) ($s*.04) ($s*.92) ($s*.92) ($s*.22)
        Round $g $white ($s*.2) ($s*.24) ($s*.6) ($s*.52) ($s*.08)
        Round $g (B '#0B4F49') ($s*.26) ($s*.3) ($s*.48) ($s*.4) ($s*.035)
        $g.FillEllipse((B '#FFD166'), [single]($s*.56), [single]($s*.36), [single]($s*.1), [single]($s*.1))
        $g.FillPolygon((B '#5BD6C4'), [System.Drawing.PointF[]]@((Pt ($s*.27) ($s*.69)), (Pt ($s*.42) ($s*.47)), (Pt ($s*.53) ($s*.61)), (Pt ($s*.59) ($s*.55)), (Pt ($s*.73) ($s*.69)))) }
    VisualLibrary = { param($g, $s) # three volumes on a shelf, one per application
        Round $g (B '#2B2D33') ($s*.04) ($s*.04) ($s*.92) ($s*.92) ($s*.22)
        Round $g (B '#F2762E') ($s*.22) ($s*.26) ($s*.15) ($s*.44) ($s*.04)
        Round $g (B '#D9447B') ($s*.425) ($s*.34) ($s*.15) ($s*.36) ($s*.04)
        Round $g (B '#1FB5A3') ($s*.63) ($s*.22) ($s*.15) ($s*.48) ($s*.04)
        Round $g $white ($s*.18) ($s*.745) ($s*.64) ($s*.045) ($s*.02) }
}
foreach ($name in $draw.Keys) {
    $frames = foreach ($s in 16, 20, 24, 32, 40, 48, 64, 128, 256) {
        $bmp = New-Object System.Drawing.Bitmap $s, $s
        $g = [System.Drawing.Graphics]::FromImage($bmp); $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'
        & $draw[$name] $g $s
        $g.Dispose(); $ms = New-Object System.IO.MemoryStream; $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        , @($s, $ms.ToArray())
    }
    $dir = "$root\$name\Assets"
    [System.IO.File]::WriteAllBytes("$dir\app.png", $frames[-1][1])
    $bw = New-Object System.IO.BinaryWriter ([System.IO.File]::Create("$dir\app.ico"))
    $bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$frames.Count)
    $off = 6 + 16 * $frames.Count
    foreach ($f in $frames) { $d = [byte]($f[0] % 256); $bw.Write($d); $bw.Write($d); $bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]32); $bw.Write([uint32]$f[1].Length); $bw.Write([uint32]$off); $off += $f[1].Length }
    foreach ($f in $frames) { $bw.Write([byte[]]$f[1]) }
    $bw.Close()
}
