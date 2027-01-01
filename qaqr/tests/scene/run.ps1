# Builds the made-up game and runs its cases against a built runtime, one process each:
#   run.ps1 -Runtime <d3d11.dll> -Wwmi <folder with Core> [-WorkRoot <folder>] [-Cases a,b]
param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$Wwmi,
    [string]$WorkRoot,
    [string[]]$Cases
)
$ErrorActionPreference = 'Stop'
if (!$WorkRoot) { $WorkRoot = Join-Path $PSScriptRoot '../../../build/scene' }
$taskWork = [IO.Path]::GetFullPath($WorkRoot)
New-Item -ItemType Directory -Path $taskWork -Force | Out-Null
$taskVswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$taskVisualStudio = & $taskVswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
Import-Module (Join-Path $taskVisualStudio 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $taskVisualStudio -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
Push-Location $taskWork
try {
    & cl.exe /nologo /EHsc /std:c++20 /O2 /MT /DNOMINMAX (Get-ChildItem (Join-Path $PSScriptRoot '*.cpp')).FullName /Fe:scene.exe
    if ($LASTEXITCODE -ne 0) { throw 'The scene does not build' }
} finally { Pop-Location }
$taskScene = Join-Path $taskWork 'scene.exe'
if (!$Cases) { $Cases = @((& $taskScene) -replace '^.*one of:\s*', '' -split ' ' | Where-Object { $_ -and $_ -notlike '*_cost' }) }
$taskFailed = @()
foreach ($taskCase in $Cases) {
    $taskFolder = Join-Path $taskWork $taskCase
    if (Test-Path -LiteralPath $taskFolder) { Remove-Item -LiteralPath $taskFolder -Recurse -Force }
    & $taskScene $Runtime $Wwmi $taskFolder $taskCase
    if ($LASTEXITCODE -ne 0) { $taskFailed += $taskCase }
}
if ($taskFailed) { throw ('Cases failed: ' + ($taskFailed -join ', ')) }
