# measure.ps1 -Dlls base,new -Fixture small -Mode frame -Options '...' -Rounds 5: alternating runs, medians of the runs' medians.
param([string[]]$Dlls, [string]$Fixture = 'small', [string]$Mode = 'frame', [string]$Options = '', [int]$Rounds = 5)
$root = $PSScriptRoot
$list = @($Dlls | ForEach-Object { $_ -split "[,+]" })
$values = @{}
$order = [Collections.Generic.List[string]]::new()
for ($r = 0; $r -lt $Rounds; $r++) {
    $turn = if ($r % 2) { [array]$x = $list.Clone(); [array]::Reverse($x); $x } else { $list }
    foreach ($dll in $turn) {
        foreach ($line in & "$root\run.ps1" -Fixture $Fixture -Dll $dll -Mode $Mode -Options $Options) {
            if ($line -match '^FAIL') { throw "$dll`: $line" }
            $name = $null
            if ($line -match '^(.+?)\s+median\s+([\d.]+)') { $name = $Matches[1]; $v = [double]$Matches[2] }
            elseif ($line -match '^(first load|heap growth)[^\d]*(?:from reload 1 to \d+: )?([-\d.]+)') { $name = $Matches[1]; $v = [double]$Matches[2] }
            elseif ($line -match '^(after the .+?|before the .+?)\s+private\s+([\d.]+) MB\s+working set\s+([\d.]+) MB\s+heap\s+([\d.]+) MB\s+peak private\s+([\d.]+)') {
                foreach ($pair in @(@('private', 2), @('working set', 3), @('heap', 4), @('peak private', 5))) {
                    $key = "$($Matches[1]): $($pair[0]) MB"
                    if (!$values.ContainsKey($key)) { $values[$key] = @{}; $order.Add($key) }
                    if (!$values[$key].ContainsKey($dll)) { $values[$key][$dll] = @() }
                    $values[$key][$dll] += [double]$Matches[$pair[1]]
                }
            }
            if ($name) {
                if (!$values.ContainsKey($name)) { $values[$name] = @{}; $order.Add($name) }
                if (!$values[$name].ContainsKey($dll)) { $values[$name][$dll] = @() }
                $values[$name][$dll] += $v
            }
        }
    }
}
foreach ($key in $order) {
    $row = '{0,-42}' -f $key
    $first = $null
    foreach ($dll in $list) {
        $v = @($values[$key][$dll] | Sort-Object); if (!$v.Count) { continue }
        $m = $v[[int][Math]::Floor($v.Count / 2)]
        if ($null -eq $first) { $first = $m }
        $row += '  {0} {1,9:0.###} [{2:0.###}..{3:0.###}]{4}' -f $dll, $m, $v[0], $v[-1], $(if ($dll -ne $list[0] -and $first) { ' {0:+0.0;-0.0}%' -f (($m / $first - 1) * 100) })
    }
    $row
}
