# Umschaltknopf Einhaengen/Aushaengen in der Werkzeugleiste (seit 1.7.3).
# Testinstanz (RDB_INSTANCE=dev, startet und beendet sich selbst; nutzt nur X:). Klickt den Knopf per WM_COMMAND
# und prueft Laufwerk, Knopftext (Bildschirmleser) und Freigabe des Knopfs.
$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '..' | Resolve-Path | Select-Object -ExpandProperty Path
$bin = "$root\build\bin"; $ctl = "$bin\rdbctl.exe"
$env:RDB_INSTANCE = 'dev'; $env:RDB_LANG = 'de'
if (Test-Path X:\) { throw "X: belegt" }
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public class MB {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string t);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static string Text(IntPtr h) { var sb = new StringBuilder(256); GetWindowTextW(h, sb, 256); return sb.ToString(); }
}
"@
$fails = 0
$ae = [char]0xE4; $txtMount = "Einh${ae}ngen"; $txtUnmount = "Aush${ae}ngen"   # Skript ist ASCII (PowerShell 5 liest UTF-8 ohne BOM falsch)
function Check([string]$name, [bool]$ok) { if ($ok) { "OK     $name" } else { "FEHLER $name"; $script:fails++ } }
function Wait-Until([scriptblock]$cond, [int]$sec = 10) {
    $end = (Get-Date).AddSeconds($sec)
    while ((Get-Date) -lt $end) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 250 }
    return [bool](& $cond)
}
foreach ($f in 'RamDiskBox.ini', 'RamDiskBoxGui.ini', 'RamDiskBox.log') { $p = Join-Path $bin $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }
"[GUI]`r`nLanguage=de`r`nTheme=light`r`nTrayClose=0`r`nStartMinimized=0`r`nWarnFull=0`r`n" | Set-Content -Encoding Unicode "$bin\RamDiskBoxGui.ini"
$h = Start-Process "$bin\RamDiskBoxSvc.exe" -ArgumentList run -WindowStyle Hidden -PassThru; Start-Sleep -Seconds 2
$g = $null
try {
    & $ctl create X 64M label=RDBBtnTest noauto nosave | Out-Null
    & $ctl dismount X | Out-Null
    Check "X: ausgehaengt angelegt" (-not (Test-Path X:\))
    $g = Start-Process "$bin\RamDiskBox.exe" -PassThru
    Start-Sleep -Seconds 4
    $main = [MB]::FindWindowW("RamDiskBoxMainWnd.dev", [NullString]::Value)
    $btn = [MB]::GetDlgItem($main, 5004)   # ID_BTN_FIRST + 3
    Check "Knopf gefunden" ($btn -ne [IntPtr]::Zero)
    "INFO   Knopftext: " + [MB]::Text($btn)
    Check "ausgehaengt: Knopf heisst 'Einhaengen' und ist frei" ([MB]::Text($btn) -eq $txtMount -and [MB]::IsWindowEnabled($btn))
    [MB]::PostMessageW($main, 0x0111, [IntPtr]5004, $btn) | Out-Null
    Check "Klick haengt X: ein" (Wait-Until { Test-Path X:\ })
    Check "eingehaengt: Knopf heisst 'Aushaengen' und ist frei" (Wait-Until { [MB]::Text($btn) -eq $txtUnmount -and [MB]::IsWindowEnabled($btn) })
    [MB]::PostMessageW($main, 0x0111, [IntPtr]5004, $btn) | Out-Null
    Check "zweiter Klick haengt X: aus" (Wait-Until { -not (Test-Path X:\) })
    Check "wieder 'Einhaengen'" (Wait-Until { [MB]::Text($btn) -eq $txtMount -and [MB]::IsWindowEnabled($btn) })
    $dlg = [MB]::FindWindowW('#32770', [NullString]::Value)
    if ($dlg -ne [IntPtr]::Zero) { "INFO   offenes Dialogfenster: " + [MB]::Text($dlg) }
} finally {
    if ($g -and -not $g.HasExited) { Stop-Process -Id $g.Id -Force }
    & $ctl delete X force discard | Out-Null; & $ctl quit 2>$null | Out-Null; Start-Sleep -Seconds 1
    if (-not $h.HasExited) { Stop-Process -Id $h.Id -Force }
    foreach ($f in 'RamDiskBox.ini', 'RamDiskBoxGui.ini', 'RamDiskBox.log') { $p = Join-Path $bin $f; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force } }
}
"Fehler gesamt: $fails"
exit $fails
