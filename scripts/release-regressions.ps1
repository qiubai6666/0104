Set-StrictMode -Version Latest

function Get-ReleaseRegressionRegistry {
    # Both release entry points use this list; new tests must be registered here.
    $definitions = @(
        @('processmanagertests', 'ProcessManagerTests'),
        @('resourceextractortests', 'ResourceExtractorTests'),
        @('deviceoperationtests', 'DeviceOperationTests'),
        @('deviceinformationtests', 'DeviceInformationTests'),
        @('screencasttests', 'ScreenCastTests'),
        @('screen-scaling-tests', 'ScreenScalingTests'),
        @('scaled-window-content-tests', 'ScaledWindowContentTests'),
        @('scaled-window-dialog-tests', 'ScaledWindowDialogTests'),
        @('wirelessdiscoverytests', 'WirelessDiscoveryTests'),
        @('configdownloadtests', 'ConfigDownloadTests'),
        @('imagecomparetests', 'ImageCompareTests'),
        @('visualflashtests', 'VisualFlashTests'),
        @('fastbootdiagnosticstests', 'FastbootDiagnosticsTests'),
        @('menuicontests', 'MenuIconTests'),
        @('openlisttests', 'OpenListTests'),
        @('encodedstringtests', 'EncodedStringTests'),
        @('ougadependencytests', 'OugaDependencyTests'),
        @('ougatests', 'OugaTests'),
        @('ouganetworktests', 'OugaNetworkTests'),
        @('xiaomitests', 'XiaomiTests')
    )
    foreach ($definition in $definitions) {
        # Ouga, OpenList and ScreenCast assert native HWND/taskbar behavior;
        # VisualFlash checks native appearance; scaling suites check native pixels/input.
        # The offscreen plugin cannot satisfy these Windows-specific checks.
        $arguments = if ($definition[1] -in @('OugaTests', 'OpenListTests', 'ScreenCastTests', 'ScreenScalingTests', 'DeviceOperationTests', 'ScaledWindowContentTests', 'ScaledWindowDialogTests', 'VisualFlashTests')) { @('-platform', 'windows') } else { @() }
        $excluded = @()
        if ($definition[1] -eq 'OpenListTests') {
            $excluded = @(
                [pscustomobject]@{ Name='liveGuestListing'; Reason='Requires explicit live cloud access; release verification stays offline.' },
                [pscustomobject]@{ Name='linkedDirectoryRejected'; Reason='Requires Windows symbolic-link privilege/developer mode; run separately on a capable host.' },
                [pscustomobject]@{ Name='downloadQueueBenchmark'; Reason='Requires a fixed queue size and an idle machine; run separately for comparative timing.' }
            )
        } elseif ($definition[1] -eq 'DeviceInformationTests') {
            $excluded = @([pscustomobject]@{ Name='measureDevicePolling'; Reason='Requires a fixed observation period for each polling scenario; run separately on an idle machine.' })
        }
        [pscustomobject]@{
            Project = $definition[0] + '.pro'; Target = $definition[1]
            Phase = 'Regression'; Arguments = @($arguments); Reason = ''; ExcludedFunctions = $excluded
        }
    }
    [pscustomobject]@{
        Project = 'readabilitytests.pro'; Target = 'ReadabilityTests'
        Phase = 'Startup'; Arguments = @('-platform', 'offscreen')
        Reason = 'Run against every application resource/protection variant before deployment.'
        ExcludedFunctions = @([pscustomobject]@{ Name='measureStartupPreparation'; Reason='Measures resource preparation with empty and occupied directories; run separately on an idle machine.' })
    }
    [pscustomobject]@{
        Project = 'deploymentsmoke.pro'; Target = 'DeploymentSmoke'
        Phase = 'Deployment'; Arguments = @()
        Reason = 'Build per application variant and run through Test-ReleaseDeployment with an isolated runtime and image argument; this is not a Qt Test suite.'
        ExcludedFunctions = @()
    }
}

function Assert-ReleaseRegressionRegistry {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$ProjectRoot,
        [object[]]$Registry = @(Get-ReleaseRegressionRegistry)
    )
    $testRoot = Join-Path ([IO.Path]::GetFullPath($ProjectRoot)) 'tests'
    if (-not (Test-Path -LiteralPath $testRoot -PathType Container)) {
        throw "Regression project directory is missing: $testRoot"
    }
    $registered = @{}
    $targets = @{}
    foreach ($entry in $Registry) {
        if ($entry.Project -notmatch '^[a-z0-9-]+\.pro$' -or $entry.Target -notmatch '^[A-Za-z][A-Za-z0-9_-]*$') {
            throw 'Invalid regression project or target name in release registry.'
        }
        if ($registered.ContainsKey($entry.Project)) { throw "Duplicate regression project: $($entry.Project)" }
        if ($targets.ContainsKey($entry.Target)) { throw "Duplicate regression target: $($entry.Target)" }
        if ($entry.Phase -notin @('Regression', 'Startup', 'Deployment')) { throw "Unknown regression phase: $($entry.Phase)" }
        if ($entry.Phase -ne 'Regression' -and [string]::IsNullOrWhiteSpace($entry.Reason)) {
            throw "Dedicated regression phase requires a reason: $($entry.Project)"
        }
        $excluded = @{}
        foreach ($function in $entry.ExcludedFunctions) {
            if ($function.Name -notmatch '^[A-Za-z_][A-Za-z0-9_]*$' -or [string]::IsNullOrWhiteSpace($function.Reason)) {
                throw "Excluded test function requires a valid name and reason: $($entry.Project)"
            }
            if ($excluded.ContainsKey($function.Name)) { throw "Duplicate excluded test function: $($function.Name)" }
            $excluded[$function.Name] = $true
        }
        $project = Join-Path $testRoot $entry.Project
        if (-not (Test-Path -LiteralPath $project -PathType Leaf)) { throw "Registered regression project is missing: $($entry.Project)" }
        $matches = [regex]::Matches([IO.File]::ReadAllText($project), '(?m)^\s*TARGET\s*=\s*"?([A-Za-z][A-Za-z0-9_-]*)"?\s*(?:#.*)?$')
        if ($matches.Count -ne 1 -or $matches[0].Groups[1].Value -cne $entry.Target) {
            throw "Regression target does not match its project: $($entry.Project) -> $($entry.Target)"
        }
        $registered[$entry.Project] = $true
        $targets[$entry.Target] = $true
    }
    $unregistered = @(Get-ChildItem -LiteralPath $testRoot -File -Filter '*.pro' |
        Where-Object { -not $registered.ContainsKey($_.Name) } | Sort-Object Name)
    if ($unregistered.Count) { throw "Unregistered regression projects: $($unregistered.Name -join ', '). Update scripts/release-regressions.ps1." }
    # The entry points build one startup check and one deployment probe per variant.
    foreach ($phase in @('Startup', 'Deployment')) {
        if (@($Registry | Where-Object Phase -eq $phase).Count -ne 1) {
            throw "Release registry requires exactly one $phase project."
        }
    }
}

function Get-ReleaseRegressionPlatform([string[]]$Arguments) {
    $index = [Array]::IndexOf($Arguments, '-platform')
    if ($index -lt 0) { return 'offscreen' }
    if ($index + 1 -ge $Arguments.Count -or [string]::IsNullOrWhiteSpace($Arguments[$index + 1]) -or $Arguments[$index + 1].StartsWith('-')) {
        throw 'Release regression -platform requires a platform name.'
    }
    return $Arguments[$index + 1]
}

function Get-ReleaseRegressionArguments {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Executable,
        [Parameter(Mandatory)][string]$Build,
        [Parameter(Mandatory)]$RegistryEntry
    )
    $arguments = @($RegistryEntry.Arguments)
    if (-not $RegistryEntry.ExcludedFunctions.Count) { return $arguments }
    # Enumerate the compiled test binary, then explicitly select every offline
    # function. Never turn on live access or weaken the runner's zero-skip gate.
    $listing = Join-Path $Build 'test-functions.txt'
    Invoke-ReleaseTool $Executable (@('-functions') + $arguments) $listing
    $available = @(Get-Content -LiteralPath $listing | ForEach-Object {
        if ($_ -match '^([A-Za-z_][A-Za-z0-9_]*)\(\)\s*$') { $Matches[1] }
    })
    if (-not $available.Count -or @($available | Select-Object -Unique).Count -ne $available.Count) {
        throw "Invalid Qt Test function inventory: $listing"
    }
    foreach ($function in $RegistryEntry.ExcludedFunctions) {
        if ($function.Name -cnotin $available) { throw "Excluded test function no longer exists: $($function.Name)" }
        Write-Host "Explicit release exclusion: $($RegistryEntry.Target)::$($function.Name) -- $($function.Reason)"
    }
    $selected = @($available | Where-Object { $_ -cnotin $RegistryEntry.ExcludedFunctions.Name })
    if (-not $selected.Count) { throw "Release test selection is empty: $($RegistryEntry.Target)" }
    @{ Target=$RegistryEntry.Target; Selected=$selected; Excluded=@($RegistryEntry.ExcludedFunctions) } |
        ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $Build 'test-selection.json') -Encoding utf8NoBOM
    return @($arguments + $selected)
}
