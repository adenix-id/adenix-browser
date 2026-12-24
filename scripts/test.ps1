param(
    [string]$Config = "Release",
    [string]$TestArgs = ""
)

$ErrorActionPreference = "Stop"
$projectDir = Resolve-Path "$PSScriptRoot\.."
$testExe = Join-Path $projectDir "build\bin\AdenixBrowserTests.exe"

if (-not (Test-Path $testExe)) {
    Write-Host "Test executable not found. Building first..." -ForegroundColor Yellow
    & "$PSScriptRoot\build.ps1" -Config $Config
}

Write-Host "Running Adenix Browser Test Suite..." -ForegroundColor Cyan
if ($TestArgs -ne "") {
    & "$testExe" $TestArgs.Split(" ")
} else {
    & "$testExe"
}

if ($LASTEXITCODE -ne 0) {
    Write-Error "Test suite failed with exit code $LASTEXITCODE"
} else {
    Write-Host "All tests passed successfully!" -ForegroundColor Green
}
