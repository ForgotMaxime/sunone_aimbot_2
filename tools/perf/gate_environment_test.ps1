param(
    [string]$Root = "C:\Users\humax\Desktop\sunone",
    [int]$HoldSeconds = 30
)
# Proof for the latency gate environment guard: start a dummy "compiler"
# (a copy of powershell.exe named cl.exe, spinning on one core), ask the gate to
# measure, then stop it. The gate must refuse with ENVIRONMENT_NOT_IDLE (exit 4)
# without measuring. Nothing is installed and no real build is started.

$ErrorActionPreference = "Continue"
$fakeDir = Join-Path $Root "build\fake-build"
New-Item -ItemType Directory -Force $fakeDir | Out-Null
$fakeExe = Join-Path $fakeDir "cl.exe"
Copy-Item (Join-Path $env:SystemRoot "System32\WindowsPowerShell\v1.0\powershell.exe") $fakeExe -Force

$proc = Start-Process -FilePath $fakeExe -ArgumentList "-NoProfile", "-Command", "while(`$true){}" -PassThru -WindowStyle Hidden
Start-Sleep -Seconds 2

try
{
    $log = Join-Path $Root "build\gate-busy.log"
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Root "tools\perf\latency_gate.ps1") *> $log
    $code = $LASTEXITCODE
    Write-Host "GATE_BUSY exit=$code"
}
finally
{
    if ($proc -and -not $proc.HasExited)
    {
        Stop-Process -Id $proc.Id -Force
    }
    Start-Sleep -Seconds 1
    if (-not $proc.HasExited)
    {
        Write-Host "GATE_BUSY fake process still alive after Stop-Process"
    }
    else
    {
        Write-Host "GATE_BUSY fake process stopped cleanly"
    }
}
