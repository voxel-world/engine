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
$counterNames = @(
    'grid_pending','grid_staged','grid_ready','tiles_pending','reads_pending','sky_uploads','sky_waiting',
    'occupancy_packed','occupancy_queued','meshes_waiting','meshes_meshing','meshes_writing'
)
$legacyCounters = @('grid_pending','grid_staged')
function Incomparable([string]$Message) { throw "INCOMPARABLE: $Message" }
function Value-At($Object, [string]$Path) {
    $value = $Object
    foreach ($part in $Path.Split('.')) {
        if ($value -isnot [System.Collections.IDictionary] -or -not $value.Contains($part)) { Incomparable "missing $Path" }
        $value = $value[$part]
    }
    return ,$value
}
function Equal-Value($Left, $Right) {
    return (ConvertTo-Json -InputObject $Left -Depth 30 -Compress) -ceq (ConvertTo-Json -InputObject $Right -Depth 30 -Compress)
}
function Number-At($Object, [string]$Path) {
    $raw = Value-At $Object $Path
    if ($raw -isnot [long] -and $raw -isnot [double] -and $raw -isnot [int]) { Incomparable "non-number $Path" }
    $number = [double]$raw
    if (-not [double]::IsFinite($number) -or $number -lt 0) { Incomparable "invalid number $Path" }
    return $number
}
function Canonical-Path([string]$Path) {
    return $Path -creplace '^stages\.(grid_pending|grid_staged)(?=\.|$)', 'counters.$1'
}
function Metric-Path($Report, [string]$Metric) {
    $Metric = Canonical-Path $Metric
    $parts = $Metric.Split('.')
    $sections = @('stages','systems','counters')
    if ($parts.Count -eq 3 -and $parts[0] -cin $sections) { return $Metric }
    if ($parts.Count -ne 2) { Incomparable "invalid metric $Metric" }
    $containers = @($sections | Where-Object { $Report[$_] -is [System.Collections.IDictionary] -and $Report[$_].Contains($parts[0]) })
    if ($containers.Count -ne 1) { Incomparable "missing or ambiguous metric $Metric; use stages./systems./counters. prefix" }
    return "$($containers[0]).$Metric"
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
function Normalize-Report($Report) {
    $run = Value-At $Report 'run'
    $version = if ($run.Contains('report_version')) { Number-At $Report 'run.report_version' } else { 1 }
    if ($version -notin 1,2) { Incomparable "unsupported report version $version" }
    if (($version -eq 2 -or $run.Contains('present_pace')) -and (Value-At $Report 'run.present_pace') -cne 'unbound') {
        Incomparable 'report pacing differs from unbound'
    }
    $stages = Value-At $Report 'stages'
    if ($stages -isnot [System.Collections.IDictionary]) { Incomparable 'invalid stages section' }
    if ($version -eq 1) {
        if ($Report.Contains('counters')) { Incomparable 'unexpected counters section in v1' }
        $Report.counters = @{}
        foreach ($name in $legacyCounters) {
            if ($stages.Contains($name)) {
                $Report.counters[$name] = $stages[$name]
                $stages.Remove($name)
            }
        }
    } else {
        foreach ($name in $counterNames) {
            if ($stages.Contains($name)) { Incomparable "counter $name appears in v2 stages" }
        }
    }
    return $version
}
function Check-Counters($Report, $Version, $Rows, $Readiness, $ReportPath) {
    if ($Readiness -notin 'settled','active') { Incomparable 'unknown readiness contract' }
    $names = $counterNames
    if ($Version -eq 1) {
        $names = @('grid_staged')
        if ($Readiness -eq 'settled') {
            $names += @('grid_pending','meshes_pending','occupancy_packed')
            $header = $Rows[0].PSObject.Properties
            if ($null -ne $header['light_bricks']) { $names += @('light_bricks','light_waiting') }
            if ($null -eq $header['light_bricks'] -or $null -ne $header['sky_uploads']) { $names += @('sky_uploads','sky_waiting') }
        }
    }
    $values = [double[]]::new($Rows.Count)
    foreach ($name in $names) {
        if ($null -eq $Rows[0].PSObject.Properties[$name]) { Incomparable "missing CSV counter $name in $ReportPath" }
        $sum = 0.0
        $needsZero = $Readiness -eq 'settled' -and $name -ne 'grid_staged'
        for ($i = 0; $i -lt $Rows.Count; $i++) {
            $n = 0.0
            if (-not [double]::TryParse($Rows[$i].$name, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$n) -or
                -not [double]::IsFinite($n) -or $n -lt 0 -or $n -ne [math]::Truncate($n)) {
                Incomparable "invalid CSV counter $name in $ReportPath"
            }
            if ($needsZero -and $n -ne 0) { Incomparable "unsettled $name in $ReportPath" }
            $values[$i] = $n
            $sum += $n
        }
        $last = $values[-1]
        [array]::Sort($values)
        if ($name -eq 'grid_staged') { $staged = @{ min = $values[0]; max = $values[-1] } }
        if ($Version -eq 2) {
            $p95 = $values[[int][math]::Ceiling(0.95 * $Rows.Count) - 1]
            if ((Number-At $Report "counters.$name.last") -ne $last -or
                (Number-At $Report "counters.$name.max") -ne $values[-1] -or
                (Number-At $Report "counters.$name.p95") -ne $p95 -or
                [math]::Abs((Number-At $Report "counters.$name.mean") - $sum / $Rows.Count) -gt 0.00000051) {
                Incomparable "CSV/counters mismatch for $name in $ReportPath"
            }
        }
    }
    return $staged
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
    $version = Normalize-Report $report
    $staged = Check-Counters $report $version $rows (Value-At $meta 'readiness') $ReportPath
    return @{ path = $ReportPath; report = $report; version = $version; meta = $meta; staged = $staged }
}
try {
    $Before = @($Before | ForEach-Object { $_.Split(',') })
    $After = @($After | ForEach-Object { $_.Split(',') })
    $Metrics = @($Metrics | ForEach-Object { $_.Split(',') })
    $WorkloadPaths = @($WorkloadPaths | ForEach-Object { $_.Split(',') } | ForEach-Object { Canonical-Path $_ })
    if ($Policy -eq 'optimization' -and (-not [double]::IsFinite($ImprovementPercent) -or $ImprovementPercent -le 0)) { Incomparable 'invalid improvement target' }
    if ($ExpectedPairs -lt 1 -or $Before.Count -ne $ExpectedPairs -or $After.Count -ne $ExpectedPairs) { Incomparable 'pair count mismatch' }
    if ($Policy -ne 'smoke' -and $ExpectedPairs -lt 3) { Incomparable 'measurement requires at least three pairs' }
    if (@($Before + $After | Sort-Object -Unique).Count -ne 2 * $ExpectedPairs) { Incomparable 'duplicate report paths' }
    if ($Metrics.Count -eq 0) { Incomparable 'select metrics' }
    $a = @($Before | ForEach-Object { Load-Report $_ })
    $b = @($After | ForEach-Object { Load-Report $_ })
    $all = @($a) + @($b)
    $reference = $a[0]
    if (@($all.version | Sort-Object -Unique).Count -gt 1 -and ($WorkloadPaths -match '^(streaming|pipeline)(\.|$)')) {
        Incomparable 'streaming and pipeline have different warmup windows in v1 and v2'
    }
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
            if ($path -cmatch '^counters\.(grid_pending|grid_staged)\.(p95|max)$') {
                if ((Number-At $reference.report $path) -ne (Number-At $entry.report $path)) { Incomparable "counter workload differs: $path in $($entry.path)" }
                continue
            }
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
        $path = Metric-Path $reference.report $metric
        $unit = if ($path.StartsWith('counters.')) { 'count' } else { 'ms' }
        foreach ($entry in $all) {
            if ((Metric-Path $entry.report $metric) -cne $path) { Incomparable "different metric sections for $metric" }
            $stats = if ($unit -eq 'count' -and $entry.version -eq 2) { 'mean','p95','max','last' } else { 'p50','p95','p99','max' }
            if ($path.Split('.')[-1] -cnotin $stats) { Incomparable "invalid metric $metric for report v$($entry.version)" }
        }
        $av = @($a | ForEach-Object { Number-At $_.report $path })
        $bv = @($b | ForEach-Object { Number-At $_.report $path })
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
        $results += [ordered]@{ metric = $metric; unit = $unit; before = $av; after = $bv; median_before = $am; median_after = $bm; delta_percent = $delta; aa_before_percent = $aa; aa_after_percent = $bb; limit_percent = $limit; regression = $bad; noisy = $noisy }
        Write-Host ('{0}: {1:F6} -> {2:F6} {3}; delta {4}; A/A {5}/{6}%' -f $metric,$am,$bm,$unit,$delta,$aa,$bb)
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
