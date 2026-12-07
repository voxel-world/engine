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
