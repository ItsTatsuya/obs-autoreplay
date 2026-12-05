# Registers the "OBS AutoReplay" scheduled task: starts OBS minimized to the tray at sign-in, elevated
# (elevated OBS gets GPU scheduling priority, which keeps capture smooth when a game uses 100% of the GPU).
param(
  [Parameter(Mandatory=$true)][string]$ObsDir,
  [Parameter(Mandatory=$true)][string]$User
)
$ErrorActionPreference = 'Stop'
$exe = Join-Path $ObsDir 'bin\64bit\obs64.exe'
$wd  = Join-Path $ObsDir 'bin\64bit'
$action    = New-ScheduledTaskAction -Execute $exe -Argument '--minimize-to-tray' -WorkingDirectory $wd
$trigger   = New-ScheduledTaskTrigger -AtLogOn -User $User
$principal = New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive -RunLevel Highest
$settings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -Priority 4  # default task priority (7) runs OBS below normal
Register-ScheduledTask -TaskName 'OBS AutoReplay' -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
