<#
.SYNOPSIS
    Local end-to-end latency gate for ai.exe (P99 by default).

.DESCRIPTION
    Runs `ai.exe --benchmark-providers --bench-e2e` N times, reads the summary row
    each run appends to the e2e CSV, and compares the chosen percentile against
    the versioned baseline in tools/perf/baseline.json.

    Rules (2026-12-14 campaign):
      * default metric = total P99;
      * a stage fails when it exceeds BOTH +5% relative and +2 ms absolute over
        its baseline, i.e. the accepted ceiling is max(baseline*1.05, baseline+2ms);
      * CoV of the measured percentile across repetitions is printed; above 10%
        the verdict is NOISY and no pass/fail is claimed.

    This gate is LOCAL ONLY: no hosted CI, no GPU runner. Run it on an idle
    machine; a loaded host makes the percentiles meaningless (the script records
    the CPU load and compiler processes it saw, refuses with ENVIRONMENT_NOT_IDLE when they are not clean, and says NOISY when the spread is too wide).

    Exit codes: 0 = PASS, 1 = FAIL, 2 = bench error, 3 = NOISY (inconclusive), 4 = ENVIRONMENT_NOT_IDLE (nothing measured).

.PARAMETER Exe
    ai.exe to measure. Default: build\cuda\Release\ai.exe under the repo root.

.PARAMETER Runs
    Timed iterations per bench process. Default 1000.

.PARAMETER Warmup
    Warmup iterations per bench process. Default 200.

.PARAMETER Repetitions
    Separate bench processes. Default 3.

.PARAMETER Attempts
    Maximum batches tried when a batch is too spread to conclude (CoV > 10%).
    The batch with the lowest CoV is kept; retrying never loosens the rule.
    Default 3.

.PARAMETER Metric
    CSV stage prefix to gate on: total (default), preprocess, inference,
    postprocess, acquire, send_input.

.PARAMETER Baseline
    Baseline JSON. Default: tools\perf\baseline.json.

.PARAMETER UpdateBaseline
    Rewrite the baseline with this run's measured values (median across
    repetitions). Only use after an intended, measured improvement.

.PARAMETER AllowBusy
    Measure even when the host looks loaded (the CoV rule still applies).

.PARAMETER MaxCpuPercent
    CPU ceiling for a conforming environment. Default 15. Raising it is allowed
    but the run is then marked NON_CONFORMING and the value is stored in the
    baseline: a run above the default can be measured, it cannot prove a fine
    gain.

.PARAMETER SkipPrewarm
    Skip the discarded first process (cold DLL mapping / GPU clock ramp).

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tools\perf\latency_gate.ps1
#>
[CmdletBinding()]
param(
    [string]$Exe = "",
    [int]$Runs = 1000,
    [int]$Warmup = 200,
    [int]$Repetitions = 3,
    [int]$Attempts = 3,
    [ValidateSet("total", "preprocess", "inference", "postprocess", "acquire", "send_input")]
    [string]$Metric = "total",
    [string]$Baseline = "",
    [switch]$UpdateBaseline,
    [switch]$ForceBaseline,
    [switch]$AllowBusy,
    [ValidateRange(1, 100)]
    [int]$MaxCpuPercent = 15,
    [switch]$SkipPrewarm
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$scriptPath = $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $scriptPath))
$inv = [System.Globalization.CultureInfo]::InvariantCulture

if ([string]::IsNullOrWhiteSpace($Exe)) {
    $Exe = Join-Path $repoRoot "build\cuda\Release\ai.exe"
}
$Exe = [System.IO.Path]::GetFullPath($Exe)
if (-not (Test-Path -LiteralPath $Exe)) {
    Write-Host "[gate] ai.exe not found: $Exe" -ForegroundColor Red
    exit 2
}
if ([string]::IsNullOrWhiteSpace($Baseline)) {
    $Baseline = Join-Path $repoRoot "tools\perf\baseline.json"
}

function ConvertTo-InvariantDouble {
    param([string]$Text)
    $value = 0.0
    if ([string]::IsNullOrWhiteSpace($Text)) { return $null }
    if ([double]::TryParse($Text, [System.Globalization.NumberStyles]::Float, $inv, [ref]$value)) {
        return $value
    }
    return $null
}

# The bench needs the CUDA runtime DLLs on PATH when cudart is not next to the exe.
$cudaRoot = "C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA"
if (Test-Path -LiteralPath $cudaRoot) {
    $cudaBin = Get-ChildItem -LiteralPath $cudaRoot -Directory |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "bin\x64" } |
        Where-Object { Test-Path -LiteralPath $_ } |
        Select-Object -First 1
    if ($cudaBin -and ($env:PATH -notlike "*$cudaBin*")) {
        $env:PATH = "$cudaBin;$env:PATH"
    }
}

function Get-HostLoadPercent {
    try {
        $load = (Get-CimInstance -ClassName Win32_Processor -ErrorAction Stop |
            Measure-Object -Property LoadPercentage -Average).Average
        if ($null -eq $load) { return $null }
        return [double]$load
    }
    catch {
        return $null
    }
}

# Reads the last data row of an e2e CSV and returns a hashtable of column -> text.
function Read-LastCsvRow {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) { throw "e2e CSV was not written: $Path" }
    $lines = @(Get-Content -LiteralPath $Path | Where-Object { $_ -ne "" })
    if ($lines.Count -lt 2) { throw "e2e CSV has no data row: $Path" }
    $header = $lines[0].Split(',')
    $row = $lines[$lines.Count - 1].Split(',')
    if ($row.Count -ne $header.Count) {
        throw "e2e CSV header/data column count mismatch ($($header.Count) vs $($row.Count)): $Path"
    }
    $result = @{}
    for ($i = 0; $i -lt $header.Count; $i++) {
        $result[$header[$i]] = $row[$i]
    }
    return $result
}

function Get-Stat {
    param([double[]]$Values)
    if ($Values.Count -eq 0) { return $null }
    $mean = ($Values | Measure-Object -Average).Average
    if ($Values.Count -lt 2) {
        return [pscustomobject]@{ Mean = $mean; Stdev = 0.0; CoV = 0.0; Min = $Values[0]; Max = $Values[0]; Median = $Values[0] }
    }
    $variance = 0.0
    foreach ($v in $Values) { $variance += [math]::Pow($v - $mean, 2) }
    $stdev = [math]::Sqrt($variance / ($Values.Count - 1))
    $sorted = @($Values | Sort-Object)
    $median = if ($sorted.Count % 2 -eq 1) {
        $sorted[[int](($sorted.Count - 1) / 2)]
    } else {
        ($sorted[$sorted.Count / 2 - 1] + $sorted[$sorted.Count / 2]) / 2.0
    }
    $cov = if ($mean -ne 0) { $stdev / [math]::Abs($mean) } else { 0.0 }
    return [pscustomobject]@{
        Mean = $mean; Stdev = $stdev; CoV = $cov
        Min = $sorted[0]; Max = $sorted[$sorted.Count - 1]; Median = $median
    }
}

$stages = @("total", "preprocess", "inference", "postprocess", "acquire", "send_input")

# ---- baseline ---------------------------------------------------------------
$baselineData = $null
if (Test-Path -LiteralPath $Baseline) {
    $baselineData = Get-Content -LiteralPath $Baseline -Raw | ConvertFrom-Json
} elseif (-not $UpdateBaseline) {
    Write-Host "[gate] no baseline at $Baseline; run once with -UpdateBaseline to create it" -ForegroundColor Yellow
    exit 2
}

$maxCov = 0.10
$relMargin = 0.05
$absMarginMs = 2.0
if ($baselineData -and $baselineData.tolerance) {
    if ($null -ne $baselineData.tolerance.max_cov) { $maxCov = [double]$baselineData.tolerance.max_cov }
    if ($null -ne $baselineData.tolerance.relative) { $relMargin = [double]$baselineData.tolerance.relative }
    if ($null -ne $baselineData.tolerance.absolute_ms) { $absMarginMs = [double]$baselineData.tolerance.absolute_ms }
}

# ---- environment ------------------------------------------------------------
# The gate refuses to produce a verdict on a machine that is not idle: a build,
# a VM or an IDE beside the bench is what made earlier runs unusable (CoV 9-20 %
# and one invalid "-19 %" batch). Compilers and CPU are hard rules; VMs are
# reported because the CPU sample already covers their cost.
function Get-EnvironmentState {
    $compilers = @(Get-Process -Name cl, ninja, msbuild, cmake, nvcc, link, clang, clang-cl -ErrorAction SilentlyContinue |
        Select-Object -ExpandProperty Name -Unique)
    $vms = @(Get-Process -Name VBoxHeadless, qemu-system-x86_64, qemu-system-x86_64w, vmware-vmx, vmmem, vmwp -ErrorAction SilentlyContinue |
        Select-Object -ExpandProperty Name -Unique)
    $loads = @()
    for ($i = 0; $i -lt 3; $i++) {
        $sample = Get-HostLoadPercent
        if ($null -ne $sample) { $loads += $sample }
        Start-Sleep -Milliseconds 200
    }
    $cpu = if ($loads.Count -gt 0) { ($loads | Measure-Object -Average).Average } else { $null }
    $os = Get-CimInstance Win32_OperatingSystem -ErrorAction SilentlyContinue
    $freeGb = if ($os) { [math]::Round($os.FreePhysicalMemory / 1MB, 2) } else { $null }
    return [pscustomobject]@{ Cpu = $cpu; FreeGb = $freeGb; Compilers = $compilers; Vms = $vms }
}

$environment = Get-EnvironmentState
$cpuText = if ($null -eq $environment.Cpu) { "unknown" } else { ("{0:N1}%" -f $environment.Cpu) }
$compilerText = if ($environment.Compilers.Count -eq 0) { "none" } else { ($environment.Compilers -join ",") }
$vmText = if ($environment.Vms.Count -eq 0) { "none" } else { ($environment.Vms -join ",") }
Write-Host "[gate] environment : cpu=$cpuText max_cpu=$MaxCpuPercent% free_ram_gb=$($environment.FreeGb) compilers=$compilerText vms=$vmText"

$environmentNotIdle = ($environment.Compilers.Count -gt 0) -or
    (($null -ne $environment.Cpu) -and ($environment.Cpu -gt $MaxCpuPercent))
if ($MaxCpuPercent -gt 15) {
    Write-Host ("[gate] NON_CONFORMING: max_cpu={0} (default 15); the figures below can be recorded but cannot prove a fine gain" -f $MaxCpuPercent) -ForegroundColor Yellow
}
if ($environmentNotIdle -and (-not $AllowBusy)) {
    Write-Host ((("[gate] VERDICT: ENVIRONMENT_NOT_IDLE - cpu={0} max_cpu={1}% compilers={2} vms={3}; nothing was measured " +
        "(stop the build/VM/IDE, raise -MaxCpuPercent knowingly, or pass -AllowBusy to record an overridden run)") -f `
        $cpuText, $MaxCpuPercent, $compilerText, $vmText)) -ForegroundColor Yellow
    exit 4
}
if ($environmentNotIdle) {
    Write-Host "[gate] ENVIRONMENT_OVERRIDDEN by -AllowBusy; the figures below are recorded, not a verdict" -ForegroundColor Yellow
}

Write-Host "[gate] exe      : $Exe"
Write-Host "[gate] baseline : $Baseline"
Write-Host "[gate] params   : runs=$Runs warmup=$Warmup repetitions=$Repetitions metric=$Metric"

# ---- bench process ----------------------------------------------------------
function Invoke-BenchProcess {
    param([string]$Tag, [int]$RunCount)
    $csv = Join-Path ([System.IO.Path]::GetTempPath()) ("sunone-latency-{0}-{1}.csv" -f $PID, $Tag)
    if (Test-Path -LiteralPath $csv) { Remove-Item -LiteralPath $csv -Force }
    $benchArgs = @(
        "--benchmark-providers",
        "--bench-e2e",
        "--bench-runs", "$RunCount",
        "--bench-warmup", "$Warmup",
        "--bench-e2e-results", $csv
    )
    $log = Join-Path ([System.IO.Path]::GetTempPath()) ("sunone-latency-{0}-{1}.log" -f $PID, $Tag)
    # PS 5.1 turns a native program's stderr into a terminating error when the
    # preference is Stop, and the bench writes its DDA note on stderr.
    $previousPreference = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & $Exe @benchArgs *> $log
        $code = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $previousPreference
    }
    if ($code -ne 0) {
        Write-Host "[gate] ai.exe exited $code" -ForegroundColor Red
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log | Select-Object -Last 20 }
        exit 2
    }
    Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
    $row = Read-LastCsvRow -Path $csv
    Remove-Item -LiteralPath $csv -Force -ErrorAction SilentlyContinue
    if ($row["status"] -ne "ok") {
        Write-Host "[gate] bench status=$($row["status"]) error=$($row["error"])" -ForegroundColor Red
        exit 2
    }
    return $row
}

# ---- repetitions ------------------------------------------------------------
# A batch that is too spread to conclude is retried up to -Attempts times; the
# batch with the lowest CoV is kept. Retrying never loosens the rule, it only
# gives the host another chance to be quiet.
$best = $null
$quietBest = $null
for ($attempt = 1; $attempt -le $Attempts; $attempt++) {
    $samples = @{}
    foreach ($stage in $stages) { $samples[$stage] = @{ "$stage p50" = @(); "$stage p95" = @(); "$stage p99" = @() } }

    # Discard one process so the timed reps never inherit the cold first launch
    # (DLL mapping from disk, GPU clock ramp): a cold start is not a latency
    # regression and must not be gated.
    if (($attempt -eq 1) -and (-not $SkipPrewarm)) {
        Write-Host "[gate] prewarm (discarded) ..."
        $prewarmRuns = [math]::Min($Runs, 200)
        Invoke-BenchProcess -Tag "prewarm" -RunCount $prewarmRuns | Out-Null
    }

    for ($rep = 1; $rep -le $Repetitions; $rep++) {
        Write-Host ("[gate] attempt {0}/{1} run {2}/{3} ..." -f $attempt, $Attempts, $rep, $Repetitions)
        $row = Invoke-BenchProcess -Tag "a${attempt}r$rep" -RunCount $Runs

        foreach ($stage in $stages) {
            foreach ($p in @("p50", "p95", "p99")) {
                $column = "${stage}_${p}_ms"
                if (-not $row.ContainsKey($column)) { throw "CSV column missing: $column" }
                $value = ConvertTo-InvariantDouble $row[$column]
                if ($null -ne $value) { $samples[$stage]["$stage $p"] += $value }
            }
        }
        Write-Host ("[gate] attempt {0} run {1}: total p50={2} p95={3} p99={4} load_s={5}" -f `
            $attempt, $rep, $row["total_p50_ms"], $row["total_p95_ms"], $row["total_p99_ms"], $row["load_s"])
    }

    $attemptP99 = Get-Stat -Values ([double[]]$samples[$Metric]["$Metric p99"])
    if (-not $attemptP99) { throw "no samples for metric $Metric" }
    Write-Host ("[gate] attempt {0}: {1}_p99={2:N3} ms CoV={3:N1}%" -f `
        $attempt, $Metric, $attemptP99.Median, ($attemptP99.CoV * 100.0))

    $candidate = [pscustomobject]@{ Samples = $samples; P99 = $attemptP99; Attempt = $attempt }
    if (($null -eq $best) -or ($attemptP99.CoV -lt $best.P99.CoV)) { $best = $candidate }
    if ($attemptP99.CoV -le $maxCov) {
        # For a baseline capture the quietest batch wins (lowest P99), not the
        # one with the smallest CoV: a busy host can be consistently slow.
        if (($null -eq $quietBest) -or ($attemptP99.Median -lt $quietBest.P99.Median)) {
            $quietBest = $candidate
        }
        if (-not $UpdateBaseline) { break }
    }

    if ($attempt -lt $Attempts) {
        Write-Host ("[gate] CoV {0:N1}% > {1:N0}%: attempt retried, the machine was not quiet" -f `
            ($attemptP99.CoV * 100.0), ($maxCov * 100.0)) -ForegroundColor Yellow
    }
}

$samples = $best.Samples
if ($UpdateBaseline -and ($null -ne $quietBest)) { $best = $quietBest; $samples = $best.Samples }
# ---- verdict ---------------------------------------------------------------
$metricP99 = $best.P99

Write-Host ""
Write-Host ("environment at measurement: cpu={0} max_cpu={1}% free_ram_gb={2} compilers={3} vms={4}" -f `
    $cpuText, $MaxCpuPercent, $environment.FreeGb, $compilerText, $vmText)
Write-Host ("measured (ms, attempt {0}, {1} repetitions of {2} runs)" -f $best.Attempt, $Repetitions, $Runs)
Write-Host ("{0,-12} {1,9} {2,9} {3,9} {4,9} {5,9} {6,9}" -f "stage", "p50 med", "p95 med", "p99 med", "p99 min", "p99 max", "p99 CoV")
foreach ($stage in $stages) {
    $p50 = Get-Stat -Values ([double[]]$samples[$stage]["$stage p50"])
    $p95 = Get-Stat -Values ([double[]]$samples[$stage]["$stage p95"])
    $p99 = Get-Stat -Values ([double[]]$samples[$stage]["$stage p99"])
    if (-not $p50) { continue }
    Write-Host ("{0,-12} {1,9:N3} {2,9:N3} {3,9:N3} {4,9:N3} {5,9:N3} {6,8:N1}%" -f `
        $stage, $p50.Median, $p95.Median, $p99.Median, $p99.Min, $p99.Max, ($p99.CoV * 100.0))
}

$gateValue = $metricP99.Median
$baselineValue = $null
if ($baselineData -and $baselineData.metrics -and $baselineData.metrics.$Metric) {
    $baselineValue = [double]$baselineData.metrics.$Metric.p99
}

if ($baselineValue -ne $null) {
    $ceiling = [math]::Max($baselineValue * (1.0 + $relMargin), $baselineValue + $absMarginMs)
    Write-Host ""
    Write-Host ("[gate] metric {0}_p99: baseline={1:N3} ms ceiling={2:N3} ms (max of +{3:N0}% and +{4:N1} ms) measured={5:N3} ms" -f `
        $Metric, $baselineValue, $ceiling, ($relMargin * 100.0), $absMarginMs, $gateValue)
}

if ($UpdateBaseline) {
    # A baseline is the quiet reference, not a moving average: never raise it
    # because the host happened to be busy. -ForceBaseline overrides after an
    # intended, measured change.
    if (($null -ne $baselineValue) -and ($gateValue -gt $baselineValue) -and (-not $ForceBaseline)) {
        Write-Host ("[gate] measured {0}_p99 {1:N3} ms is above the existing baseline {2:N3} ms; baseline kept (use -ForceBaseline to overwrite)" -f `
            $Metric, $gateValue, $baselineValue) -ForegroundColor Yellow
        exit 0
    }
    $stageTable = [ordered]@{}
    foreach ($stage in $stages) {
        $p50 = Get-Stat -Values ([double[]]$samples[$stage]["$stage p50"])
        $p95 = Get-Stat -Values ([double[]]$samples[$stage]["$stage p95"])
        $p99 = Get-Stat -Values ([double[]]$samples[$stage]["$stage p99"])
        if (-not $p50) { continue }
        $stageTable[$stage] = [ordered]@{
            p50     = [math]::Round($p50.Median, 3)
            p95     = [math]::Round($p95.Median, 3)
            p99     = [math]::Round($p99.Median, 3)
            cov_p99 = [math]::Round($p99.CoV, 4)
        }
    }
    $gpu = "unknown"
    if (Get-Command nvidia-smi -ErrorAction SilentlyContinue) {
        $gpu = (& nvidia-smi --query-gpu=name,compute_cap --format=csv,noheader 2>$null | Select-Object -First 1)
    }
    $doc = [ordered]@{
        schema       = 1
        captured_utc = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
        machine      = [ordered]@{
            gpu             = "$gpu".Trim()
            cpu             = $cpuText
            free_ram_gb     = $environment.FreeGb
            compilers       = $compilerText
            vms             = $vmText
            max_cpu_percent = $MaxCpuPercent
            conforming      = ($MaxCpuPercent -le 15)
            note            = "Local gate only: no hosted CI, no GPU runner. Recapture on an idle machine."
        }
        bench        = [ordered]@{
            exe         = $Exe
            runs        = $Runs
            warmup      = $Warmup
            repetitions = $Repetitions
            bench_args  = "--benchmark-providers --bench-e2e"
        }
        gate_metric  = $Metric
        tolerance    = [ordered]@{
            relative    = $relMargin
            absolute_ms = $absMarginMs
            max_cov     = $maxCov
        }
        metrics      = $stageTable
    }
    $doc | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $Baseline -Encoding UTF8
    Write-Host "[gate] baseline updated: $Baseline"
    Write-Host ("[gate] VERDICT: BASELINE WRITTEN - {0}_p99={1:N3} ms (CoV {2:N1}%)" -f `
        $Metric, $gateValue, ($metricP99.CoV * 100.0)) -ForegroundColor Green
    exit 0
}

if ($metricP99.CoV -gt $maxCov) {
    Write-Host ("[gate] VERDICT: NOISY - CoV {0:N1}% > {1:N0}%; the measurement is too spread to conclude" -f `
        ($metricP99.CoV * 100.0), ($maxCov * 100.0)) -ForegroundColor Yellow
    exit 3
}

if ($baselineValue -eq $null) {
    Write-Host "[gate] VERDICT: PASS - no baseline for $Metric yet, measured only" -ForegroundColor Green
    exit 0
}

if ($gateValue -gt $ceiling) {
    Write-Host ("[gate] VERDICT: FAIL - {0}_p99 {1:N3} ms > ceiling {2:N3} ms" -f $Metric, $gateValue, $ceiling) -ForegroundColor Red
    exit 1
}

Write-Host ("[gate] VERDICT: PASS - {0}_p99 {1:N3} ms <= ceiling {2:N3} ms (CoV {3:N1}%)" -f `
    $Metric, $gateValue, $ceiling, ($metricP99.CoV * 100.0)) -ForegroundColor Green
exit 0
