# Gemeinsame Umgebung der Testskripte (per Punkt-Aufruf einbinden: . "$PSScriptRoot\testenv.ps1").
#  - kopiert die drei Programme in einen neuen, leeren Ordner build\testrun\<Name>-<Kennung>\bin
#  - eigener Instanzname je Lauf (RDB_INSTANCE), eigene INI, eigenes Protokoll, eigener Arbeitsordner
#  - INI- und Protokolldateien in build\bin oder anderswo werden weder gelesen noch veraendert
#  - Fehlschlag oder Abbruch ergibt nach dem Aufraeumen einen von null verschiedenen Prozesscode
# Aufbau eines Skripts:
#   New-TestEnv 'name' @('Y')          Laufwerksbuchstaben, die frei sein muessen
#   try { Start-TestHost; ...; Test-Hook } catch { Write-TestAbort $_ } finally { ...; Remove-TestEnv }
#   exit (Get-TestExit)
# RDB_TEST_BIN   anderer Ordner mit den Programmen (Standard: build\bin)
# RDB_TEST_FAIL  check = ein Vergleich schlaegt absichtlich fehl, abort = Abbruch mittendrin (prueft tests\isolation.ps1)
# RDB_TEST_KEEP  1 = Ordner des Laufs behalten
# Nur ASCII: PowerShell 5 liest UTF-8 ohne BOM falsch.
$ErrorActionPreference = 'Stop'
$script:fails = 0
$script:TestDir = $null
$script:HostProc = $null
$script:GuiProc = $null
$script:Letters = @()
$script:DriveLocks = @()

if (-not ('RdbWin' -as [type])) {
    Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public class RdbWin {
  delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p, EnumProc e, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
  // Alle Texte eines Fensters samt Knoepfen (fuer Meldungen im Testprotokoll)
  public static string Texts(IntPtr w) {
    var r = new StringBuilder();
    EnumChildWindows(w, delegate(IntPtr h, IntPtr l) { var t = new StringBuilder(2048); SendMessageW(h, 0x000D, (IntPtr)2048, t); if (t.Length > 0) r.Append(t.ToString().Replace("\r", "").Replace("\n", " ")).Append(" | "); return true; }, IntPtr.Zero);
    return r.ToString();
  }
  // Fenster nur im eigenen Testprozess suchen, nie in einem anderen laufenden RamDiskBox
  public static IntPtr Find(int pid, string cls, string title) {
    IntPtr hit = IntPtr.Zero;
    EnumWindows(delegate(IntPtr h, IntPtr l) {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != (uint)pid) return true;
      var c = new StringBuilder(128); GetClassNameW(h, c, 128);
      if (c.ToString() != cls) return true;
      if (title != null && title.Length > 0) {
        var t = new StringBuilder(256); GetWindowTextW(h, t, 256);
        if (t.ToString() != title || !IsWindowVisible(h)) return true;
      }
      hit = h; return false;
    }, IntPtr.Zero);
    return hit;
  }
}
"@
}

function Check([string]$name, $cond) { if ($cond) { "OK     $name" } else { "FEHLER $name"; $script:fails++ } }

function New-TestEnv([string]$Name, [string[]]$Drives = @()) {
    $script:Root = Split-Path $PSScriptRoot -Parent
    # Ein Buchstabe gehoert immer nur einem Testlauf: gleichzeitig gestartete Skripte warten aufeinander
    foreach ($l in ($Drives | Sort-Object)) {
        $m = New-Object Threading.Mutex $false, "RdbTestDrive-$l"
        try { if (-not $m.WaitOne(300000)) { throw "$($l): gehoert seit 5 Minuten einem anderen Testlauf" } } catch [Threading.AbandonedMutexException] {}
        $script:DriveLocks += , $m
    }
    foreach ($l in $Drives) { if (Test-Path "$($l):\") { throw "$($l): belegt, Test nicht gestartet" } }
    $script:Letters = $Drives
    $from = if ($env:RDB_TEST_BIN) { $env:RDB_TEST_BIN } else { "$script:Root\build\bin" }
    $id = "$Name-$PID-" + (Get-Date -Format 'HHmmssfff')
    $script:TestDir = "$script:Root\build\testrun\$id"
    if (Test-Path -LiteralPath $script:TestDir) { throw "Testordner gibt es schon: $script:TestDir" }
    $script:Bin = "$script:TestDir\bin"; $script:Work = "$script:TestDir\work"
    New-Item -ItemType Directory -Force $script:Bin, $script:Work | Out-Null
    foreach ($f in 'RamDiskBox.exe', 'RamDiskBoxSvc.exe', 'rdbctl.exe') { Copy-Item -LiteralPath "$from\$f" -Destination $script:Bin }
    $script:Ctl = "$script:Bin\rdbctl.exe"
    $env:RDB_INSTANCE = "test-$id"; $env:RDB_LANG = 'de'
    Remove-Item Env:RDB_DIRECTWRITE -ErrorAction SilentlyContinue
    [Console]::OutputEncoding = [Text.Encoding]::UTF8
}

function Start-TestHost {
    $script:HostProc = Start-Process "$script:Bin\RamDiskBoxSvc.exe" -ArgumentList run -WindowStyle Hidden -PassThru
    for ($i = 0; $i -lt 50; $i++) {
        Start-Sleep -Milliseconds 200
        if ($script:HostProc.HasExited) { throw "Testinstanz beendet sich sofort (Code $($script:HostProc.ExitCode))" }
        cmd /c "`"$script:Ctl`" list >nul 2>nul"
        if ($LASTEXITCODE -eq 0) { return }
    }
    throw 'Testinstanz antwortet nicht'
}

# rdbctl der Testinstanz; Ausgabe als Text, Exitcode in $LASTEXITCODE
function Invoke-Ctl { $o = cmd /c "`"$script:Ctl`" $($args -join ' ') 2>&1" | Out-String; $o.Trim() }

# Ist unter dem Buchstaben wirklich das eben angelegte Testlaufwerk? Vorher wird nichts beschrieben.
function Assert-Drive([string]$Letter, [string]$Label) {
    $v = ''
    for ($i = 0; $i -lt 25; $i++) {
        $v = try { ([IO.DriveInfo]$Letter).VolumeLabel } catch { '' }
        if ($v -eq $Label) { if ($env:RDB_TEST_FAIL -eq 'abort') { throw 'absichtlicher Abbruch' }; return }
        Start-Sleep -Milliseconds 200
    }
    throw "$($Letter): ist nicht das Testlaufwerk ($v)"
}

function Set-TestGuiIni([string]$Keys) { "[GUI]`r`nLanguage=de`r`n$($Keys -replace ';', "`r`n")`r`n" | Set-Content -Encoding Unicode "$script:Bin\RamDiskBoxGui.ini" }

# Oberflaeche der Testinstanz starten, Hauptfenster liefern
function Start-TestGui {
    $script:GuiProc = Start-Process "$script:Bin\RamDiskBox.exe" -PassThru
    for ($i = 0; $i -lt 75; $i++) {
        Start-Sleep -Milliseconds 200
        $h = [RdbWin]::Find($script:GuiProc.Id, "RamDiskBoxMainWnd.$env:RDB_INSTANCE", '')
        if ($h -ne [IntPtr]::Zero) { Start-Sleep -Seconds 2; return $h }
    }
    throw 'Hauptfenster der Testinstanz nicht gefunden'
}

# Bis zur Bedingung warten, hoechstens $Sec Sekunden
function Wait-Until([scriptblock]$Cond, [double]$Sec = 10) {
    $end = (Get-Date).AddSeconds($Sec)
    while ((Get-Date) -lt $end) { if (& $Cond) { return $true }; Start-Sleep -Milliseconds 200 }
    return [bool](& $Cond)
}

# Absichtlicher Fehlschlag fuer die Pruefung der Skripte selbst (der Abbruch steckt in Assert-Drive)
function Test-Hook {
    if ($env:RDB_TEST_FAIL -eq 'check') { Check 'absichtlich fehlgeschlagener Vergleich' $false }
}

function Write-TestAbort($Err) { $script:fails++; "FEHLER Abbruch: $($Err.Exception.Message) ($($Err.InvocationInfo.ScriptName | Split-Path -Leaf):$($Err.InvocationInfo.ScriptLineNumber))" }

# Nur die selbst gestarteten Prozesse und den selbst angelegten Ordner entfernen
function Remove-TestEnv {
    if (-not $script:TestDir) { return }
    if ($script:GuiProc -and -not $script:GuiProc.HasExited) { Stop-Process -Id $script:GuiProc.Id -Force; $script:GuiProc.WaitForExit(5000) | Out-Null }
    if ($script:HostProc -and -not $script:HostProc.HasExited) {
        foreach ($l in $script:Letters) { cmd /c "`"$script:Ctl`" delete $l force discard >nul 2>nul" }
        cmd /c "`"$script:Ctl`" quit discard >nul 2>nul"
        if (-not $script:HostProc.WaitForExit(15000)) { "FEHLER Testinstanz beendet sich nicht"; $script:fails++; Stop-Process -Id $script:HostProc.Id -Force }
    }
    foreach ($l in $script:Letters) { if (Test-Path "$($l):\") { "FEHLER $($l): blieb nach dem Test eingehaengt"; $script:fails++ } }
    if ($env:RDB_TEST_KEEP -ne '1') {
        # Verknuepfungen zuerst einzeln entfernen, damit rmdir /s nie in ihre Ziele laeuft
        Get-ChildItem -LiteralPath $script:TestDir -Recurse -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue | ForEach-Object { cmd /c rmdir "$($_.FullName)" }
        for ($i = 0; $i -lt 10 -and (Test-Path -LiteralPath $script:TestDir); $i++) { cmd /c "rmdir /s /q `"$script:TestDir`" 2>nul"; if (Test-Path -LiteralPath $script:TestDir) { Start-Sleep -Milliseconds 500 } }
    }
}

function Get-TestExit { foreach ($m in $script:DriveLocks) { $m.ReleaseMutex(); $m.Dispose() }; $script:DriveLocks = @(); Write-Host "Fehler gesamt: $script:fails"; [Math]::Min($script:fails, 100) }
