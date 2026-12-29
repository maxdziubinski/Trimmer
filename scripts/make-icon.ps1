# Draws src\app.ico: a waveform between two trim handles. Only needed to change the icon.
Add-Type -AssemblyName System.Drawing
$out = Join-Path $PSScriptRoot '..\src\app.ico'
$pngs = foreach ($s in 16, 20, 24, 32, 48, 256) {
    $b = New-Object Drawing.Bitmap $s, $s
    $g = [Drawing.Graphics]::FromImage($b); $g.SmoothingMode = 'AntiAlias'
    $k = $s / 32.0
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $r = 7 * $k; $e = $s - 1
    $p.AddArc(0, 0, $r, $r, 180, 90); $p.AddArc($e - $r, 0, $r, $r, 270, 90); $p.AddArc($e - $r, $e - $r, $r, $r, 0, 90); $p.AddArc(0, $e - $r, $r, $r, 90, 90); $p.CloseFigure()
    $g.FillPath((New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 24, 38, 52))), $p)
    $w = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 76, 194, 255))
    $i = 0
    foreach ($h in 8, 16, 11, 5) { $x = (10 + $i * 3.4) * $k; $g.FillRectangle($w, [single]$x, [single](($s - $h * $k) / 2), [single](2 * $k), [single]($h * $k)); $i++ }
    $y = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 255, 200, 87))
    foreach ($x in 5, 25) { $g.FillRectangle($y, [single]($x * $k), [single](5 * $k), [single](2.2 * $k), [single](22 * $k)) }
    $g.Dispose()
    $m = New-Object IO.MemoryStream; $b.Save($m, [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
    , @($s, $m.ToArray())
}
$f = [IO.File]::Create($out); $bw = New-Object IO.BinaryWriter $f
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$pngs.Count)
$o = 6 + 16 * $pngs.Count
foreach ($p in $pngs) { $d = [byte]($p[0] % 256); $bw.Write($d); $bw.Write($d); $bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]32); $bw.Write([uint32]$p[1].Length); $bw.Write([uint32]$o); $o += $p[1].Length }
foreach ($p in $pngs) { $bw.Write([byte[]]$p[1]) }
$bw.Close()
