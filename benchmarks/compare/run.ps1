# benchmarks/compare/run.ps1 — Reproducible Windows benchmark runner
# Usage: pwsh benchmarks/compare/run.ps1 [-Runs 3] [-QotroExe path] [-BaselineExe path] [-OutMarkdown path]
param(
    [int]$Runs = 3,
    [string]$QotroExe = "",
    [string]$BaselineExe = "",
    [string]$OutMarkdown = ""
)

$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $QotroExe) {
    $cand = Join-Path $dir "..\..\qotro.exe"
    if (Test-Path $cand) { $QotroExe = (Resolve-Path $cand).Path }
    elseif (Get-Command qotro -ErrorAction SilentlyContinue) { $QotroExe = (Get-Command qotro).Source }
    else { throw "Could not locate qotro.exe; pass -QotroExe <path>." }
}

$benchNames = @("int_while", "int_range", "fib", "float_loop", "arr_bench", "form_bench")
$labels = @{
    int_while  = '`int_while` (20M)'
    int_range  = '`int_range` (20M)'
    fib        = '`fib(34)` (recursive)'
    float_loop = '`float_loop` (5M)'
    arr_bench  = '`arr_bench` (1M)'
    form_bench = '`form_bench` (2M)'
}

function Get-Median([double[]]$vals) {
    $s = $vals | Sort-Object
    $n = $s.Count
    if ($n % 2 -eq 1) { return $s[[int][Math]::Floor($n / 2)] }
    return ($s[$n / 2 - 1] + $s[$n / 2]) / 2.0
}

function Format-Ms([double]$ms) {
    if ($ms -lt 10.0) { return ("{0:F2} ms" -f $ms) }
    return ("{0:F1} ms" -f $ms)
}

function Invoke-BenchRun([string]$label, [scriptblock]$cmd, [int]$nRuns) {
    $samples = @{}
    foreach ($b in $benchNames) { $samples[$b] = [System.Collections.Generic.List[double]]::new() }
    for ($r = 1; $r -le $nRuns; $r++) {
        $out = & $cmd
        if ($LASTEXITCODE -ne 0) { throw "$label failed on run $r (exit $LASTEXITCODE)" }
        foreach ($line in $out) {
            $parts = "$line".Trim().Split("|")
            if ($parts.Count -eq 3 -and $samples.ContainsKey($parts[0])) {
                $ms = [double]::Parse($parts[1], [System.Globalization.CultureInfo]::InvariantCulture)
                $samples[$parts[0]].Add($ms)
            }
        }
    }
    $med = @{}
    foreach ($b in $benchNames) {
        if ($samples[$b].Count -ne $nRuns) { throw "$label missing output for $b (got $($samples[$b].Count)/$nRuns)" }
        $med[$b] = Get-Median ($samples[$b].ToArray())
    }
    return $med
}

# Collect hardware & toolchain specs
$cpu = ((Get-CimInstance Win32_Processor | Select-Object -First 1).Name).Trim()
$os = ((Get-CimInstance Win32_OperatingSystem).Caption).Trim()
$ramGb = [Math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB, 1)
$qVer = (& $QotroExe --version 2>&1 | Select-Object -First 1).ToString().Trim()
$bVer = if ($BaselineExe -and (Test-Path $BaselineExe)) { (& $BaselineExe --version 2>&1 | Select-Object -First 1).ToString().Trim() } else { "" }
$nodeCmd = Get-Command node -ErrorAction SilentlyContinue
$nodeVer = if ($nodeCmd) { (& node --version).Trim() } else { "" }
$pyCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pyCmd) { $pyCmd = Get-Command python3 -ErrorAction SilentlyContinue }
$pyVer = if ($pyCmd) { (& $pyCmd.Source --version 2>&1).ToString().Trim() } else { "" }
$gccCmd = Get-Command gcc -ErrorAction SilentlyContinue
$gccVer = ""
$cExe = Join-Path $dir "bench_c.exe"

$results = [ordered]@{}
$columns = [System.Collections.Generic.List[string]]::new()

try {
    if ($BaselineExe -and (Test-Path $BaselineExe)) {
        $col = "Baseline ($bVer)"
        $columns.Add($col)
        $results[$col] = Invoke-BenchRun $col { & $BaselineExe (Join-Path $dir "bench.qo") } $Runs
    }

    $qCol = "**$qVer**"
    $columns.Add($qCol)
    $results[$qCol] = Invoke-BenchRun $qVer { & $QotroExe (Join-Path $dir "bench.qo") } $Runs

    if ($nodeCmd) {
        $col = "Node.js $nodeVer (V8)"
        $columns.Add($col)
        $results[$col] = Invoke-BenchRun $col { & node (Join-Path $dir "bench.js") } $Runs
    }

    if ($pyCmd) {
        $col = $pyVer
        $columns.Add($col)
        $results[$col] = Invoke-BenchRun $col { & $pyCmd.Source (Join-Path $dir "bench.py") } $Runs
    }

    if ($gccCmd) {
        $gccLine = (& gcc --version 2>&1 | Select-Object -First 1).ToString().Trim()
        if ($gccLine -match '(\d+\.\d+\.\d+)') { $gccVer = $matches[1] } else { $gccVer = $gccLine }
        & gcc -O3 (Join-Path $dir "bench.c") -o $cExe -lm
        if ($LASTEXITCODE -ne 0) { throw "gcc failed to compile bench.c" }
        $col = "C (gcc $gccVer -O3)"
        $columns.Add($col)
        $results[$col] = Invoke-BenchRun $col { & $cExe } $Runs
    }
} finally {
    if (Test-Path $cExe) { Remove-Item -Force $cExe -ErrorAction SilentlyContinue }
}

$specParts = [System.Collections.Generic.List[string]]::new()
$specParts.Add("$os x86_64")
$specParts.Add("CPU: $cpu")
$specParts.Add("RAM: $ramGb GB")
$specParts.Add($qVer)
if ($bVer) { $specParts.Add("Baseline: $bVer") }
if ($nodeVer) { $specParts.Add("Node.js $nodeVer") }
if ($pyVer) { $specParts.Add($pyVer) }
if ($gccVer) { $specParts.Add("GCC $gccVer (-O3)") }
$specLine = ($specParts -join " | ")

$hasBase = ($BaselineExe -and (Test-Path $BaselineExe))
$headerCols = @("Benchmark") + $columns
if ($hasBase) { $headerCols += "Speedup vs Baseline" }

$sb = [System.Text.StringBuilder]::new()
[void]$sb.AppendLine("> **Test Machine (median of $Runs runs):** $specLine")
[void]$sb.AppendLine("")
[void]$sb.AppendLine("| " + ($headerCols -join " | ") + " |")
$aligns = @(":---") + ($columns | ForEach-Object { "---:" })
if ($hasBase) { $aligns += "---:" }
[void]$sb.AppendLine("| " + ($aligns -join " | ") + " |")

foreach ($b in $benchNames) {
    $row = @($labels[$b])
    foreach ($col in $columns) {
        $v = Format-Ms $results[$col][$b]
        if ($col -eq $qCol) { $v = "**$v**" }
        $row += $v
    }
    if ($hasBase) {
        $baseCol = "Baseline ($bVer)"
        $sp = $results[$baseCol][$b] / $results[$qCol][$b]
        $row += ("**{0:F1}x**" -f $sp)
    }
    [void]$sb.AppendLine("| " + ($row -join " | ") + " |")
}

$md = $sb.ToString()
Write-Output $md
if ($OutMarkdown) {
    [System.IO.File]::WriteAllText($OutMarkdown, $md, (New-Object System.Text.UTF8Encoding($false)))
}
