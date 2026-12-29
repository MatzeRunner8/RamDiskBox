# Bearbeiten-Dialog und Reaktionsfaehigkeit der Oberflaeche mit dem echten Treiber (eigene Testinstanz, U: und V:).
# Prueft: OK ohne Aenderung laesst eine krumme Groesse bytegenau, Umbenennen U: -> V: behaelt Inhalt und Optionen,
# eingehaengt ist der Buchstabe gesperrt, das Fenster antwortet auch dann, wenn die Hintergrund-Instanz haengt,
# ein Befehl aus dem Infobereich-Menue tut nichts mehr, wenn sich der Zustand inzwischen geaendert hat, und die Spalte
# Bezeichnung laesst sich in breitem und schmalem Fenster ziehen und mit Doppelklick zuruecksetzen.
. "$PSScriptRoot\testenv.ps1"
New-TestEnv 'guiedit' @('U', 'V')
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public class GE {
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
  [DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr h, uint m, IntPtr w, IntPtr l, uint f, uint ms, out IntPtr r);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string t);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hh, uint f);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
  [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
  public static string Text(IntPtr h) { var s = new StringBuilder(512); SendMessageW(h, 0x000D, (IntPtr)512, s); return s.ToString(); }
  public static void SetText(IntPtr h, string t) { SendMessageW(h, 0x000C, IntPtr.Zero, t); }
  public static int Count(IntPtr cb) { return (int)SendMessageW(cb, 0x0146, IntPtr.Zero, (string)null); }
  // Eintrag waehlen und wie ein Mausklick melden (CBN_SELCHANGE)
  public static bool Select(IntPtr dlg, int id, string t) {
    IntPtr cb = GetDlgItem(dlg, id); int i = (int)SendMessageW(cb, 0x0158, (IntPtr)(-1), t);
    if (i < 0) return false;
    SendMessageW(cb, 0x014E, (IntPtr)i, (string)null); SendMessageTimeoutW(dlg, 0x0111, (IntPtr)((1 << 16) | id), cb, 0, 5000, out cb); return true;
  }
  // Wie lange braucht das Fenster fuer eine Antwort? -1 = laenger als ms
  public static long Ping(IntPtr h, uint ms) { IntPtr r; var w = System.Diagnostics.Stopwatch.StartNew(); return SendMessageTimeoutW(h, 0, IntPtr.Zero, IntPtr.Zero, 0, ms, out r) == IntPtr.Zero ? -1 : w.ElapsedMilliseconds; }
}
"@
[GE]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null   # Fenstermasse in echten Pixeln
function Open-Edit {
    [GE]::PostMessageW($main, 0x0111, [IntPtr]40002, [IntPtr]::Zero) | Out-Null
    $script:dlg = [IntPtr]::Zero
    $null = Wait-Until { $script:dlg = [RdbWin]::Find($GuiProc.Id, '#32770', ''); $script:dlg -ne [IntPtr]::Zero }
    if ($script:dlg -eq [IntPtr]::Zero) { throw 'Dialog nicht gefunden' }
    Start-Sleep -Milliseconds 500; $script:dlg
}
function Press-DlgOk($d) { [GE]::PostMessageW($d, 0x0111, [IntPtr]1, [GE]::GetDlgItem($d, 1)) | Out-Null; $null = Wait-Until { [RdbWin]::Find($GuiProc.Id, '#32770', '') -eq [IntPtr]::Zero } }
function Ini-Lines { Get-Content -LiteralPath "$Bin\RamDiskBox.ini" -Encoding Unicode }
Set-TestGuiIni 'Theme=light;TrayClose=0;StartMinimized=0;WarnFull=0'
try {
    Start-TestHost
    & $Ctl create U 40.5M label=RDBEdit noauto "image=$Work\U.img" autosave=45 "folders=Temp;A B" compress=max | Out-Null; Assert-Drive U RDBEdit
    $data = New-Object byte[] 3000000; (New-Object Random 3).NextBytes($data); [IO.File]::WriteAllBytes('U:\d.bin', $data)
    $main = Start-TestGui
    $d = Open-Edit
    Check 'eingehaengt: nur der eigene Buchstabe waehlbar' ([GE]::Count([GE]::GetDlgItem($d, 1001)) -eq 1)
    "INFO   Groesse im Dialog: $([GE]::Text([GE]::GetDlgItem($d, 1002)))"
    Press-DlgOk $d; Start-Sleep 1
    Check 'OK ohne Aenderung: Groesse bytegenau, Inhalt da' ((Ini-Lines) -contains 'Size=42467328' -and [Linq.Enumerable]::SequenceEqual([byte[]]$data, [IO.File]::ReadAllBytes('U:\d.bin')))
    & $Ctl dismount U | Out-Null; $null = Wait-Until { -not (Test-Path 'U:\') }; Start-Sleep 2
    $before = Ini-Lines | Where-Object { $_ -match '=' -and $_ -notlike 'letter=*' } | Sort-Object
    $d = Open-Edit
    Check 'ausgehaengt: V: waehlbar' ([GE]::Select($d, 1001, 'V:'))
    Press-DlgOk $d
    Check 'umbenannt: V: in der Liste, U: weg' (Wait-Until { $o = & $Ctl list | Out-String; $o -match '(?m)^V: ' -and $o -notmatch '(?m)^U: ' })
    $sec = @(Ini-Lines | Where-Object { $_ -match '^\[Volume\.' })
    $after = Ini-Lines | Where-Object { $_ -match '=' -and $_ -notlike 'letter=*' } | Sort-Object
    foreach ($x in (Compare-Object $before $after)) { "INFO   Unterschied $($x.SideIndicator) $($x.InputObject)" }
    Check "alle Optionen gleich, ein Eintrag ($($sec -join ' '))" ("$sec" -eq '[Volume.V]' -and -not (Compare-Object $before $after))
    & $Ctl mount V | Out-Null; Assert-Drive V RDBEdit
    Check 'Inhalt unter V: unveraendert' ([Linq.Enumerable]::SequenceEqual([byte[]]$data, [IO.File]::ReadAllBytes('V:\d.bin')))
    # Instanz fuer 9 s anhalten: Das Fenster muss weiter antworten und danach wieder den Stand zeigen
    [GE]::NtSuspendProcess($HostProc.Handle) | Out-Null
    $worst = 0
    try { $end = (Get-Date).AddSeconds(9); while ((Get-Date) -lt $end) { $p = [GE]::Ping($main, 3000); if ($p -lt 0) { $worst = 99999 } elseif ($p -gt $worst) { $worst = $p }; Start-Sleep -Milliseconds 40 } }
    finally { [GE]::NtResumeProcess($HostProc.Handle) | Out-Null }
    Check "Instanz haengt 9 s: Fenster antwortet immer (laengste Antwort $worst ms)" ($worst -lt 400)
    Start-Sleep 3
    Check 'danach wieder normal' ([RdbWin]::Texts($main) -match 'V: ')
    # Infobereich-Menue: 41000 = einhaengen, 41128 = aushaengen (+ Buchstabe)
    function Tray([int]$cmd) { [GE]::PostMessageW($main, 0x0111, [IntPtr]($cmd + [int][char]'V'), [IntPtr]::Zero) | Out-Null }
    Tray 41000; Start-Sleep 3; Check 'Menue "einhaengen", Laufwerk ist es schon: bleibt eingehaengt' (Test-Path 'V:\d.bin')
    Tray 41128; Check 'Menue "aushaengen"' (Wait-Until { -not (Test-Path 'V:\') }); Start-Sleep 2
    Tray 41128; Start-Sleep 3; Check 'noch einmal: bleibt ausgehaengt' (-not (Test-Path 'V:\'))
    Tray 41000; Check 'Menue "einhaengen": Inhalt wieder da' (Wait-Until { Test-Path 'V:\d.bin' })
    # Spalten: Mausnachrichten direkt an die Kopfzeile, der echte Mauszeiger bleibt, wo er ist
    & $Ctl dismount V | Out-Null; & $Ctl update V label=Lange_Bezeichnung_mit_32_Zeichen | Out-Null; Start-Sleep 2
    $lv = [GE]::FindWindowExW($main, [IntPtr]::Zero, 'SysListView32', $null); $hd = [GE]::SendMessageW($lv, 0x101F, [IntPtr]::Zero, [IntPtr]::Zero); $z = [GE]::GetDpiForWindow($main) / 96
    function Cols { @(0..5 | ForEach-Object { [int][GE]::SendMessageW($lv, 0x101D, [IntPtr]$_, [IntPtr]::Zero) }) }
    function Mouse([uint32]$msg, [int]$x) { [GE]::PostMessageW($hd, $msg, [IntPtr]$(if ($msg -eq 0x0202) { 0 } else { 1 }), [IntPtr]((8 -shl 16) -bor $x)) | Out-Null }
    function Grip { $c = Cols; $c[0] + $c[1] - 2 }                             # rechte Grenze der Spalte Bezeichnung
    function Drag([int]$dx) { $x = Grip; Mouse 0x0201 $x; foreach ($k in 1..5) { Mouse 0x0200 ($x + [int]($dx * $k / 5)) }; Mouse 0x0202 ($x + $dx); Start-Sleep -Milliseconds 500 }
    function Click { $x = Grip; Mouse 0x0201 $x; Mouse 0x0202 $x; Start-Sleep -Milliseconds 500 }
    function DblClick { $x = Grip; Mouse 0x0201 $x; Mouse 0x0202 $x; Start-Sleep -Milliseconds 150; Mouse 0x0203 $x; Mouse 0x0202 $x; Start-Sleep -Milliseconds 500 }
    foreach ($win in @('breites', 1100), @('schmales', 620), @('kleinstes', 1)) {
        [GE]::SetWindowPos($main, [IntPtr]::Zero, 0, 0, [int]($win[1] * $z), [int](400 * $z), 0x16) | Out-Null; Start-Sleep 1
        $a = Cols; Click; $b = Cols; Drag ([int](60 * $z)); $c = Cols; DblClick; $d = Cols
        "INFO   $($win[0]) Fenster: $a | Klick $b | gezogen $c | Doppelklick $d"
        Check "$($win[0]) Fenster: ein Klick auf die Grenze aendert nichts" ("$a" -eq "$b")
        Check "$($win[0]) Fenster: breiter gezogen ($($a[1]) -> $($c[1]))" ($(if ($win[1] -eq 1100) { [Math]::Abs($c[1] - $a[1] - 60 * $z) -le 2 } else { $c[1] -ge $a[1] }) -and ($c | Measure-Object -Sum).Sum -eq ($a | Measure-Object -Sum).Sum)
        Check "$($win[0]) Fenster: Doppelklick stellt die Spalten zurueck" ("$d" -eq "$a")
    }
    Test-Hook
} catch { Write-TestAbort $_ } finally { Remove-TestEnv }
exit (Get-TestExit)
