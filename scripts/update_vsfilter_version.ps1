param(
    [string]$VersionHeader,
    [string]$SolutionDir,
    [string]$Platform,
    [Parameter(Mandatory)]
    [string]$LibassHeader
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ($SolutionDir) {
    $RepoRoot = (Resolve-Path $SolutionDir).Path
}

if (-not $VersionHeader) {
    $VersionHeader = Join-Path $RepoRoot "src\filters\transform\vsfilter\version_in.h"
}

if (-not [System.IO.Path]::IsPathRooted($VersionHeader)) {
    $VersionHeader = Join-Path (Get-Location) $VersionHeader
}

function Invoke-Git([string[]]$arguments) {
    $previousErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & git -C $RepoRoot @arguments 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw "Git $arguments in $RepoRoot failed ($LASTEXITCODE): $output"
        }
        return (($output | Out-String).Trim())
    }
    finally {
        $ErrorActionPreference = $previousErrorActionPreference
    }
}

function Convert-LibassVersionMacro([string]$value) {
    $hex = $value.Trim()
    if ($hex.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
        $hex = $hex.Substring(2)
    }
    $hex = $hex.PadLeft(8, "0")

    if ($hex -match '^(\d)(\d{2})(\d{2})\d{3}$') {
        return "$([int]$Matches[1]).$([int]$Matches[2]).$([int]$Matches[3])"
    }

    return $null
}

function Get-LibassVersionFromHeader([string]$path) {
    if ([string]::IsNullOrWhiteSpace($path) -or -not (Test-Path $path)) {
        return $null
    }

    $assHeaderText = Get-Content $path -Raw
    if ($assHeaderText -match '#define\s+LIBASS_VERSION_STRING\s+"([^"]+)"') {
        return $Matches[1]
    }

    if ($assHeaderText -match '#define\s+LIBASS_VERSION\s+(0x[0-9A-Fa-f]{8,})') {
        return Convert-LibassVersionMacro $Matches[1]
    }

    return $null
}

# Date-based tags keep the established 3.0.0 file-version prefix.
$major = 3
$minor = 0
$patch = 0
$sha1 = Invoke-Git @("rev-parse", "HEAD")

$tag = Invoke-Git @("describe", "--tag", "--abbrev=0")
if ($tag -and $tag -match '^(\d+)\.(\d+)\.(\d+)') {
    $major = [int]$Matches[1]
    $minor = [int]$Matches[2]
    $patch = [int]$Matches[3]
}

$currentRevCount = Invoke-Git @("rev-list", "HEAD", "--count")
$baseRevCount = Invoke-Git @("rev-list", "3.0.0.4", "--count")
$commit = [int]$currentRevCount - [int]$baseRevCount + 4

$libassVersion = Get-LibassVersionFromHeader $LibassHeader
if (-not $libassVersion) {
    throw "Cannot read the libass version from '$LibassHeader'."
}

$buildDate = Get-Date -Format "yyyy/MM/dd"
$content = @"
#define XY_VSFILTER_VERSION_MAJOR $major
#define XY_VSFILTER_VERSION_MINOR  $minor
#define XY_VSFILTER_VERSION_PATCH  $patch
#define XY_VSFILTER_VERSION_COMMIT $commit
#define XY_VSFILTER_VERSION_COMMIT_SHA1 "$sha1"

#define LIBASS_VERSION_STRING "$libassVersion"
#define BUILD_DATE_STRING "$buildDate"
"@

# MSBuild gives each project, configuration and platform its own output path.
$versionHeaderExists = [IO.File]::Exists($VersionHeader)
if ($versionHeaderExists -and
    [IO.File]::ReadAllText($VersionHeader).TrimEnd() -ceq $content.TrimEnd()) {
    return
}

$versionHeaderDir = Split-Path $VersionHeader -Parent
$versionHeaderName = Split-Path $VersionHeader -Leaf
$tempVersionHeader = Join-Path $versionHeaderDir "$versionHeaderName.tmp.$PID"
try {
    Set-Content -LiteralPath $tempVersionHeader -Value $content -Encoding ASCII
    if ($versionHeaderExists) {
        [IO.File]::Replace($tempVersionHeader, $VersionHeader, [NullString]::Value)
    } else {
        [IO.File]::Move($tempVersionHeader, $VersionHeader)
    }
} finally {
    [IO.File]::Delete($tempVersionHeader)
}
