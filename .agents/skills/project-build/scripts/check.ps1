[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BuildDir,
    [Parameter(Mandatory)][ValidateSet('build', 'test', 'shaders')][string]$Mode,
    [string[]]$Targets = @(),
    [string]$TestRegex,
    [Parameter(Mandatory)][string]$ArtifactDir,
    [string]$VcVarsPath,
    [string]$CMakePath = 'cmake',
    [string]$CTestPath = 'ctest'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$result = [ordered]@{
    schema_version = 1
    mode = $Mode
    status = 'running'
    exit_code = 0
    build_dir = $BuildDir
    configuration = ''
    headless = $null
    warnings_as_errors = $null
    targets = @($Targets)
    test_regex = $TestRegex
    selected_count = 0
    executed_count = 0
    passed_count = 0
    failed_count = 0
    skipped_count = 0
    selected_tests = @()
    failed_tests = @()
    baseline_assessment = 'not_performed'
    commands = [System.Collections.Generic.List[object]]::new()
    environment = [ordered]@{vcvars = ''; exit_code = $null; log = ''}
    artifact_dir = ''
    message = ''
}
$runnerCode = 0
$failureCode = 64
$failureStatus = 'input_error'
$runDir = ''

function Resolve-Executable([string]$Value, $Environment) {
    if ([IO.Path]::IsPathRooted($Value) -or $Value.Contains('/') -or $Value.Contains('\')) {
        $path = [IO.Path]::GetFullPath($Value)
        if ([IO.File]::Exists($path)) { return $path }
        throw "Executable does not exist: $path"
    }
    $suffixes = @('')
    if (-not [IO.Path]::GetExtension($Value)) {
        $suffixes += @($Environment['PATHEXT'] -split ';' | Where-Object { $_ })
    }
    foreach ($directory in @($Environment['PATH'] -split ';' | Where-Object { $_ })) {
        foreach ($suffix in $suffixes) {
            $candidate = Join-Path $directory.Trim('"') ($Value + $suffix)
            if ([IO.File]::Exists($candidate)) { return [IO.Path]::GetFullPath($candidate) }
        }
    }
    throw "Executable is not available in the selected environment: $Value"
}

function New-ProcessInfo([string]$Executable, [string[]]$Arguments, $Environment) {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $Executable
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $info.ArgumentList.Add($argument) }
    if ($null -ne $Environment) {
        $info.Environment.Clear()
        foreach ($entry in $Environment.GetEnumerator()) { $info.Environment[$entry.Key] = $entry.Value }
    }
    return $info
}

function Find-VcVars {
    if ($VcVarsPath) {
        $path = [IO.Path]::GetFullPath($VcVarsPath)
        if ([IO.File]::Exists($path)) { return $path }
        throw "vcvars64.bat does not exist: $path"
    }
    $installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if ([IO.File]::Exists($installer)) {
        $info = New-ProcessInfo $installer @('-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath') $null
        $process = [Diagnostics.Process]::Start($info)
        $output = $process.StandardOutput.ReadToEndAsync()
        $errors = $process.StandardError.ReadToEndAsync()
        $process.WaitForExit()
        $outputText = $output.GetAwaiter().GetResult()
        $errorText = $errors.GetAwaiter().GetResult()
        [IO.File]::WriteAllText((Join-Path $runDir 'vswhere.log'), $outputText + $errorText)
        if ($process.ExitCode -eq 0) {
            foreach ($installation in @($outputText -split '\r?\n' | Where-Object { $_ })) {
                $path = Join-Path $installation.Trim() 'VC/Auxiliary/Build/vcvars64.bat'
                if ([IO.File]::Exists($path)) { return $path }
            }
        }
    }
    foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ }) {
        foreach ($version in @('2026', '2022', '2019')) {
            foreach ($edition in @('Community', 'Professional', 'Enterprise', 'BuildTools')) {
                $path = Join-Path $base "Microsoft Visual Studio/$version/$edition/VC/Auxiliary/Build/vcvars64.bat"
                if ([IO.File]::Exists($path)) { return $path }
            }
        }
    }
    throw 'Visual Studio C++ environment was not found; supply -VcVarsPath.'
}

function Read-BuildEnvironment([string]$BatchPath) {
    if ($BatchPath -match '["%!\r\n]') { throw 'vcvars path contains unsupported cmd characters.' }
    $environmentLog = Join-Path $runDir 'vcvars.log'
    if ($environmentLog -match '["%!\r\n]') { throw 'Artifact path contains unsupported cmd characters.' }
    $result.environment.vcvars = $BatchPath
    $result.environment.log = $environmentLog
    $command = 'call "' + $BatchPath + '" > "' + $environmentLog + '" 2>&1 && set'
    $info = New-ProcessInfo (Join-Path $env:SystemRoot 'System32/cmd.exe') @('/d', '/v:off', '/s', '/c', $command) $null
    $info.ArgumentList.Clear()
    $info.Arguments = '/d /v:off /s /c "' + $command + '"'
    $process = [Diagnostics.Process]::Start($info)
    $output = $process.StandardOutput.ReadToEndAsync()
    $errors = $process.StandardError.ReadToEndAsync()
    $process.WaitForExit()
    $environmentText = $output.GetAwaiter().GetResult()
    $errorText = $errors.GetAwaiter().GetResult()
    $result.environment.exit_code = $process.ExitCode
    if ($errorText) { [IO.File]::AppendAllText($environmentLog, $errorText) }
    if ($process.ExitCode -ne 0) { throw "vcvars failed with exit code $($process.ExitCode)." }
    $map = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($line in $environmentText -split '\r?\n') {
        if ($line -match '^([^=]+)=(.*)$') { $map[$matches[1]] = $matches[2] }
    }
    if (-not $map.ContainsKey('PATH') -or -not $map.ContainsKey('VCToolsInstallDir')) {
        throw 'vcvars did not provide PATH and VCToolsInstallDir.'
    }
    return ,$map
}

function Invoke-Recorded([string]$Name, [string]$Executable, [string[]]$Arguments, $Environment) {
    $stdoutPath = Join-Path $runDir "$Name.stdout.log"
    $stderrPath = Join-Path $runDir "$Name.stderr.log"
    $actualExecutable = $Executable
    $actualArguments = $Arguments
    if ([IO.Path]::GetExtension($Executable) -in @('.cmd', '.bat')) {
        foreach ($argument in @($Executable) + $Arguments) {
            if ($argument -match '["%!\r\n]') { throw 'Batch tool arguments contain unsupported cmd characters.' }
        }
        $quoted = @($Arguments | ForEach-Object { '"' + $_ + '"' })
        $actualExecutable = Join-Path $env:SystemRoot 'System32/cmd.exe'
        $actualArguments = @('/d', '/v:off', '/s', '/c', ('call "' + $Executable + '" ' + ($quoted -join ' ')))
    }
    $info = New-ProcessInfo $actualExecutable $actualArguments $Environment
    if ([IO.Path]::GetExtension($Executable) -in @('.cmd', '.bat')) {
        $info.ArgumentList.Clear()
        $info.Arguments = '/d /v:off /s /c "' + $actualArguments[-1] + '"'
    }
    $entry = [ordered]@{name=$Name; executable=$Executable; arguments=@($Arguments); exit_code=$null; stdout=$stdoutPath; stderr=$stderrPath; duration_ms=0}
    $result.commands.Add($entry)
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($info)
    $outFile = [IO.File]::Create($stdoutPath)
    $errFile = [IO.File]::Create($stderrPath)
    try {
        $outTask = $process.StandardOutput.BaseStream.CopyToAsync($outFile)
        $errTask = $process.StandardError.BaseStream.CopyToAsync($errFile)
        $process.WaitForExit()
        $null = $outTask.GetAwaiter().GetResult()
        $null = $errTask.GetAwaiter().GetResult()
    } finally {
        $outFile.Dispose()
        $errFile.Dispose()
    }
    $entry.exit_code = $process.ExitCode
    $entry.duration_ms = [Math]::Round($watch.Elapsed.TotalMilliseconds, 1)
    return $entry
}

function Run-Checks {
    if (-not $IsWindows) { throw 'check.ps1 supports Windows; use the Linux/CI reference on other systems.' }
    $repository = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../..')).TrimEnd('\','/')
    $artifactRoot = [IO.Path]::GetFullPath($ArtifactDir)
    if ($artifactRoot.Equals($repository, [StringComparison]::OrdinalIgnoreCase) -or $artifactRoot.StartsWith($repository + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'ArtifactDir must be outside the repository.'
    }
    $script:runDir = Join-Path $artifactRoot ((Get-Date).ToUniversalTime().ToString('yyyyMMddTHHmmssfffZ') + "-$PID")
    [IO.Directory]::CreateDirectory($runDir) | Out-Null
    $result.artifact_dir = $runDir
    $buildPath = [IO.Path]::GetFullPath($BuildDir)
    $result.build_dir = $buildPath
    $cachePath = Join-Path $buildPath 'CMakeCache.txt'
    if (-not [IO.File]::Exists($cachePath)) { throw 'BuildDir must contain an existing CMakeCache.txt; configure explicitly first.' }
    $cache = @{}
    foreach ($line in [IO.File]::ReadLines($cachePath)) {
        if ($line -match '^([^#/:][^:=]*):[^=]+=(.*)$') { $cache[$matches[1]] = $matches[2] }
    }
    if ($cache['CMAKE_GENERATOR'] -ne 'Ninja') { throw 'BuildDir must use the Ninja single-config generator.' }
    $result.configuration = $cache['CMAKE_BUILD_TYPE']
    $result.headless = $cache.ContainsKey('VW_BUILD_GFX') -and $cache['VW_BUILD_GFX'] -in @('OFF','FALSE','0')
    $result.warnings_as_errors = $cache.ContainsKey('VW_WARNINGS_AS_ERRORS') -and $cache['VW_WARNINGS_AS_ERRORS'] -in @('ON','TRUE','1')
    if ($Mode -eq 'shaders') {
        if ($Targets.Count -gt 0 -and ($Targets.Count -ne 1 -or $Targets[0] -ne 'vw_compile_shaders')) { throw 'shaders mode builds only vw_compile_shaders.' }
        $script:Targets = @('vw_compile_shaders')
    }
    if ($Targets.Count -eq 0 -or @($Targets | Where-Object { [string]::IsNullOrWhiteSpace($_) }).Count -gt 0) { throw 'Specify explicit -Targets.' }
    if ($Mode -eq 'test' -and [string]::IsNullOrWhiteSpace($TestRegex)) { throw 'test mode requires an explicit -TestRegex.' }
    if ($Mode -ne 'test' -and $TestRegex) { throw '-TestRegex is supported only in test mode.' }
    $result.targets = @($Targets)
    $script:failureCode = 69
    $script:failureStatus = 'environment_error'
    $environment = Read-BuildEnvironment (Find-VcVars)
    $cmake = Resolve-Executable $CMakePath $environment
    $ninjaValue = if ($cache.ContainsKey('CMAKE_MAKE_PROGRAM')) { $cache['CMAKE_MAKE_PROGRAM'] } else { 'ninja' }
    $null = Resolve-Executable $ninjaValue $environment
    $ctest = if ($Mode -eq 'test') { Resolve-Executable $CTestPath $environment } else { '' }
    $build = Invoke-Recorded 'build' $cmake (@('--build', $buildPath, '--target') + $Targets) $environment
    if ($build.exit_code -ne 0) {
        $result.status = 'build_failed'
        $script:runnerCode = $build.exit_code
        return
    }
    if ($Mode -ne 'test') { $result.status = 'passed'; return }
    $discovery = Invoke-Recorded 'discover' $ctest @('--test-dir', $buildPath, '--show-only=json-v1', '-R', $TestRegex) $environment
    if ($discovery.exit_code -ne 0) {
        $result.status = 'discovery_failed'
        $script:runnerCode = $discovery.exit_code
        return
    }
    $script:failureCode = 66
    $script:failureStatus = 'invalid_discovery'
    $discovered = Get-Content -LiteralPath $discovery.stdout -Raw | ConvertFrom-Json
    if ($null -eq $discovered.PSObject.Properties['tests']) { throw 'CTest discovery did not return a tests array.' }
    $selected = @($discovered.tests | ForEach-Object { [string]$_.name })
    $result.selected_tests = $selected
    $result.selected_count = $selected.Count
    if ($selected.Count -eq 0) { $result.status = 'zero_tests'; $script:runnerCode = 65; return }
    $junit = Join-Path $runDir 'tests.junit.xml'
    $script:failureCode = 69
    $script:failureStatus = 'environment_error'
    $tested = Invoke-Recorded 'test' $ctest @('--test-dir', $buildPath, '--output-on-failure', '-R', $TestRegex, '--output-junit', $junit) $environment
    $result.status = if ($tested.exit_code -eq 0) { 'passed' } else { 'tests_failed' }
    $script:runnerCode = $tested.exit_code
    $script:failureCode = if ($tested.exit_code -ne 0) { $tested.exit_code } else { 66 }
    $script:failureStatus = 'invalid_results'
    if (-not [IO.File]::Exists($junit)) { throw 'CTest did not produce its JUnit results.' }
    [xml]$xml = Get-Content -LiteralPath $junit -Raw
    $cases = @($xml.SelectNodes('/testsuite/testcase'))
    $names = @($cases | ForEach-Object { [string]$_.GetAttribute('name') })
    foreach ($case in $cases) {
        if ($null -ne $case.SelectSingleNode('skipped')) { $result.skipped_count++; continue }
        $notRun = $case.GetAttribute('status') -eq 'notrun'
        if (-not $notRun) { $result.executed_count++ }
        if ($null -ne $case.SelectSingleNode('failure') -or $null -ne $case.SelectSingleNode('error')) {
            $result.failed_count++
            $result.failed_tests += $case.GetAttribute('name')
        } elseif ($notRun) { $result.skipped_count++ } else { $result.passed_count++ }
    }
    $expectedNames = @($selected | Sort-Object)
    $actualNames = @($names | Sort-Object)
    if (($expectedNames -join "`n") -cne ($actualNames -join "`n")) { throw 'CTest discovery and executed result selections differ.' }
    if ($result.executed_count -eq 0) {
        if ($script:runnerCode -eq 0) { $result.status = 'zero_tests'; $script:runnerCode = 65 }
    } elseif ($tested.exit_code -eq 0 -and $result.failed_count -gt 0) {
        $result.status = 'invalid_results'
        $script:runnerCode = 66
    }
}

try {
    Run-Checks
} catch {
    $result.status = $failureStatus
    $result.message = $_.Exception.Message
    $runnerCode = $failureCode
    if ($runDir -and [IO.Directory]::Exists($runDir)) { [IO.File]::WriteAllText((Join-Path $runDir 'runner-error.log'), ($_ | Out-String)) }
}
$result.exit_code = $runnerCode
if ($runDir -and [IO.Directory]::Exists($runDir)) {
    $summaryPath = Join-Path $runDir 'summary.json'
    $result | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $summaryPath -Encoding utf8
    $summary = "project-build: $($result.status); exit=$runnerCode; selected=$($result.selected_count); executed=$($result.executed_count); passed=$($result.passed_count); failed=$($result.failed_count); skipped=$($result.skipped_count)"
    [IO.File]::WriteAllText((Join-Path $runDir 'summary.txt'), $summary + [Environment]::NewLine + "summary: $summaryPath" + [Environment]::NewLine)
    Write-Output $summary
    Write-Output "summary: $summaryPath"
} else {
    Write-Output ($result | ConvertTo-Json -Depth 12 -Compress)
}
exit $runnerCode
