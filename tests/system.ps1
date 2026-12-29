# Systemtests: Setup, Dienst, Aktualisierung von der veroeffentlichten Fassung, Defender, Entfernen.
# AENDERT DAS SYSTEM (Dienste, Registry, Programme). Nur in einer entbehrlichen Windows-Testumgebung (VM) und
# als Administrator starten:  tests\system.ps1 -SystemAendern -Old <altes Setup> -New <neues Setup> [-Part ...]
# -OldBin: Ordner mit den Programmen der aelteren Fassung (Teil benutzer: laufende portable Instanz)
# Teile (in dieser Reihenfolge): setup, dienst, neustart (nach einem echten Neustart), entfernen, benutzer
param([ValidateSet('setup', 'dienst', 'neustart', 'entfernen', 'benutzer')][string]$Part = 'setup',
      [string]$Old = '', [string]$New = '', [string]$OldBin = '', [switch]$SystemAendern)
$ErrorActionPreference = 'Stop'
if (-not $SystemAendern) { throw 'Aendert Dienste, Registry und Programme. Nur in einer Testumgebung und mit -SystemAendern starten.' }
if (-not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Bitte als Administrator starten.' }
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$env:RDB_LANG = 'de'
$prog = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\RamDiskBox' -ErrorAction SilentlyContinue).InstallLocation
if (-not $prog) { $prog = "$env:ProgramFiles\RamDiskBox" }
$data = "$env:ProgramData\RamDiskBox"; $ctl = "$prog\rdbctl.exe"; $svc = 'RamDiskBox'
$fails = 0
function Check([string]$name, $cond) { if ($cond) { "OK     $name" } else { "FEHLER $name"; $script:fails++ } }
function Info($t) { "INFO   $t" }
function Ctl { $o = cmd /c "`"$ctl`" $($args -join ' ') 2>&1" | Out-String; ($o -replace '\s+', ' ').Trim() }
function Run([string]$exe, [string]$a) { $p = Start-Process -FilePath $exe -ArgumentList $a -PassThru; $null = $p.Handle; if (-not $p.WaitForExit(240000)) { return -999 }; $p.ExitCode }
function State { $s = Get-Service $svc -ErrorAction SilentlyContinue; if ($s) { "$($s.Status)" } else { 'fehlt' } }
function Hash($p) { if (Test-Path -LiteralPath $p) { (Get-FileHash -LiteralPath $p).Hash } else { '' } }
function Wait-For([scriptblock]$c, [int]$s = 60) { $e = (Get-Date).AddSeconds($s); while ((Get-Date) -lt $e) { if (& $c) { return $true }; Start-Sleep -Milliseconds 300 }; [bool](& $c) }
$foreign = 'Notizen.old-1.txt', 'RamDiskBox.exe.old-sicherung', 'Projekt.old-2025', 'eigene.dat'
# Zugriff ueber die Freigabe: 'gelesen' oder die Fehlermeldung
function Unc { try { if ([IO.File]::ReadAllText('\\localhost\RDBSYS\neu.txt').Trim() -eq 'spaeter geschrieben') { 'gelesen' } else { 'falscher Inhalt' } } catch { $_.Exception.InnerException.Message.Trim() } }
# Die Deinstallation arbeitet in einer Temp-Kopie weiter: auf deren Ende warten
function Remove-App([string]$a) { $rc = Run "$prog\Uninstall.exe" $a; Start-Sleep 1; $null = Wait-For { -not (Get-Process 'RamDiskBox-Uninstall-*' -ErrorAction SilentlyContinue) } 180; $rc }
function Foreign-Ok { @($foreign | Where-Object { (Get-Content -LiteralPath "$prog\$_" -ErrorAction SilentlyContinue) -ne "fremd $_" }).Count -eq 0 }
# Mit TEMP auf dem RAM-Laufwerk und von dort gestartet, wie es z. B. Paketverwaltungen tun
function From-Ram([scriptblock]$b) {
    New-Item -ItemType Directory 'R:\tmp' -Force | Out-Null; $t = $env:TEMP, $env:TMP; $env:TEMP = $env:TMP = 'R:\tmp'; Push-Location 'R:\tmp'
    try { & $b } finally { Pop-Location; $env:TEMP, $env:TMP = $t }
}
# rdbctl als angemeldeter Benutzer ohne Administratorrechte: "<Exitcode> <Ausgabe>"
function Ctl-AsUser([string]$a) {
    $o = "$env:PUBLIC\rdb-user.txt"; Remove-Item $o, "$o.rc" -ErrorAction SilentlyContinue
    Set-Content "$env:PUBLIC\rdb-user.cmd" "@echo off`r`nset RDB_LANG=de`r`n`"$ctl`" $a > $o 2>&1`r`n> $o.rc echo %ERRORLEVEL%" -Encoding ASCII
    $p = New-ScheduledTaskPrincipal -UserId (Get-CimInstance Win32_ComputerSystem).UserName -LogonType Interactive -RunLevel Limited
    Register-ScheduledTask RdbUser -Force -Action (New-ScheduledTaskAction -Execute "$env:PUBLIC\rdb-user.cmd") -Principal $p | Out-Null
    Start-ScheduledTask RdbUser; $null = Wait-For { Test-Path "$o.rc" } 30; Unregister-ScheduledTask RdbUser -Confirm:$false
    "$(Get-Content "$o.rc" -ErrorAction SilentlyContinue) $((Get-Content $o -Encoding UTF8 -ErrorAction SilentlyContinue) -join ' ')"
}
$ref = "$env:SystemDrive\rdb-ref"   # Vergleichsdaten ausserhalb des RAM-Laufwerks
function Same { $bad = 0; foreach ($f in Get-ChildItem $ref -File) { if ((Hash "R:\daten\$($f.Name)") -ne (Hash $f.FullName)) { $bad++ } }; $bad }

if ($Part -eq 'setup') {
    Info "vorher: Dienst $(State), $((Get-CimInstance Win32_OperatingSystem).Caption) $((Get-CimInstance Win32_OperatingSystem).Version)"
    # 1) veroeffentlichte Fassung still installieren und benutzen
    $rc = Run $Old '/quiet'; Check "1.7.4 still installiert ($rc)" ($rc -eq 0 -and (State) -eq 'Running')
    $oldExe = Hash "$prog\RamDiskBoxSvc.exe"
    Info (Ctl create R 256M label=System "`"image=$data\Images\R.img`"" compress=fast)
    New-Item -ItemType Directory $ref, 'R:\daten' -Force | Out-Null
    $r = New-Object Random 5; foreach ($i in 1..12) { $b = New-Object byte[] ($i * 700001); $r.NextBytes($b); if ($i % 2) { [Array]::Clear($b, 1000, [int]($b.Length / 2)) }; [IO.File]::WriteAllBytes("$ref\d$i", $b); [IO.File]::WriteAllBytes("R:\daten\d$i", $b) }
    # zum Vergleich: die aeltere Fassung, wenn ihr Setup auf dem RAM-Laufwerk liegt (danach wieder herstellen)
    Info (Ctl save R)
    $rc = From-Ram { Copy-Item $Old 'R:\tmp\Setup.exe'; Run 'R:\tmp\Setup.exe' '/quiet' }
    Info ("1.7.4, Setup in TEMP auf R: Code {0} (0x{0:X8}), Dienst $(State)" -f $rc)
    if ((State) -ne 'Running') { Info "1.7.4 erneut installiert: $(Run $Old '/quiet')" }
    $null = Wait-For { Test-Path 'R:\daten\d12' }
    foreach ($f in $foreign) { "fremd $f" | Set-Content -LiteralPath "$prog\$f" }
    'alt' | Set-Content "$prog\RamDiskBox.exe.old-123456"; 'alt' | Set-Content "$prog\rdbctl.exe.old-77"
    # 2) Aktualisieren, waehrend das Image gesperrt ist: nichts darf sich aendern, nichts verloren gehen
    Info (Ctl save R)
    'spaeter geschrieben' | Set-Content 'R:\daten\neu.txt'
    $lock = [IO.File]::Open("$data\Images\R.img", 'Open', 'Read', 'Read')
    $rc = Run $New '/quiet'; $lock.Close()
    Check "Aktualisierung bei gesperrtem Image bricht ab ($rc)" ($rc -ne 0)
    Check 'alte Fassung laeuft weiter, Inhalt vollstaendig' ((Hash "$prog\RamDiskBoxSvc.exe") -eq $oldExe -and (State) -eq 'Running' -and (Same) -eq 0 -and (Test-Path 'R:\daten\neu.txt'))
    # 3) gewoehnliche Aktualisierung
    $rc = Run $New '/quiet'; Check "Aktualisierung ($rc)" ($rc -eq 0)
    Check 'neue Fassung laeuft als Dienst' ((Hash "$prog\RamDiskBoxSvc.exe") -ne $oldExe -and (State) -eq 'Running')
    Check 'Laufwerk R: mit vollem Inhalt wieder da' ((Wait-For { Test-Path 'R:\daten\neu.txt' }) -and (Same) -eq 0)
    Check 'fremde Dateien im Programmordner unveraendert' (Foreign-Ok)
    Check 'eigene Reste entfernt' (-not (Test-Path "$prog\RamDiskBox.exe.old-123456") -and -not (Test-Path "$prog\rdbctl.exe.old-77"))
    # 4) nochmals dieselbe Fassung (Reparatur)
    $rc = Run $New '/quiet'; Check "erneut installiert ($rc)" ($rc -eq 0 -and (State) -eq 'Running' -and (Wait-For { Test-Path 'R:\daten\neu.txt' }) -and (Same) -eq 0 -and (Foreign-Ok))
    # 5) Setup liegt auf dem RAM-Laufwerk, das es mit dem Dienst beendet
    $rc = From-Ram { Copy-Item $New 'R:\tmp\Setup.exe' -Force; Run 'R:\tmp\Setup.exe' '/quiet' }
    Check "Setup in TEMP auf dem RAM-Laufwerk ($rc)" ($rc -eq 0 -and (State) -eq 'Running' -and (Wait-For { Test-Path 'R:\daten\neu.txt' }) -and (Same) -eq 0 -and (Foreign-Ok) -and (Hash "$prog\Uninstall.exe") -eq (Hash $New))
    # 6) Installation scheitert, nachdem der Dienst beendet ist: Er laeuft danach wieder
    'x' | Set-Content "$env:SystemDrive\rdb-datei"
    $rc = Run $New "/quiet /dir=$env:SystemDrive\rdb-datei\ziel"
    Check "Zielordner nicht anlegbar ($rc): Dienst laeuft danach wieder, Inhalt vollstaendig" ($rc -eq 1 -and (Wait-For { (State) -eq 'Running' -and (Test-Path 'R:\daten\neu.txt') }) -and (Same) -eq 0)
}
if ($Part -eq 'dienst') {
    # Anhalten und Starten: Inhalt bleibt
    foreach ($k in 1..3) { Stop-Service $svc; if (Test-Path 'R:\') { $script:fails++; 'FEHLER R: nach dem Anhalten noch da' }; Start-Service $svc; $null = Wait-For { Test-Path 'R:\daten\neu.txt' } }
    Check 'dreimal angehalten und gestartet: Inhalt vollstaendig' ((Same) -eq 0)
    # Image beim Anhalten dauerhaft gesperrt: Dienst endet, danach steht ein Hinweis am Laufwerk
    'geht verloren' | Set-Content 'R:\daten\zuspaet.txt'
    $lock = [IO.File]::Open("$data\Images\R.img", 'Open', 'Read', 'Read'); $t0 = Get-Date
    & sc.exe stop $svc | Out-Null; $ok = Wait-For { (State) -eq 'Stopped' } 180; $sec = [int]((Get-Date) - $t0).TotalSeconds; $lock.Close()
    Start-Service $svc; $null = Wait-For { Test-Path 'R:\daten\neu.txt' }
    $l = Ctl list
    Check "gesperrtes Image beim Anhalten: Dienst endet nach $sec s, Hinweis danach sichtbar" ($ok -and $l -match 'ging der Inhalt verloren' -and (Same) -eq 0)
    Info (Ctl save R); Check 'Hinweis verschwindet nach dem naechsten Speichern' ((Ctl list) -notmatch 'ging der Inhalt verloren')
    # Entfernen von Hand mit gesperrtem Image: Code 7, Dienst und Inhalt bleiben
    $lock = [IO.File]::Open("$data\Images\R.img", 'Open', 'Read', 'Read')
    $rc = Run "$prog\RamDiskBoxSvc.exe" 'uninstall'; $lock.Close()
    Check "Dienst entfernen bei gesperrtem Image: Code $rc, nichts entfernt" ($rc -eq 7 -and (State) -eq 'Running' -and (Test-Path 'R:\daten\neu.txt') -and (Same) -eq 0)
    $l = Ctl list; Check 'der Grund steht am Laufwerk' ($l -match 'Image nicht gespeichert')
    # Bezeichnung: in RamDiskBox, ueber Windows und im Explorer geaendert; gilt jeweils sofort, die letzte Aenderung uebersteht das Wiedereinhaengen
    function Remount { $null = Ctl dismount R force; $null = Ctl mount R; $null = Wait-For { Test-Path 'R:\daten\neu.txt' } }
    function Label([string]$l) { [bool]((Wait-For { ([IO.DriveInfo]'R').VolumeLabel -eq $l } 5) -and (Ctl list) -match "Bezeichnung: $l ") }
    $r = @(); $null = Ctl update R label=Programm; $r += Label 'Programm'
    ([IO.DriveInfo]'R').VolumeLabel = 'Windows'; $r += Label 'Windows'; Remount; $r += Label 'Windows'
    $null = Ctl update R label=Danach; $r += Label 'Danach'; Remount; $r += Label 'Danach'
    (New-Object -ComObject Shell.Application).NameSpace(17).ParseName('R:\').Name = 'Explorer'; $r += Label 'Explorer'; Remount; $r += Label 'Explorer'
    $null = Ctl update R label=System; $r += Label 'System'
    Check "Bezeichnung: RamDiskBox, Windows und Explorer im Wechsel ($($r -join ' '))" ($r.Count -eq 8 -and $r -notcontains $false -and (Same) -eq 0)
    # Offene Dateien: abgewiesene Zugriffe und ersetzte Dateien, die Windows noch zwischenspeichert, zaehlen nicht mit
    Add-Type -Namespace RdbTest -Name K32 -MemberDefinition '[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern bool MoveFileEx(string a, string b, int f);'
    function Open-Count { [int][regex]::Match((Ctl list), 'R: .*? (\d+) offen').Groups[1].Value }
    New-Item -ItemType Directory 'R:\offen' -Force | Out-Null; $f = 'R:\offen\p'; $moved = 0
    foreach ($k in 1..300) { [IO.File]::WriteAllText("$f.tmp", "Fassung $k"); if ([RdbTest.K32]::MoveFileEx("$f.tmp", $f, 1)) { $moved++ }; $null = [IO.File]::ReadAllText($f) }
    $h = [IO.File]::Open($f, 'Open', 'ReadWrite', 'None'); $deny = 0
    foreach ($k in 1..300) { try { [IO.File]::OpenRead($f).Close() } catch { $deny++ } }
    $n = Open-Count; $o = Ctl dismount R; $h.Close(); $z = Wait-For { (Open-Count) -eq 0 } 10; $free = Wait-For { $null = Ctl dismount R; $LASTEXITCODE -eq 0 } 10
    $null = Ctl mount R; $null = Wait-For { Test-Path 'R:\daten\neu.txt' }
    Check "$moved Dateien ersetzt, $deny Zugriffe abgewiesen: $n offen, danach 0 ($z), Aushaengen ohne force ($free)" ($moved -eq 300 -and $deny -eq 300 -and $n -ge 1 -and $n -lt 20 -and $o -match 'force' -and $z -and $free -and [IO.File]::ReadAllText($f) -eq 'Fassung 300' -and (Same) -eq 0)
    # Absturz (Faden an einer ungueltigen Adresse): Windows startet den Dienst neu, der Inhalt kommt aus dem Image
    Add-Type -Namespace RdbTest -Name Crash -MemberDefinition '[DllImport("kernel32.dll")] public static extern IntPtr CreateRemoteThread(IntPtr p, IntPtr a, IntPtr s, IntPtr start, IntPtr arg, uint f, IntPtr id);'
    $null = Ctl save R; [Diagnostics.Process]::EnterDebugMode(); $p = Get-Process RamDiskBoxSvc; $t0 = Get-Date
    $null = [RdbTest.Crash]::CreateRemoteThread($p.Handle, [IntPtr]0, [IntPtr]0, [IntPtr]16, [IntPtr]0, 0, [IntPtr]0)
    $end = $p.WaitForExit(30000); $ok = Wait-For { (State) -eq 'Running' -and (Test-Path 'R:\daten\neu.txt') } 60; $sec = [int]((Get-Date) - $t0).TotalSeconds
    Check "Absturz des Dienstes ($end): nach $sec s neu gestartet, Inhalt aus dem Image vollstaendig" ($end -and $p.ExitCode -ne 0 -and $ok -and (Same) -eq 0)
    # "Benutzer duerfen steuern" gilt sofort, ohne Neustart des Dienstes
    $a = Ctl-AsUser 'list'; $null = Ctl settings allowuser off; $b = Ctl-AsUser 'list'; $null = Ctl settings allowuser on; $c = Ctl-AsUser 'list'
    Info "ohne Administratorrechte: $b"
    Check 'Benutzer duerfen steuern: aus und an wirkt sofort' ($a -like '0 *System*' -and $b -like '1 *verweigert*' -and $b -notlike '*System*' -and $c -like '0 *System*')
    $rc = Run "$prog\RamDiskBoxSvc.exe" 'uninstall'; Check "Dienst entfernen ($rc)" ($rc -eq 0 -and (State) -eq 'fehlt')
    $rc = Run "$prog\RamDiskBoxSvc.exe" 'install'; Check "Dienst einrichten ($rc)" ($rc -eq 0 -and (State) -eq 'Running' -and (Wait-For { Test-Path 'R:\daten\neu.txt' }) -and (Same) -eq 0)
    # Einen deaktivierten Dienst richtet install wieder vollstaendig ein
    Stop-Service $svc; & sc.exe config $svc start= disabled | Out-Null
    $rc = Run "$prog\RamDiskBoxSvc.exe" 'install'; Check "deaktivierter Dienst wird wieder eingerichtet ($rc)" ($rc -eq 0 -and (State) -eq 'Running' -and (Get-Service $svc).StartType -eq 'Automatic')
    $null = Wait-For { Test-Path 'R:\daten\neu.txt' }
    # Defender-Ausnahme
    $has = { @((Get-MpPreference).ExclusionPath) -contains 'R:\' }
    try {
        $null = Get-MpPreference
        Info (Ctl update R avexclude); Check 'Defender-Ausnahme gesetzt' (Wait-For { & $has } 40)
        Info (Ctl update R noavexclude); Check 'Defender-Ausnahme wieder entfernt' (Wait-For { -not (& $has) } 40)
    } catch { Info "Defender nicht abfragbar: $($_.Exception.Message)" }
    # Freigabe fuer den Neustart
    New-SmbShare -Name RDBSYS -Path 'R:\daten' -Description 'Test' -ReadAccess (New-Object Security.Principal.SecurityIdentifier 'S-1-1-0').Translate([Security.Principal.NTAccount]).Value | Out-Null
    $u = Unc; Check "Zugriff ueber die Freigabe vor dem Neustart ($u; braucht einen Netzwerkadapter)" ($u -eq 'gelesen')
    Check 'Freigabe gemerkt' (Wait-For { (Get-Content "$data\RamDiskBox.ini" -Encoding Unicode) -match '^RDBSYS=' } 40)
}
if ($Part -eq 'neustart') {
    Info "Windows gestartet: $((Get-CimInstance Win32_OperatingSystem).LastBootUpTime)"
    Check 'nach dem Neustart: Dienst laeuft, Inhalt vollstaendig' ((Wait-For { (State) -eq 'Running' -and (Test-Path 'R:\daten\neu.txt') } 120) -and (Same) -eq 0)
    Check 'nach dem Neustart: Freigabe wieder da' ((Wait-For { [bool](Get-SmbShare -Name RDBSYS -ErrorAction SilentlyContinue) } 60) -and (Get-SmbShare -Name RDBSYS).Path -eq 'R:\daten')
    $null = Wait-For { (Unc) -eq 'gelesen' } 30; $u = Unc; Check "nach dem Neustart: Zugriff ueber die Freigabe ($u)" ($u -eq 'gelesen')
    Check 'als vorhanden angezeigt, nicht als ausstehend' (Wait-For { $l = Ctl list; $l -match 'RDBSYS' -and $l -notmatch 'noch nicht wiederhergestellt' } 40)
    & net.exe share RDBSYS /delete /y | Out-Null
}
if ($Part -eq 'entfernen') {
    $img = Hash "$data\Images\R.img"
    $lock = [IO.File]::Open("$data\Images\R.img", 'Open', 'Read', 'Read')
    $t0 = Get-Date; $rc = Remove-App '/uninstall /quiet'; $lock.Close(); Info "Dauer $([int]((Get-Date) - $t0).TotalSeconds) s"
    Check "Deinstallation bei gesperrtem Image ($rc): nichts entfernt, nichts verloren" ($rc -eq 2 -and (State) -eq 'Running' -and (Test-Path "$prog\RamDiskBox.exe") -and (Test-Path 'R:\daten\neu.txt') -and (Same) -eq 0)
    $rc = From-Ram { Remove-App '/uninstall /quiet' }   # TEMP liegt auf dem Laufwerk, das dabei verschwindet
    Check "entfernt ($rc): Dienst, Programme und Eintrag weg" ($rc -eq 0 -and (Wait-For { (State) -eq 'fehlt' -and -not (Test-Path "$prog\RamDiskBox.exe") -and -not (Test-Path "$prog\Uninstall.exe") -and -not (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\RamDiskBox') }))
    Check 'fremde Dateien im Programmordner unveraendert' (Foreign-Ok)
    Check 'Einstellungen und Image bleiben ohne /purge' ((Test-Path "$data\RamDiskBox.ini") -and (Test-Path "$data\Images\R.img"))
    Info "Reste im Programmordner: $((Get-ChildItem $prog -Force).Name -join ', ')"
    # neu installieren: alter Bestand wird wieder benutzt; danach mit /purge alles weg
    $rc = Run $New '/quiet'; Check "neu installiert ($rc), alter Inhalt wieder da" ($rc -eq 0 -and (Wait-For { Test-Path 'R:\daten\neu.txt' }) -and (Same) -eq 0)
    $rc = Remove-App '/uninstall /quiet /purge'
    Check "mit /purge entfernt ($rc)" ($rc -eq 0 -and (Wait-For { -not (Test-Path $data) }) -and (Foreign-Ok))
}
if ($Part -eq 'benutzer') {
    # Nur fuer einen Benutzer, ohne Dienst, in einen vorhandenen fremden Ordner
    $d = "$env:SystemDrive\rdb-fremd"; New-Item -ItemType Directory $d -Force | Out-Null; 'x' | Set-Content "$d\RamDiskBox.exe.old-5"; 'y' | Set-Content "$d\wichtig.txt"
    $rc = Run $New "/quiet /user /dir=$d"
    $in = @(Get-ChildItem $d -Recurse -Filter RamDiskBox.exe | Select-Object -First 1)
    Check "Benutzerinstallation in fremden Ordner ($rc): $($in.FullName)" ($rc -eq 0 -and $in.Count -eq 1 -and (Get-Content "$d\RamDiskBox.exe.old-5") -eq 'x' -and (Get-Content "$d\wichtig.txt") -eq 'y' -and (State) -eq 'fehlt')
    if ($OldBin) {   # eine portable Instanz der aelteren Fassung laeuft: Sie wird beendet, aber nicht um den Preis ihres Inhalts
        $img = "$env:SystemDrive\rdb-alt.img"; $o = "$env:SystemDrive\rdb-altbin"; $oldCtl = "$o\rdbctl.exe"
        foreach ($x in $img, $o) { if (Test-Path $x) { Remove-Item $x -Recurse -Force } }   # frische Kopie ohne alte Einstellungen
        New-Item -ItemType Directory $o | Out-Null; foreach ($f in 'RamDiskBox.exe', 'RamDiskBoxSvc.exe', 'rdbctl.exe') { Copy-Item "$OldBin\$f" $o }
        $p = Start-Process "$o\RamDiskBoxSvc.exe" run -WindowStyle Hidden -PassThru; $null = $p.Handle
        $null = Wait-For { & $oldCtl list | Out-Null; $LASTEXITCODE -eq 0 } 20
        Info "$(& $oldCtl create T 64M label=Alt image=$img)"; $null = Wait-For { Test-Path 'T:\' } 10
        Copy-Item "$ref\d3" 'T:\a.bin'; & $oldCtl save T | Out-Null; Copy-Item "$ref\d4" 'T:\b.bin'
        $lock = [IO.File]::Open($img, 'Open', 'Read', 'Read'); $rc = Run $New "/quiet /user /dir=$($in.DirectoryName)"; $lock.Close()
        Check "portable 1.7.4 mit gesperrtem Image ($rc): laeuft mit vollem Inhalt weiter" ($rc -eq 1 -and -not $p.HasExited -and (Hash 'T:\b.bin') -eq (Hash "$ref\d4"))
        $rc = Run $New "/quiet /user /dir=$($in.DirectoryName)"
        Check "portable 1.7.4 wird zur Installation beendet ($rc)" ($rc -eq 0 -and $p.HasExited -and -not (Test-Path 'T:\'))
        $newCtl = Join-Path $in.DirectoryName 'rdbctl.exe'; $p = Start-Process (Join-Path $in.DirectoryName 'RamDiskBoxSvc.exe') run -WindowStyle Hidden -PassThru; $null = $p.Handle
        $null = Wait-For { & $newCtl list | Out-Null; $LASTEXITCODE -eq 0 } 20
        Info "$(& $newCtl create T 64M label=Neu image=$img)"; $null = Wait-For { Test-Path 'T:\b.bin' } 10
        Check 'ihr Image ist vollstaendig' ((Hash 'T:\a.bin') -eq (Hash "$ref\d3") -and (Hash 'T:\b.bin') -eq (Hash "$ref\d4"))
        & $newCtl delete T discard | Out-Null; & $newCtl quit | Out-Null; Check 'neue portable Instanz beendet sich' ($p.WaitForExit(20000))
    }
    $u = Join-Path $in.DirectoryName 'Uninstall.exe'; $rc = Run $u '/uninstall /quiet'
    Check "wieder entfernt ($rc), fremde Dateien da" ($rc -eq 0 -and (Wait-For { -not (Test-Path $in.FullName) }) -and (Get-Content "$d\RamDiskBox.exe.old-5") -eq 'x' -and (Get-Content "$d\wichtig.txt") -eq 'y')
}
"Fehler gesamt: $fails"
exit ([Math]::Min($fails, 100))
