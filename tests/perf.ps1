# Geschwindigkeitsvergleich zweier Programmstaende (kein Bestanden/Fehlgeschlagen, nur Messwerte; Laufwerke U: und V:).
# Aufruf: tests\perf.ps1 -Old <Ordner mit alten Programmen> [-Rounds 8]   Neu = build\bin
# Beide Staende laufen gleichzeitig und arbeiten reihum. Nacheinander gestartet weicht selbst derselbe Stand um 5 bis 10 %
# von sich ab, dann misst man den Zustand des PCs statt der Programme.
param([Parameter(Mandatory = $true)][string]$Old, [int]$Rounds = 8)
. "$PSScriptRoot\testenv.ps1"
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Diagnostics; using System.Threading.Tasks;
public static class PF {
    const int BL = 1 << 20, N = 700; static ParallelOptions four = new ParallelOptions { MaxDegreeOfParallelism = 4 };
    static byte[] Data(bool text) { var b = new byte[BL]; var r = new Random(4); if (!text) { r.NextBytes(b); return b; } for (int i = 0; i < BL; i++) b[i] = (byte)(32 + ((i * 7 + i / 97 + (r.Next(40) == 0 ? r.Next(9) : 0)) % 90)); return b; }
    static byte[][] data = { Data(false), Data(true) };
    public static double Write(string p, bool text) { var b = data[text ? 1 : 0]; var w = Stopwatch.StartNew();
        using (var f = new FileStream(p, FileMode.Create, FileAccess.Write, FileShare.None, 1, FileOptions.SequentialScan)) for (int i = 0; i < N; i++) f.Write(b, 0, BL);
        return N / w.Elapsed.TotalSeconds; }
    // ohne Windows-Cache, damit das RAM-Laufwerk selbst gemessen wird
    public static double Read(string p) { var g = new byte[BL]; var w = Stopwatch.StartNew();
        using (var f = new FileStream(p, FileMode.Open, FileAccess.Read, FileShare.Read, 1, (FileOptions)0x20000000)) while (f.Read(g, 0, BL) > 0) { }
        return N / w.Elapsed.TotalSeconds; }
    public static double Rand(string p) { const int per = 6000; var w = Stopwatch.StartNew();
        Parallel.For(0, 4, four, t => { var r = new Random(t); var q = new byte[4096];
            using (var f = new FileStream(p, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 4096, (FileOptions)0x20000000)) for (int i = 0; i < per; i++) { f.Position = (long)r.Next(0, N * 256) * 4096; f.Read(q, 0, 4096); } });
        return per * 4 / w.Elapsed.TotalSeconds / 1000; }
    public static double[] Small(string d) { const int n = 3000; var s = new byte[4096]; Array.Copy(data[0], s, 4096); Directory.CreateDirectory(d); var r = new double[3];
        var w = Stopwatch.StartNew(); Parallel.For(0, n, four, i => File.WriteAllBytes(d + "\\" + i, s)); r[0] = n / w.Elapsed.TotalSeconds / 1000;
        w.Restart(); Parallel.For(0, n, four, i => File.ReadAllBytes(d + "\\" + i)); r[1] = n / w.Elapsed.TotalSeconds / 1000;
        w.Restart(); Parallel.For(0, n, four, i => File.Delete(d + "\\" + i)); r[2] = n / w.Elapsed.TotalSeconds / 1000; return r; }
}
'@
$names = 'Schreiben MB/s', 'Lesen MB/s', 'Lesen 4K Tsd/s', 'Dateien anlegen Tsd/s', 'Dateien lesen Tsd/s', 'Dateien loeschen Tsd/s'
$vars = 'TestDir', 'Bin', 'Work', 'Ctl', 'HostProc', 'Letters'; $run = [ordered]@{}; $res = @{}
function Use($r) { foreach ($v in $vars) { Set-Variable $v $r[$v] -Scope Script }; $env:RDB_INSTANCE = $r.Inst }
function Median($a) { $s = @($a | Sort-Object); ($s[[int][Math]::Floor(($s.Count - 1) / 2)] + $s[[int][Math]::Floor($s.Count / 2)]) / 2 }
function Turn([int]$k, [scriptblock]$b) { foreach ($n in $(if ($k % 2) { 'neu', 'alt' } else { 'alt', 'neu' })) { & $b $n "$($run[$n].L):\"; Start-Sleep -Milliseconds 50 } }
try {
    foreach ($v in @('alt', 'U', $Old), @('neu', 'V', '')) {
        $env:RDB_TEST_BIN = $v[2]; New-TestEnv "perf-$($v[0])" @($v[1]); Start-TestHost
        $r = @{ L = $v[1]; Inst = $env:RDB_INSTANCE }; foreach ($n in $vars) { $r[$n] = Get-Variable $n -Scope Script -ValueOnly }; $run[$v[0]] = $r
    }
    foreach ($c in 'off', 'fast') {
        $text = $c -eq 'fast'; foreach ($n in 'alt', 'neu') { $res["$n/$c"] = @(foreach ($i in 0..5) { , (New-Object Collections.ArrayList) }) }
        foreach ($r in $run.Values) { Use $r; & $Ctl create $r.L 2G label=RDBPerf noauto nosave "compress=$c" | Out-Null; Assert-Drive $r.L RDBPerf; $null = [PF]::Write("$($r.L):\s.bin", $text) }
        for ($k = 0; $k -lt $Rounds; $k++) { Turn $k { param($n, $d) $null = $res["$n/$c"][0].Add([PF]::Write("${d}s.bin", $text)) } }
        if ($text) { Start-Sleep 4 }   # der Hintergrund komprimiert erst nach einer kurzen Pause
        for ($k = 0; $k -lt $Rounds; $k++) { Turn $k { param($n, $d) $null = $res["$n/$c"][1].Add([PF]::Read("${d}s.bin")); $null = $res["$n/$c"][2].Add([PF]::Rand("${d}s.bin")) } }
        for ($k = 0; $k -lt $Rounds; $k++) { Turn $k { param($n, $d) $x = [PF]::Small("${d}k"); foreach ($i in 0..2) { $null = $res["$n/$c"][3 + $i].Add($x[$i]) } } }
        foreach ($r in $run.Values) { Use $r; & $Ctl delete $r.L force discard | Out-Null }
    }
    foreach ($c in 'off', 'fast') { for ($i = 0; $i -lt 6; $i++) { $a = Median $res["alt/$c"][$i]; $n = Median $res["neu/$c"][$i]; '{0,-6}{1,-24}alt {2,9:N1}   neu {3,9:N1}   {4,6:+0.0;-0.0} %   (Median aus {5} Runden)' -f $c, $names[$i], $a, $n, (($n / $a - 1) * 100), $Rounds } }
    foreach ($r in $run.Values) { $r.HostProc.Refresh() }
    'Speicher der Instanz am Ende: alt {0:N1} MB, neu {1:N1} MB' -f ($run['alt'].HostProc.PrivateMemorySize64 / 1MB), ($run['neu'].HostProc.PrivateMemorySize64 / 1MB)
} catch { Write-TestAbort $_ } finally { Remove-TestEnv; foreach ($r in $run.Values) { Use $r; Remove-TestEnv } }
exit (Get-TestExit)
