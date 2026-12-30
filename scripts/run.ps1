param(
    [string]$Config = "Release",
    [string]$Url = ""
)

$ErrorActionPreference = "Stop"
$projectDir = Resolve-Path "$PSScriptRoot\.."
$browserExe = Join-Path $projectDir "build\bin\AdenixBrowser.exe"

if (-not (Test-Path $browserExe)) {
    Write-Host "Browser executable not found. Building first..." -ForegroundColor Yellow
    & "$PSScriptRoot\build.ps1" -Config $Config
}

Write-Host "Launching Adenix Browser..." -ForegroundColor Cyan
if ($Url -ne "") {
    Start-Process -FilePath "$browserExe" -ArgumentList "`"$Url`""
} else {
    Start-Process -FilePath "$browserExe"
}
