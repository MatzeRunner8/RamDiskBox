# Zusammenspiel mit dem echten Treiber (eigene Testinstanz):
# Teil daten:  alle Komprimierungsstufen gleichzeitig, Blockgrenzen, Stufenwechsel unter Last, Image-Rundlauf, Hashvergleich
# Teil image:  beschaedigte, gesperrte und zu grosse Images, volle Zielplatte, Beenden ohne und mit discard, automatische Sicherung
# Teil stand:  Attribute und Zeiten, Zahl der offenen Dateien, wiederholtes Ein- und Aushaengen, Neustart, Umbenennen, Grenzwerte, Speicher und Handles
# Aufruf: tests\integration.ps1 [-Part daten|image|stand|alle] (daten: O: P: Q: T:, image: X: Y: und W: ueber subst, stand: U: V:)
param([ValidateSet('daten', 'image', 'stand', 'alle')][string]$Part = 'alle')
if ($Part -eq 'alle') {
    $sum = 0
    foreach ($p in 'daten', 'image', 'stand') { powershell.exe -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath -Part $p; $sum += $LASTEXITCODE }
    exit ([Math]::Min($sum, 100))
}
. "$PSScriptRoot\testenv.ps1"
$use = @{ daten = 'O', 'P', 'Q', 'T'; image = 'X', 'Y', 'W'; stand = 'U', 'V' }[$Part]
New-TestEnv "integration-$Part" $use
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Collections.Generic; using System.Security.Cryptography; using System.Threading; using System.Threading.Tasks;
public static class IT {
    // Inhalt: gemischt gut komprimierbar, zufaellig und Nullbereiche; aus dem Startwert jederzeit nachrechenbar
    public static byte[] Make(int seed, int len) {
        var b = new byte[len]; var r = new Random(seed); int p = 0;
        while (p < len) {
            int n = Math.Min(len - p, r.Next(1, 90000)); int kind = r.Next(4);
            if (kind == 0) { var t = new byte[n]; r.NextBytes(t); Array.Copy(t, 0, b, p, n); }
            else if (kind == 1) { byte v = (byte)r.Next(256); for (int i = 0; i < n; i++) b[p + i] = v; }
            else if (kind == 2) { int m = r.Next(3, 40); for (int i = 0; i < n; i++) b[p + i] = (byte)(65 + (i % m)); }
            p += n;
        }
        return b;
    }
    static readonly int[] sizes = { 0, 1, 4095, 4096, 4097, 65535, 65536, 65537, 131072, 200001, 1048576, 3000017, 9000001 };
    public static void Fill(string dir, int seed) {
        Directory.CreateDirectory(dir);
        Parallel.For(0, sizes.Length * 3, i => File.WriteAllBytes(Path.Combine(dir, "f" + i), Make(seed + i, sizes[i % sizes.Length])));
    }
    public static int Verify(string dir, int seed) {
        int bad = 0;
        Parallel.For(0, sizes.Length * 3, i => {
            byte[] a = Make(seed + i, sizes[i % sizes.Length]), g;
            try { g = File.ReadAllBytes(Path.Combine(dir, "f" + i)); } catch (Exception) { Interlocked.Increment(ref bad); return; }
            if (g.Length != a.Length) { Interlocked.Increment(ref bad); return; }
            for (int k = 0; k < a.Length; k++) if (g[k] != a[k]) { Interlocked.Increment(ref bad); return; }
        });
        return bad;
    }
    // Mehrere Faeden aendern je eine eigene Datei (Teil- und Ganzbloecke, Kuerzen, Verlaengern) und vergleichen staendig
    public static string Stress(string dir, int threads, int seconds, int seed) {
        long ops = 0; int bad = 0; string first = null; var end = DateTime.UtcNow.AddSeconds(seconds);
        var th = new List<Thread>();
        for (int t = 0; t < threads; t++) {
            int id = t;
            var x = new Thread(() => {
                var r = new Random(seed + id); var model = new byte[6 << 20]; int len = 0;
                string p = Path.Combine(dir, "stress" + id);
                try {
                    using (var f = new FileStream(p, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 1, id % 2 == 0 ? FileOptions.None : FileOptions.SequentialScan)) {
                        while (DateTime.UtcNow < end) {
                            int op = r.Next(10);
                            if (op < 5) {
                                int pos = r.Next(3) == 0 ? r.Next(0, 80) * 65536 : r.Next(0, 5 << 20); int n = r.Next(4) == 0 ? 65536 * r.Next(1, 5) : r.Next(1, 100000);
                                var d = Make(r.Next(), n); f.Position = pos; f.Write(d, 0, n);
                                if (pos > len) Array.Clear(model, len, pos - len);
                                Array.Copy(d, 0, model, pos, n); len = Math.Max(len, pos + n);
                            } else if (op == 5) { int n = r.Next(0, 5 << 20); f.SetLength(n); if (n > len) Array.Clear(model, len, n - len); len = n; }
                            else if (len > 0) {
                                int pos = r.Next(0, len), n = Math.Min(len - pos, r.Next(1, 200000)); var g = new byte[n]; f.Position = pos; int got = 0;
                                while (got < n) { int k = f.Read(g, got, n - got); if (k <= 0) break; got += k; }
                                bool ok = got == n; for (int k = 0; k < n && ok; k++) if (g[k] != model[pos + k]) ok = false;
                                if (!ok) { Interlocked.Increment(ref bad); if (first == null) first = p + " @" + pos + "+" + n; }
                            }
                            Interlocked.Increment(ref ops);
                        }
                    }
                    var all = File.ReadAllBytes(p); bool same = all.Length == len; for (int k = 0; k < len && same; k++) if (all[k] != model[k]) same = false;
                    if (!same) { Interlocked.Increment(ref bad); if (first == null) first = p + " am Ende"; }
                    using (var h = SHA256.Create()) File.WriteAllText(p + ".sum", BitConverter.ToString(h.ComputeHash(all)));
                } catch (Exception e) { Interlocked.Increment(ref bad); if (first == null) first = e.Message; }
            });
            th.Add(x); x.Start();
        }
        foreach (var x in th) x.Join();
        return ops + "|" + bad + "|" + first;
    }
    public static int VerifySums(string dir) {
        int bad = 0;
        foreach (var s in Directory.GetFiles(dir, "stress*.sum")) using (var h = SHA256.Create())
            if (BitConverter.ToString(h.ComputeHash(File.ReadAllBytes(s.Substring(0, s.Length - 4)))) != File.ReadAllText(s)) bad++;
        return bad;
    }
}
'@
function State($l) { $o = & $Ctl list | Out-String; $m = [regex]::Match($o, "(?ms)^$($l):.*?(?=^\w:|\z)"); $m.Value }
function Info([string]$t) { "INFO   $t" }

try {
    Start-TestHost
    if ($Part -eq 'daten') {
        $lv = [ordered]@{ O = 'off'; P = 'fast'; Q = 'normal'; T = 'max' }
        foreach ($l in $lv.Keys) {
            $o = & $Ctl create $l 768M "label=IT$l" "compress=$($lv[$l])" "image=$Work\$l.img" noauto
            Assert-Drive $l "IT$l"
        }
        $i = 0; foreach ($l in $lv.Keys) { [IT]::Fill("$($l):\ruhe", 1000 * (++$i)) }
        # Last auf allen vier Laufwerken zugleich, waehrenddessen Stufen wechseln und Images sichern
        $jobs = foreach ($l in $lv.Keys) {
            $ps = [PowerShell]::Create(); [void]$ps.AddScript({ param($d, $s) [IT]::Stress($d, 3, 20, $s) }).AddArgument("$($l):\").AddArgument([int][char]$l)
            @{ l = $l; ps = $ps; h = $ps.BeginInvoke() }
        }
        $n = 0; $saveBad = 0; $levels = 'off', 'fast', 'normal', 'max'
        while (@($jobs | Where-Object { -not $_.h.IsCompleted }).Count) {
            foreach ($l in $lv.Keys) { & $Ctl update $l "compress=$($levels[($n + [int][char]$l) % 4])" | Out-Null; if ($LASTEXITCODE) { $saveBad++ } }
            $l = @($lv.Keys)[$n % 4]; & $Ctl save $l | Out-Null; if ($LASTEXITCODE) { $saveBad++ }
            $n++
        }
        Check "Stufenwechsel und Sichern unter Last: $n Runden ohne Fehlermeldung" ($saveBad -eq 0 -and $n -gt 3)
        foreach ($j in $jobs) {
            $r = "$($j.ps.EndInvoke($j.h))".Split('|'); $j.ps.Dispose()
            Check "$($j.l): $($r[0]) Zugriffe unter Last, falsche: $($r[1]) $($r[2])" ($r[1] -eq '0' -and [long]$r[0] -gt 100)
        }
        $i = 0; foreach ($l in $lv.Keys) { Check "$($l): ruhende Dateien nach Stufenwechseln" ([IT]::Verify("$($l):\ruhe", 1000 * (++$i)) -eq 0) }
        foreach ($l in $lv.Keys) { & $Ctl dismount $l | Out-Null; & $Ctl mount $l | Out-Null; Assert-Drive $l "IT$l" }
        $i = 0; foreach ($l in $lv.Keys) { $b = [IT]::Verify("$($l):\ruhe", 1000 * (++$i)); $s = [IT]::VerifySums("$($l):\"); Check "$($l): nach dem Image-Rundlauf unveraendert ($b/$s falsch)" ($b + $s -eq 0) }
        # Zwei kleine komprimierte Dateien, eine je Laufwerk; beide Images entstehen beim Beenden nacheinander (R01)
        foreach ($l in $lv.Keys) { & $Ctl delete $l force discard | Out-Null }
        $byte = [ordered]@{ O = 65; P = 66 }
        foreach ($l in $byte.Keys) {
            & $Ctl create $l 16M "label=K$l" compress=fast "image=$Work\K$l.img" auto | Out-Null; Assert-Drive $l "K$l"
            [IO.File]::WriteAllBytes("$($l):\datei.txt", [byte[]](, [byte]$byte[$l] * 3000))
        }
        $z = @($byte.Keys | ForEach-Object { $l = $_; if (Wait-Until { (State $l) -match 'gespart' } 20) { $l } }).Count
        & $Ctl quit | Out-Null; $q = $HostProc.WaitForExit(20000); Start-TestHost
        foreach ($l in $byte.Keys) {
            Assert-Drive $l "K$l"; $d = [IO.File]::ReadAllBytes("$($l):\datei.txt"); $w = @($d | Group-Object | ForEach-Object { "$($_.Count) x $([char][int]$_.Name)" }) -join ', '
            Check "$($l): kleine Datei nach dem Beenden und Neustart ($w)" ($z -eq 2 -and $q -and $w -eq "3000 x $([char]$byte[$l])")
        }
    }
    if ($Part -eq 'image') {
        # Kleines RAM-Laufwerk Y: als Zielplatte, damit sie wirklich voll werden kann
        & $Ctl create Y 40M label=Ziel noauto nosave nocache | Out-Null; Assert-Drive Y Ziel
        # Images auf RAM-Laufwerken lehnt das Programm ab; ueber einen zweiten Buchstaben (subst W:) geht es fuer den Test
        cmd /c subst W: Y:\; $substW = $LASTEXITCODE -eq 0; if (-not $substW) { throw 'subst W: nicht moeglich' }
        $o = Invoke-Ctl create X 256M label=Quelle noauto 'image=Y:\X.img'; Check 'Image auf einem RAM-Laufwerk abgelehnt' ($LASTEXITCODE -ne 0)
        & $Ctl create X 256M label=Quelle noauto "image=W:\X.img" nocompress | Out-Null; Assert-Drive X Quelle
        [IO.File]::WriteAllBytes('X:\klein.bin', [IT]::Make(1, 5MB)); & $Ctl save X | Out-Null
        $h0 = (Get-FileHash 'Y:\X.img').Hash
        [IO.File]::WriteAllBytes('X:\gross.bin', [IT]::Make(2, 60MB))
        $o = Invoke-Ctl save X; Check "volle Zielplatte: Sichern meldet Fehler ($($o -replace '\s+', ' '))" ($LASTEXITCODE -ne 0)
        Check 'volle Zielplatte: letztes gutes Image unveraendert, keine Reste' ((Get-FileHash 'Y:\X.img').Hash -eq $h0 -and @(Get-ChildItem 'Y:\' -Force -File).Count -eq 1)
        $o = Invoke-Ctl dismount X; Check 'volle Zielplatte: Aushaengen bricht ab, Laufwerk bleibt mit Inhalt' ($LASTEXITCODE -ne 0 -and (Test-Path 'X:\gross.bin'))
        $o = Invoke-Ctl dismount X force; Check 'auch mit force' ($LASTEXITCODE -ne 0 -and (Test-Path 'X:\gross.bin'))
        $o = Invoke-Ctl delete X; Check 'Entfernen bricht ab, Laufwerk bleibt' ($LASTEXITCODE -ne 0 -and (Test-Path 'X:\gross.bin'))
        $o = Invoke-Ctl quit; Start-Sleep 1; Check 'Beenden ohne discard bricht ab, Instanz und Inhalt bleiben' ($LASTEXITCODE -ne 0 -and -not $HostProc.HasExited -and (Test-Path 'X:\gross.bin'))
        $o = Invoke-Ctl save X "`"$Work\X2.img`""; Check "Sichern an einen anderen Ort gelingt danach" ($LASTEXITCODE -eq 0)
        $o = Invoke-Ctl dismount X; Check 'Aushaengen gelingt nach dem Beheben' ($LASTEXITCODE -eq 0 -and -not (Test-Path 'X:\'))
        $img = "$Work\X2.img"; $good = [IO.File]::ReadAllBytes($img); $hg = (Get-FileHash $img).Hash
        # Vorgesehenes Verhalten: Image als .damaged-<Zeit> aufheben, Laufwerk leer mit Hinweis einhaengen
        function Test-Damaged([string]$name, [byte[]]$bytes) {
            [IO.File]::WriteAllBytes($img, $bytes); $hb = (Get-FileHash $img).Hash
            $o = Invoke-Ctl mount X; $keep = @(Get-ChildItem "$img.damaged-*")
            Check "$name`: Datei unveraendert aufgehoben, Laufwerk leer, Hinweis" ($o -match 'Image konnte nicht geladen werden' -and $keep.Count -eq 1 -and (Get-FileHash $keep[0].FullName).Hash -eq $hb -and -not (Test-Path 'X:\klein.bin'))
            Invoke-Ctl dismount X discard | Out-Null
            foreach ($k in $keep) { Remove-Item -LiteralPath $k.FullName }
        }
        foreach ($c in @(@('Kopf', 3), @('Mitte', [int]($good.Length / 2)), @('letzter Datenblock', ($good.Length - 30)))) {
            $b = $good.Clone(); $b[$c[1]] = $b[$c[1]] -bxor 0x5A
            Test-Damaged "beschaedigtes Image ($($c[0]))" $b
        }
        Test-Damaged 'abgeschnittenes Image' $good[0..([int]($good.Length * 0.7))]
        [IO.File]::WriteAllBytes($img, $good)
        $lock = [IO.File]::Open($img, 'Open', 'Read', 'None'); $o = Invoke-Ctl mount X; $rc = $LASTEXITCODE; $lock.Close()
        Check "gesperrtes Image: nicht eingehaengt ($($o -replace '\s+', ' '))" ($rc -ne 0 -and -not (Test-Path 'X:\'))
        & $Ctl update X size=32M | Out-Null; $o = Invoke-Ctl mount X
        Check "Image groesser als das Laufwerk: nicht eingehaengt, Image unveraendert ($($o -replace '\s+', ' '))" ($LASTEXITCODE -ne 0 -and -not (Test-Path 'X:\') -and (Get-FileHash $img).Hash -eq $hg)
        & $Ctl update X size=256M autosave=1 | Out-Null; $o = Invoke-Ctl mount X; Assert-Drive X Quelle
        $want = [IT]::Make(2, 60MB); Check 'danach wieder mit vollem Inhalt' ([Linq.Enumerable]::SequenceEqual([byte[]]$want, [IO.File]::ReadAllBytes('X:\gross.bin')))
        # automatische Sicherung (1 Minute), waehrend eine Datei offen ist
        [IO.File]::WriteAllText('X:\auto.txt', 'automatisch'); $f = [IO.File]::Open('X:\offen.bin', 'Create', 'ReadWrite', 'ReadWrite'); $f.WriteByte(7); $f.Flush()
        $t0 = (Get-Item $img).LastWriteTimeUtc
        Check 'automatische Sicherung nach etwa einer Minute' (Wait-Until { (Get-Item $img).LastWriteTimeUtc -gt $t0 } 100)
        $f.Close(); & $Ctl update X nosave autosave=0 | Out-Null; & $Ctl dismount X | Out-Null; & $Ctl mount X | Out-Null; Assert-Drive X Quelle
        Check 'automatisch gesicherter Inhalt ist im Image' ((Get-Content 'X:\auto.txt') -eq 'automatisch' -and (Get-Item 'X:\offen.bin').Length -eq 1)
        # Sichern unmoeglich: quit bricht ab, quit discard beendet
        & $Ctl update X save | Out-Null; [IO.File]::WriteAllText('X:\neu.txt', 'neu')
        $lock = [IO.File]::Open($img, 'Open', 'Read', 'Read'); $o = Invoke-Ctl quit; $rc = $LASTEXITCODE; Start-Sleep 1
        Check 'gesperrtes Image beim Beenden: Instanz laeuft weiter, Inhalt da' ($rc -ne 0 -and -not $HostProc.HasExited -and (Test-Path 'X:\neu.txt'))
        $o = Invoke-Ctl quit discard; Check 'quit discard beendet' ($LASTEXITCODE -eq 0 -and $HostProc.WaitForExit(15000)); $lock.Close()
    }
    if ($Part -eq 'stand') {
        & $Ctl create U 512M label=ITU noauto "image=$Work\U.img" compress=fast | Out-Null; Assert-Drive U ITU
        # Attribute: "Normal" loescht Schreibgeschuetzt und Versteckt
        $f = 'U:\a.txt'; [IO.File]::WriteAllText($f, 'x')
        [IO.File]::SetAttributes($f, 'ReadOnly, Hidden, System'); $a1 = [IO.File]::GetAttributes($f)
        [IO.File]::SetAttributes($f, 'Normal'); $a2 = [IO.File]::GetAttributes($f)
        Check "Attribute gesetzt ($a1) und mit Normal geloescht ($a2)" ("$a1" -eq 'ReadOnly, Hidden, System' -and ([int]$a2 -band 7) -eq 0)
        New-Item -ItemType Directory 'U:\d' | Out-Null; [IO.File]::SetAttributes('U:\d', 'Hidden, Directory'); [IO.File]::SetAttributes('U:\d', 'Normal')
        Check 'Ordner bleibt nach Normal ein Ordner' ([IO.Directory]::Exists('U:\d') -and ([int][IO.File]::GetAttributes('U:\d') -band 2) -eq 0)
        # Offene Dateien: Zugriffe, die der Treiber abweist (Datei gesperrt), zaehlen nicht mit
        $f = 'U:\belegt.txt'; $h = [IO.File]::Open($f, 'Create', 'ReadWrite', 'None'); $deny = 0
        foreach ($k in 1..300) { try { [IO.File]::OpenRead($f).Close() } catch { $deny++ } }
        $n = [int][regex]::Match((State 'U'), '(\d+) offen').Groups[1].Value; $o = Invoke-Ctl dismount U; $rc = $LASTEXITCODE; $h.Close()
        $free = Wait-Until { $null = Invoke-Ctl dismount U; $LASTEXITCODE -eq 0 } 5; & $Ctl mount U | Out-Null; Assert-Drive U ITU
        Check "$deny abgewiesene Zugriffe: $n offen, Aushaengen abgelehnt ($rc), nach dem Schliessen ohne force moeglich ($free)" ($deny -eq 300 -and $n -ge 1 -and $n -lt 20 -and $rc -ne 0 -and $o -match 'force' -and $free)
        # Grosse Datei: Auffrischen der Metadaten nach dem Schliessen aendert weder Attribute noch Zeiten
        $g = 'U:\g.bin'; [IO.File]::WriteAllBytes($g, [IT]::Make(5, 8MB)); $dt = [datetime]'2020-02-03 04:05:06'
        [IO.File]::SetCreationTime($g, $dt); [IO.File]::SetLastWriteTime($g, $dt); [IO.File]::SetAttributes($g, 'Hidden, Archive')
        $s = [IO.File]::Open($g, 'Open', 'ReadWrite'); $s.WriteByte(1); $s.Close(); [IO.File]::SetLastWriteTime($g, $dt); Start-Sleep 3
        $i = Get-Item $g -Force; Check "Attribute und Zeiten bleiben ($($i.Attributes), $($i.LastWriteTime))" ("$($i.Attributes)" -eq 'Hidden, Archive' -and $i.LastWriteTime -eq $dt -and $i.CreationTime -eq $dt)
        # Wiederholtes Ein- und Aushaengen mit Image, Speicher und Handles der Instanz
        [IT]::Fill('U:\r', 77); $m0 = $null
        for ($k = 0; $k -lt 25; $k++) {
            $o = Invoke-Ctl dismount U; if ($LASTEXITCODE) { throw "Aushaengen $k $o" }
            $o = Invoke-Ctl mount U; if ($LASTEXITCODE) { throw "Einhaengen $k $o" }
            if ($k -eq 4) { $HostProc.Refresh(); $m0 = @($HostProc.PrivateMemorySize64, $HostProc.HandleCount, $HostProc.Threads.Count) }
        }
        $HostProc.Refresh(); $m1 = @($HostProc.PrivateMemorySize64, $HostProc.HandleCount, $HostProc.Threads.Count)
        Info ('nach Runde 5 / 25: {0:N1} / {1:N1} MB, {2} / {3} Handles, {4} / {5} Faeden' -f ($m0[0] / 1MB), ($m1[0] / 1MB), $m0[1], $m1[1], $m0[2], $m1[2])
        Check '25-mal ein- und ausgehaengt: Speicher, Handles und Faeden wachsen nicht' ($m1[0] - $m0[0] -lt 20MB -and $m1[1] - $m0[1] -lt 15 -and $m1[2] - $m0[2] -lt 5)
        Check 'Inhalt nach 25 Rundlaeufen' ([IT]::Verify('U:\r', 77) -eq 0)
        # Bezeichnung im Betrieb aendern: sofort sichtbar, bleibt nach dem Wiedereinhaengen (Aenderung ueber Windows: system.ps1)
        & $Ctl update U label=Anders | Out-Null; $a1 = Wait-Until { ([IO.DriveInfo]'U').VolumeLabel -eq 'Anders' } 5
        & $Ctl dismount U | Out-Null; & $Ctl mount U | Out-Null; $a2 = Wait-Until { ([IO.DriveInfo]'U').VolumeLabel -eq 'Anders' } 5
        Check "Bezeichnung geaendert: sofort sichtbar ($a1), nach dem Wiedereinhaengen noch da ($a2)" ($a1 -and $a2 -and (State 'U') -match 'Anders')
        # Umbenennen: gleicher Inhalt unter neuem Buchstaben, ein Eintrag; ohne Image bleibt es unmoeglich, solange eingehaengt
        $o = Invoke-Ctl update U letter=V; Check 'Buchstabe eingehaengt aendern: abgelehnt' ($LASTEXITCODE -ne 0 -and (Test-Path 'U:\r'))
        & $Ctl dismount U | Out-Null; $o = Invoke-Ctl update U letter=V 'label=ITV'; $rc = $LASTEXITCODE; & $Ctl mount V | Out-Null; Assert-Drive V ITV
        Check 'Buchstabe ausgehaengt aendern: Inhalt unter V:, U: weg' ($rc -eq 0 -and [IT]::Verify('V:\r', 77) -eq 0 -and -not (State 'U'))
        # Neustart der Instanz: Einstellungen und Inhalt bleiben
        & $Ctl update V 'label=Mit \"Anf\" 1' autosave=30 auto | Out-Null
        $o = Invoke-Ctl quit; Check 'Beenden sichert und endet' ($LASTEXITCODE -eq 0 -and $HostProc.WaitForExit(15000))
        Start-TestHost; Assert-Drive V 'Mit "Anf" 1'
        Check 'nach dem Neustart eingehaengt, Inhalt und Einstellungen gleich' ([IT]::Verify('V:\r', 77) -eq 0 -and (State 'V') -match 'alle 30 min')
        # Grenzwerte der Kommandozeile
        $bad = 0; foreach ($a in 'nan', 'inf', '1e9999', '-5', '0x10', '10X', 'autosave=-1', 'autosave=30min', 'autosave=4294967297', 'letter=VW') { Invoke-Ctl update V $a | Out-Null; if ($LASTEXITCODE -eq 0) { $bad++; Info "angenommen: $a" } }
        Check 'ungueltige Groessen, Intervalle und Buchstaben abgelehnt' ($bad -eq 0 -and (State 'V') -match '512,0\d? MB' -and (State 'V') -match 'alle 30 min')
        # Groesse im Betrieb: unter den Belegungsstand geht nicht, 16,5 MB bleiben genau
        $o = Invoke-Ctl resize V 16M; Check 'Verkleinern unter die Belegung abgelehnt, Inhalt bleibt' ($LASTEXITCODE -ne 0 -and [IT]::Verify('V:\r', 77) -eq 0)
        $o = Invoke-Ctl resize V 600.5M; $rc = $LASTEXITCODE; $null = Wait-Until { ([IO.DriveInfo]'V').TotalSize -ne 512MB } 5   # Windows merkt sich die alte Groesse kurz
        Check "Groesse mit Bruchteil genau ($o, $(([IO.DriveInfo]'V').TotalSize) Bytes)" ($rc -eq 0 -and ([IO.DriveInfo]'V').TotalSize -eq 600.5MB)
        # Voll: sauberer Fehler, nichts Vorhandenes leidet
        $err = ''; try { [IO.File]::WriteAllBytes('V:\voll.bin', (New-Object byte[] 700MB)) } catch { $err = $_.Exception.InnerException.HResult }
        Check "volles Laufwerk meldet 'Speicherplatz reicht nicht' ($err)" ($err -eq -2147024784 -and [IT]::Verify('V:\r', 77) -eq 0)
    }
    Test-Hook
} catch { Write-TestAbort $_ } finally { if ($substW) { cmd /c subst W: /d }; Remove-TestEnv }
exit (Get-TestExit)
