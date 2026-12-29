# Prueft die Testskripte selbst: Bei Erfolg, Fehlschlag und Abbruch bleiben vorhandene INI- und Protokolldateien
# neben den Programmen bytegleich, der Prozesscode stimmt, und es bleiben weder Laufwerk, Prozess noch Ordner zurueck.
# Die "vorhandenen" Dateien sind kuenstlich und liegen in einem eigenen Ordner (RDB_TEST_BIN); build\bin wird nur verglichen.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$dir = "$root\build\testrun\isolation-$PID"
$src = "$dir\quelle"
New-Item -ItemType Directory "$src\Images" -Force | Out-Null
foreach ($f in 'RamDiskBox.exe', 'RamDiskBoxSvc.exe', 'rdbctl.exe') { Copy-Item -LiteralPath "$root\build\bin\$f" -Destination $src }
"[Volume.Y]`r`nLabel=Produktiv`r`nSize=1073741824`r`nAutoMount=1`r`n[Shares.Y]`r`nWICHTIG=1|0|4294967295|0|Y:\||`r`n" | Set-Content -Encoding Unicode "$src\RamDiskBox.ini"
"[GUI]`r`nLanguage=en`r`nTheme=dark`r`n[Temp]`r`nBackupTEMP=C:\Alt`r`n" | Set-Content -Encoding Unicode "$src\RamDiskBoxGui.ini"
'altes Protokoll' | Set-Content "$src\RamDiskBox.log"; 'noch aelter' | Set-Content "$src\RamDiskBox.log.1"; 'Image' | Set-Content "$src\Images\Y.img"
function Snapshot($d) { (Get-ChildItem -LiteralPath $d -Recurse -File | Sort-Object FullName | ForEach-Object { "$($_.FullName)|$($_.Length)|$($_.LastWriteTimeUtc.Ticks)|$((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join "`n" }
$fails = 0
function Check([string]$name, $cond) { if ($cond) { "OK     $name" } else { "FEHLER $name"; $script:fails++ } }
$before = Snapshot $src; $binBefore = Snapshot "$root\build\bin"
$env:RDB_TEST_BIN = $src

# Skripte einer Runde laufen gleichzeitig; ihre Laufwerksbuchstaben ueberschneiden sich nicht
function Run-Round([string]$mode, [string[]]$names) {
    $env:RDB_TEST_FAIL = $mode
    $p = @{}
    foreach ($n in $names) { $p[$n] = Start-Process powershell.exe -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSScriptRoot\$n.ps1`"" -WindowStyle Hidden -PassThru -RedirectStandardOutput "$dir\$mode-$n.log"; $null = $p[$n].Handle }
    foreach ($n in $names) {
        if (-not $p[$n].WaitForExit(180000)) { Check "$n ($mode): endet" $false; continue }
        $f0 = $script:fails; $c = $p[$n].ExitCode; $t = Get-Content -LiteralPath "$dir\$mode-$n.log" -Raw
        if ($mode) { Check "$n ($mode): Prozesscode $c, genau der absichtliche Fehler" ($c -eq 1 -and $t -cmatch 'FEHLER .*absichtlich') }
        else { Check "$n (Erfolg): Prozesscode $c" ($c -eq 0 -and $t -cnotmatch 'FEHLER') }
        if ($script:fails -gt $f0) { ($t -split "`n" | Where-Object { $_ -cmatch '^(FEHLER|INFO)' }) | ForEach-Object { "         $_" } }
        Check "$n ($mode): Ordner des Laufs entfernt" (@(Get-ChildItem "$root\build\testrun" -Directory -Filter "$n-*" | Where-Object { $_.Name -match "^$n-$($p[$n].Id)-" }).Count -eq 0)
    }
    Check "Runde $mode/$($names -join ','): INI, Protokoll und Image bytegleich" ((Snapshot $src) -eq $before)
}
try {
    Run-Round 'abort' 'comptest', 'changelog', 'newfeat'
    Run-Round 'abort' 'directwrite', 'mountbutton'
    Run-Round 'abort' 'fullwarn'
    Run-Round 'abort' 'cachereloc'
    Run-Round 'check' 'mountbutton', 'directwrite'
    Run-Round '' 'mountbutton', 'directwrite'
    Check 'build\bin unveraendert' ((Snapshot "$root\build\bin") -eq $binBefore)
    Check 'keine Testinstanz laeuft weiter' (@(Get-Process RamDiskBox, RamDiskBoxSvc -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$root\build\testrun\*" }).Count -eq 0)
    foreach ($l in 'O', 'P', 'Q', 'T', 'X', 'Y') { if (Test-Path "$($l):\") { Check "$($l): frei" $false } }
} finally {
    Remove-Item Env:RDB_TEST_FAIL, Env:RDB_TEST_BIN -ErrorAction SilentlyContinue
    cmd /c "rmdir /s /q `"$dir`""
}
"Fehler gesamt: $fails"
exit ([Math]::Min($fails, 100))
