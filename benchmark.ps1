param(
    [string]$Path = "C:\",
    [ValidateRange(1, 20)][int]$Runs = 3,
    [ValidateRange(0, 10)][int]$Warmup = 1,
    [string]$Cli = ".\build\size.exe",
    [string]$OutFile = ""
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path -LiteralPath $Cli -PathType Leaf)) {
    throw "size.exe not found: $Cli"
}
$cliPath = (Resolve-Path -LiteralPath $Cli).Path

$principal = [Security.Principal.WindowsPrincipal]::new(
    [Security.Principal.WindowsIdentity]::GetCurrent())
$isAdmin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

$methods = @("api")
if ($isAdmin) {
    $methods += "mft"
} else {
    Write-Host 'Not elevated: skipping -m mft (run an elevated PowerShell for the $MFT benchmark).'
}

$results = [System.Collections.Generic.List[object]]::new()

foreach ($method in $methods) {
    for ($i = 1; $i -le $Warmup; $i++) {
        & $cliPath $Path -m $method --no-progress -d 0 -t 8 -j *> $null
        if ($LASTEXITCODE -ne 0) {
            throw "warm-up failed: method=$method exit=$LASTEXITCODE"
        }
    }

    for ($i = 1; $i -le $Runs; $i++) {
        $sw = [Diagnostics.Stopwatch]::StartNew()
        & $cliPath $Path -m $method --no-progress -d 0 -t 8 -j *> $null
        $code = $LASTEXITCODE
        $sw.Stop()

        $results.Add([pscustomobject]@{
            Method  = $method
            Run     = $i
            Seconds = [Math]::Round($sw.Elapsed.TotalSeconds, 3)
            ExitCode = $code
        })
    }
}

$results | Format-Table -AutoSize
if ($OutFile) {
    $results | Export-Csv -LiteralPath $OutFile -NoTypeInformation -Encoding utf8
    Write-Host "Wrote $OutFile"
}
