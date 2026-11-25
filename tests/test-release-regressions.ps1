[CmdletBinding()]
param([string]$StageRoot)
. (Join-Path $PSScriptRoot '..\scripts\SingleExe.Common.ps1')
. (Join-Path $PSScriptRoot '..\scripts\release-regressions.ps1')
$stage = New-ReleaseTemp $StageRoot
$checks = 0
function Assert-Check([bool]$Condition, [string]$Label) {
    if (-not $Condition) { throw "Failed release registry check: $Label" }
    $script:checks++
}
function Must-Fail([scriptblock]$Action, [string]$Message, [string]$Label) {
    $failure = $null
    try { & $Action } catch { $failure = $_.Exception.Message }
    Assert-Check ($null -ne $failure -and $failure -like $Message) $Label
}
function Copy-Registry([object[]]$Registry) {
    foreach ($entry in $Registry) {
        $excluded = @($entry.ExcludedFunctions | ForEach-Object { [pscustomobject]@{ Name=$_.Name; Reason=$_.Reason } })
        [pscustomobject]@{ Project=$entry.Project; Target=$entry.Target; Phase=$entry.Phase; Arguments=@($entry.Arguments); Reason=$entry.Reason; ExcludedFunctions=$excluded }
    }
}
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$registry = @(Get-ReleaseRegressionRegistry)
Assert-ReleaseRegressionRegistry -ProjectRoot $projectRoot -Registry $registry
Assert-Check ($registry.Count -eq @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'tests') -File -Filter '*.pro').Count) 'every current Qt project is registered once'
foreach ($phase in @('Regression', 'Startup', 'Deployment')) {
    Assert-Check (@($registry | Where-Object Phase -eq $phase).Count -gt 0) "registered phase $phase"
}
$ouga = $registry | Where-Object Target -eq 'OugaTests'
Assert-Check (($ouga.Arguments -join ',') -eq '-platform,windows') 'Ouga retains native Windows platform'
$visualFlash = $registry | Where-Object Target -eq 'VisualFlashTests'
Assert-Check (($visualFlash.Arguments -join ',') -eq '-platform,windows') 'VisualFlash uses native light appearance hints'
$openList = $registry | Where-Object Target -eq 'OpenListTests'
Assert-Check (($openList.Arguments -join ',') -eq '-platform,windows') 'OpenList checks native HWND ownership and minimization'
$screenCast = $registry | Where-Object Target -eq 'ScreenCastTests'
Assert-Check (($screenCast.Arguments -join ',') -eq '-platform,windows') 'ScreenCast and its helper processes require native Windows windows'
$screenScaling = $registry | Where-Object Target -eq 'ScreenScalingTests'
Assert-Check (($screenScaling.Arguments -join ',') -eq '-platform,windows') 'ScreenScaling verifies actual window and display pixel ratios'
$startup = $registry | Where-Object Phase -eq 'Startup'
Assert-Check ($startup.Target -eq 'ReadabilityTests' -and ($startup.Arguments -join ',') -eq '-platform,offscreen') 'startup suite retains offscreen resource validation'
$deployment = $registry | Where-Object Phase -eq 'Deployment'
Assert-Check ($deployment.Target -eq 'DeploymentSmoke') 'deployment probe remains a dedicated non-Qt-Test phase'
Assert-Check (@($registry | Where-Object { $_.Phase -eq 'Regression' -and $_.Target -eq 'EncodedStringTests' }).Count -eq 1) 'encoding regression runs in both release entry points'
$nativeSuites = @('OugaTests','OpenListTests','ScreenCastTests','ScreenScalingTests','DeviceOperationTests','ScaledWindowContentTests','ScaledWindowDialogTests','VisualFlashTests')
foreach ($entry in $registry | Where-Object Phase -eq 'Regression') {
    $expectedArguments = if ($entry.Target -in $nativeSuites) { '-platform,windows' } else { '' }
    Assert-Check (($entry.Arguments -join ',') -eq $expectedArguments) "$($entry.Target) retains its release platform"
}
foreach ($measurement in @(
    @{ Target='OpenListTests'; Name='downloadQueueBenchmark' },
    @{ Target='DeviceInformationTests'; Name='measureDevicePolling' },
    @{ Target='ReadabilityTests'; Name='measureStartupPreparation' }
)) {
    $entry = $registry | Where-Object Target -eq $measurement.Target
    Assert-Check ($measurement.Name -in $entry.ExcludedFunctions.Name) "$($measurement.Target) runs its timing measurements separately"
}
Assert-Check ((Get-ReleaseRegressionPlatform -Arguments @()) -eq 'offscreen') 'unspecified platform uses the isolated offscreen default'
Assert-Check ((Get-ReleaseRegressionPlatform -Arguments @('-platform','windows')) -eq 'windows') 'explicit native platform propagates to the process environment'
Must-Fail { Get-ReleaseRegressionPlatform -Arguments @('-platform') } '*requires a platform name*' 'missing platform value is rejected'

# The fixture only contains inert qmake declarations; no build or device command runs.
$fixture = Join-Path $stage 'registry-fixture'
$testRoot = Join-Path $fixture 'tests'
[IO.Directory]::CreateDirectory($testRoot) | Out-Null
foreach ($entry in $registry) {
    [IO.File]::WriteAllText((Join-Path $testRoot $entry.Project), ('TARGET = ' + $entry.Target + [Environment]::NewLine))
}
Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $registry
$checks++
$newProject = Join-Path $testRoot 'new-regression.pro'
[IO.File]::WriteAllText($newProject, 'TARGET = NewRegressionTests')
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $registry } '*Unregistered regression projects: new-regression.pro*' 'new unregistered project blocks release'
$newEntry = [pscustomobject]@{ Project='new-regression.pro'; Target='NewRegressionTests'; Phase='Regression'; Arguments=@(); Reason=''; ExcludedFunctions=@() }
Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry @($registry + $newEntry)
$checks++
Remove-Item -LiteralPath $newProject
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry @($registry + $newEntry) } '*Registered regression project is missing: new-regression.pro*' 'removed project cannot leave a stale registration'
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry @($registry + $registry[0]) } '*Duplicate regression project*' 'duplicate project is rejected'
$changed = @(Copy-Registry $registry)
$changed[1].Target = $changed[0].Target
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*Duplicate regression target*' 'duplicate executable target is rejected'
$changed = @(Copy-Registry $registry)
$changed[0].Target = 'WrongTarget'
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*Regression target does not match its project*' 'renamed executable cannot silently diverge from qmake'
$changed = @(Copy-Registry $registry)
$changed[0].Phase = 'Skipped'
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*Unknown regression phase*' 'unknown phase cannot silently omit a suite'
$changed = @(Copy-Registry $registry)
($changed | Where-Object Phase -eq 'Startup').Reason = ''
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*Dedicated regression phase requires a reason*' 'dedicated stage requires an explanation'
$changed = @(Copy-Registry $registry)
($changed | Where-Object Target -eq 'OpenListTests').ExcludedFunctions[0].Reason = ''
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*Excluded test function requires a valid name and reason*' 'individual exclusions require an explanation'
$changed = @(Copy-Registry $registry)
($changed | Where-Object Phase -eq 'Startup').Phase = 'Regression'
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*requires exactly one Startup project*' 'startup phase cannot disappear'
$changed = @(Copy-Registry $registry)
$changed[0].Project = '..\outside.pro'
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $changed } '*Invalid regression project or target name*' 'registry project cannot escape tests directory'
$project = Join-Path $testRoot $registry[0].Project
[IO.File]::WriteAllText($project, ('TARGET = ' + $registry[0].Target + [Environment]::NewLine + 'TARGET = ShadowTarget'))
Must-Fail { Assert-ReleaseRegressionRegistry -ProjectRoot $fixture -Registry $registry } '*Regression target does not match its project*' 'ambiguous target declarations are rejected'

# Verify both entry points consume the shared registry in each phase and validate
# before tool discovery. Parse only: this must never invoke a release pipeline.
foreach ($entryPoint in @('release.ps1', 'build-protected-release.ps1')) {
    $entryPath = Join-Path $projectRoot $entryPoint
    $tokens = $null; $parseErrors = $null
    $ast = [Management.Automation.Language.Parser]::ParseFile($entryPath, [ref]$tokens, [ref]$parseErrors)
    Assert-Check (@($parseErrors).Count -eq 0) "$entryPoint parses"
    $commands = @($ast.FindAll({ param($node) $node -is [Management.Automation.Language.CommandAst] }, $true))
    $validation = @($commands | Where-Object { $_.GetCommandName() -eq 'Assert-ReleaseRegressionRegistry' })
    Assert-Check ($validation.Count -eq 2) "$entryPoint validates working tree and source snapshot"
    $discovery = $commands | Where-Object { $_.GetCommandName() -eq 'Get-Command' } | Select-Object -First 1
    Assert-Check ($validation[0].Extent.StartOffset -lt $discovery.Extent.StartOffset) "$entryPoint rejects omissions before tool discovery"
    Assert-Check (@($commands | Where-Object { $_.GetCommandName() -eq 'Get-ReleaseRegressionRegistry' }).Count -eq 1) "$entryPoint loads the shared registry"
    $text = $ast.Extent.Text
    foreach ($phase in @('Regression', 'Startup', 'Deployment')) {
        Assert-Check ($text.Contains("Where-Object Phase -eq '$phase'")) "$entryPoint consumes phase $phase"
    }
    Assert-Check ($text.Contains('test-release-regressions.ps1')) "$entryPoint runs registry safety tests"
}

# Mock only the process boundary, exercising the real function selector and
# isolated runners without building programs, contacting a server, or running ADB.
$originalInvoker = ${function:Invoke-ReleaseTool}
$script:functionListing = @('offlineAlpha()', 'liveGuestListing()', 'linkedDirectoryRejected()', 'downloadQueueBenchmark()', 'realZipValidation()')
$script:runnerMode = $false
$script:failProcess = $false
$script:reportSkip = $false
try {
    function Invoke-ReleaseTool([string]$Tool, [string[]]$Arguments, [string]$Log) {
        if ($Arguments -contains '-functions') {
            $expectedPlatform = if ($script:runnerMode) { $script:expectedPlatform } else { 'windows' }
            Assert-Check ((Get-ReleaseRegressionPlatform -Arguments $Arguments) -eq $expectedPlatform) 'function enumeration retains the suite platform'
            if ($script:runnerMode) { Assert-Check ($env:QT_QPA_PLATFORM -eq $expectedPlatform) 'function enumeration inherits the selected platform' }
            $script:functionListing | Set-Content -LiteralPath $Log -Encoding utf8NoBOM
            return
        }
        if (-not $script:runnerMode) { throw 'Unexpected mocked tool execution' }
        Assert-Check ($env:MIRROR_COMPARE_PREVIEW -eq $script:expectedSnapshots) 'mirror preview stays in the isolated build'
        Assert-Check ($env:MENU_ICON_PREVIEW -eq (Join-Path $script:expectedSnapshots 'menu-icons.png')) 'menu preview stays in the isolated build'
        Assert-Check ($env:OPENLIST_SCREENSHOT -eq (Join-Path $script:expectedSnapshots 'openlist.png')) 'OpenList preview stays in the isolated build'
        Assert-Check ($env:OPENLIST_7ZIP -eq (Join-Path $source 'qiubai\bin\7zip\7z.exe')) 'OpenList uses the explicit bundled archive tool'
        Assert-Check (-not [Environment]::GetEnvironmentVariable('OPENLIST_LIVE_READ','Process')) 'inherited live cloud opt-in is cleared'
        Assert-Check ($env:QT_QPA_PLATFORM -eq $script:expectedPlatform) 'test processes and their helpers inherit the suite platform'
        if ($script:expectedExcludedFunctions) {
            Assert-Check ($Arguments -contains 'offlineAlpha' -and $Arguments -contains 'realZipValidation' -and
                $Arguments -notcontains 'liveGuestListing' -and $Arguments -notcontains 'linkedDirectoryRejected' -and
                $Arguments -notcontains 'downloadQueueBenchmark' -and $Arguments -notcontains 'measureDevicePolling' -and
                $Arguments -notcontains 'measureStartupPreparation') 'runner executes all selected offline functions'
        } else {
            Assert-Check ($Arguments -notcontains 'offlineAlpha' -and $Arguments -notcontains 'realZipValidation') 'unfiltered suites run every test function'
        }
        if ($script:expectedPlatform -eq 'windows') {
            Assert-Check ($Arguments -contains '-platform' -and $Arguments -contains 'windows') 'native tests retain the Windows platform argument'
        }
        if ($script:failProcess) { throw 'Simulated regression process failure' }
        $report = $Arguments[[Array]::IndexOf($Arguments, '-o') + 1] -replace ',txt$', ''
        $skipped = if ($script:reportSkip) { 1 } else { 0 }
        [IO.File]::WriteAllText($report, "Totals: 4 passed, 0 failed, $skipped skipped, 0 blacklisted, 1ms")
    }
    $selectionBuild = Join-Path $stage 'function-selection'
    [IO.Directory]::CreateDirectory($selectionBuild) | Out-Null
    $openList = $registry | Where-Object Target -eq 'OpenListTests'
    $selected = @(Get-ReleaseRegressionArguments -Executable 'inert.exe' -Build $selectionBuild -RegistryEntry $openList)
    Assert-Check (($selected -join ',') -eq '-platform,windows,offlineAlpha,realZipValidation') 'only explicitly excluded test functions are omitted and platform arguments are preserved'
    Assert-Check (Test-Path -LiteralPath (Join-Path $selectionBuild 'test-selection.json')) 'explicit exclusions are recorded with their reasons'
    $script:functionListing = @('offlineAlpha()', 'realZipValidation()')
    Must-Fail { Get-ReleaseRegressionArguments -Executable 'inert.exe' -Build $selectionBuild -RegistryEntry $openList } '*Excluded test function no longer exists*' 'stale exclusion fails instead of hiding coverage changes'
    $script:functionListing = @('liveGuestListing()', 'linkedDirectoryRejected()', 'downloadQueueBenchmark()')
    Must-Fail { Get-ReleaseRegressionArguments -Executable 'inert.exe' -Build $selectionBuild -RegistryEntry $openList } '*Release test selection is empty*' 'empty offline selection is rejected'
    $script:runnerMode = $true
    $source = $fixture
    $testArtifacts = Join-Path $stage 'runner-homes'
    [IO.Directory]::CreateDirectory($testArtifacts) | Out-Null
    function Remove-ReleaseAsciiTestHome($Mapping) {}
    $environmentNames = @('MIRROR_COMPARE_PREVIEW','MENU_ICON_PREVIEW','OPENLIST_SCREENSHOT','OPENLIST_7ZIP','OPENLIST_LIVE_READ','QT_QPA_PLATFORM')
    $environmentBefore = @{}
    foreach ($name in $environmentNames) { $environmentBefore[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
    try {
        foreach ($name in $environmentNames) { [Environment]::SetEnvironmentVariable($name, 'original-'+$name, 'Process') }
        [Environment]::SetEnvironmentVariable('MENU_ICON_PREVIEW', $null, 'Process')
        $expectedEnvironment = @{}
        foreach ($name in $environmentNames) { $expectedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
        foreach ($runner in @(
            @{ File='release.ps1'; Name='Invoke-QtRegression'; Id='qt-runner' },
            @{ File='scripts\Protection.Build.ps1'; Name='Invoke-ProtectionRegression'; Id='protection-runner' }
        )) {
            $parseTokens = $null; $parseErrors = $null
            $runnerAst = [Management.Automation.Language.Parser]::ParseFile((Join-Path $projectRoot $runner.File), [ref]$parseTokens, [ref]$parseErrors)
            $functionAst = $runnerAst.Find({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $runner.Name }, $true)
            . ([scriptblock]::Create($functionAst.Extent.Text))
            foreach ($case in @(
                @{ Id='openlist'; Entry=$openList; Platform='windows' },
                @{ Id='polling'; Entry=($registry | Where-Object Target -eq 'DeviceInformationTests'); Platform='offscreen' },
                @{ Id='startup'; Entry=($registry | Where-Object Target -eq 'ReadabilityTests'); Platform='offscreen' },
                @{ Id='screencast'; Entry=$screenCast; Platform='windows' },
                @{ Id='default'; Entry=($registry | Where-Object Target -eq 'ConfigDownloadTests'); Platform='offscreen' }
            )) {
              $script:functionListing = @('offlineAlpha()', 'realZipValidation()') + @($case.Entry.ExcludedFunctions | ForEach-Object { $_.Name + '()' })
              foreach ($outcome in @('success','failure','skip')) {
                $build = Join-Path $stage ($runner.Id + '-' + $case.Id + '-' + $outcome)
                [IO.Directory]::CreateDirectory($build) | Out-Null
                $script:expectedSnapshots = Join-Path $build 'ui-snapshots'
                $script:expectedPlatform = $case.Platform
                $script:expectedExcludedFunctions = $case.Entry.ExcludedFunctions.Count -gt 0
                $script:failProcess = $outcome -eq 'failure'
                $script:reportSkip = $outcome -eq 'skip'
                $action = {
                    if ($runner.Name -eq 'Invoke-QtRegression') {
                        Invoke-QtRegression 'inert.exe' $build @() $case.Entry
                    } else {
                        Invoke-ProtectionRegression 'inert.exe' $build $source @() $case.Entry
                    }
                }
                if ($outcome -eq 'success') { & $action; $checks++ }
                elseif ($outcome -eq 'failure') { Must-Fail $action '*Simulated regression process failure*' "$($runner.Name) propagates process failures" }
                else { Must-Fail $action '*regression*' "$($runner.Name) keeps its zero-skipped gate" }
                foreach ($name in $environmentNames) {
                    Assert-Check ([Environment]::GetEnvironmentVariable($name,'Process') -ceq $expectedEnvironment[$name]) "$($runner.Name) restores $name after $outcome"
                }
              }
            }
        }
    } finally {
        foreach ($name in $environmentNames) { [Environment]::SetEnvironmentVariable($name,$environmentBefore[$name],'Process') }
    }
} finally { ${function:Invoke-ReleaseTool} = $originalInvoker }
@{ Passed=$checks; RegisteredProjects=$registry.Count; Stage=$stage } | ConvertTo-Json |
    Set-Content -LiteralPath (Join-Path $stage 'result.json') -Encoding utf8NoBOM
Write-Host "$checks release registry checks passed; $($registry.Count) Qt projects registered. Evidence: $stage"
