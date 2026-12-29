# Warnung bei fast vollem Laufwerk und Netzwerkfreigabe in der Statuszeile (seit 1.7.3).
# Eigene Testinstanz (startet und beendet sich selbst; nutzt nur Y:). Liest die Statuszeile der
# Oberflaeche (WM_GETTEXT = Teil 0). Die Warnung erscheint dabei auch als Hinweis im Infobereich.
# Prueft: "fast voll" ab 90 %, "voll" ab 98 %, keine Wiederholung bei gleichbleibender Belegung, erneute Warnung nach
# Leeren und Wiederauffuellen. Freigaben stellt nur der Dienst wieder her: portabel wird keine angekuendigt; gegen einen
# nachgestellten Dienst (dieselbe Antwort auf LIST, um Freigaben ergaenzt) nennt die Statuszeile ausstehende und vorhandene.
param([string]$Shot = '')   # optional: Bildschirmfoto der Einstellungen (PNG)
. "$PSScriptRoot\testenv.ps1"
New-TestEnv 'fullwarn' @('Y')
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Core @"
using System; using System.IO; using System.IO.Pipes; using System.Text; using System.Threading; using System.Runtime.InteropServices;
public class FW {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string t);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  public static string Text(IntPtr h) { var sb = new StringBuilder(1024); SendMessageW(h, 0x000D, (IntPtr)1024, sb); return sb.ToString(); }
}
public class FakeSvc {
  public static volatile string Reply = "";
  static string Receive(PipeStream p) { var m = new MemoryStream(); var b = new byte[65536]; do { int n = p.Read(b, 0, b.Length); if (n == 0) break; m.Write(b, 0, n); } while (!p.IsMessageComplete); return Encoding.Unicode.GetString(m.ToArray()); }
  static void Send(PipeStream p, string t) { var b = Encoding.Unicode.GetBytes(t); p.Write(b, 0, b.Length); }
  public static string Ask(string pipe, string msg) { using (var p = new NamedPipeClientStream(".", pipe, PipeDirection.InOut)) { p.Connect(5000); p.ReadMode = PipeTransmissionMode.Message; Send(p, msg); return Receive(p); } }
  public static void Start(string pipe) {
    for (int i = 0; i < 2; i++) { var t = new Thread(delegate() { while (true) try { using (var p = new NamedPipeServerStream(pipe, PipeDirection.InOut, 4, PipeTransmissionMode.Message)) {
      p.WaitForConnection(); Send(p, Receive(p).StartsWith("LIST") ? Reply : "ERR\nmessage=nachgestellt\n"); p.WaitForPipeDrain(); } } catch (IOException) {} }); t.IsBackground = true; t.Start(); }
  }
}
"@
[FW]::SetProcessDPIAware() | Out-Null
# Freigabe "vortaeuschen": im Dienstmodus pflegt der Dienst [Shares.<L>] selbst; portabel bleibt der Abschnitt stehen
$ini = "$Bin\RamDiskBox.ini"
"[Shares.Y]`r`nRDBTEST=1|0|4294967295|0|Y:\||`r`n" | Set-Content -Encoding Unicode $ini
Set-TestGuiIni 'Theme=dark;TrayClose=1;StartMinimized=0'
try {
    Start-TestHost
    & $Ctl create Y 64M label=RDBFullTest noauto nosave | Out-Null
    Assert-Drive Y RDBFullTest
    $main = Start-TestGui
    $sb = [FW]::FindWindowExW($main, [IntPtr]::Zero, 'msctls_statusbar32', [NullString]::Value)
    Check "Hauptfenster und Statuszeile gefunden" ($main -ne [IntPtr]::Zero -and $sb -ne [IntPtr]::Zero)
    $t = [FW]::Text($sb); "INFO   Statuszeile: $t"
    # RDBTEST steht nur in der INI, Windows kennt sie nicht, und eine portable Instanz stellt sie auch nicht wieder her
    Check "portabel: keine Freigabe in der Statuszeile" ($t -match '^Y: ' -and $t -notmatch 'RDBTEST|Freigabe|freigegeben')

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
        $d = [RdbWin]::Find($GuiProc.Id, '#32770', 'Einstellungen')
        Check "Einstellungen geoeffnet" ($d -ne [IntPtr]::Zero)
        $r = New-Object FW+RECT; [FW]::GetWindowRect($d, [ref]$r) | Out-Null
        [FW]::SetWindowPos($d, [IntPtr](-1), 0, 0, 0, 0, 0x0003) | Out-Null; Start-Sleep -Milliseconds 1200
        $bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
        $gr = [System.Drawing.Graphics]::FromImage($bmp); $gr.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size); $gr.Dispose()
        $bmp.Save($Shot, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        [FW]::PostMessageW($d, 0x0111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Seconds 1
    }
    $pipe = "RamDiskBox.Control.$env:RDB_INSTANCE"; $list = [FakeSvc]::Ask($pipe, "LIST`nlang=de`n")
    & $Ctl delete Y force discard | Out-Null
    $left = Get-Content -LiteralPath $ini | Select-String 'Shares\.Y'
    Check "Entfernen des Laufwerks vergisst [Shares.Y]" (-not $left)
    & $Ctl quit | Out-Null; if (-not $HostProc.WaitForExit(15000)) { throw 'Testinstanz beendet sich nicht' }
    $share = "\\$env:COMPUTERNAME\RDBTEST"; $svc = $list -replace 'mode=portable', 'mode=service'
    [FakeSvc]::Reply = $svc -replace '\[Y\]\n', "[Y]`nshareswaiting=RDBTEST`n"; [FakeSvc]::Start($pipe)
    $t = WaitStatus 'RDBTEST'; Check "Dienst: ausstehende Freigabe ($t)" ($svc -ne $list -and $t -match [regex]::Escape("Freigabe steht noch aus: $share"))
    [FakeSvc]::Reply = $svc -replace '\[Y\]\n', "[Y]`nshares=RDBTEST`n"
    $t = WaitStatus 'freigegeben'; Check "Dienst: vorhandene Freigabe ($t)" ($t -match [regex]::Escape("freigegeben als $share") -and $t -notmatch 'steht noch aus')
    Test-Hook
} catch { Write-TestAbort $_ } finally { Remove-TestEnv }
exit (Get-TestExit)
