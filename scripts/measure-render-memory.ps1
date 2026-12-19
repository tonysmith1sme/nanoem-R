# Run alongside nanoem-R. Stop with Ctrl+C or close the application.
[CmdletBinding()]
param(
    [int]$ProcessId,
    [string]$OutputPath = (Join-Path $env:TEMP ("nanoem-memory-{0}.csv" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(0,86400)][int]$Samples = 0
)
$ErrorActionPreference = 'Stop'
if ($ProcessId) {
    $app = Get-Process -Id $ProcessId
} else {
    $apps = @(Get-Process -Name 'nanoem-R' -ErrorAction SilentlyContinue)
    if ($apps.Count -ne 1) { throw 'Start nanoem-R first. For multiple instances specify -ProcessId.' }
    $app = $apps[0]
}
if (Test-Path -LiteralPath $OutputPath) { throw "File already exists: $OutputPath" }
Write-Host "Monitoring PID $($app.Id). CSV: $OutputPath"
$prefix = "pid_$($app.Id)_"
$count = 0
while (!$app.HasExited) {
    $gpu = @(Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory -Filter "Name LIKE '$prefix%'" |
        Where-Object { $_.Name.StartsWith($prefix) })
    $memory = Get-CimInstance Win32_PerfFormattedData_PerfOS_Memory
    $app.Refresh()
    if ($app.HasExited) { break }
    # Windows PowerShell 5.1 cannot parse these conditional values inside the hash literal.
    $dedicated = $null
    $shared = $null
    if ($gpu.Count) {
        $dedicated = [math]::Round(($gpu | Measure-Object DedicatedUsage -Sum).Sum / 1MB)
        $shared = [math]::Round(($gpu | Measure-Object SharedUsage -Sum).Sum / 1MB)
    }
    $row = [pscustomobject]@{
        Time = (Get-Date).ToString('o')
        PID = $app.Id
        WorkingMiB = [math]::Round($app.WorkingSet64 / 1MB)
        PrivateMiB = [math]::Round($app.PrivateMemorySize64 / 1MB)
        DedicatedMiB = $dedicated
        SharedMiB = $shared
        AvailableMiB = $memory.AvailableMBytes
    }
    $row | Export-Csv -LiteralPath $OutputPath -NoTypeInformation -Append -Encoding UTF8
    Write-Host "RAM $($row.WorkingMiB) MiB | Dedicated $($row.DedicatedMiB) MiB | Shared $($row.SharedMiB) MiB"
    $count++
    if ($Samples -and $count -ge $Samples) { break }
    Start-Sleep -Seconds 1
}
