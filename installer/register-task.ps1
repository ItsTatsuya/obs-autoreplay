param(
  [Parameter(Mandatory=$true)][string]$ObsDir,
  [Parameter(Mandatory=$true)][string]$User
)
$ErrorActionPreference = 'Stop'
$exe = Join-Path $ObsDir 'bin\64bit\obs64.exe'
$wd  = Join-Path $ObsDir 'bin\64bit'
$action    = New-ScheduledTaskAction -Execute $exe -Argument '--minimize-to-tray --disable-shutdown-check' -WorkingDirectory $wd
$trigger   = New-ScheduledTaskTrigger -AtLogOn -User $User
$principal = New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive -RunLevel Highest
$settings  = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -Priority 4  # default task priority (7) runs OBS below normal
Register-ScheduledTask -TaskName 'OBS AutoReplay' -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
