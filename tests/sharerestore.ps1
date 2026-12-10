# Netzwerkfreigaben merken und wiederherstellen (seit 1.7.2). Braucht Administratorrechte, weil Freigaben nur
# im Dienstmodus funktionieren: richtet einen eigenen Test-Dienst "RamDiskBoxTest" (build\bin, RDB_INSTANCE=dev)
# ein, nutzt nur Y: und die Freigabenamen RDBTEST/RDBSUB und raeumt am Ende alles wieder ab.
# Prueft: Merken, Wiederherstellen nach Neustart (Freigaben fehlen, Laufwerk leer) mit gleichen Einstellungen,
# fehlender Unterordner wird angelegt, entfernte Freigabe wird vergessen, Laufwerk entfernen vergisst alles.
# Aufruf (als Administrator): tests\sharerestore.ps1 [-Out Protokolldatei]
param([string]$Out = '')
$ErrorActionPreference = 'Continue'
$root = Join-Path $PSScriptRoot '..\build\bin' | Resolve-Path | Select-Object -ExpandProperty Path
$svcExe = Join-Path $root 'RamDiskBoxSvc.exe'
$ctl = Join-Path $root 'rdbctl.exe'
$ini = Join-Path $root 'RamDiskBox.ini'
$svcLog = Join-Path $root 'RamDiskBox.log'
$name = 'RamDiskBoxTest'
$env:RDB_INSTANCE = 'dev'
$env:RDB_LANG = 'de'
$lines = New-Object System.Collections.Generic.List[string]
$script:errors = 0
function L($s) { $lines.Add($s); Write-Host $s }
function Check($ok, $what) { if ($ok) { L "OK    $what" } else { L "FEHLER $what"; $script:errors++ } }
function Desc($n) { $s = Get-SmbShare -Name $n -ErrorAction SilentlyContinue; if ($s) { "$($s.Path)|$($s.Description)|$($s.FolderEnumerationMode)|$($s.CachingMode)|$($s.SecurityDescriptor)" } else { '' } }
function IniKeys() {
    $in = $false; $keys = @()
    foreach ($line in (Get-Content -LiteralPath $ini -Encoding Unicode -ErrorAction SilentlyContinue)) {
        if ($line -match '^\[') { $in = $line -eq '[Shares.Y]'; continue }
        if ($in -and $line -match '^([^=]+)=') { $keys += $Matches[1] }
    }
    ,$keys
}

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'Bitte als Administrator starten.' }
if (Test-Path Y:\) { throw 'Y: belegt' }
if (Get-SmbShare -Name RDBTEST, RDBSUB -ErrorAction SilentlyContinue) { throw 'Testfreigaben gibt es schon' }
if (Get-Service $name -ErrorAction SilentlyContinue) { throw "Dienst $name gibt es schon" }
if ((Get-Process RamDiskBoxSvc -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $svcExe })) { throw 'Testinstanz laeuft noch (rdbctl quit mit RDB_INSTANCE=dev)' }

$everyone = (New-Object Security.Principal.SecurityIdentifier 'S-1-1-0').Translate([Security.Principal.NTAccount]).Value
$users = (New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-545').Translate([Security.Principal.NTAccount]).Value
$admins = (New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-544').Translate([Security.Principal.NTAccount]).Value
try {
    foreach ($f in $ini, $svcLog) { if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f } }
    sc.exe create $name binPath= "`"$svcExe`" service" start= demand DisplayName= 'RamDiskBox Test' | Out-Null
    New-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Services\$name" -Name Environment -PropertyType MultiString -Value @('RDB_INSTANCE=dev') -Force | Out-Null
    Start-Service $name; Start-Sleep 2
    & $ctl create Y 64M label=ShareTest nosave noload | Out-Null
    Start-Sleep 1
    if (((cmd /c vol Y:) -join ' ') -notmatch 'ShareTest') { throw 'Y: ist nicht das Testlaufwerk' }

    New-Item -ItemType Directory -Path 'Y:\Sub\Deep' -Force | Out-Null
    New-SmbShare -Name RDBTEST -Path 'Y:\' -Description ' Test "Quote" | Pipe %20 ' -ChangeAccess $everyone | Out-Null
    New-SmbShare -Name RDBSUB -Path 'Y:\Sub\Deep' -FolderEnumerationMode AccessBased -CachingMode None -ReadAccess $users -FullAccess $admins | Out-Null
    $before = @{ RDBTEST = (Desc RDBTEST); RDBSUB = (Desc RDBSUB) }
    Start-Sleep 22
    $k = IniKeys
    Check (($k -contains 'RDBTEST') -and ($k -contains 'RDBSUB')) "Freigaben gemerkt ($($k -join ', '))"

    # Hochfahren nachstellen: Dienst stoppen (Y: weg), Freigaben fehlen, Dienst startet mit leerem Laufwerk
    Stop-Service $name; Start-Sleep 2
    net share RDBTEST /delete /y | Out-Null
    net share RDBSUB /delete /y | Out-Null
    Check (-not (Get-SmbShare -Name RDBTEST, RDBSUB -ErrorAction SilentlyContinue)) 'Freigaben vor dem Start entfernt'
    Start-Service $name
    $sec = 0
    for (; $sec -lt 40; $sec++) { Start-Sleep 1; if ((Desc RDBTEST) -and (Desc RDBSUB)) { break } }
    Check ((Desc RDBTEST) -and (Desc RDBSUB)) "Freigaben nach dem Start wiederhergestellt ($($sec + 1) s)"
    Check ((Desc RDBTEST) -eq $before.RDBTEST) 'RDBTEST: Pfad, Kommentar mit Sonderzeichen, Berechtigungen gleich'
    Check ((Desc RDBSUB) -eq $before.RDBSUB) 'RDBSUB: zugriffsbasierte Aufzaehlung, Offline-Cache, Berechtigungen gleich'
    Check (Test-Path 'Y:\Sub\Deep') 'Freigegebener Unterordner neu angelegt'
    Check (Test-Path '\\localhost\RDBSUB') 'Zugriff ueber \\localhost\RDBSUB'

    # Benutzer entfernt eine Freigabe im Betrieb -> vergessen
    Start-Sleep 5
    net share RDBSUB /delete /y | Out-Null
    Start-Sleep 15
    $k = IniKeys
    Check (($k -contains 'RDBTEST') -and -not ($k -contains 'RDBSUB')) 'Entfernte Freigabe vergessen, andere bleibt'

    & $ctl delete Y force discard | Out-Null
    Start-Sleep 1
    Check ((IniKeys).Count -eq 0) 'Laufwerk entfernen vergisst seine Freigaben'
} finally {
    foreach ($n in 'RDBTEST', 'RDBSUB') {
        net share $n /delete /y 2>&1 | Out-Null
        Remove-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\LanmanServer\Shares' -Name $n -ErrorAction SilentlyContinue
        Remove-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\LanmanServer\Shares\Security' -Name $n -ErrorAction SilentlyContinue
    }
    & $ctl delete Y force discard 2>&1 | Out-Null
    Stop-Service $name -ErrorAction SilentlyContinue; Start-Sleep 1
    sc.exe delete $name | Out-Null
    L "Aufgeraeumt: Y: da=$(Test-Path Y:\), Testfreigaben=$((Get-SmbShare -Name RDBTEST, RDBSUB -ErrorAction SilentlyContinue | Measure-Object).Count), Dienst=$([bool](Get-Service $name -ErrorAction SilentlyContinue))"
    L '--- Dienst-Protokoll'
    Get-Content -LiteralPath $svcLog -Encoding UTF8 -ErrorAction SilentlyContinue | ForEach-Object { L "  $_" }
    L "Fehler gesamt: $script:errors"
    if ($Out) { $lines | Set-Content -LiteralPath $Out -Encoding UTF8 }
}
