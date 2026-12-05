<#
.SYNOPSIS
    Configures and builds the WebAssembly app into build/wasm.

.PARAMETER Toolchain
    Folder holding emsdk/, qt/<version>/ and venv/ (see README.md).
    Defaults to $env:WASM_TOOLCHAIN, then to a "toolchain" folder next to the repo.

.PARAMETER NoTestHooks
    Leave out the hooks the end-to-end tests use to read the app's state
    (globalThis.editorTest). Use this for a build that is going to be published.

.PARAMETER BuildDir
    Folder to build into, relative to the repo unless absolute. A build for
    publishing can have its own folder (build\publish), so the development build
    in build\wasm stays as it is.

.PARAMETER Serve
    After a successful build, serve the build folder on http://localhost:<Port>/editor.html.
#>
param(
    [string]$Toolchain = $env:WASM_TOOLCHAIN,
    [string]$QtVersion = "6.12.1",
    [string]$BuildType = "Release",
    [string]$BuildDir = "build\wasm",
    [switch]$NoTestHooks,
    [switch]$Serve,
    [int]$Port = 8080
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot

if (-not $Toolchain) { $Toolchain = Join-Path (Split-Path -Parent $repo) "toolchain" }
if (-not (Test-Path (Join-Path $Toolchain "emsdk"))) {
    throw "Toolchain folder not found at '$Toolchain'. Pass -Toolchain or set WASM_TOOLCHAIN."
}

$qtWasm = Join-Path $Toolchain "qt\$QtVersion\wasm_singlethread"
$qtHost = Join-Path $Toolchain "qt\$QtVersion\msvc2022_64"
$venvScripts = Join-Path $Toolchain "venv\Scripts"
$buildDir = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $repo $BuildDir }

# Qt's toolchain file locates Emscripten through EMSDK. The variables are set
# here instead of through emsdk_env.ps1, which writes a POSIX-style PATH (and so
# breaks the session) when PowerShell was started from Git Bash.
$emsdk = Join-Path $Toolchain "emsdk"
$env:EMSDK = $emsdk -replace '\\', '/'
$node = Get-ChildItem (Join-Path $emsdk "node\*\bin\node.exe") | Select-Object -First 1
$python = Get-ChildItem (Join-Path $emsdk "python\*\python.exe") | Select-Object -First 1
if ($node) { $env:EMSDK_NODE = $node.FullName }
if ($python) { $env:EMSDK_PYTHON = $python.FullName }
$env:PATH = "$emsdk\upstream\emscripten;$venvScripts;$env:PATH"

$testHooks = if ($NoTestHooks) { "OFF" } else { "ON" }
cmake -S $repo -B $buildDir -G Ninja `
    "-DCMAKE_BUILD_TYPE=$BuildType" `
    "-DEDITOR_TEST_HOOKS=$testHooks" `
    "-DCMAKE_TOOLCHAIN_FILE=$qtWasm\lib\cmake\Qt6\qt.toolchain.cmake" `
    "-DQT_HOST_PATH=$qtHost"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

cmake --build $buildDir
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

Write-Host "Built: $buildDir\editor.html"

if ($Serve) {
    Write-Host "Serving on http://localhost:$Port/editor.html (Ctrl+C to stop)"
    & (Join-Path $venvScripts "python.exe") -m http.server $Port --directory $buildDir
}
