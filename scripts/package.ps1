param (
    [string]$Version = "1.3.55",
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
$RootDir   = Split-Path -Parent $ScriptDir
$DistDir   = Join-Path $RootDir "dist"
$BinDir    = Join-Path $RootDir "build\bin"

Write-Host "==========================================" -ForegroundColor Cyan
Write-Host " Packaging Adenix Browser v$Version ($Config)" -ForegroundColor Cyan
Write-Host " Inno Setup GUI Installer Builder"         -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor Cyan

# 1. Cari Inno Setup Compiler (ISCC.exe)
$iscc = @(
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
    "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $iscc) {
    $cmd = Get-Command "ISCC.exe" -ErrorAction SilentlyContinue
    if ($cmd) { $iscc = $cmd.Source }
}

if (-not $iscc) {
    Write-Error "Inno Setup Compiler (ISCC.exe) tidak ditemukan! Silakan install via: winget install JRSoftware.InnoSetup"
}

# 2. Pastikan build up-to-date
$ExePath = Join-Path $BinDir "AdenixBrowser.exe"
if (-not (Test-Path $ExePath)) {
    Write-Host "[*] Binary belum ada. Memulai build..." -ForegroundColor Yellow
    & "$ScriptDir\build.ps1" -Config $Config
}

# 3. Jalankan unit test
Write-Host "[*] Menjalankan automated test suite..." -ForegroundColor Yellow
& "$ScriptDir\test.ps1"
if ($LASTEXITCODE -ne 0) {
    Write-Error "[-] Test suite gagal. Packaging dibatalkan."
}

# 4. Siapkan output dir
if (-not (Test-Path $DistDir)) {
    New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
}

# 5. Compile Inno Setup Script
Write-Host "[*] Mengompilasi Installer GUI dengan Inno Setup..." -ForegroundColor Yellow
$issPath = Join-Path $ScriptDir "installer\AdenixBrowser.iss"
& $iscc "/DMyAppVersion=$Version" $issPath

if ($LASTEXITCODE -ne 0) {
    Write-Error "[-] Kompilasi installer gagal!"
}

$setupExe = Join-Path $DistDir "AdenixBrowser-Setup-v$Version.exe"
if (-not (Test-Path $setupExe)) {
    Write-Error "[-] File installer tidak ditemukan di $setupExe"
}

# 6. Generate Checksum
$hash = (Get-FileHash -Path $setupExe -Algorithm SHA256).Hash
$ChecksumFile = Join-Path $DistDir "SHA256SUMS.txt"
"$hash  AdenixBrowser-Setup-v$Version.exe" | Out-File -FilePath $ChecksumFile -Encoding utf8

$sizeMB = [math]::Round((Get-Item $setupExe).Length / 1MB, 2)

Write-Host ""
Write-Host "==========================================" -ForegroundColor Green
Write-Host " INSTALLER SELESAI DIBUAT!"                 -ForegroundColor Green
Write-Host "==========================================" -ForegroundColor Green
Write-Host " File    : $setupExe"                      -ForegroundColor Cyan
Write-Host " Ukuran  : $sizeMB MB"                      -ForegroundColor Cyan
Write-Host " SHA256  : $hash"                          -ForegroundColor Gray
Write-Host ""
Write-Host "Tinggal kirim SATU file ini ke PC lain."   -ForegroundColor Yellow
Write-Host "Di PC target: Klik dua kali -> Next -> Next -> Selesai!" -ForegroundColor Yellow
Write-Host "==========================================" -ForegroundColor Green
