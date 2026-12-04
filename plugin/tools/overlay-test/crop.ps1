param([string]$n,[string]$corner)
Add-Type -AssemblyName System.Drawing
$b=[System.Drawing.Bitmap]::FromFile((Join-Path $PWD "$n.png"))
$w=520;$h=200
$x= if($corner -like '*R'){$b.Width-$w}else{0}
$y= if($corner -like 'B*'){$b.Height-$h}else{0}
$c=$b.Clone([System.Drawing.Rectangle]::new($x,$y,$w,$h),$b.PixelFormat)
$c.Save((Join-Path $PWD "${n}_crop.png")); $b.Dispose()
