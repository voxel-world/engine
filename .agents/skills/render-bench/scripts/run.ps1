param(
    [ValidateSet('smoke','measure')][string]$Mode = 'smoke',
    [Parameter(Mandatory)][string]$BeforeExeDir,
    [Parameter(Mandatory)][string]$AfterExeDir,
    [Parameter(Mandatory)][string[]]$Scenes,
    [Parameter(Mandatory)][string[]]$Metrics,
    [Parameter(Mandatory)][string]$OutDir,
    [int]$Frames = 0,
    [int]$Warmup = 0,
    [int]$Pairs = 0,
    [ValidateRange(1,10)][int]$Discard = 1,
    [string[]]$Extra = @(),
    [string[]]$WorkloadPaths = @(),
    [ValidateSet('settled','active')][string]$Readiness = 'settled',
    [ValidateSet('regression','optimization','feature')][string]$Policy = 'regression',
    [string]$Target,
    [double]$ImprovementPercent = 2,
    [hashtable]$Budgets = @{},
    [int]$TimeoutSeconds = 900
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'runner-common.ps1')
try {
    if ($Frames -eq 0) { $Frames = if ($Mode -eq 'smoke') { 120 } else { 6000 } }
    if ($Warmup -eq 0) { $Warmup = if ($Mode -eq 'smoke') { 60 } else { 1500 } }
    if ($Pairs -eq 0) { $Pairs = if ($Mode -eq 'smoke') { 1 } else { 3 } }
    if ($Frames -lt 1 -or $Warmup -lt 1 -or $Pairs -lt 1 -or $TimeoutSeconds -lt 1 -or ($Mode -eq 'measure' -and $Pairs -lt 3)) { throw 'invalid sample configuration' }
    $Scenes = @($Scenes | ForEach-Object { $_.Split(',') })
    $selections = @(Resolve-BenchSelections $Scenes)
    $Metrics = @($Metrics | ForEach-Object { $_.Split(',') })
    foreach ($arg in $Extra) {
        if ($arg -notmatch '^--[a-z0-9-]+(=.*)?$' -or $arg -match '^--(bench($|[=-])|scene($|=)|camera($|=)|present($|=)|fps($|=)|trace($|=)|quit-after($|=)|shot($|[=-])|verify-(lights|direct)($|=)|cluster-stats($|=))') { throw "reserved or invalid extra argument $arg" }
    }
    $root = [IO.Path]::GetFullPath($OutDir)
    $workspace = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../..'))
    if ($root.Equals($workspace,[StringComparison]::OrdinalIgnoreCase) -or $root.StartsWith($workspace + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) { throw 'artifacts must be outside repository' }
    if ((Test-Path -LiteralPath $root) -and @(Get-ChildItem -LiteralPath $root -Force).Count) { throw 'OutDir must be new or empty; raw reports are never overwritten' }
    New-Item -ItemType Directory -Force -Path $root | Out-Null
    $dirs = @{ A = (Resolve-Path -LiteralPath $BeforeExeDir).Path; B = (Resolve-Path -LiteralPath $AfterExeDir).Path }
    $bins = @{}
    foreach ($side in @('A','B')) {
        $exe = Join-Path $dirs[$side] 'testbed.exe'
        if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "missing $exe" }
        $bins[$side] = @{ path = $exe; sha256 = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash }
    }
    $shell = New-Object -ComObject WScript.Shell
    function Invoke-Sample([string]$Side, [string]$Scene, [string]$Camera, [int]$Pair, [string]$Order, [string]$Purpose, [string]$Stem) {
        $stemPath = Join-Path $root $Stem
        $argv = @("--scene=$Scene","--camera=$Camera",'--bench','--present=unbound',"--bench-frames=$Frames","--bench-warmup=$Warmup","--bench-out=$stemPath.txt","--bench-json=$stemPath.json","--bench-series=$stemPath.csv") + $Extra
        $meta = [ordered]@{ schema = 1; side = $Side; pair = $Pair; order = $Order; purpose = $Purpose; scene = $Scene; camera = $Camera; frames = $Frames; warmup = $Warmup; present = 'unbound'; readiness = $Readiness; extra = @($Extra); binary = $bins[$Side].path; binary_sha256 = $bins[$Side].sha256; argv = $argv; utc_start = [DateTime]::UtcNow.ToString('o') }
        $meta | ConvertTo-Json -Depth 15 | Set-Content -LiteralPath "$stemPath.meta.json" -Encoding utf8
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = $bins[$Side].path
        $start.WorkingDirectory = $dirs[$Side]
        $start.UseShellExecute = $false
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        foreach ($arg in $argv) { $start.ArgumentList.Add($arg) }
        $process = [Diagnostics.Process]::new()
        $process.StartInfo = $start
        $null = $process.Start()
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
        $timedOut = $false
        while (-not $process.WaitForExit(1000)) {
            $null = $shell.AppActivate($process.Id)
            if ([DateTime]::UtcNow -gt $deadline) { $process.Kill($true); $timedOut = $true; break }
        }
        $process.WaitForExit()
        $stdout.GetAwaiter().GetResult() | Set-Content -LiteralPath "$stemPath.stdout.txt" -Encoding utf8
        $stderr.GetAwaiter().GetResult() | Set-Content -LiteralPath "$stemPath.stderr.txt" -Encoding utf8
        $meta['exit_code'] = $process.ExitCode
        $meta['timed_out'] = $timedOut
        $meta['utc_end'] = [DateTime]::UtcNow.ToString('o')
        $meta | ConvertTo-Json -Depth 15 | Set-Content -LiteralPath "$stemPath.meta.json" -Encoding utf8
        $log = Join-Path $dirs[$Side] 'testbed.log'
        if (Test-Path -LiteralPath $log) { Copy-Item -LiteralPath $log -Destination "$stemPath.engine.log" }
        if ($timedOut -or $process.ExitCode -ne 0) { throw "testbed failed: $Stem exit=$($process.ExitCode), timeout=$timedOut" }
        if ((Get-FileHash -LiteralPath $bins[$Side].path -Algorithm SHA256).Hash -ne $bins[$Side].sha256) { throw 'binary changed during run' }
        foreach ($extension in @('json','txt','csv')) { if (-not (Test-Path -LiteralPath "$stemPath.$extension" -PathType Leaf)) { throw "missing $Stem.$extension" } }
        Write-Host "$Stem complete"
        return "$stemPath.json"
    }
    $codes = @()
    foreach ($selection in $selections) {
        $scene = $selection.scene
        $camera = $selection.camera
        $label = $selection.label
        for ($discardIndex = 1; $discardIndex -le $Discard; $discardIndex++) {
            foreach ($side in @('A','B')) { $null = Invoke-Sample $side $scene $camera 0 'discard' 'discard' "$label-discard$discardIndex-$side" }
        }
        $beforePaths = @()
        $afterPaths = @()
        for ($pair = 1; $pair -le $Pairs; $pair++) {
            $order = if ($pair % 2) { 'AB' } else { 'BA' }
            foreach ($side in $order.ToCharArray()) {
                $path = Invoke-Sample ([string]$side) $scene $camera $pair $order 'measured' "$label-pair$pair-$side"
                if ($side -eq 'A') { $beforePaths += $path } else { $afterPaths += $path }
            }
        }
        $compareArgs = @{ Before = $beforePaths; After = $afterPaths; Metrics = $Metrics; ExpectedPairs = $Pairs; Policy = if ($Mode -eq 'smoke') { 'smoke' } else { $Policy }; Target = $Target; ImprovementPercent = $ImprovementPercent; Budgets = $Budgets; WorkloadPaths = $WorkloadPaths; OutFile = (Join-Path $root "$label-comparison.json") }
        $argsFile = Join-Path $root "$label-compare-args.clixml"
        $compareArgs | Export-Clixml -LiteralPath $argsFile
        $invocation = '& ' + "'$($PSScriptRoot.Replace("'","''"))/compare.ps1'" + ' @params'
        $command = '$params = Import-Clixml -LiteralPath ' + "'$($argsFile.Replace("'","''"))'; " + $invocation
        & (Join-Path $PSHOME 'pwsh.exe') -NoProfile -Command ($command + '; exit $LASTEXITCODE')
        $codes += $LASTEXITCODE
    }
    $final = Resolve-BenchExit $codes
    @{ mode = $Mode; policy = $Policy; exit_code = $final; binaries = $bins; scenes = $Scenes; metrics = $Metrics; frames = $Frames; warmup = $Warmup; pairs = $Pairs; discard_per_binary = $Discard } | ConvertTo-Json -Depth 15 | Set-Content -LiteralPath (Join-Path $root 'run.json') -Encoding utf8
    exit $final
} catch {
    Write-Error -Message $_.Exception.Message -ErrorAction Continue
    exit 3
}
