# run.ps1 -Fixture <dir under runs> -Dll <dir under dll> -Mode frame -Options 'frames=300 bg=0'
param([string]$Fixture, [string]$Dll, [string]$Mode = 'frame', [string]$Options = '')
$root = $PSScriptRoot
$dir = "$root\runs\$Fixture@$Dll"
if (!(Test-Path $dir)) { robocopy "$root\runs\$Fixture" $dir /E /NFL /NDL /NJH /NJS /NP /MT:8 | Out-Null }
Copy-Item "$root\dll\$Dll\d3d11.dll", "$root\dll\$Dll\d3d11.pdb" $dir -Force
Copy-Item "$root\bench.exe" $dir -Force
Push-Location $dir
try { & "$dir\bench.exe" $Mode @($Options -split ' ' | Where-Object { $_ }) } finally { Pop-Location }
