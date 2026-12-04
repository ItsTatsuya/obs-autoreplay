param([string]$out, [int]$delay)
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Start-Sleep -Milliseconds $delay
$s=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$b=New-Object System.Drawing.Bitmap $s.Width,$s.Height
$g=[System.Drawing.Graphics]::FromImage($b); $g.CopyFromScreen($s.Location,[System.Drawing.Point]::Empty,$s.Size)
$b.Save($out); Write-Host "$($s.Width)x$($s.Height)"
