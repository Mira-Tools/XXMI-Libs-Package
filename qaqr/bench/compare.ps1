# compare.ps1 <dllA> <dllB> [-Fixture check]: the same scene through both, then the calls, states, images and variables line by line.
param([string]$A, [string]$B, [string]$Fixture = 'check', [string]$Options = 'frames=24')
$root = $PSScriptRoot
function Digest($dll, $name) {
    $dir = "$root\runs\$Fixture@$dll"
    Remove-Item "$dir\d3dx_user.ini", "$dir\digest-$name.txt" -ErrorAction SilentlyContinue
    Get-ChildItem $dir -Directory -Filter 'FrameAnalysis-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse
    & "$root\run.ps1" -Fixture $Fixture -Dll $dll -Mode check -Options "$Options out=digest-$name.txt" | Out-Null
    $text = [IO.File]::ReadAllLines("$dir\digest-$name.txt")
    $user = if (Test-Path "$dir\d3dx_user.ini") { [IO.File]::ReadAllLines("$dir\d3dx_user.ini") } else { @() }
    # The log without its times, addresses and durations:
    $log = [IO.File]::ReadAllLines("$dir\d3d11_log.txt") | ForEach-Object {
        $_ -replace '\b0x[0-9a-fA-F]+\b|\b[0-9A-F]{16}\b', '#' -replace '\d+(\.\d+)?\s?(ms|us|s)\b', 'T' -replace [regex]::Escape("$Fixture@$dll"), 'DIR' -replace 'starting init.*', ''
    }
    # Every command as it ran, with the addresses numbered in the order they come up:
    $ids = @{}
    $frame = Get-ChildItem $dir -Directory -Filter 'FrameAnalysis-*' | ForEach-Object { [IO.File]::ReadAllLines("$($_.FullName)\log.txt") } | ForEach-Object {
        [regex]::Replace($_, '(0x)?[0-9A-F]{16}\b', { param($m) if (!$ids.ContainsKey($m.Value)) { $ids[$m.Value] = $ids.Count }; "#$($ids[$m.Value])" })
    }
    [pscustomobject]@{ Calls = $text; User = $user; Log = @($log); Frame = @($frame) }
}
$x = Digest $A 'a'; $y = Digest $B 'b'
$bad = 0
foreach ($part in 'Calls', 'User', 'Log', 'Frame') {
    $p = $x.$part; $q = $y.$part; $n = [Math]::Max($p.Count, $q.Count); $diff = 0; $first = $null
    for ($i = 0; $i -lt $n; $i++) { if ($p[$i] -cne $q[$i]) { $diff++; if (!$first) { $first = $i } } }
    "$part`: $($p.Count) vs $($q.Count) lines, different $diff$(if ($diff) { ", first at line $($first + 1): <$($p[$first])> vs <$($q[$first])>" })"
    if ($part -ne 'Log') { $bad += $diff }
}
if ($bad) { exit 1 }
