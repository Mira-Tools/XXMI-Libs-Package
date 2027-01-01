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
        # Every test is one file that passes when its program ends with 0. A line "// with: ..." near its top names the
        # sources of the runtime it is compiled with. Its program has its name, as the runtime only loads into the ones its settings name. It gets the path of the runtime just built. Tests do not depend on each other and run side by side. One with a line "// alone" there goes by the clock, which needs a machine that is not busy: it has its turn after all others, by itself.
        $taskQueue = [Collections.Generic.Queue[object]]::new()
        $taskAlone = [Collections.Generic.Queue[object]]::new()
        # Without this line the runtime beeps for every load of a script with a mistake, and some tests have those on purpose:
        $taskLoud = Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'tests') -Filter '*.cpp' -Recurse | Where-Object { $taskText = [IO.File]::ReadAllText($_.FullName); $taskText.Contains('"d3dx.ini"') -and !$taskText.Contains('show_warnings = 0') }
        if ($taskLoud) { throw ('These tests would be heard, as their d3dx.ini lacks show_warnings = 0: ' + ($taskLoud.Name -join ', ')) }
        foreach ($taskFile in Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'tests') -Filter '*.cpp') {
            $taskFolder = Join-Path $taskWork ('tests/' + $taskFile.BaseName)
            New-Item -ItemType Directory -Path $taskFolder -Force | Out-Null
            $taskHead = @(Get-Content -LiteralPath $taskFile.FullName -TotalCount 8 -Encoding UTF8)
            $taskWith = $taskHead | Where-Object { $_ -match '^// with: ' } | ForEach-Object { $_.Substring(9).Trim() -split '\s+' }
            $taskInputs = @($taskFile.FullName) + @($taskWith | Where-Object { $_ } | ForEach-Object { Join-Path (Join-Path $taskSource 'DirectX11') $_ }) | ForEach-Object { '"' + $_ + '"' }
            $taskItem = @{ Name = $taskFile.BaseName; Folder = $taskFolder; Compile = '/nologo /EHsc /std:c++20 /utf-8 /O2 /MT /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS ' + ($taskInputs -join ' ') + ' /Fe:' + $taskFile.BaseName + '.exe /link "/LIBPATH:' + (Join-Path $taskSource 'vcpkg-installed/x64-windows-static/lib') + '"' }
            if ($taskHead -contains '// alone') { $taskAlone.Enqueue($taskItem) } else { $taskQueue.Enqueue($taskItem) }
        }
        $taskSlots = [Math]::Max(2, [Math]::Min(6, [int]([Environment]::ProcessorCount / 4)))
        $taskRunning = @()
        $taskFailures = @()
        while ($taskQueue.Count -or $taskRunning -or $taskAlone.Count) {
            if (!$taskQueue.Count -and !$taskRunning) { $taskQueue.Enqueue($taskAlone.Dequeue()) }
            while ($taskQueue.Count -and $taskRunning.Count -lt $taskSlots) {
                $taskItem = $taskQueue.Dequeue()
                # Compiling and running are one unit of work, so a test starts as soon as it is built.
                $taskCommand = '/d /c "cl.exe ' + $taskItem.Compile + ' && .\' + $taskItem.Name + '.exe "' + (Join-Path $taskWork 'd3d11.dll') + '""'
                $taskItem.Process = Start-Process -FilePath $env:ComSpec -ArgumentList $taskCommand -WorkingDirectory $taskItem.Folder -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $taskItem.Folder 'output.txt') -RedirectStandardError (Join-Path $taskItem.Folder 'errors.txt')
                # Without this the exit code is lost once the process has ended.
                $null = $taskItem.Process.Handle
                $taskRunning += $taskItem
            }
            Start-Sleep -Milliseconds 200
            # Asked once: a test that ends in between must not get lost.
            $taskEnded = @($taskRunning | Where-Object { $_.Process.HasExited })
            $taskRunning = @($taskRunning | Where-Object { $taskEnded -notcontains $_ })
            foreach ($taskItem in $taskEnded) {
                # The program's last line comes last.
                $taskLines = @(Get-Content -LiteralPath (Join-Path $taskItem.Folder 'errors.txt') -Encoding UTF8) + @(Get-Content -LiteralPath (Join-Path $taskItem.Folder 'output.txt') -Encoding UTF8) | Where-Object { $_.Trim() }
                if ($taskItem.Process.ExitCode) {
                    $taskFailures += $taskItem.Name
                    Write-Output ('FAIL ' + $taskItem.Name)
                    $taskLines | Select-Object -Last 40 | Write-Output
                } else { Write-Output ('PASS ' + $taskItem.Name + ': ' + ($taskLines | Select-Object -Last 1)) }
            }
        }
        if ($taskFailures) { throw ('Tests failed: ' + ($taskFailures -join ', ')) }
    }
    $taskHash = [Security.Cryptography.SHA256]::Create()
    $taskStream = [IO.File]::OpenRead((Join-Path $taskWork 'd3d11.dll'))
    try { Write-Output ('SHA256 ' + [BitConverter]::ToString($taskHash.ComputeHash($taskStream)).Replace('-', '').ToLowerInvariant()) }
    finally { $taskStream.Dispose(); $taskHash.Dispose() }
} finally {
    foreach ($entry in $taskEnvironment.GetEnumerator()) { [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value, 'Process') }
}
