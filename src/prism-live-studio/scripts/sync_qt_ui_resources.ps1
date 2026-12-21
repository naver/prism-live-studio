<#
.SYNOPSIS
    Synchronize PRISM module data and Qt UI resources to an OBS runtime directory.

.DESCRIPTION
    CMake resource targets may not be rebuilt when only CSS or image files
    change. This script copies each module's complete data directory into the
    same runtime layout as the Windows build output. It never deletes files
    from the runtime directory.

#>

[CmdletBinding(SupportsShouldProcess)]
param(
    [string]$RuntimeDir,
    [ValidateSet("x64", "arm64")]
    [string]$Architecture = "x64",
    [ValidateSet("Debug", "RelWithDebInfo", "Release")]
    [string]$Configuration = "RelWithDebInfo"
)

$ErrorActionPreference = "Stop"

$scriptRoot = [IO.Path]::GetFullPath($PSScriptRoot)
$repoRoot = [IO.Path]::GetFullPath((Join-Path $scriptRoot "..\..\.."))

if ([string]::IsNullOrWhiteSpace($RuntimeDir)) {
    $RuntimeDir = Join-Path $repoRoot "src\obs-studio\build_$Architecture\rundir\$Configuration"
}
$RuntimeDir = [IO.Path]::GetFullPath($RuntimeDir)

if (-not (Test-Path -LiteralPath $RuntimeDir -PathType Container)) {
    throw "Runtime directory does not exist: $RuntimeDir"
}

$runtimeData = Join-Path $RuntimeDir "data"
$pluginRuntimeRoot = Join-Path $runtimeData "obs-plugins"
$libraryRuntimeRoot = Join-Path $runtimeData "prism-studio"

# Some packaged builds use the shortened historical directory name. Prefer
# the current source module name when that directory exists, otherwise reuse
# the known package alias.
$runtimeNameAliases = @{
    "prism-facebook-platform" = "prism-facebook"
}

$copiedFiles = 0
$copiedBytes = 0L
$plannedFiles = 0
$plannedBytes = 0L
$sourceRoots = 0

function Sync-ResourceDirectory {
    param(
        [Parameter(Mandatory)] [string]$Source,
        [Parameter(Mandatory)] [string]$Destination,
        [string[]]$SkipRelativePaths = @()
    )

    if (-not (Test-Path -LiteralPath $Source -PathType Container)) {
        return
    }

    $script:sourceRoots++
    $files = @(Get-ChildItem -LiteralPath $Source -Recurse -File)
    foreach ($file in $files) {
        $relativePath = $file.FullName.Substring($Source.Length).TrimStart('\', '/')
        if ($SkipRelativePaths -contains $relativePath) {
            continue
        }

        Sync-ResourceFile -SourceFile $file -Target (Join-Path $Destination $relativePath)
    }
}

function Sync-ResourceFile {
    param(
        [Parameter(Mandatory)] [System.IO.FileInfo]$SourceFile,
        [Parameter(Mandatory)] [string]$Target
    )

    $targetParent = Split-Path -Parent $Target
    $script:plannedFiles++
    $script:plannedBytes += $SourceFile.Length

    if ($PSCmdlet.ShouldProcess($Target, "Copy resource")) {
        if (-not (Test-Path -LiteralPath $targetParent -PathType Container)) {
            New-Item -ItemType Directory -Path $targetParent -Force | Out-Null
        }

        Copy-Item -LiteralPath $SourceFile.FullName -Destination $Target -Force
        $script:copiedFiles++
        $script:copiedBytes += $SourceFile.Length
    }
}

function Get-RuntimeModuleName {
    param(
        [Parameter(Mandatory)] [string]$SourceName,
        [Parameter(Mandatory)] [string]$RuntimeRoot
    )

    $currentNamePath = Join-Path $RuntimeRoot $SourceName
    if (Test-Path -LiteralPath $currentNamePath -PathType Container) {
        return $SourceName
    }

    if ($runtimeNameAliases.ContainsKey($SourceName)) {
        $alias = $runtimeNameAliases[$SourceName]
        if (Test-Path -LiteralPath (Join-Path $RuntimeRoot $alias) -PathType Container) {
            return $alias
        }
    }

    return $SourceName
}

function Sync-ModuleResources {
    param(
        [Parameter(Mandatory)] [string]$ModuleRoot,
        [Parameter(Mandatory)] [string]$RuntimeRoot
    )

    $moduleName = Split-Path -Leaf $ModuleRoot
    $runtimeModuleName = Get-RuntimeModuleName -SourceName $moduleName -RuntimeRoot $RuntimeRoot
    $sourceData = Join-Path $ModuleRoot "data"
    $runtimeModuleRoot = Join-Path $RuntimeRoot $runtimeModuleName

    Sync-ResourceDirectory $sourceData $runtimeModuleRoot
}

$libraryRoot = Join-Path $repoRoot "src\prism-live-studio\libs"
foreach ($module in @(Get-ChildItem -LiteralPath $libraryRoot -Directory)) {
    Sync-ModuleResources -ModuleRoot $module.FullName -RuntimeRoot $libraryRuntimeRoot
}

$pluginRoot = Join-Path $repoRoot "src\prism-live-studio\plugins"
foreach ($category in @("features", "sources")) {
    $categoryRoot = Join-Path $pluginRoot $category
    foreach ($module in @(Get-ChildItem -LiteralPath $categoryRoot -Directory)) {
        Sync-ModuleResources -ModuleRoot $module.FullName -RuntimeRoot $pluginRuntimeRoot
    }
}

$reportedFiles = if ($WhatIfPreference) { $plannedFiles } else { $copiedFiles }
$reportedBytes = if ($WhatIfPreference) { $plannedBytes } else { $copiedBytes }
$operation = if ($WhatIfPreference) { "would be synchronized" } else { "synchronized" }
Write-Host ("Qt UI resources {0}: {1} files, {2:N0} bytes, {3} source roots" -f $operation, $reportedFiles, $reportedBytes, $sourceRoots)
Write-Host "Runtime directory: $RuntimeDir"
