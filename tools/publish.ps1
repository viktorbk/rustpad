<#
.SYNOPSIS
    Publishes the app: gives it the next version number, builds it without the
    test hooks into build\publish and uploads it with deploy\deploy.sh.

.DESCRIPTION
    Every published build has its own version number, which the ? menu shows.
    It is the version of the Rust core (rust\editor_core\Cargo.toml). This
    script raises its last number by one, and commits that as "Version x.y.z"
    once the build is online. When the build or the upload fails, the number
    is put back.

    Only committed work is published: the script stops when tracked files have
    uncommitted changes.

.PARAMETER Toolchain
    Folder holding emsdk/, qt/<version>/ and venv/, as for build-wasm.ps1.

.PARAMETER KeepVersion
    Publish under the version number the source has now, for a number that was
    set by hand and has not been published yet.
#>
param(
    [string]$Toolchain = $env:WASM_TOOLCHAIN,
    [switch]$KeepVersion
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$manifest = Join-Path $repo "rust\editor_core\Cargo.toml"
$lockFile = Join-Path $repo "rust\editor_core\Cargo.lock"

# Replaces the one place in a file that the pattern matches.
function Set-VersionIn([string]$Path, [string]$Pattern, [string]$Replacement) {
    $text = [System.IO.File]::ReadAllText($Path)
    $regex = [regex]$Pattern
    if ($regex.Matches($text).Count -ne 1) { throw "Expected one version entry in $Path" }
    [System.IO.File]::WriteAllText($Path, $regex.Replace($text, $Replacement))
}

$changes = git -C $repo status --porcelain --untracked-files=no
if ($LASTEXITCODE -ne 0) { throw "git status failed" }
if ($changes) {
    throw "Tracked files have uncommitted changes. Commit them first: only committed work is published.`n$($changes -join "`n")"
}

$current = [regex]::Match([System.IO.File]::ReadAllText($manifest), '(?m)^version = "(\d+)\.(\d+)\.(\d+)"')
if (-not $current.Success) { throw "No version of the form x.y.z in $manifest" }
$major, $minor, $patch = $current.Groups[1..3].Value
$version = "$major.$minor.$patch"

if (-not $KeepVersion) {
    $previous = $version
    $version = "$major.$minor.$([int]$patch + 1)"
    $escaped = [regex]::Escape($previous)
    Set-VersionIn $manifest "(?m)^version = `"$escaped`"" "version = `"$version`""
    # Cargo would bring its lock file up to date during the build; doing it
    # here keeps the two files in step even when the build fails early.
    Set-VersionIn $lockFile "(?m)^(name = `"editor_core`"\r?\n)version = `"$escaped`"" "`${1}version = `"$version`""
}

Write-Host "==> publish version $version"
try {
    & (Join-Path $PSScriptRoot "build-wasm.ps1") -Toolchain $Toolchain -NoTestHooks -BuildDir build\publish

    # deploy.sh needs the bash that comes with Git; a plain "bash" can be the
    # one of the Windows Subsystem for Linux.
    $gitBash = Join-Path (git --exec-path | Split-Path | Split-Path | Split-Path) "bin\bash.exe"
    if (-not (Test-Path $gitBash)) { throw "Git's bash not found at $gitBash" }
    & $gitBash (($repo -replace '\\', '/') + "/deploy/deploy.sh")
    if ($LASTEXITCODE -ne 0) { throw "Upload failed" }
} catch {
    if (-not $KeepVersion) {
        git -C $repo checkout --quiet -- $manifest $lockFile
        Write-Host "Not published; the version is $previous again."
    }
    throw
}

if (-not $KeepVersion) {
    git -C $repo commit --quiet -m "Version $version" -- $manifest $lockFile
    if ($LASTEXITCODE -ne 0) { throw "Version $version is online, but committing the new number failed" }
    Write-Host "Committed as `"Version $version`"; push it with: git push origin wasm; git push-github wasm"
}
Write-Host "Published version $version"
