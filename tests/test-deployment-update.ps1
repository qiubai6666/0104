[CmdletBinding()]
param([Parameter(Mandatory)][string]$StageRoot,
      [ValidateSet('Suite','Interrupt','Concurrent')][string]$Operation = 'Suite')
. (Join-Path $PSScriptRoot '..\scripts\deploy-runtime.ps1')
$temp = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\TEMP')).TrimEnd('\') + '\'
$fixture = [IO.Path]::GetFullPath($StageRoot)
if (!$fixture.StartsWith($temp, [StringComparison]::OrdinalIgnoreCase)) { throw "Test fixture must be in project TEMP: $fixture" }
Assert-NoLinks $fixture
$candidate = Join-Path $fixture 'candidate'
$installed = Join-Path $fixture 'installed package'
$optional = 'old-plugin.dll'
$script:realWrite = ${function:Write-DeploymentFile}
if ($Operation -ne 'Suite' -and ![IO.File]::Exists((Join-Path $fixture 'fixture-marker'))) { throw 'Missing fixture marker' }
if ($Operation -eq 'Interrupt') {
    function Write-DeploymentFile($Source,$Target,$Before,$After,$Scratch) {
        & $script:realWrite $Source $Target $Before $After $Scratch
        [Environment]::Exit(86)
    }
    Sync-ReleaseDeployment $candidate $installed {} -Prune $optional
    throw 'Expected interruption'
}
if ($Operation -eq 'Concurrent') {
    try { Sync-ReleaseDeployment $candidate $installed {} }
    catch { if ($_.Exception.Message -like '*Another deployment*') { exit 87 }; throw }
    throw 'Expected busy deployment'
}
if (Test-Path -LiteralPath $fixture) { throw "Refusing existing deployment fixture: $fixture" }
[IO.Directory]::CreateDirectory($fixture) | Out-Null
[IO.File]::WriteAllText((Join-Path $fixture 'fixture-marker'), 'deployment test')
function Write-Fixture($Root,$Relative,$Value) {
    $path = Join-Path $Root $Relative
    [IO.Directory]::CreateDirectory((Split-Path -Parent $path)) | Out-Null
    [IO.File]::WriteAllText($path,$Value)
}
function Require-Failure([scriptblock]$Action, [string]$Pattern) {
    try { & $Action } catch {
        if ($_.Exception.Message -like $Pattern) { return }
        throw
    }
    throw "Missing expected failure: $Pattern"
}
function Invoke-FixtureChild($Mode,$Expected) {
    & (Join-Path $PSHOME 'pwsh.exe') -NoProfile -File $PSCommandPath -StageRoot $fixture -Operation $Mode
    if ($LASTEXITCODE -ne $Expected) { throw "Unexpected $Mode child exit: $LASTEXITCODE" }
}
Write-Fixture $candidate 'app.exe' 'new version'
Write-Fixture $candidate 'core.dll' 'new core'
Write-Fixture $candidate 'qt.conf' 'portable'
Write-Fixture $candidate 'new\image.dll' 'new plugin'
Write-Fixture $installed 'app.exe' 'old version'
Write-Fixture $installed 'core.dll' 'old core'
Write-Fixture $installed 'qt.conf' 'portable'
Write-Fixture $installed $optional 'old plugin'
Write-Fixture $installed 'user\settings.ini' 'my preferences'
$baseline = @(Get-ReleaseManifest $installed)

# Fail immediately after a real atomic replacement, both early and midway.
foreach ($threshold in @(1,2)) {
    $script:written = 0
    function Write-DeploymentFile($Source,$Target,$Before,$After,$Scratch) {
        & $script:realWrite $Source $Target $Before $After $Scratch
        if (++$script:written -eq $threshold) { throw 'injected write failure' }
    }
    Require-Failure { Sync-ReleaseDeployment $candidate $installed {} -Prune $optional } '*injected write failure*'
    Assert-ReleaseManifest $baseline $installed
}
Set-Item Function:Write-DeploymentFile $script:realWrite
Require-Failure { Sync-ReleaseDeployment $candidate $installed { throw 'injected smoke failure' } -Prune $optional } '*injected smoke failure*'
Assert-ReleaseManifest $baseline $installed
$fresh = Join-Path $fixture 'first install\nested\app'
Require-Failure { Sync-ReleaseDeployment $candidate $fresh { throw 'first smoke failure' } } '*first smoke failure*'
if (Test-Path -LiteralPath (Join-Path $fixture 'first install')) { throw 'First-install rollback left files or directories' }

foreach ($locked in 'core.dll','qt.conf') {
    $handle = [IO.File]::Open((Join-Path $installed $locked), 'Open', 'Read', 'Read')
    try { Require-Failure { Sync-ReleaseDeployment $candidate $installed {} } "*$locked*" }
    finally { $handle.Dispose() }
}
Assert-ReleaseManifest $baseline $installed
$link = Join-Path $installed 'linked'
New-Item -ItemType Junction -Path $link -Target $candidate -ErrorAction Stop | Out-Null
try { Require-Failure { Sync-ReleaseDeployment $candidate $installed {} } '*linked*' }
finally { [IO.Directory]::Delete($link) }

Invoke-FixtureChild 'Interrupt' 86
if ([IO.File]::ReadAllText((Join-Path $installed 'app.exe')) -ne 'new version') { throw 'Missing interrupted write' }
Write-Fixture $installed 'app.exe' 'external content'
Require-Failure { Sync-ReleaseDeployment $candidate $installed {} } '*External change*app.exe*'
if ([IO.File]::ReadAllText((Join-Path $installed 'app.exe')) -ne 'external content') { throw 'External edit lost' }
Write-Fixture $installed 'app.exe' 'new version'
Require-Failure { Sync-ReleaseDeployment $candidate $installed { throw 'recovery probe' } -Prune $optional } '*recovery probe*'
Assert-ReleaseManifest $baseline $installed

Sync-ReleaseDeployment $candidate $installed { Invoke-FixtureChild 'Concurrent' 87 }
if (!(Test-Path -LiteralPath (Join-Path $installed $optional))) { throw 'Non-pruning update removed an existing member' }
Sync-ReleaseDeployment $candidate $installed {} -Prune $optional
if (Test-Path -LiteralPath (Join-Path $installed $optional)) { throw 'Explicit optional member was not pruned' }
function Write-DeploymentFile { throw 'Unchanged deployment rewrote a member' }
Sync-ReleaseDeployment $candidate $installed {}
if ([IO.File]::ReadAllText((Join-Path $installed 'user\settings.ini')) -ne 'my preferences') { throw 'User settings changed' }
Write-Host 'Deployment update, rollback, lock, link, process interruption and conflict recovery checks passed.'
