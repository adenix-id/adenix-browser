# Adenix Browser — Build & Release Guide

## 1. Prerequisites

- **Operating System:** Windows 11 x64 (Build 22000 or higher)
- **Compiler:** Visual Studio 2022 / 2026 with C++ Desktop Workload (MSVC 19.3x / 19.4x / 19.5x)
- **CMake:** Version 3.25 or higher
- **Ninja:** Version 1.10 or higher
- **Runtime:** Microsoft Edge WebView2 Evergreen Runtime (pre-installed on Windows 11)

---

## 2. Fast Build Process

We provide PowerShell scripts that activate the Visual Studio 64-bit developer environment automatically:

### Compile Everything (Release):
```powershell
.\scripts\build.ps1 -Config Release
```

### Compile Everything (Debug):
```powershell
.\scripts\build.ps1 -Config Debug
```

### Run Automated Tests:
```powershell
.\scripts\test.ps1
```

### Launch Adenix Browser:
```powershell
.\scripts\run.ps1
```

---

## 3. CMake Configuration Details

To configure directly via CMake and Ninja:
```cmd
call "E:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -B build -G "Ninja" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The resulting binaries will be placed in `build/bin/`:
- `AdenixBrowser.exe`
- `AdenixBrowserTests.exe`
- `WebView2Loader.dll`
