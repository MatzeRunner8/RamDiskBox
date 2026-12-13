# Warnung bei fast vollem Laufwerk und Netzwerkfreigabe in der Statuszeile (seit 1.7.3).
# Testinstanz (RDB_INSTANCE=dev, startet und beendet sich selbst; nutzt nur Y:). Liest die Statuszeile der
# Oberflaeche (WM_GETTEXT = Teil 0). Die Warnung erscheint dabei auch als Hinweis im Infobereich.
# Prueft: Freigabe aus [Shares.Y] in LIST und Statuszeile, "fast voll" ab 90 %, "voll" ab 98 %, keine
# Wiederholung bei gleichbleibender Belegung, erneute Warnung nach Leeren und Wiederauffuellen.
param([string]$Shot = '')   # optional: Bildschirmfoto der Einstellungen (PNG)
$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '..' | Resolve-Path | Select-Object -ExpandProperty Path
$bin = "$root\build\bin"; $ctl = "$bin\rdbctl.exe"
$env:RDB_INSTANCE = 'dev'; $env:RDB_LANG = 'de'
if (Test-Path Y:\) { throw "Y: belegt" }
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public class FW {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string t);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string t);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  public static string Text(IntPtr h) { var sb = new StringBuilder(1024); SendMessageW(h, 0x000D, (IntPtr)1024, sb); return sb.ToString(); }
}
"@
[FW]::SetProcessDPIAware() | Out-Null
$fails = 0
function Check([string]$name, [bool]$ok) { if ($ok) { "OK     $name" } else { "FEHLER $name"; $script:fails++ } }

# Freigabe "vortaeuschen": im Dienstmodus pflegt der Dienst [Shares.<L>] selbst; portabel bleibt der Abschnitt stehen
$ini = "$bin\RamDiskBox.ini"
foreach ($f in 'RamDiskBox.ini', 'RamDiskBoxGui.ini', 'RamDiskBox.log') { $p = Join-Path $bin $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }
"[Shares.Y]`r`nRDBTEST=1|0|4294967295|0|Y:\||`r`n" | Set-Content -Encoding Unicode $ini
"[GUI]`r`nLanguage=de`r`nTheme=dark`r`nTrayClose=1`r`nStartMinimized=0`r`n" | Set-Content -Encoding Unicode "$bin\RamDiskBoxGui.ini"

$h = Start-Process "$bin\RamDiskBoxSvc.exe" -ArgumentList run -WindowStyle Hidden -PassThru; Start-Sleep -Seconds 2
$g = $null
try {
    & $ctl create Y 64M label=RDBFullTest noauto nosave | Out-Null
    $lbl = try { ([IO.DriveInfo]'Y').VolumeLabel } catch { '' }
    if ($lbl -ne 'RDBFullTest') { throw "Y: nicht als Testlaufwerk eingehaengt ($lbl)" }
    $g = Start-Process "$bin\RamDiskBox.exe" -PassThru
    Start-Sleep -Seconds 4
    $main = [FW]::FindWindowW("RamDiskBoxMainWnd.dev", [NullString]::Value)
    $sb = [FW]::FindWindowExW($main, [IntPtr]::Zero, 'msctls_statusbar32', [NullString]::Value)
    Check "Hauptfenster und Statuszeile gefunden" ($main -ne [IntPtr]::Zero -and $sb -ne [IntPtr]::Zero)
    $t = [FW]::Text($sb); "INFO   Statuszeile: $t"
    Check "Statuszeile nennt die Freigabe" ($t -match [regex]::Escape("freigegeben als \\$env:COMPUTERNAME\RDBTEST"))

    function Fill([long]$bytes) {
        $p = 'Y:\fill.bin'
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force }
        if ($bytes -gt 0) { $fs = [IO.File]::Create($p); $fs.SetLength($bytes); $buf = New-Object byte[] (1MB); (New-Object Random 1).NextBytes($buf); $left = $bytes; while ($left -gt 0) { $n = [Math]::Min($left, $buf.Length); $fs.Write($buf, 0, $n); $left -= $n }; $fs.Close() }
    }
    function WaitStatus([string]$pattern, [int]$sec = 8) {
        $end = (Get-Date).AddSeconds($sec)
        while ((Get-Date) -lt $end) { $s = [FW]::Text($sb); if ($s -match $pattern) { return $s }; Start-Sleep -Milliseconds 300 }
        return [FW]::Text($sb)
    }
    $cap = 64MB
    Fill ([long]($cap * 0.50)); Start-Sleep -Seconds 3
    $t = [FW]::Text($sb); Check "50 %: keine Warnung" ($t -notmatch 'voll')
    Fill ([long]($cap * 0.93))
    $t = WaitStatus 'fast voll'; "INFO   $t"
    Check "93 %: Warnung 'fast voll' mit Prozent" ($t -match 'Laufwerk Y: ist fast voll: 9\d %')
    Start-Sleep -Seconds 7   # Meldung laeuft nach 6 s ab
    $t = [FW]::Text($sb); Check "93 % bleibt: keine neue Warnung" ($t -notmatch 'voll')
    Fill ([long]($cap * 0.985))
    $t = WaitStatus 'ist voll'; "INFO   $t"
    Check "98,5 %: Warnung 'voll'" ($t -match 'Laufwerk Y: ist voll')
    if ($Shot) {
        Start-Sleep -Seconds 2
        Add-Type -AssemblyName System.Windows.Forms
        $scr = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
        $bmp = New-Object System.Drawing.Bitmap 760, 420
        $gr = [System.Drawing.Graphics]::FromImage($bmp); $gr.CopyFromScreen($scr.Right - 760, $scr.Bottom - 420, 0, 0, $bmp.Size); $gr.Dispose()
        $bmp.Save(($Shot -replace '\.png$', '-toast.png'), [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    }
    Start-Sleep -Seconds 7
    Fill 0; Start-Sleep -Seconds 3
    Fill ([long]($cap * 0.93))
    $t = WaitStatus 'fast voll'; Check "nach Leeren erneut gewarnt" ($t -match 'ist fast voll')

    if ($Shot) {
        [FW]::PostMessageW($main, 0x0111, [IntPtr]40010, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Seconds 2
        $d = [FW]::FindWindowW('#32770', 'Einstellungen')
        Check "Einstellungen geoeffnet" ($d -ne [IntPtr]::Zero)
        $r = New-Object FW+RECT; [FW]::GetWindowRect($d, [ref]$r) | Out-Null
        [FW]::SetWindowPos($d, [IntPtr](-1), 0, 0, 0, 0, 0x0003) | Out-Null; Start-Sleep -Milliseconds 1200
        $bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
        $gr = [System.Drawing.Graphics]::FromImage($bmp); $gr.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size); $gr.Dispose()
        $bmp.Save($Shot, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        [FW]::PostMessageW($d, 0x0111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Seconds 1
    }
} finally {
    if ($g -and -not $g.HasExited) { Stop-Process -Id $g.Id -Force }
    & $ctl delete Y force discard | Out-Null; & $ctl quit 2>$null | Out-Null; Start-Sleep -Seconds 1
    if (-not $h.HasExited) { Stop-Process -Id $h.Id -Force }
    $left = Get-Content -LiteralPath $ini -ErrorAction SilentlyContinue | Select-String 'Shares\.Y'
    foreach ($f in 'RamDiskBox.ini', 'RamDiskBoxGui.ini', 'RamDiskBox.log') { $p = Join-Path $bin $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }
}
Check "Entfernen des Laufwerks vergisst [Shares.Y]" (-not $left)
"Fehler gesamt: $fails"
exit $fails
