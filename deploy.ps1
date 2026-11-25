[CmdletBinding()]
param(
    [string]$ExecutablePath = (Join-Path $PSScriptRoot 'build\release-check\release\Orange Tools.exe'),
    [string]$QtBinPath,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot 'OrangeToolsApp'),
    [switch]$IncludeSoftwareOpenGL,
    [switch]$IncludeOptionalDependencies,
    [switch]$PreserveExistingFiles,
    [switch]$UseUpx = $true,
    [string]$UpxPath,
    # Folder with libbz2-1.dll from the MinGW kit that linked the executable
    # (mingw64\opt\bin). Defaults to the g++ found on PATH.
    [string]$CodecBinPath,
    [string]$ProtectionManifestPath,
    # Reuse a matching Release probe, or build it with this Qt kit in project TEMP.
    [string]$SmokeExecutable
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'scripts\Protection.Common.ps1')
. (Join-Path $PSScriptRoot 'scripts\deploy-runtime.ps1')

Sync-ReleaseDeployment -Destination $OutputDirectory -RepairOnly
if ($UseUpx -and $ProtectionManifestPath) {
    throw 'Protected deployment must preserve its manifest hash. Pass -UseUpx:$false.'
}
if (-not (Test-Path -LiteralPath $ExecutablePath -PathType Leaf)) {
    throw "Release executable not found: $ExecutablePath. Build first or pass -ExecutablePath."
}
$executable = (Resolve-Path -LiteralPath $ExecutablePath).Path
if ($ProtectionManifestPath) { Assert-ProtectionManifest $executable $ProtectionManifestPath }
$buildMakefile = Join-Path (Split-Path -Parent (Split-Path -Parent $executable)) 'Makefile.Release'
if ((Test-Path -LiteralPath $buildMakefile) -and
    [IO.File]::ReadAllText($buildMakefile).Contains('ORANGE_PROTECTED_RELEASE') -and -not $ProtectionManifestPath) {
    throw 'Protected Release requires the manifest from Finalize-ProtectedExecutable before deployment.'
}
# The statically linked Zstandard decoder's BSD notice must accompany binaries.
$zstdLicense = Join-Path $PSScriptRoot 'third_party\zstd\LICENSE'
if (-not (Test-Path -LiteralPath $zstdLicense -PathType Leaf)) {
    throw "Zstandard license is missing: $zstdLicense"
}

# Prefer the Qt kit recorded by the executable's own qmake build.
if ([string]::IsNullOrWhiteSpace($QtBinPath)) {
    $exeDirectory = Split-Path -Parent $executable
    $makefiles = @(
        (Join-Path $exeDirectory 'Makefile'),
        (Join-Path (Split-Path -Parent $exeDirectory) 'Makefile')
    )
    foreach ($makefile in $makefiles) {
        if (Test-Path -LiteralPath $makefile -PathType Leaf) {
            $match = [regex]::Match([IO.File]::ReadAllText($makefile), '(?m)^QMAKE\s*=\s*(.+?)\r?$')
            if ($match.Success) {
                $qmake = $match.Groups[1].Value.Trim().Trim('"')
                if (Test-Path -LiteralPath $qmake -PathType Leaf) {
                    $QtBinPath = Split-Path -Parent $qmake
                    break
                }
            }
        }
    }
    if ([string]::IsNullOrWhiteSpace($QtBinPath)) {
        $command = Get-Command windeployqt.exe -ErrorAction SilentlyContinue
        if ($command) { $QtBinPath = Split-Path -Parent $command.Source }
    }
}
if ([string]::IsNullOrWhiteSpace($QtBinPath)) {
    throw 'Qt kit not found. Pass -QtBinPath pointing to the bin directory of the Qt kit used to build this executable.'
}
$deployTool = Join-Path $QtBinPath 'windeployqt.exe'
if (-not (Test-Path -LiteralPath $deployTool -PathType Leaf)) {
    throw "Deployment tool not found: $deployTool"
}
$QtBinPath = (Resolve-Path -LiteralPath $QtBinPath).Path

if ($UseUpx) {
    if ([string]::IsNullOrWhiteSpace($UpxPath)) {
        $upxCommand = Get-Command upx.exe -ErrorAction SilentlyContinue
        if (-not $upxCommand) { throw 'UPX is enabled by default. Pass -UpxPath or use -UseUpx:$false for an unpacked deployment.' }
        $UpxPath = $upxCommand.Source
    }
    $UpxPath = (Resolve-Path -LiteralPath $UpxPath).Path
}

# In-process Payload extraction links bzip2 dynamically; windeployqt does not copy it.
if ([string]::IsNullOrWhiteSpace($CodecBinPath)) {
    $compiler = Get-Command g++.exe -ErrorAction SilentlyContinue
    if ($compiler) { $CodecBinPath = Join-Path (Split-Path -Parent (Split-Path -Parent $compiler.Source)) 'opt\bin' }
}
$codec = if ([string]::IsNullOrWhiteSpace($CodecBinPath)) { $null } else { Join-Path $CodecBinPath 'libbz2-1.dll' }
if (-not $codec -or -not (Test-Path -LiteralPath $codec -PathType Leaf)) {
    throw 'libbz2-1.dll not found. Pass -CodecBinPath pointing to the MinGW kit opt\bin used for the build.'
}
$output = [IO.Path]::GetFullPath($OutputDirectory)
if ($UseUpx -and [string]::Equals($executable, (Join-Path $output ([IO.Path]::GetFileName($executable))), [StringComparison]::OrdinalIgnoreCase)) {
    throw 'UPX requires a separate output directory so the original Release executable stays intact.'
}
$tempRoot = Join-Path $PSScriptRoot 'TEMP'
$workParent = $tempRoot
if ($env:TEMP -and [IO.Path]::GetFullPath($env:TEMP).StartsWith($tempRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
    $workParent = $env:TEMP
}
$workspace = Join-Path $workParent ('deploy-candidate-' + [guid]::NewGuid().ToString('N'))
Assert-NoLinks $workspace
if (Test-Path -LiteralPath $workspace) { throw "Deployment work directory already exists: $workspace" }
[IO.Directory]::CreateDirectory($workspace) | Out-Null
try {
    $candidate = Join-Path $workspace 'candidate'
    [IO.Directory]::CreateDirectory($candidate) | Out-Null
    $target = Join-Path $candidate ([IO.Path]::GetFileName($executable))
    Copy-Item -LiteralPath $executable -Destination $target
    # Plain Widgets currently does not use OpenGL; keep its optional software renderer opt-in.
    $deployArguments = @('--release', '--force', '--compiler-runtime', '--concurrent', '--no-translations',
                         '--qtpaths', (Join-Path $QtBinPath 'qtpaths.exe'), '--dir', $candidate)
    if (-not $IncludeSoftwareOpenGL) {
        $deployArguments += '--no-opengl-sw'
    }
    if (-not $IncludeOptionalDependencies) {
        $deployArguments += @('--no-system-d3d-compiler',
                              '--skip-plugin-types', 'generic,iconengines',
                              '--exclude-plugins', 'qico,qjpeg,qsvg,qcertonlybackend')
    }
    # Inspect the build artifact, not the output beside potentially stale Qt DLLs.
    $deployArguments += $executable

    # Do not alter the user's PATH or copy DLLs into Windows system directories.
    $originalPath = $env:PATH
    try {
        $env:PATH = "$QtBinPath;$originalPath"
        & $deployTool @deployArguments
        if ($LASTEXITCODE -ne 0) {
            throw "windeployqt failed with exit code $LASTEXITCODE. Do not distribute the incomplete output."
        }
    } finally {
        $env:PATH = $originalPath
    }
    Copy-Item -LiteralPath $codec -Destination (Join-Path $candidate 'libbz2-1.dll') -Force
    $licenseDirectory = Join-Path $candidate 'licenses'
    [IO.Directory]::CreateDirectory($licenseDirectory) | Out-Null
    Copy-Item -LiteralPath $zstdLicense -Destination (Join-Path $licenseDirectory 'zstd-BSD.txt') -Force

    # Resolve plugins relative to the executable instead of the developer's Qt installation.
    [IO.File]::WriteAllText((Join-Path $candidate 'qt.conf'), "[Paths]`r`nPrefix = .`r`nPlugins = .`r`n", [Text.UTF8Encoding]::new($false))
    $required = @('Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll', 'Qt6Concurrent.dll', 'Qt6Svg.dll',
                  'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll', 'libbz2-1.dll',
                  'licenses\zstd-BSD.txt', 'platforms\qwindows.dll', 'imageformats\qgif.dll',
                  'styles\qmodernwindowsstyle.dll',
                  'networkinformation\qnetworklistmanager.dll', 'tls\qschannelbackend.dll')
    foreach ($file in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $candidate $file) -PathType Leaf)) {
            throw "Incomplete deployment: $file is missing."
        }
    }
    # windeployqt only copies files. Prune an explicit allowlist, never arbitrary DLLs.
    $optionalFiles = @()
    if (-not $IncludeSoftwareOpenGL) {
        $optionalFiles += 'opengl32sw.dll'
    }
    if (-not $IncludeOptionalDependencies) {
        $optionalFiles += @('D3Dcompiler_47.dll', 'generic\qtuiotouchplugin.dll',
                            'iconengines\qsvgicon.dll', 'imageformats\qico.dll',
                            'imageformats\qjpeg.dll', 'imageformats\qsvg.dll', 'tls\qcertonlybackend.dll')
    }
    # Safe in-place application updates must not prune any existing files.
    if ($PreserveExistingFiles) { $optionalFiles = @() }
    foreach ($relative in $optionalFiles) {
        $optional = Resolve-DeploymentMember $candidate $relative
        if (Test-Path -LiteralPath $optional -PathType Leaf) { Remove-Item -LiteralPath $optional -ErrorAction Stop }
    }
    if ($UseUpx) {
        & (Join-Path $PSScriptRoot 'compress-release.ps1') -OutputDirectory $candidate -UpxPath $UpxPath -ExecutableName ([IO.Path]::GetFileName($target)) -ScratchDirectory (Join-Path $workspace 'compression')
    } elseif ((Get-DeploymentHash $target) -ne (Get-DeploymentHash $executable)) {
        throw "Deployment copy differs from build: $target"
    }
    Assert-ReleasePayload $candidate
    if (!$SmokeExecutable) {
        $probeBuild = Join-Path $workspace 'probe'
        [IO.Directory]::CreateDirectory($probeBuild) | Out-Null
        $kitRoot = Split-Path -Parent (Split-Path -Parent $CodecBinPath)
        $make = Join-Path $kitRoot 'bin\mingw32-make.exe'
        if (!(Test-Path -LiteralPath $make -PathType Leaf)) { $make = (Get-Command mingw32-make.exe -ErrorAction Stop).Source }
        $compilerDirectory = Split-Path -Parent $make
        $qtArguments = @((Join-Path $PSScriptRoot 'tests\deploymentsmoke.pro'), 'CONFIG+=release', 'CONFIG-=debug')
        $qmakeFile = Join-Path (Split-Path -Parent $buildMakefile) 'Makefile'
        if ([IO.File]::Exists($qmakeFile) -and (Select-String -LiteralPath $qmakeFile -Pattern '^# Command:.*CONFIG\+=compressed_resources' -Quiet)) {
            $qtArguments += 'CONFIG+=compressed_resources'
        }
        if ($ProtectionManifestPath) { $qtArguments += 'CONFIG+=protected_release' }
        $savedPath = $env:PATH
        Push-Location -LiteralPath $probeBuild
        try {
            $env:PATH = "$compilerDirectory;$QtBinPath;$savedPath"
            Invoke-ReleaseTool (Join-Path $QtBinPath 'qmake.exe') $qtArguments (Join-Path $probeBuild 'qmake.log')
            Invoke-ReleaseTool $make @('-j2', '-f', 'Makefile.Release') (Join-Path $probeBuild 'make.log')
        } finally { $env:PATH = $savedPath; Pop-Location }
        $SmokeExecutable = Join-Path $probeBuild 'release\DeploymentSmoke.exe'
    }
    $probePath = (Resolve-Path -LiteralPath $SmokeExecutable).Path
    $checkScript = Join-Path $PSScriptRoot 'tests\check-deployment.ps1'
    $imagePath = Join-Path $PSScriptRoot 'qiubai\icon.png'
    $check = { param($replica) & $checkScript -OutputDirectory $replica -SmokeExecutable $probePath -ImagePath $imagePath }
    $firstCheck = Join-Path $workspace 'preflight'
    Copy-ReleaseTree $candidate $firstCheck
    & $check $firstCheck
    if (Test-Path -LiteralPath $output -PathType Container) {
        foreach ($relative in @(Get-ReleaseLeaks $output)) { Write-Warning "Existing source/debug/build residue retained: $relative" }
    }
    Sync-ReleaseDeployment -Source $candidate -Destination $output -Verify $check -Prune $optionalFiles
    Write-Host "Deployment complete: $(Join-Path $output ([IO.Path]::GetFileName($executable)))"
} finally {
    Remove-DeploymentWork $workspace
}
