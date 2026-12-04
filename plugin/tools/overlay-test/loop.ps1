param([string]$prefix,[int]$start,[int]$count,[int]$step)
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Start-Sleep -Milliseconds $start
$s=[System.Windows.Forms.Screen]::PrimaryScreen.Bounds
for($i=0;$i -lt $count;$i++){
 $b=New-Object System.Drawing.Bitmap $s.Width,$s.Height
 $g=[System.Drawing.Graphics]::FromImage($b); $g.CopyFromScreen($s.Location,[System.Drawing.Point]::Empty,$s.Size)
 $b.Save("$prefix$i.png"); Start-Sleep -Milliseconds $step }
