param(
    [string]$Config = "Release",
    [switch]$Clean = $false
)

$ErrorActionPreference = "Stop"

$vsPath = "E:\Program Files\Microsoft Visual Studio\18\Community"
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
$cmake = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

if (-not (Test-Path $vcvars)) {
    Write-Error "vcvars64.bat not found at $vcvars"
}

$projectDir = Resolve-Path "$PSScriptRoot\.."
$buildDir = Join-Path $projectDir "build"

if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "Cleaning build directory..." -ForegroundColor Yellow
    Remove-Item $buildDir -Recurse -Force
}

# Ensure no locked files from previous running instances
Get-Process AdenixBrowser, AdenixBrowserTests, msedgewebview2 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

Write-Host "Configuring Adenix Browser ($Config)..." -ForegroundColor Cyan
$cmdConfig = "`"$vcvars`" && `"$cmake`" -B `"$buildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$Config -DCMAKE_MAKE_PROGRAM=`"$ninja`""
cmd.exe /c $cmdConfig
if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed with code $LASTEXITCODE"
}

Write-Host "Building Adenix Browser..." -ForegroundColor Cyan
$cmdBuild = "`"$vcvars`" && `"$cmake`" --build `"$buildDir`" --config $Config"
cmd.exe /c $cmdBuild
if ($LASTEXITCODE -ne 0) {
    Write-Error "Build failed with code $LASTEXITCODE"
}

Write-Host "Build completed successfully!" -ForegroundColor Green
