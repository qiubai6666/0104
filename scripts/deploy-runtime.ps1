# Both release entry points publish only the members of a verified candidate.
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'SingleExe.Common.ps1')

function Resolve-DeploymentMember([string]$Root, [string]$Relative) {
    if (!$Relative -or [IO.Path]::IsPathRooted($Relative) -or $Relative.Contains(':') -or
        @($Relative -split '[\\/]' | Where-Object { $_ -in @('', '.', '..') }).Count) {
        throw "Invalid deployment member: $Relative"
    }
    $full = [IO.Path]::GetFullPath((Join-Path $Root $Relative))
    if (!$full.StartsWith($Root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "Path outside deployment: $full" }
    return $full
}

function Get-DeploymentHash([string]$Path) {
    if ([IO.Directory]::Exists($Path)) { throw "Expected a regular deployment file: $Path" }
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return '' }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash
}

function Assert-DeploymentWritable([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return }
    try { [IO.File]::Open($Path, 'Open', 'ReadWrite', 'None').Dispose() }
    catch { throw "Deployment file is locked or not writable: $Path. $($_.Exception.Message)" }
}

function Flush-DeploymentBackup([string]$Path) {
    $stream = [IO.File]::Open($Path, 'Open', 'Write', 'Read')
    try { $stream.Flush($true) } finally { $stream.Dispose() }
}

function Remove-DeploymentWork([string]$Directory) {
    $root = [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $PSScriptRoot) 'TEMP')).TrimEnd('\') + '\'
    $full = [IO.Path]::GetFullPath($Directory)
    if (!$full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { throw "Unexpected deployment work directory: $full" }
    Assert-NoLinks $full
    if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Recurse -Force -ErrorAction Stop }
}

function Write-DeploymentFile([string]$Source, [string]$Target, [string]$Before, [string]$After, [string]$Scratch) {
    Assert-NoLinks $Target
    if ($After) {
        [IO.Directory]::CreateDirectory((Split-Path -Parent $Target)) | Out-Null
        [IO.File]::Copy($Source, $Scratch, $false)
        if ((Get-DeploymentHash $Scratch) -ne $After) { throw "Copy verification failed: $Scratch" }
    }
    if ((Get-DeploymentHash $Target) -ne $Before) { throw "Deployment member changed externally: $Target" }
    if ($After) { [IO.File]::Move($Scratch, $Target, [bool]$Before) }
    else { [IO.File]::Delete($Target) }
    if ((Get-DeploymentHash $Target) -ne $After) { throw "Deployment verification failed: $Target" }
}

function Undo-DeploymentUpdate([string]$Root, [string]$Recovery) {
    Assert-NoLinks $Recovery
    Assert-NoLinks $Root
    $journal = Get-Content -LiteralPath (Join-Path $Recovery 'intent.json') -Raw | ConvertFrom-Json
    if ($journal.Target -ne $Root -or $journal.Id -notmatch '^[a-f0-9]{32}$' -or $journal.Version -ne 1) {
        throw "Unrecognized deployment journal: $Recovery"
    }
    $errorsFound = [Collections.Generic.List[string]]::new()
    $changes = @($journal.Changes)
    [array]::Reverse($changes)
    foreach ($change in $changes) {
        try {
            $path = Resolve-DeploymentMember $Root $change.Path
            $scratch = Join-Path (Split-Path -Parent $path) ('.deploy-' + $journal.Id + '.tmp')
            # The journal reserves this previously absent, transaction-specific filename.
            Assert-NoLinks $scratch
            if ([IO.File]::Exists($scratch)) { [IO.File]::Delete($scratch) }
            $current = Get-DeploymentHash $path
            if ($current -eq $change.Before) { continue }
            if ($current -ne $change.After) { throw "External change at $path" }
            Assert-DeploymentWritable $path
            $backup = Resolve-DeploymentMember (Join-Path $Recovery 'old') $change.Path
            Write-DeploymentFile $backup $path $change.After $change.Before $scratch
        } catch { $errorsFound.Add($_.Exception.Message) }
    }
    if ($errorsFound.Count) { throw "Deployment recovery incomplete. Backup: $Recovery. $($errorsFound -join ' | ')" }
    foreach ($relative in $journal.Directories) {
        $path = if ($relative -eq '.') { $Root } else { Resolve-DeploymentMember $Root $relative }
        if ([IO.Directory]::Exists($path) -and !([IO.Directory]::EnumerateFileSystemEntries($path) | Select-Object -First 1)) {
            [IO.Directory]::Delete($path)
        }
    }
    # CreateDirectory also creates any missing parents of a custom first-install path.
    $parent = $Root
    for ($index = 0; $index -lt $journal.MissingParents; ++$index) {
        $parent = Split-Path -Parent $parent
        if (!$parent -or $parent -eq [IO.Path]::GetPathRoot($parent)) { break }
        if ([IO.Directory]::Exists($parent) -and !([IO.Directory]::EnumerateFileSystemEntries($parent) | Select-Object -First 1)) {
            [IO.Directory]::Delete($parent)
        }
    }
}

function Sync-ReleaseDeployment {
    [CmdletBinding(DefaultParameterSetName='Update')]
    param([Parameter(Mandatory,ParameterSetName='Update',Position=0)][string]$Source,
          [Parameter(Mandatory,Position=1)][string]$Destination,
          [Parameter(Mandatory,ParameterSetName='Update',Position=2)][scriptblock]$Verify,
          [Parameter(ParameterSetName='Update')][string[]]$Prune = @(),
          [Parameter(Mandatory,ParameterSetName='Repair')][switch]$RepairOnly)
    $root = [IO.Path]::GetFullPath($Destination).TrimEnd('\')
    if ($root -eq [IO.Path]::GetPathRoot([IO.Path]::GetFullPath($Destination)).TrimEnd('\')) { throw "Invalid deployment root: $Destination" }
    if (!$RepairOnly) {
        $sourceRoot = (Resolve-Path -LiteralPath $Source).Path.TrimEnd('\')
        if ($root -eq $sourceRoot -or $sourceRoot.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -or
            $root.StartsWith($sourceRoot + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "Overlapping deployment roots: $Source / $Destination" }
    }
    $hasher = [Security.Cryptography.SHA256]::Create()
    try { $key = [BitConverter]::ToString($hasher.ComputeHash([Text.Encoding]::UTF8.GetBytes($root.ToUpperInvariant()))).Replace('-', '') }
    finally { $hasher.Dispose() }
    $temp = Join-Path (Split-Path -Parent $PSScriptRoot) 'TEMP'
    $recovery = Join-Path $temp ('deploy-recovery-' + $key.ToLowerInvariant())
    $id = [guid]::NewGuid().ToString('N')
    $work = Join-Path $temp ('deploy-update-' + $id)
    $mutex = [Threading.Mutex]::new($false, ('Global\OrangeTools-Deploy-' + $key))
    $held = $false
    $ownsWork = $false
    try {
        try { $held = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $held = $true }
        if (!$held) { throw "Another deployment is updating $root" }
        if (Test-Path -LiteralPath $recovery) {
            Undo-DeploymentUpdate $root $recovery
            [IO.Directory]::Move($recovery, $work)
            Remove-DeploymentWork $work
        }
        if ($RepairOnly) { return }
        Assert-NoLinks $root
        if ([IO.File]::Exists($root)) { throw "Deployment output is not a directory: $root" }
        # Check the ancestors of this new work directory without scanning unrelated TEMP jobs.
        Assert-NoLinks $work
        if (Test-Path -LiteralPath $work) { throw "Deployment work directory already exists: $work" }
        [IO.Directory]::CreateDirectory($work) | Out-Null
        $ownsWork = $true
        $manifest = @(Get-ReleaseManifest $sourceRoot)
        if (!$manifest.Count) { throw "Empty deployment candidate: $sourceRoot" }
        $desired = [ordered]@{}
        foreach ($item in $manifest) { $desired[$item.Path] = $item.Sha256 }
        foreach ($relative in $Prune) { if (!$desired.Contains($relative)) { $desired[$relative] = '' } }
        $changes = [Collections.Generic.List[object]]::new()
        $directories = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
        foreach ($relative in $desired.Keys) {
            $path = Resolve-DeploymentMember $root $relative
            $oldHash = Get-DeploymentHash $path
            $newHash = $desired[$relative]
            if ($oldHash -and ($path -match '\.(exe|dll)$' -or $relative -eq 'qt.conf' -or $oldHash -ne $newHash)) {
                Assert-DeploymentWritable $path
            }
            if ($oldHash -eq $newHash) { continue }
            $directory = Split-Path -Parent $path
            $scratch = Join-Path $directory ('.deploy-' + $id + '.tmp')
            if (Test-Path -LiteralPath $scratch) { throw "Deployment staging name exists: $scratch" }
            while (!$directories.Contains($directory) -and ![IO.Directory]::Exists($directory)) {
                [void]$directories.Add($directory)
                if ($directory -eq $root) { break }
                $directory = Split-Path -Parent $directory
            }
            if ($oldHash) {
                $backup = Resolve-DeploymentMember (Join-Path $work 'old') $relative
                [IO.Directory]::CreateDirectory((Split-Path -Parent $backup)) | Out-Null
                [IO.File]::Copy($path, $backup)
                Flush-DeploymentBackup $backup
                if ((Get-DeploymentHash $backup) -ne $oldHash) { throw "Backup verification failed: $path" }
            }
            $changes.Add([pscustomobject]@{ Path=$relative; Before=$oldHash; After=$newHash })
        }
        if ($changes.Count) {
            $directoryList = @($directories | Sort-Object Length -Descending | ForEach-Object { [IO.Path]::GetRelativePath($root, $_) })
            $missingParents = 0
            $parent = Split-Path -Parent $root
            while ($parent -and ![IO.Directory]::Exists($parent)) {
                $missingParents++
                $parent = Split-Path -Parent $parent
            }
            $journal = @{ Version=1; Id=$id; Target=$root; Changes=$changes; Directories=$directoryList; MissingParents=$missingParents }
            $intent = Join-Path $work 'intent.json'
            [IO.File]::WriteAllText($intent, ($journal | ConvertTo-Json -Depth 5))
            Flush-DeploymentBackup $intent
            # A visible recovery directory always has a complete intent and verified backups.
            [IO.Directory]::Move($work, $recovery)
            $ownsWork = $false
        }
        try {
            foreach ($change in $changes) {
                $path = Resolve-DeploymentMember $root $change.Path
                $scratch = Join-Path (Split-Path -Parent $path) ('.deploy-' + $id + '.tmp')
                Write-DeploymentFile (Join-Path $sourceRoot $change.Path) $path $change.Before $change.After $scratch
            }
            # Re-read formal members from the target; the verifier only sees this clean replica.
            $verifyRoot = Join-Path $(if ($changes.Count) { $recovery } else { $work }) 'verified'
            foreach ($item in $manifest) {
                $copy = Resolve-DeploymentMember $verifyRoot $item.Path
                [IO.Directory]::CreateDirectory((Split-Path -Parent $copy)) | Out-Null
                [IO.File]::Copy((Join-Path $root $item.Path), $copy)
            }
            Assert-ReleaseManifest $manifest $verifyRoot
            & $Verify $verifyRoot
        } catch {
            $failure = $_
            if ($changes.Count) {
                try { Undo-DeploymentUpdate $root $recovery }
                catch { throw "$($failure.Exception.Message) | $($_.Exception.Message) | Backup: $recovery" }
                [IO.Directory]::Move($recovery, $work)
                $ownsWork = $true
            }
            throw $failure
        }
        if ($changes.Count) {
            [IO.Directory]::Move($recovery, $work)
            $ownsWork = $true
        }
        Write-Host "Verified $($manifest.Count) deployment files; changed $($changes.Count) in $root."
    } finally {
        try { if ($ownsWork) { Remove-DeploymentWork $work } }
        finally { if ($held) { $mutex.ReleaseMutex() }; $mutex.Dispose() }
    }
}
