param(
    [string]$WorkRoot,
    [switch]$Test
)
$ErrorActionPreference = 'Stop'
$taskSource = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
if (!$WorkRoot) { $WorkRoot = Join-Path $taskSource 'build/qaqr' }
$taskWork = [IO.Path]::GetFullPath($WorkRoot)
foreach ($taskRoot in @($taskSource, $taskWork)) {
    for ($taskParent = $taskRoot; $taskParent; $taskParent = Split-Path -Parent $taskParent) {
        if ((Split-Path -Leaf $taskParent) -in @('Mods','Core','ShaderFixes','ShaderCache') -or (Test-Path -LiteralPath (Join-Path $taskParent 'd3dx.ini'))) { throw 'Build outside a live importer directory' }
    }
}
$taskVswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$taskVisualStudio = & $taskVswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$taskVisualStudio) { throw 'Visual C++ x64 build tools are required' }
$taskSdk = Get-ChildItem -LiteralPath (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/Include') -Directory | Where-Object Name -Match '^10\.0\.\d+\.0$' | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
if (!$taskSdk) { throw 'Windows 10 SDK is required' }
New-Item -ItemType Directory -Path $taskWork -Force | Out-Null
$taskEnvironment = @{}
foreach ($name in @('GITHUB_ACTOR','GIT_AUTHOR_NAME','GIT_AUTHOR_EMAIL','GIT_COMMITTER_NAME','GIT_COMMITTER_EMAIL','CL')) { $taskEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
try {
    $env:GITHUB_ACTOR = 'mira-publisher[bot]'
    $env:GIT_AUTHOR_NAME = $env:GITHUB_ACTOR
    $env:GIT_COMMITTER_NAME = $env:GITHUB_ACTOR
    $env:GIT_AUTHOR_EMAIL = '338412940+mira-publisher[bot]@users.noreply.github.com'
    $env:GIT_COMMITTER_EMAIL = $env:GIT_AUTHOR_EMAIL
    $env:CL = ($env:CL + ' "/pathmap:' + $taskSource + '=/src" "/pathmap:' + $taskWork + '=/build"').Trim()
    Push-Location $taskSource
    try {
        $taskGenerated = Join-Path $taskWork 'version.generated.h'
        & ./tools/generate-version.ps1 -VersionFile (Join-Path $taskSource 'version.h') -OutputFile $taskGenerated
        if ($LASTEXITCODE -ne 0) { throw 'Version resource generation failed' }
        $taskHeader = Join-Path $taskSource 'version.generated.h'
        if (!(Test-Path -LiteralPath $taskHeader) -or [IO.File]::ReadAllText($taskGenerated) -ne [IO.File]::ReadAllText($taskHeader)) { Copy-Item -LiteralPath $taskGenerated -Destination $taskHeader }
        & (Join-Path $taskVisualStudio 'MSBuild/Current/Bin/MSBuild.exe') ./StereovisionHacks.sln /t:DirectX11 '/p:Configuration=Zip Release' /p:Platform=x64 "/p:WindowsTargetPlatformVersion=$taskSdk" /m:4 /v:minimal /nologo
        if ($LASTEXITCODE -ne 0) { throw 'Native build failed' }
    } finally { Pop-Location }
    Copy-Item -LiteralPath (Join-Path $taskSource 'x64/Zip Release/d3d11.dll') -Destination (Join-Path $taskWork 'd3d11.dll')
    if ($Test) {
        Import-Module (Join-Path $taskVisualStudio 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll')
        Enter-VsDevShell -VsInstallPath $taskVisualStudio -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
        Push-Location $taskWork
        try {
            # Every file in tests is a program of its own that prints what failed. Each gets the runtime just built.
            $taskProbes = foreach ($file in Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'tests') -Filter '*.cpp') {
                $name = $file.BaseName
                $build = 'cl.exe /nologo /EHsc /std:c++20 /O2 /MT "{0}" /Fo{1}.obj /Fe{1}.exe && .\{1}.exe "{2}"' -f $file.FullName, $name, (Join-Path $taskWork 'd3d11.dll')
                $process = Start-Process -FilePath $env:ComSpec -ArgumentList ('/d /s /c "' + $build + '"') -WorkingDirectory $taskWork -NoNewWindow -PassThru -RedirectStandardOutput "$name.log" -RedirectStandardError "$name.err"
                $null = $process.Handle # keeps the exit code readable after the process has ended
                [pscustomobject]@{ Name = $name; Process = $process }
            }
            $taskFailed = @(foreach ($probe in $taskProbes) {
                $probe.Process.WaitForExit()
                if ($probe.Process.ExitCode -ne 0) { Get-Content "$($probe.Name).log", "$($probe.Name).err" | Write-Host; $probe.Name }
            })
            if ($taskFailed) { throw 'Failed checks: ' + ($taskFailed -join ', ') }
            Write-Output ('Checks passed: ' + ($taskProbes.Name -join ', '))
        } finally { Pop-Location }
    }
    $taskHash = [Security.Cryptography.SHA256]::Create()
    $taskStream = [IO.File]::OpenRead((Join-Path $taskWork 'd3d11.dll'))
    try { Write-Output ('SHA256 ' + [BitConverter]::ToString($taskHash.ComputeHash($taskStream)).Replace('-', '').ToLowerInvariant()) }
    finally { $taskStream.Dispose(); $taskHash.Dispose() }
} finally {
    foreach ($entry in $taskEnvironment.GetEnumerator()) { [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value, 'Process') }
}
