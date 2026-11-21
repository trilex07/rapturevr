# E045: prepares the VR panel art (user-supplied PNGs) for src/vr_panel.cpp.
# Input: assets/ui/src/*.png (originals, kept as supplied). Output: assets/ui/*.png (cropped, cleaned, resized).
# Cleaning: pixels with alpha below a threshold become fully transparent (removes the red/yellow matting fringe),
# semi-transparent glow pixels get the panel gold instead of their fringe colour.
param([string]$Root = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class UiArt {
    static byte[] Bytes(Bitmap b, out BitmapData d) {
        d = b.LockBits(new Rectangle(0, 0, b.Width, b.Height), ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
        var a = new byte[d.Stride * b.Height]; Marshal.Copy(d.Scan0, a, 0, a.Length); return a;
    }
    static void Put(Bitmap b, BitmapData d, byte[] a) { Marshal.Copy(a, 0, d.Scan0, a.Length); b.UnlockBits(d); }
    public static Bitmap Load(string path) {
        using (var src = new Bitmap(path)) {
            var b = new Bitmap(src.Width, src.Height, PixelFormat.Format32bppArgb);
            using (var g = Graphics.FromImage(b)) g.DrawImage(src, 0, 0, src.Width, src.Height);
            return b;
        }
    }
    // alpha < cut -> 0; alpha < glowBelow -> colour replaced by (r,g,b) keeping alpha (fringe removal)
    public static void Clean(Bitmap b, int cut, int glowBelow, int r, int g, int bl) {
        BitmapData d; var a = Bytes(b, out d);
        for (int i = 0; i < a.Length; i += 4) {
            int al = a[i + 3];
            if (al < cut) { a[i] = a[i + 1] = a[i + 2] = a[i + 3] = 0; continue; }
            if (al < glowBelow) { a[i] = (byte)bl; a[i + 1] = (byte)g; a[i + 2] = (byte)r; }
        }
        Put(b, d, a);
    }
    // Bounding box of pixels with alpha >= minAlpha inside rect.
    public static Rectangle Bounds(Bitmap b, Rectangle r, int minAlpha) {
        BitmapData d; var a = Bytes(b, out d);
        int x0 = int.MaxValue, y0 = int.MaxValue, x1 = -1, y1 = -1;
        for (int y = r.Top; y < r.Bottom; ++y) for (int x = r.Left; x < r.Right; ++x)
            if (a[y * d.Stride + x * 4 + 3] >= minAlpha) { if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y; }
        b.UnlockBits(d);
        return x1 < 0 ? Rectangle.Empty : Rectangle.FromLTRB(x0, y0, x1 + 1, y1 + 1);
    }
    public static Bitmap Crop(Bitmap b, Rectangle r, int w, int h) {
        var o = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(o)) {
            g.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = System.Drawing.Drawing2D.PixelOffsetMode.HighQuality;
            g.CompositingMode = System.Drawing.Drawing2D.CompositingMode.SourceCopy;
            using (var ia = new ImageAttributes()) {
                ia.SetWrapMode(System.Drawing.Drawing2D.WrapMode.TileFlipXY);
                g.DrawImage(b, new Rectangle(0, 0, w, h), r.X, r.Y, r.Width, r.Height, GraphicsUnit.Pixel, ia);
            }
        }
        return o;
    }
}
'@
$src = Join-Path $Root 'assets\ui\src'
$out = Join-Path $Root 'assets\ui'
function Save($bmp, $name) { $bmp.Save((Join-Path $out $name), [System.Drawing.Imaging.ImageFormat]::Png); "{0} {1}x{2}" -f $name, $bmp.Width, $bmp.Height }
function Plate($file, $name, $cut, $glow, $maxW) {
    $b = [UiArt]::Load((Join-Path $src $file))
    [UiArt]::Clean($b, $cut, $glow, 240, 190, 110)
    $r = [UiArt]::Bounds($b, (New-Object System.Drawing.Rectangle 0, 0, $b.Width, $b.Height), 24)
    $w = [Math]::Min($maxW, $r.Width); $h = [int]([Math]::Round($r.Height * $w / $r.Width))
    Save ([UiArt]::Crop($b, $r, $w, $h)) $name
}
# Panel body background (opaque, 4:3): fitted to the body rect 1152 x 838 by the renderer; stored at 2x-ish.
$bg = [UiArt]::Load((Join-Path $src 'panel_bg.png'))
Save ([UiArt]::Crop($bg, (New-Object System.Drawing.Rectangle 0, 0, $bg.Width, $bg.Height), 1448, 1086)) 'panel_bg.png'
Plate 'header.png' 'header.png' 40 0 2060
Plate 'button_normal.png' 'button_normal.png' 40 0 1124
Plate 'button_hover.png' 'button_hover.png' 40 0 1168
Plate 'button_selected.png' 'button_selected.png' 60 170 1116
Plate 'button_accent.png' 'button_accent.png' 60 170 1212
# Controllers (Controls page): fringe on the white shell edges -> cut harder, no recolour.
$c = [UiArt]::Load((Join-Path $src 'controllers.png'))
[UiArt]::Clean($c, 110, 0, 0, 0, 0)
$cr = [UiArt]::Bounds($c, (New-Object System.Drawing.Rectangle 0, 0, $c.Width, $c.Height), 24)
Save ([UiArt]::Crop($c, $cr, 1200, [int][Math]::Round($cr.Height * 1200 / $cr.Width))) 'controllers.png'
# Icons: 2 rows x 5 on one sheet.
$names = @('walk', 'turn', 'snap', 'eye', 'screen', 'recentre', 'sharpen', 'vignette', 'controls', 'reset')
$sheet = [UiArt]::Load((Join-Path $src 'icons.png'))
[UiArt]::Clean($sheet, 40, 0, 0, 0, 0)
$colW = $sheet.Width / 5; $rows = @(@(150, 500), @(520, 880))
for ($i = 0; $i -lt 10; ++$i) {
    $col = $i % 5; $row = [Math]::Floor($i / 5)
    $cell = New-Object System.Drawing.Rectangle ([int]($col * $colW)), $rows[$row][0], ([int]$colW), ($rows[$row][1] - $rows[$row][0])
    $r = [UiArt]::Bounds($sheet, $cell, 40)
    $side = [Math]::Max($r.Width, $r.Height) + 16
    $sq = New-Object System.Drawing.Rectangle ([int]($r.X + $r.Width / 2 - $side / 2)), ([int]($r.Y + $r.Height / 2 - $side / 2)), $side, $side
    Save ([UiArt]::Crop($sheet, $sq, 128, 128)) ("icon_" + $names[$i] + ".png")
}
