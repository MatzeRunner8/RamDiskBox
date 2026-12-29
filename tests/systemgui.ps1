# Oberflaeche mit echten Systemeinstellungen: TEMP/TMP in der Registry, Kontrastdesign, Bildschirmfotos.
# AENDERT HKCU\Environment UND DAS DESIGN. Nur in einer entbehrlichen Windows-Testumgebung (VM), in der angemeldeten
# Sitzung:  tests\systemgui.ps1 -SystemAendern [-Shots Ordner] [-Setup Datei]
# Eigene portable Testinstanz, Laufwerke U: bis Z:. -Setup: Installation "nur fuer mich", waehrend diese Instanz samt
# Oberflaeche laeuft (der Dienst darf dann nicht eingerichtet sein); sie wird danach wieder entfernt.
param([string]$Shots = '', [string]$Setup = '', [switch]$SystemAendern)
if (-not $SystemAendern) { throw 'Aendert TEMP/TMP und das Windows-Design. Nur in einer Testumgebung und mit -SystemAendern starten.' }
. "$PSScriptRoot\testenv.ps1"
New-TestEnv 'systemgui' @('U', 'V', 'W', 'X', 'Y', 'Z')
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing @"
using System; using System.Drawing; using System.Runtime.InteropServices;
public class SG {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct HC { public int cb; public int flags; public IntPtr scheme; }
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, UIntPtr e);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string t);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern bool SystemParametersInfoW(uint a, uint b, ref HC c, uint f);
  [DllImport("user32.dll")] public static extern int GetSysColor(int i);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hh, uint f);
  public static bool Contrast(bool on, string scheme) { var h = new HC(); h.cb = Marshal.SizeOf(typeof(HC)); h.flags = on ? 1 : 0; h.scheme = Marshal.StringToHGlobalUni(scheme); return SystemParametersInfoW(0x43, (uint)h.cb, ref h, 3); }
  public static Bitmap Shot(IntPtr h) { RECT r; GetWindowRect(h, out r); var b = new Bitmap(r.R - r.L, r.B - r.T); using (var g = Graphics.FromImage(b)) { IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); } return b; }
}
"@
[SG]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null
$key = 'HKCU:\Environment'
function Env-Val([string]$n) { $k = Get-Item $key; if ($k.GetValueNames() -notcontains $n) { return '(fehlt)' }; "$($k.GetValueKind($n)):$($k.GetValue($n, '', 'DoNotExpandEnvironmentNames'))" }
function Set-Env([string]$n, $v, [string]$t) { if ($null -eq $v) { Remove-ItemProperty $key $n -ErrorAction SilentlyContinue } else { New-ItemProperty $key $n -Value $v -PropertyType $t -Force | Out-Null } }
function Wait-Win([string]$title, [int]$s = 15) { $script:w = [IntPtr]::Zero; $null = Wait-Until { $script:w = [RdbWin]::Find($GuiProc.Id, '#32770', $title); $script:w -ne [IntPtr]::Zero } $s; Start-Sleep -Milliseconds 300; $script:w }
function Press($h, [int]$id) { [SG]::PostMessageW($h, 0x0111, [IntPtr]$id, [SG]::GetDlgItem($h, $id)) | Out-Null; Start-Sleep -Milliseconds 400 }
# Meldungen bestaetigen (OK bzw. Ja), Texte zurueckgeben
function Confirm-Boxes([int]$max = 4) { $t = @(); for ($i = 0; $i -lt $max; $i++) { $b = Wait-Win 'RamDiskBox' 3; if ($b -eq [IntPtr]::Zero) { break }; $t += [RdbWin]::Texts($b); foreach ($id in 6, 1, 2) { if ([SG]::GetDlgItem($b, $id) -ne [IntPtr]::Zero) { Press $b $id; break } } }; $t -join ' // ' }
function Open-Cmd([int]$cmd, [string]$title) { [SG]::PostMessageW($main, 0x0111, [IntPtr]$cmd, [IntPtr]::Zero) | Out-Null; $d = Wait-Win $title; if ($d -eq [IntPtr]::Zero) { throw "Dialog '$title' nicht gefunden" }; $d }
function Col([int]$i) { [int][SG]::SendMessageW($lv, 0x101D, [IntPtr]$i, [IntPtr]::Zero) }   # Spaltenbreite
# Hauptfenster: wie es ist, mit ausgewaehlter Zeile und Mauszeiger ueber einer anderen, beim und nach dem Ziehen einer
# Spalte mit der Maus, so klein wie moeglich mit Bildlaufleiste, darin nach unten gerollt; danach wieder in der alten
# Groesse. Dazu die Cache-Liste mit und ohne Auswahl und der Laufwerksdialog.
function Shoot([string]$theme) {
    $z = $dpi / 96; $r = New-Object SG+RECT; [SG]::GetWindowRect($main, [ref]$r) | Out-Null
    [SG]::SetCursorPos(5, $r.B + 20) | Out-Null; Start-Sleep -Milliseconds 300
    $null = Save-Shot $main "haupt-$theme-$dpi"
    [SG]::SendMessageW($lv, 7, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # WM_SETFOCUS
    foreach ($i in 1..2) { [SG]::SendMessageW($lv, 0x0100, [IntPtr]0x28, [IntPtr]1) | Out-Null }   # Pfeil nach unten
    $q = New-Object SG+RECT; [SG]::GetWindowRect($lv, [ref]$q) | Out-Null
    [SG]::SetCursorPos($q.L + [int](120 * $z), $q.T + [int](40 * $z)) | Out-Null; Start-Sleep -Milliseconds 700
    $null = Save-Shot $main "haupt-$theme-auswahl-$dpi"
    # Spalte Bezeichnung mit der Maus breiter ziehen, Doppelklick auf die Grenze stellt sie zurueck
    $h = New-Object SG+RECT; [SG]::GetWindowRect([SG]::SendMessageW($lv, 0x101F, [IntPtr]::Zero, [IntPtr]::Zero), [ref]$h) | Out-Null
    $was = Col 1; $sum = (0..5 | ForEach-Object { Col $_ } | Measure-Object -Sum).Sum; $x = $h.L + (Col 0) + $was - 2; $y = [int](($h.T + $h.B) / 2)
    [SG]::SetWindowPos($main, [IntPtr](-1), 0, 0, 0, 0, 0x13) | Out-Null   # waehrenddessen ueber allen Fenstern
    [SG]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 200; [SG]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero)
    foreach ($k in 1..6) { [SG]::SetCursorPos($x + [int](10 * $z * $k), $y) | Out-Null; Start-Sleep -Milliseconds 60 }
    $null = Save-Shot $main "haupt-$theme-ziehen-$dpi"; [SG]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 700
    $now = Col 1; $sum2 = (0..5 | ForEach-Object { Col $_ } | Measure-Object -Sum).Sum; $null = Save-Shot $main "haupt-$theme-gezogen-$dpi"
    $x = $h.L + (Col 0) + $now - 2; [SG]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 200
    foreach ($f in 2, 4, 2, 4) { [SG]::mouse_event($f, 0, 0, 0, [UIntPtr]::Zero) }; Start-Sleep -Milliseconds 700
    # Bei 100 % ist Platz fuer die gewuenschte Breite; passt das Fenster kaum auf den Bildschirm, zaehlt nur: nicht schmaler
    $good = if ($dpi -eq 96) { [Math]::Abs($now - $was - 60) -le 3 } else { $now -ge $was }
    Check "$($theme): Spalte gezogen ($was -> $now, zurueck auf $(Col 1)), Liste bleibt genau gefuellt ($sum = $sum2)" ($good -and $sum -eq $sum2 -and (Col 1) -eq $was)
    [SG]::SetWindowPos($main, [IntPtr](-2), 0, 0, 0, 0, 0x13) | Out-Null; [SG]::SetCursorPos(5, $r.B + 20) | Out-Null
    [SG]::SetWindowPos($main, [IntPtr]::Zero, 0, 0, [int](640 * $z), 50, 0x16) | Out-Null; Start-Sleep -Milliseconds 800
    $null = Save-Shot $main "haupt-$theme-klein-$dpi"
    $n = [int][SG]::SendMessageW($lv, 0x1028, [IntPtr]::Zero, [IntPtr]::Zero); Check "$($theme): kleinstes Fenster zeigt $n von 6 Zeilen" ($n -ge 2 -and $n -lt 6)
    [SG]::SendMessageW($lv, 0x0115, [IntPtr]7, [IntPtr]::Zero) | Out-Null; Start-Sleep -Milliseconds 400; $null = Save-Shot $main "haupt-$theme-unten-$dpi"
    Check "$($theme): bis zum Ende gerollt" ([int][SG]::SendMessageW($lv, 0x1027, [IntPtr]::Zero, [IntPtr]::Zero) + $n -ge 6)
    [SG]::SendMessageW($lv, 0x0115, [IntPtr]6, [IntPtr]::Zero) | Out-Null
    [SG]::SetWindowPos($main, [IntPtr]::Zero, 0, 0, $r.R - $r.L, $r.B - $r.T, 0x16) | Out-Null; Start-Sleep -Milliseconds 500
    [SG]::SendMessageW($lv, 0x0100, [IntPtr]0x26, [IntPtr]1) | Out-Null; Start-Sleep -Milliseconds 300   # Pfeil nach oben: V:, eingehaengt
    $d = Open-Cmd 40002 ''; $null = Save-Shot $d "laufwerk-$theme-$dpi"; Press $d 2
    $d = Open-Cmd 40021 'Cache verlagern'; $cl = [SG]::FindWindowExW($d, [IntPtr]::Zero, 'SysListView32', $null)
    $null = Save-Shot $d "cache-$theme-$dpi"
    [SG]::SendMessageW($cl, 7, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null; [SG]::SendMessageW($cl, 0x0100, [IntPtr]0x28, [IntPtr]1) | Out-Null; Start-Sleep -Milliseconds 400
    $null = Save-Shot $d "cache-$theme-auswahl-$dpi"; Press $d 2
}
function Save-Shot($h, [string]$name) { $b = [SG]::Shot($h); if ($Shots) { $b.Save("$Shots\$name.png") }; $b }
$orig = @{ TEMP = (Env-Val 'TEMP'); TMP = (Env-Val 'TMP') }
"INFO   vorher: TEMP=$($orig.TEMP) TMP=$($orig.TMP)"
Set-TestGuiIni 'Theme=light;TrayClose=0;StartMinimized=0;WarnFull=0'
if ($Shots) { New-Item -ItemType Directory -Force $Shots | Out-Null }
try {
    Start-TestHost
    & $Ctl create U 128M label=Temp noauto nosave compress=fast | Out-Null; Assert-Drive U Temp
    & $Ctl create V 64M label=Zwei noauto nosave | Out-Null; Assert-Drive V Zwei
    & $Ctl create W 64M label=Drei noauto nosave | Out-Null; & $Ctl dismount W | Out-Null
    & $Ctl create X 64M label=Vier noauto nosave compress=max | Out-Null
    & $Ctl create Y 64M label=Lange_Bezeichnung_mit_32_Zeichen noauto nosave | Out-Null
    & $Ctl create Z 64M label=Letztes noauto nosave | Out-Null; & $Ctl dismount Z | Out-Null
    [IO.File]::WriteAllBytes('U:\a.bin', (New-Object byte[] 40MB))
    $main = Start-TestGui
    # TEMP/TMP in der echten Registry: verschiedene Werte und Typen, danach ein fehlender Wert
    $cases = @(@('%USERPROFILE%\AppData\Local\Temp', 'ExpandString', 'C:\eigen tmp', 'String'), @('C:\nur-temp', 'String', $null, ''))
    foreach ($c in $cases) {
        Set-Env TEMP $c[0] $c[1]; Set-Env TMP $c[2] $c[3]; $t0 = Env-Val TEMP; $m0 = Env-Val TMP
        $d = Open-Cmd 40009 ''; $cb = [SG]::GetDlgItem($d, 3001)
        $i = [int][SG]::SendMessageW($cb, 0x014C, [IntPtr](-1), 'U:'); if ($i -ge 0) { [SG]::SendMessageW($cb, 0x014E, [IntPtr]$i, [IntPtr]::Zero) | Out-Null }
        Press $d 1; "INFO   $(Confirm-Boxes)"
        Check "umgeleitet: $(Env-Val TEMP), $(Env-Val TMP)" ((Env-Val TEMP) -like '*:U:\Temp' -and (Env-Val TMP) -like '*:U:\Temp' -and (Test-Path 'U:\Temp'))
        $d = [RdbWin]::Find($GuiProc.Id, '#32770', ''); if ($d -eq [IntPtr]::Zero) { $d = Open-Cmd 40009 '' }
        Press $d 3004; "INFO   $(Confirm-Boxes)"
        Check "zurueckgesetzt: $(Env-Val TEMP), $(Env-Val TMP)" ((Env-Val TEMP) -eq $t0 -and (Env-Val TMP) -eq $m0)
        $d = [RdbWin]::Find($GuiProc.Id, '#32770', ''); if ($d -ne [IntPtr]::Zero) { Press $d 2 }
    }
    # Kontrastdesign im laufenden Betrieb ein- und ausschalten
    $lv = [SG]::FindWindowExW($main, [IntPtr]::Zero, 'SysListView32', $null)
    $dpi = [SG]::GetDpiForWindow($main); "INFO   Skalierung $([int]($dpi / 0.96)) %"
    Shoot 'hell'
    Check 'Kontrastdesign eingeschaltet' ([SG]::Contrast($true, 'High Contrast Black')); Start-Sleep 4
    $bg = [SG]::GetSysColor(5); $fg = [SG]::GetSysColor(8)
    $lb = [int][SG]::SendMessageW($lv, 0x1000, [IntPtr]::Zero, [IntPtr]::Zero); $lf = [int][SG]::SendMessageW($lv, 0x1023, [IntPtr]::Zero, [IntPtr]::Zero)
    Check ('Liste nimmt die Systemfarben: Grund {0:X6}, Schrift {1:X6}' -f $lb, $lf) ($lb -eq $bg -and $lf -eq $fg)
    Shoot 'kontrast'
    Check 'Kontrastdesign ausgeschaltet' ([SG]::Contrast($false, 'High Contrast Black')); Start-Sleep 4
    $null = Save-Shot $main "haupt-hell-danach-$dpi"; $lb = [int][SG]::SendMessageW($lv, 0x1000, [IntPtr]::Zero, [IntPtr]::Zero)
    Check ('danach wieder normale Farben (Grund {0:X6})' -f $lb) ($lb -eq [SG]::GetSysColor(5) -and $lb -ne 0)
    Stop-Process -Id $GuiProc.Id -Force; $GuiProc.WaitForExit(); $script:GuiProc = $null
    Set-TestGuiIni 'Theme=dark;TrayClose=0;StartMinimized=0;WarnFull=0'; $main = Start-TestGui
    $lv = [SG]::FindWindowExW($main, [IntPtr]::Zero, 'SysListView32', $null); Shoot 'dunkel'
    if ($Setup) {
        # Installation "nur fuer mich", waehrend Testinstanz und Oberflaeche laufen; das Image von V: ist zuerst gesperrt
        $inst = "$Work\inst"; $img = "$Work\V.img"
        function Run-Setup([string]$exe, [string]$a) { $p = Start-Process $exe -ArgumentList $a -PassThru; $null = $p.Handle; if (-not $p.WaitForExit(120000)) { return -999 }; $p.ExitCode }
        function Gui-From([string]$dir) { @(Get-Process RamDiskBox -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$dir\RamDiskBox.exe" }) }
        & $Ctl update V save "image=$img" | Out-Null; & $Ctl save V | Out-Null; 'nach dem Speichern' | Set-Content 'V:\neu.txt'
        $was = $GuiProc.Id; $lock = [IO.File]::Open($img, 'Open', 'Read', 'Read'); $rc = Run-Setup $Setup "/quiet /user /dir=$inst"; $lock.Close()
        $null = Wait-Until { (Gui-From $Bin).Count -eq 1 } 10; $g = Gui-From $Bin
        Check "Setup bei gesperrtem Image ($rc): Instanz laeuft mit vollem Inhalt weiter" ($rc -eq 1 -and -not $HostProc.HasExited -and (Get-Content 'V:\neu.txt') -eq 'nach dem Speichern')
        Check 'die beendete Oberflaeche ist wieder da' ($g.Count -eq 1 -and $g[0].Id -ne $was)
        if ($g.Count -eq 1) { $script:GuiProc = $g[0] }
        $rc = Run-Setup $Setup "/quiet /user /dir=$inst"; $null = Wait-Until { (Gui-From $inst).Count -eq 1 } 10
        Check "Setup ($rc): Instanz beendet, Image gespeichert, neue Oberflaeche offen" ($rc -eq 0 -and $HostProc.HasExited -and -not (Test-Path 'V:\') -and (Gui-From $inst).Count -eq 1 -and (Gui-From $Bin).Count -eq 0)
        Start-Sleep 3
        $rc = Run-Setup "$inst\Uninstall.exe" '/uninstall /quiet /purge'
        Check "wieder entfernt ($rc)" ($rc -eq 0 -and (Wait-Until { -not (Test-Path -LiteralPath $inst) } 20) -and (Gui-From $inst).Count -eq 0)
    }
    Test-Hook
} catch { Write-TestAbort $_ } finally {
    [SG]::Contrast($false, 'High Contrast Black') | Out-Null
    foreach ($n in 'TEMP', 'TMP') { if ($orig[$n] -eq '(fehlt)') { Set-Env $n $null '' } else { $p = $orig[$n].Split(':', 2); Set-Env $n $p[1] $p[0] } }
    Remove-TestEnv
}
exit (Get-TestExit)
