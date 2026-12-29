# Umschaltknopf Einhaengen/Aushaengen in der Werkzeugleiste (seit 1.7.3).
# Eigene Testinstanz (startet und beendet sich selbst; nutzt nur X:). Klickt den Knopf per WM_COMMAND
# und prueft Laufwerk, Knopftext (Bildschirmleser) und Freigabe des Knopfs.
. "$PSScriptRoot\testenv.ps1"
New-TestEnv 'mountbutton' @('X')
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public class MB {
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static string Text(IntPtr h) { var sb = new StringBuilder(256); GetWindowTextW(h, sb, 256); return sb.ToString(); }
}
"@
$ae = [char]0xE4; $txtMount = "Einh${ae}ngen"; $txtUnmount = "Aush${ae}ngen"   # Skript ist ASCII (PowerShell 5 liest UTF-8 ohne BOM falsch)
Set-TestGuiIni 'Theme=light;TrayClose=0;StartMinimized=0;WarnFull=0'
try {
    Start-TestHost
    & $Ctl create X 64M label=RDBBtnTest noauto nosave | Out-Null
    Assert-Drive X RDBBtnTest
    & $Ctl dismount X | Out-Null
    Check "X: ausgehaengt angelegt" (-not (Test-Path X:\))
    $main = Start-TestGui
    $btn = [MB]::GetDlgItem($main, 5004)   # ID_BTN_FIRST + 3
    Check "Knopf gefunden" ($btn -ne [IntPtr]::Zero)
    "INFO   Knopftext: " + [MB]::Text($btn)
    Check "ausgehaengt: Knopf heisst 'Einhaengen' und ist frei" ([MB]::Text($btn) -eq $txtMount -and [MB]::IsWindowEnabled($btn))
    [MB]::PostMessageW($main, 0x0111, [IntPtr]5004, $btn) | Out-Null
    Check "Klick haengt X: ein" (Wait-Until { Test-Path X:\ })
    Check "eingehaengt: Knopf heisst 'Aushaengen' und ist frei" (Wait-Until { [MB]::Text($btn) -eq $txtUnmount -and [MB]::IsWindowEnabled($btn) })
    # Oeffnet gerade ein anderes Programm (Explorer, Virenschutz) das neue Laufwerk, fragt RamDiskBox zu Recht nach.
    # Dann "Nein" und noch einmal klicken, sobald nichts mehr offen ist.
    for ($k = 0; $k -lt 4; $k++) {
        $null = Wait-Until { (& $Ctl list | Out-String) -match ' 0 offen' }
        [MB]::PostMessageW($main, 0x0111, [IntPtr]5004, $btn) | Out-Null
        $null = Wait-Until { ((& $Ctl list | Out-String) -match 'X:  ausgeh') -or [RdbWin]::Find($GuiProc.Id, '#32770', 'RamDiskBox') -ne [IntPtr]::Zero }
        $q = [RdbWin]::Find($GuiProc.Id, '#32770', 'RamDiskBox')
        if ($q -eq [IntPtr]::Zero) { break }
        $t = [RdbWin]::Texts($q); "INFO   Rueckfrage: $t"
        if ($t -notmatch 'noch \d+ Datei') { break }
        [MB]::PostMessageW($q, 0x0111, [IntPtr]7, [IntPtr]::Zero) | Out-Null; Start-Sleep -Seconds 1
    }
    Check "zweiter Klick haengt X: aus" (Wait-Until { -not (Test-Path X:\) })
    Check "wieder 'Einhaengen'" (Wait-Until { [MB]::Text($btn) -eq $txtMount -and [MB]::IsWindowEnabled($btn) })
    $dlg = [RdbWin]::Find($GuiProc.Id, '#32770', '')
    if ($dlg -ne [IntPtr]::Zero) { "INFO   offenes Dialogfenster: " + [RdbWin]::Texts($dlg) }
    Test-Hook
} catch { Write-TestAbort $_ } finally { Remove-TestEnv }
exit (Get-TestExit)
