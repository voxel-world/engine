param(
    [Parameter(Mandatory)][string[]]$Before,
    [Parameter(Mandatory)][string[]]$After,
    [Parameter(Mandatory)][string[]]$Metrics,
    [int]$ExpectedPairs = 3,
    [ValidateSet('smoke','regression','optimization','feature')][string]$Policy = 'regression',
    [string]$Target,
    [double]$ImprovementPercent = 2,
    [hashtable]$Budgets = @{},
    [string[]]$WorkloadPaths = @(),
    [string]$ExpectedGpu = 'NVIDIA GeForce RTX 3070',
    [string]$OutFile
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
function Incomparable([string]$Message) { throw "INCOMPARABLE: $Message" }
function Value-At($Object, [string]$Path) {
    $value = $Object
    foreach ($part in $Path.Split('.')) {
        if ($null -eq $value -or -not $value.Contains($part)) { Incomparable "missing $Path" }
        $value = $value[$part]
    }
    return $value
}
function Equal-Value($Left, $Right) {
    return (ConvertTo-Json -InputObject $Left -Depth 30 -Compress) -ceq (ConvertTo-Json -InputObject $Right -Depth 30 -Compress)
}
function Number-At($Object, [string]$Path) {
    $raw = Value-At $Object $Path
    if ($raw -is [string] -or $raw -is [bool] -or $null -eq $raw) { Incomparable "non-number $Path" }
    $number = [double]$raw
    if (-not [double]::IsFinite($number) -or $number -lt 0) { Incomparable "invalid number $Path" }
    return $number
}
function Metric-At($Report, [string]$Metric) {
    if ($Metric.StartsWith('stages.') -or $Metric.StartsWith('systems.')) { return Number-At $Report $Metric }
    $parts = $Metric.Split('.')
    if ($parts.Count -ne 2 -or $parts[1] -notin @('p50','p95','p99','max')) { Incomparable "invalid metric $Metric" }
    $containers = @(@('stages','systems') | Where-Object { $Report.Contains($_) -and $Report[$_].Contains($parts[0]) })
    if (@($containers).Count -ne 1) { Incomparable "missing or ambiguous metric $Metric; use stages./systems. prefix" }
    return Number-At $Report "$($containers[0]).$Metric"
}
function Median([double[]]$Values) {
    $ordered = @($Values | Sort-Object)
    $mid = [int][math]::Floor($ordered.Count / 2)
    if ($ordered.Count % 2) { return $ordered[$mid] }
    return ($ordered[$mid - 1] + $ordered[$mid]) / 2
}
function Spread([double[]]$Values) {
    $range = $Values | Measure-Object -Minimum -Maximum
    if ($range.Minimum -eq 0) { if ($range.Maximum -eq 0) { return 0 }; return $null }
    return 100 * ($range.Maximum / $range.Minimum - 1)
}
function Load-Report([string]$ReportPath) {
    $report = Get-Content -LiteralPath $ReportPath -Raw | ConvertFrom-Json -AsHashtable
    if ($report.Contains('shading parts') -and $report['shading parts'] -is [System.Collections.IDictionary] -and $report['shading parts'].Contains('light_cache') -and -not $report['shading parts'].Contains('sky_light')) {
        $renamed = [ordered]@{}
        foreach ($part in $report['shading parts'].GetEnumerator()) { $renamed[$(if ($part.Key -eq 'light_cache') { 'sky_light' } else { $part.Key })] = $part.Value }
        $report['shading parts'] = $renamed
    }
    foreach ($extension in @('meta.json','csv')) { if (-not (Test-Path -LiteralPath ([IO.Path]::ChangeExtension($ReportPath, $extension)) -PathType Leaf)) { Incomparable "missing companion $extension for $ReportPath" } }
    $meta = Get-Content -LiteralPath ([IO.Path]::ChangeExtension($ReportPath, 'meta.json')) -Raw | ConvertFrom-Json -AsHashtable
    $rows = @(Import-Csv -LiteralPath ([IO.Path]::ChangeExtension($ReportPath, 'csv')))
    if ((Value-At $meta 'schema') -ne 1) { Incomparable 'unsupported metadata schema' }
    foreach ($requiredField in @('run.gpu','run.build','run.present_mode','run.resolution','run.antialiasing','run.frames_in_flight','run.warmup_frames','run.measured_frames','stand.scene','stand.camera','stand.quality','stand.view_distance','stand.lod_distance')) { $null = Value-At $report $requiredField }
    if ((Value-At $report 'run.gpu') -cne $ExpectedGpu) { Incomparable "expected GPU $ExpectedGpu" }
    if ((Value-At $report 'run.build') -ine 'release') { Incomparable 'Release required' }
    if ((Value-At $report 'run.present_mode') -cne 'mailbox') { Incomparable 'unbound mailbox baseline required' }
    if ((Value-At $meta 'present') -cne 'unbound') { Incomparable 'present pacing differs from unbound' }
    if ((Value-At $meta 'exit_code') -ne 0 -or (Value-At $meta 'timed_out')) { throw 'testbed execution failed' }
    if ((Value-At $report 'stand.scene') -cne (Value-At $meta 'scene') -or (Value-At $report 'stand.camera') -cne (Value-At $meta 'camera')) { Incomparable 'command/report scene or camera mismatch' }
    if ((Value-At $meta 'purpose') -ne 'measured') { Incomparable 'discard run cannot be measured' }
    if ((Value-At $report 'stand.camera') -in @('free','fly')) { Incomparable 'camera is not deterministic in bench mode' }
    if ((Number-At $report 'run.measured_frames') -ne $rows.Count -or $rows.Count -lt 1) { Incomparable "CSV/sample count mismatch $ReportPath" }
    if ((Number-At $report 'run.ready_frames') -lt 1) { Incomparable 'missing scene readiness' }
    if ((Number-At $report 'run.warmup_frames') -ne (Number-At $meta 'warmup') -or $rows.Count -ne (Number-At $meta 'frames')) { Incomparable 'command/report sample mismatch' }
    foreach ($axis in @('x','y','z','pitch','yaw','far')) { $position = Value-At $report "camera pose.$axis"; if ($position -is [string] -or $position -is [bool] -or $null -eq $position -or -not [double]::IsFinite([double]$position)) { Incomparable "invalid camera $axis" } }
    if ($report['camera pose'].Contains('bounds_corners_inside_frustum') -and $report['camera pose']['bounds_corners_inside_frustum'] -ne 8) { Incomparable 'workload bounds outside current camera' }
    if ((Value-At $meta 'readiness') -eq 'settled') {
        $lightCounters = @('sky_uploads','sky_waiting')
        if ($null -ne $rows[0].PSObject.Properties['light_bricks']) { $lightCounters = @('light_bricks','light_waiting') }
        foreach ($counter in @('grid_pending','meshes_pending','occupancy_packed') + $lightCounters) {
            foreach ($row in $rows) {
                if ($null -eq $row.PSObject.Properties[$counter]) { Incomparable "missing CSV counter $counter" }
                $n = [double]::Parse($row.$counter, [Globalization.CultureInfo]::InvariantCulture)
                if (-not [double]::IsFinite($n) -or $n -ne 0) { Incomparable "unsettled $counter in $ReportPath" }
            }
        }
    } elseif ((Value-At $meta 'readiness') -ne 'active') { Incomparable 'unknown readiness contract' }
    foreach ($metric in $Metrics) { $null = Metric-At $report $metric }
    $staged = @($rows | ForEach-Object {
        if ($null -eq $_.PSObject.Properties['grid_staged']) { Incomparable 'missing CSV grid_staged' }
        $value = [double]::Parse($_.grid_staged, [Globalization.CultureInfo]::InvariantCulture)
        if (-not [double]::IsFinite($value) -or $value -lt 0) { Incomparable 'invalid grid_staged count' }
        $value
    } | Measure-Object -Minimum -Maximum)
    return @{ path = $ReportPath; report = $report; meta = $meta; staged = @{ min = $staged[0].Minimum; max = $staged[0].Maximum } }
}
try {
    $Before = @($Before | ForEach-Object { $_.Split(',') })
    $After = @($After | ForEach-Object { $_.Split(',') })
    $Metrics = @($Metrics | ForEach-Object { $_.Split(',') })
    $WorkloadPaths = @($WorkloadPaths | ForEach-Object { $_.Split(',') })
    if ($Policy -eq 'optimization' -and (-not [double]::IsFinite($ImprovementPercent) -or $ImprovementPercent -le 0)) { Incomparable 'invalid improvement target' }
    if ($ExpectedPairs -lt 1 -or $Before.Count -ne $ExpectedPairs -or $After.Count -ne $ExpectedPairs) { Incomparable 'pair count mismatch' }
    if ($Policy -ne 'smoke' -and $ExpectedPairs -lt 3) { Incomparable 'measurement requires at least three pairs' }
    if (@($Before + $After | Sort-Object -Unique).Count -ne 2 * $ExpectedPairs) { Incomparable 'duplicate report paths' }
    if ($Metrics.Count -eq 0) { Incomparable 'select metrics' }
    $a = @($Before | ForEach-Object { Load-Report $_ })
    $b = @($After | ForEach-Object { Load-Report $_ })
    $all = @($a) + @($b)
    $reference = $a[0]
    $scene = Value-At $reference.report 'stand.scene'
    $workload = switch ($scene) {
        'terrain' { @('meshing.chunks','meshing.quads') }
        'animated-crowd' { @('crowd.bodies','crowd.bones','crowd.blend_period','crowd.entities','crowd.grounded','crowd.drift') }
        'physics-pile' { @('physics-pile.things','physics-pile.tossed','physics-pile.walkers','physics-pile.zones','physics-pile.standing','physics-pile.frozen') }
        default { @() }
    }
    $workload = @($workload) + @($WorkloadPaths)
    foreach ($entry in $all) {
        if ($scene -eq 'terrain' -and ((Number-At $entry.report 'meshing.chunks') -lt 1 -or (Number-At $entry.report 'meshing.quads') -lt 1)) { Incomparable 'terrain workload is empty' }
        if ($scene -eq 'physics-pile' -and (Number-At $entry.report 'physics-pile.frozen') -ne 0) { Incomparable 'physics workload frozen' }
        if ($scene -eq 'animated-crowd' -and ((Number-At $entry.report 'crowd.bodies') -lt 1 -or (Number-At $entry.report 'crowd.grounded') -ne (Number-At $entry.report 'crowd.bodies') -or (Number-At $entry.report 'crowd.drift') -ne 0)) { Incomparable 'crowd workload not grounded/stable' }
    }
    if ($workload.Count -eq 0) { Incomparable "explicit -WorkloadPaths required for $scene" }
    $reportPaths = @('run.gpu','run.build','run.present_mode','run.resolution','run.antialiasing','run.frames_in_flight','run.warmup_frames','run.measured_frames','stand.scene','stand.camera','stand.quality','stand.view_distance','stand.lod_distance','camera pose','shading parts') + $workload
    if ((Value-At $reference.report 'stand.camera') -ne 'parked') { $reportPaths += 'run.ready_frames' }
    foreach ($entry in $all) {
        foreach ($path in $reportPaths) {
            if (-not (Equal-Value (Value-At $reference.report $path) (Value-At $entry.report $path))) { Incomparable "metadata/workload differs: $path in $($entry.path)" }
        }
        foreach ($path in @('present','frames','warmup','extra','readiness','scene','camera')) {
            if (-not (Equal-Value (Value-At $reference.meta $path) (Value-At $entry.meta $path))) { Incomparable "command differs: $path" }
        }
    }
    if ((Value-At $reference.meta 'readiness') -eq 'settled') {
        foreach ($entry in $all) { if (-not (Equal-Value $reference.staged $entry.staged)) { Incomparable "staged cache workload differs in $($entry.path)" } }
    }
    foreach ($side in @(@{ entries = $a; name = 'before' }, @{ entries = $b; name = 'after' })) {
        $hashes = @($side.entries | ForEach-Object { Value-At $_.meta 'binary_sha256' } | Sort-Object -Unique)
        if ($hashes.Count -ne 1 -or $hashes[0] -notmatch '^[0-9A-Fa-f]{64}$') { Incomparable "binary identity differs within $($side.name)" }
    }
    for ($i = 0; $i -lt $ExpectedPairs; $i++) {
        $order = if ($i % 2) { 'BA' } else { 'AB' }
        foreach ($entry in @($a[$i], $b[$i])) {
            if ((Value-At $entry.meta 'pair') -ne $i + 1 -or (Value-At $entry.meta 'order') -ne $order) { Incomparable 'AB/BA pair provenance mismatch' }
        }
        if ((Value-At $a[$i].meta 'side') -ne 'A' -or (Value-At $b[$i].meta 'side') -ne 'B') { Incomparable 'pair sides mismatch' }
    }
    $results = @()
    $regression = $false
    $unstable = $false
    foreach ($metric in $Metrics) {
        $av = @($a | ForEach-Object { Metric-At $_.report $metric })
        $bv = @($b | ForEach-Object { Metric-At $_.report $metric })
        $am = Median $av
        $bm = Median $bv
        $delta = if ($am -eq 0) { if ($bm -eq 0) { 0 } else { $null } } else { 100 * ($bm / $am - 1) }
        $limit = if ($metric -match '(^|\.)gpu_') { 3.0 } elseif ($metric.EndsWith('.p99') -or $metric.EndsWith('.max')) { 5.0 } else { 2.0 }
        if ($Budgets.ContainsKey($metric)) { $limit = [double]$Budgets[$metric] }
        if (-not [double]::IsFinite($limit) -or $limit -lt 0) { Incomparable "invalid budget $metric" }
        $aa = Spread $av
        $bb = Spread $bv
        $bad = $null -eq $delta -or $delta -gt $limit
        $noisy = $null -eq $aa -or $null -eq $bb -or $aa -gt $limit -or $bb -gt $limit
        $regression = $regression -or $bad
        $unstable = $unstable -or $noisy
        $results += [ordered]@{ metric = $metric; unit = 'ms'; before = $av; after = $bv; median_before = $am; median_after = $bm; delta_percent = $delta; aa_before_percent = $aa; aa_after_percent = $bb; limit_percent = $limit; regression = $bad; noisy = $noisy }
        Write-Host ('{0}: {1:F6} -> {2:F6} ms; delta {3}; A/A {4}/{5}%' -f $metric,$am,$bm,$delta,$aa,$bb)
    }
    $exit = 0
    $status = if ($Policy -eq 'smoke') { 'smoke-valid-not-performance' } else { 'pass' }
    if ($Policy -ne 'smoke') {
        if ($regression) { $exit = 1; $status = 'regression' }
        elseif ($unstable) { $exit = 4; $status = 'noise-exceeds-budget' }
        elseif ($Policy -eq 'feature' -and @($Metrics | Where-Object { -not $Budgets.ContainsKey($_) }).Count) { $exit = 4; $status = 'feature-budget-required' }
        elseif ($Policy -eq 'optimization') {
            $targetResult = @($results | Where-Object metric -eq $Target)
            if ($targetResult.Count -ne 1 -or $ImprovementPercent -le 0 -or $targetResult[0].delta_percent -gt -$ImprovementPercent) { $exit = 4; $status = 'improvement-not-proven' }
        }
    }
    $output = [ordered]@{ status = $status; exit_code = $exit; policy = $Policy; pairs = $ExpectedPairs; before = $Before; after = $After; metrics = $results }
    if ($OutFile) { $output | ConvertTo-Json -Depth 30 | Set-Content -LiteralPath $OutFile -Encoding utf8 }
    Write-Host $status
    exit $exit
} catch {
    $code = if ($_.Exception.Message.StartsWith('INCOMPARABLE:')) { 2 } else { 3 }
    Write-Error -Message $_.Exception.Message -ErrorAction Continue
    if ($OutFile) { @{ status = if ($code -eq 2) { 'incomparable' } else { 'tool-error' }; error = $_.Exception.Message; exit_code = $code } | ConvertTo-Json | Set-Content -LiteralPath $OutFile -Encoding utf8 }
    exit $code
}
