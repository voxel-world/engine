param([Parameter(Mandatory)][string]$OutDir)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = [IO.Path]::GetFullPath($OutDir)
if ((Test-Path -LiteralPath $root) -and @(Get-ChildItem -LiteralPath $root -Force).Count) { throw 'fixture output directory must be new or empty' }
New-Item -ItemType Directory -Force -Path $root | Out-Null
function Reports([string]$Name, [double[]]$BeforeValues, [double[]]$AfterValues) {
    $directory = Join-Path $root $Name
    New-Item -ItemType Directory -Force -Path $directory | Out-Null
    $paths = @{ Before = @(); After = @() }
    foreach ($side in @('A','B')) {
        for ($pair = 1; $pair -le 3; $pair++) {
            $value = if ($side -eq 'A') { $BeforeValues[$pair - 1] } else { $AfterValues[$pair - 1] }
            $report = @{ run = @{ gpu = 'NVIDIA GeForce RTX 3070'; build = 'release'; present_mode = 'mailbox'; resolution = '1280x720'; antialiasing = 'none'; frames_in_flight = 2; warmup_frames = 60; measured_frames = 2; ready_frames = 700 }; stages = @{ frame = @{ p50 = 0.4; p99 = 0.5 } }; systems = @{ physics = @{ p50 = $value } }; stand = @{ scene = 'terrain'; camera = 'parked'; quality = 'medium'; view_distance = 8; lod_distance = 3.73 }; 'camera pose' = @{ x = 0; y = 100; z = 100; pitch = -30; yaw = 180; far = 7000; bounds_corners_inside_frustum = 8 }; 'shading parts' = @{ light_cache = $true }; meshing = @{ chunks = 1737; quads = 2217406 } }
            $meta = @{ schema = 1; side = $side; pair = $pair; order = if ($pair % 2) { 'AB' } else { 'BA' }; purpose = 'measured'; present = 'unbound'; extra = @(); readiness = 'settled'; scene = 'terrain'; camera = 'parked'; frames = 2; warmup = 60; binary_sha256 = ('A' * 64); exit_code = 0; timed_out = $false }
            $report.stages.grid_staged = @{ p50 = 72.0; p95 = 72.0; p99 = 72.0; max = 72.0 }
            $report.stages.grid_pending = @{ p50 = 0.0; p95 = 0.0; p99 = 0.0; max = 0.0 }
            $report.stages.grid_requests = @{ p50 = 0.001 }
            $stem = Join-Path $directory "$side$pair"
            $report | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath "$stem.json" -Encoding utf8
            $meta | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath "$stem.meta.json" -Encoding utf8
            @('sample,grid_pending,grid_staged,meshes_pending,light_bricks,light_waiting,occupancy_packed','0,0,72,0,0,0,0','1,0,72,0,0,0,0') | Set-Content -LiteralPath "$stem.csv" -Encoding utf8
            if ($side -eq 'A') { $paths.Before += "$stem.json" } else { $paths.After += "$stem.json" }
        }
    }
    return $paths
}
function Modify-Json([string]$Path, [scriptblock]$Action) {
    $object = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json -AsHashtable
    & $Action $object
    $object | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $Path -Encoding utf8
}
$v2Counters = @(
    'grid_pending','grid_staged','grid_ready','tiles_pending','reads_pending','sky_uploads','sky_waiting',
    'occupancy_packed','occupancy_queued','meshes_waiting','meshes_meshing','meshes_writing'
)
function Set-V2([string[]]$Paths, [string]$Queued) {
    $initial = [ordered]@{ sample = 0 }
    foreach ($name in $v2Counters) { $initial[$name] = if ($name -eq 'grid_staged') { 72 } else { 0 } }
    $final = [ordered]@{} + $initial
    $final.sample = 1
    if ($Queued) { $initial[$Queued] = 1 }
    foreach ($path in $Paths) {
        Modify-Json $path {
            param($o)
            $o.run.report_version = 2
            $o.run.present_pace = 'unbound'
            $o.stages.Remove('grid_staged')
            $o.stages.Remove('grid_pending')
            foreach ($stage in @('app_update','debug_tool','poll_events','track')) { $o.stages[$stage] = @{ p50 = 0.015 } }
            $o.counters = @{}
            foreach ($name in $v2Counters) {
                $n = $final[$name]
                $o.counters[$name] = @{ mean = $n; p95 = $n; max = $n; last = $n }
            }
            if ($Queued) { $o.counters[$Queued] = @{ mean = 0.5; p95 = 1; max = 1; last = 0 } }
        }
        @($initial.Keys -join ','; $initial.Values -join ','; $final.Values -join ',') |
            Set-Content -LiteralPath ([IO.Path]::ChangeExtension($path, 'csv')) -Encoding utf8
    }
}
$script:results = @()
function Check([string]$Name, $Paths, [int]$Expected, [hashtable]$ExtraArgs = @{}) {
    $params = @{ Before = $Paths.Before; After = $Paths.After; Metrics = @('physics.p50'); ExpectedPairs = 3; OutFile = (Join-Path $root "$Name-result.json") }
    foreach ($key in $ExtraArgs.Keys) { $params[$key] = $ExtraArgs[$key] }
    $argsFile = Join-Path $root "$Name-args.clixml"
    $params | Export-Clixml -LiteralPath $argsFile
    $command = '$params = Import-Clixml -LiteralPath ' + "'$($argsFile.Replace("'","''"))'; & '$($PSScriptRoot.Replace("'","''"))/compare.ps1' @params"
    & (Join-Path $PSHOME 'pwsh.exe') -NoProfile -Command ($command + '; exit $LASTEXITCODE') *> (Join-Path $root "$Name.log")
    $actual = $LASTEXITCODE
    $script:results += @{ case = $Name; expected = $Expected; actual = $actual; pass = ($actual -eq $Expected) }
    if ($actual -ne $Expected) { throw "$Name expected $Expected, got $actual; see $root/$Name.log" }
}
function Check-Trace([string]$Name, [string[]]$Rows, [int]$Expected, [string]$Pattern) {
    $trace = Join-Path $root "$Name.csv"
    $log = Join-Path $root "$Name.log"
    $Rows | Set-Content -LiteralPath $trace -Encoding utf8
    & python -B (Join-Path $PSScriptRoot 'trace_report.py') $trace --start-ms 10 --budget 1 *> $log
    $actual = $LASTEXITCODE
    $output = Get-Content -LiteralPath $log -Raw
    $counts = ($v2Counters + @('jobs_terrain','jobs_mesh','light_bricks','meshes_pending')) -join '|'
    $pass = $actual -eq $Expected -and $output -match $Pattern -and $output -notmatch "(?m)^\s+($counts)\s"
    $script:results += @{ case = $Name; expected = $Expected; actual = $actual; pass = $pass }
    if (-not $pass) { throw "$Name failed; see $log" }
}
try {
    $good = Reports 'stable' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Check 'stable' $good 0
    $short = Reports 'short' @(0.034,0.034,0.034) @(0.039,0.039,0.039)
    Check 'short' $short 1
    $mismatch = Reports 'gpu' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Modify-Json $mismatch.After[0] { param($o) $o.run.gpu = 'NVIDIA GeForce RTX 3090' }
    Check 'gpu' $mismatch 2
    $debugBuild = Reports 'debug-build' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Modify-Json $debugBuild.After[0] { param($o) $o.run.build = 'debug' }
    Check 'debug-build' $debugBuild 2
    $resolution = Reports 'resolution' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Modify-Json $resolution.After[0] { param($o) $o.run.resolution = '2560x1440' }
    Check 'resolution' $resolution 2
    $missing = Reports 'missing' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Modify-Json $missing.After[0] { param($o) $o.systems.Remove('physics') | Out-Null }
    Check 'missing' $missing 2
    $badJson = Reports 'malformed' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    '{invalid' | Set-Content -LiteralPath $badJson.After[0] -Encoding utf8
    Check 'malformed' $badJson 3
    $process = Reports 'process-error' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Modify-Json ([IO.Path]::ChangeExtension($process.After[0],'meta.json')) { param($o) $o.exit_code = 7 }
    Check 'process-error' $process 3
    $pose = Reports 'pose' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Modify-Json $pose.After[0] { param($o) $o['camera pose'].x = 500 }
    Check 'pose' $pose 2
    $unsettled = Reports 'unsettled' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    @('sample,grid_pending,grid_staged,meshes_pending,light_bricks,light_waiting,occupancy_packed','0,1,72,0,0,0,0','1,0,72,0,0,0,0') | Set-Content -LiteralPath ([IO.Path]::ChangeExtension($unsettled.After[0],'csv')) -Encoding utf8
    Check 'unsettled' $unsettled 2
    $noise = Reports 'noise' @(0.030,0.034,0.040) @(0.034,0.034,0.034)
    Check 'noise' $noise 4
    Check 'optimization-unproven' $good 4 @{ Policy = 'optimization'; Target = 'physics.p50' }
    Check 'feature-unbudgeted' $good 4 @{ Policy = 'feature' }
    Check 'feature-budget' $short 0 @{ Policy = 'feature'; Budgets = @{ 'physics.p50' = 20 } }
    Check 'smoke' @{ Before = @($good.Before[0]); After = @($good.After[0]) } 0 @{ Policy = 'smoke'; ExpectedPairs = 1 }
    $invalidPair = @{ Before = @($good.Before[0]); After = @($good.After[0]) }
    Check 'insufficient-pairs' $invalidPair 2
    Check 'stable-cached72' $good 0
    $dirtyLight = Reports 'dirty-light' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    @('sample,grid_pending,grid_staged,meshes_pending,light_bricks,light_waiting,occupancy_packed','0,0,72,0,1,0,0','1,0,72,0,0,0,0') | Set-Content -LiteralPath ([IO.Path]::ChangeExtension($dirtyLight.After[0],'csv')) -Encoding utf8
    Check 'dirty-light' $dirtyLight 2
    $dirtyResult = Get-Content -LiteralPath (Join-Path $root 'dirty-light-result.json') -Raw | ConvertFrom-Json
    if (-not $dirtyResult.error.Contains($dirtyLight.After[0])) { throw 'error lost actual report path' }
    $dirtySky = Reports 'dirty-sky' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    @('sample,grid_pending,grid_staged,meshes_pending,sky_uploads,sky_waiting,occupancy_packed','0,0,72,0,0,3,0','1,0,72,0,0,0,0') | Set-Content -LiteralPath ([IO.Path]::ChangeExtension($dirtySky.After[0],'csv')) -Encoding utf8
    Check 'dirty-sky' $dirtySky 2
    $settledSky = Reports 'settled-sky' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    @('sample,grid_pending,grid_staged,meshes_pending,sky_uploads,sky_waiting,occupancy_packed','0,0,72,0,0,0,0','1,0,72,0,0,0,0') | Set-Content -LiteralPath ([IO.Path]::ChangeExtension($settledSky.After[0],'csv')) -Encoding utf8
    Check 'settled-sky' $settledSky 0
    $renamedPart = Reports 'renamed-sky-part' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    foreach ($renamed in $renamedPart.After) { Modify-Json $renamed { param($o) $o['shading parts'] = @{ sky_light = $true } } }
    Check 'renamed-sky-part' $renamedPart 0
    $orderedPart = Reports 'renamed-sky-part-order' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    foreach ($renamed in $orderedPart.Before) { Modify-Json $renamed { param($o) $o['shading parts'] = [ordered]@{ corners = $true; light_cache = $true; fog = $true } } }
    foreach ($renamed in $orderedPart.After) { Modify-Json $renamed { param($o) $o['shading parts'] = [ordered]@{ corners = $true; sky_light = $true; fog = $true } } }
    Check 'renamed-sky-part-order' $orderedPart 0
    $offSky = Reports 'sky-part-differs' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    foreach ($renamed in $offSky.After) { Modify-Json $renamed { param($o) $o['shading parts'] = @{ sky_light = $false } } }
    Check 'sky-part-differs' $offSky 2
    $cacheMismatch = Reports 'cache-mismatch' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    @('sample,grid_pending,grid_staged,meshes_pending,light_bricks,light_waiting,occupancy_packed','0,0,71,0,0,0,0','1,0,71,0,0,0,0') | Set-Content -LiteralPath ([IO.Path]::ChangeExtension($cacheMismatch.After[0],'csv')) -Encoding utf8
    Check 'cache-mismatch' $cacheMismatch 2
    $mixed = Reports 'mixed' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Set-V2 $mixed.After
    foreach ($path in $mixed.Before + $mixed.After) {
        Modify-Json $path { param($o) $o.streaming = @{ frames = 2 }; $o.pipeline = @{ cull_frames = 2 } }
    }
    Check 'mixed' $mixed 0 @{
        Metrics = @('frame.p50','physics.p50','grid_requests.p50','grid_staged.p95','counters.grid_pending.max','stages.grid_staged.max')
        WorkloadPaths = @('stages.grid_staged.max','counters.grid_pending.p95')
    }
    $mixedResult = Get-Content -LiteralPath (Join-Path $root 'mixed-result.json') -Raw | ConvertFrom-Json
    if (($mixedResult.metrics.unit -join ',') -ne 'ms,ms,ms,count,count,count') { throw 'mixed report confused counts with timings' }
    Check 'legacy-percentile' $good 0 @{ Metrics = @('stages.grid_staged.p50') }
    Check 'mixed-percentile' $mixed 2 @{ Metrics = @('stages.grid_staged.p99') }
    Check 'mixed-mean' $mixed 2 @{ Metrics = @('counters.grid_staged.mean') }
    Check 'mixed-missing-time' $mixed 2 @{ Metrics = @('debug_tool.p50') }
    Check 'mixed-streaming' $mixed 2 @{ WorkloadPaths = @('streaming.frames') }
    Check 'mixed-pipeline' $mixed 2 @{ WorkloadPaths = @('pipeline.cull_frames') }
    $modern = Reports 'modern' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Set-V2 ($modern.Before + $modern.After)
    Check 'modern' $modern 0 @{ Metrics = @('app_update.p50','stages.debug_tool.p50','poll_events.p50','track.p50','counters.grid_pending.last','grid_staged.mean') }
    foreach ($counter in @('grid_ready','meshes_waiting','meshes_meshing','meshes_writing','occupancy_queued')) {
        $queued = Reports "queued-$counter" @(0.034,0.034,0.034) @(0.034,0.034,0.034)
        Set-V2 ($queued.Before + $queued.After) -Queued $counter
        Check "queued-$counter" $queued 2
    }
    $active = Reports 'active-queued' @(0.034,0.034,0.034) @(0.034,0.034,0.034)
    Set-V2 ($active.Before + $active.After) -Queued grid_ready
    foreach ($path in $active.Before + $active.After) {
        Modify-Json ([IO.Path]::ChangeExtension($path, 'meta.json')) { param($o) $o.readiness = 'active' }
    }
    Check 'active-queued' $active 0 @{ Metrics = @('grid_ready.mean','grid_ready.p95','grid_ready.last','meshes_waiting.mean','meshes_meshing.last','meshes_writing.max','occupancy_queued.p95') }
    foreach ($case in @(
        @{ name = 'missing-csv-counter'; header = 'missing'; value = '0' }
        @{ name = 'fractional-csv-count'; header = 'grid_ready'; value = '0.5' }
        @{ name = 'invalid-csv-count'; header = 'grid_ready'; value = 'NaN' }
    )) {
        $invalid = Reports $case.name @(0.034,0.034,0.034) @(0.034,0.034,0.034)
        Set-V2 $invalid.After
        $csv = [IO.Path]::ChangeExtension($invalid.After[0], 'csv')
        $lines = Get-Content -LiteralPath $csv
        $lines[0] = $lines[0].Replace('grid_ready', $case.header)
        $lines[1] = $lines[1].Replace('0,0,72,0,', "0,0,72,$($case.value),")
        $lines | Set-Content -LiteralPath $csv -Encoding utf8
        Check $case.name $invalid 2
    }
    foreach ($case in @(
        @{ name = 'future-version'; change = { param($o) $o.run.report_version = 3 } }
        @{ name = 'bad-version'; change = { param($o) $o.run.report_version = '2' } }
        @{ name = 'capped-report'; change = { param($o) $o.run.present_pace = 'capped' } }
        @{ name = 'missing-summary'; change = { param($o) $o.counters.Remove('reads_pending') } }
        @{ name = 'inconsistent-counter'; change = { param($o) $o.counters.grid_ready.last = 1 } }
        @{ name = 'counter-as-time'; change = { param($o) $o.stages.grid_ready = @{ p50 = 0 } } }
        @{ name = 'ambiguous'; change = { param($o) $o.stages.physics = @{ p50 = 0.034 } } }
    )) {
        $invalid = Reports $case.name @(0.034,0.034,0.034) @(0.034,0.034,0.034)
        Set-V2 $invalid.After
        Modify-Json $invalid.After[0] $case.change
        Check $case.name $invalid 2
    }
    $base = 'index,elapsed_ms,since_last_ms,frame,begin_frame,grid_requests'
    $oldHead = "$base,gpu_frame,jobs_terrain,light_bricks,meshes_pending"
    $newHead = "$base,gpu_frame,jobs_mesh,$($v2Counters -join ',')"
    Check-Trace 'trace-v1' @($oldHead,'1,10,10,3,1,1.5,2,10,20,30') 0 'grid_requests\s+1\.500'
    Check-Trace 'trace-v2' @($newHead,"1,11,11,3,1,1.5,2,11$(',12' * $v2Counters.Count)") 0 'grid_requests\s+1\.500'
    Check-Trace 'trace-cpu' @($base,'1,10,10,3,1,1.5') 0 'CPU only'
    Check-Trace 'trace-empty' @($base) 2 'empty trace'
    Check-Trace 'trace-truncated' @($base,'1,10,10,3,1,1.5','2,20,10') 2 'incomplete trace row'
    Check-Trace 'trace-duplicate' @("$base,frame",'1,10,10,3,1,1.5,3') 2 'duplicate trace columns'
    Check-Trace 'trace-not-finite' @($base,'1,10,10,3,1,NaN') 2 'invalid grid_requests'
    . (Join-Path $PSScriptRoot 'runner-common.ps1')
    foreach ($case in @(@{ name = 'runner-unknown-child'; codes = @(77); expected = 3 }, @{ name = 'runner-negative-child'; codes = @(-1,0); expected = 3 }, @{ name = 'runner-empty-codes'; codes = @(); expected = 3 }, @{ name = 'runner-incomparable-propagation'; codes = @(0,2); expected = 2 }, @{ name = 'runner-success-aggregation'; codes = @(0,0); expected = 0 })) {
        $actual = Resolve-BenchExit $case.codes
        $script:results += @{ case = $case.name; expected = $case.expected; actual = $actual; pass = ($actual -eq $case.expected) }
        if ($actual -ne $case.expected) { throw "$($case.name) failed" }
    }
    $normalized = @(Resolve-BenchSelections @('terrain','physics-pile:parked'))
    if ($normalized.Count -ne 2 -or $normalized[0].label -ne 'terrain-parked' -or $normalized[1].label -ne 'physics-pile-parked') { throw 'runner normalization failed' }
    $script:results += @{ case = 'runner-scene-normalization'; expected = 0; actual = 0; pass = $true }
    $duplicateOutput = Join-Path $root 'duplicate-output'
    $runnerArgs = @{ BeforeExeDir = (Join-Path $root 'no-executable'); AfterExeDir = (Join-Path $root 'no-executable'); Scenes = @('terrain','terrain:parked'); Metrics = @('frame.p50'); OutDir = $duplicateOutput }
    $runnerArgsFile = Join-Path $root 'runner-duplicate-args.clixml'
    $runnerArgs | Export-Clixml -LiteralPath $runnerArgsFile
    $runnerCommand = '$params = Import-Clixml -LiteralPath ' + "'$($runnerArgsFile.Replace("'","''"))'; & '$($PSScriptRoot.Replace("'","''"))/run.ps1' @params; exit `$LASTEXITCODE"
    & (Join-Path $PSHOME 'pwsh.exe') -NoProfile -Command $runnerCommand *> (Join-Path $root 'runner-duplicate.log')
    $duplicateExit = $LASTEXITCODE
    $script:results += @{ case = 'runner-duplicate-preflight'; expected = 3; actual = $duplicateExit; pass = ($duplicateExit -eq 3) }
    if ($duplicateExit -ne 3 -or (Test-Path -LiteralPath $duplicateOutput) -or -not (Get-Content -LiteralPath (Join-Path $root 'runner-duplicate.log') -Raw).Contains('duplicate scene-camera')) { throw 'runner duplicate validation happened after output/launch preparation' }
    $script:results | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $root 'fixtures.json') -Encoding utf8
    Write-Host "$($script:results.Count) fixtures passed; $root"
    exit 0
} catch {
    $script:results | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $root 'fixtures.json') -Encoding utf8
    Write-Error -Message $_.Exception.Message -ErrorAction Continue
    exit 1
}
