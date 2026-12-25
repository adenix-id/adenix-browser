# Adenix Browser

**Adenix Browser** is an ultra-low-memory native desktop web browser engineered in modern **C++20**, featuring Windows 11 x64 (Win32 + WebView2), Linux (GTK3 + WebKitGTK 4.1), and Android clients.

- **Website:** https://adenix.biz.id
- **License:** [GNU GPL v3.0 or later](LICENSE)
- **Security Policy:** [SECURITY.md](SECURITY.md)
- **Third-Party Notices:** [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

---

## Key Features

- **Ultra-Low Memory Footprint:** Native GDI+ blank New Tab, intelligent tab suspension, configurable Hard RAM Ceiling, GPU hybrid memory optimization, and accurate `PrivateWorkingSetSize` reporting.
- **Adenix Shields:** Built-in ad/tracker filtering, generic cosmetic cleanup, popup/redirect guards, and video pre-roll protections.
- **Video Watch History & Auto-Resume:** Local SQLite watch progress tracking across embedded video iframes, strictly disabled in Incognito, Private, Tor, and Burn tabs.
- **Vertical & Horizontal Tabs:** Collapsible Brave-style icon rail, Split View, full tab context menu, duplicate/pin/hibernate/mute site controls.
- **Multi-Profile & Privacy Modes:** Separate persistent profiles, Clean Incognito, Private Mode, Burn Tabs, and optional **Tor / `.onion`** routing with strict isolation.
- **Embedded SQLite Storage:** Crash-resilient session restore, bookmarks, history, settings, and Password Manager (with optional Windows Hello/PIN verification via lazy-loaded `credui.dll`).
- **Multilingual UI:** Indonesian (`id-ID`), English (`en-US`), Spanish, Japanese, Malay, Portuguese, and Simplified Chinese.

---

## Building from Source (Windows x64)

### Prerequisites
- Windows 10/11 (x64)
- Visual Studio 2022 / 2026 with **Desktop development with C++** (MSVC x64)
- CMake 3.22+ and Ninja
- [Inno Setup 6](https://jrsoftware.org/isinfo.php) *(only needed to build the `.exe` installer)*

### 1. Restore Microsoft Edge WebView2 SDK
The proprietary WebView2 SDK binaries are **not** committed to this repository. Download the official NuGet package `Microsoft.Web.WebView2` (`1.0.2903.40`) into `third_party/webview2/`:

```powershell
Invoke-WebRequest -Uri "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2903.40" -OutFile "webview2.nupkg"
Expand-Archive -Path "webview2.nupkg" -DestinationPath "third_party\webview2" -Force
Remove-Item "webview2.nupkg"
```

### 2. Build & Run Tests
From a **Developer PowerShell / x64 Native Tools Command Prompt**:

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
.\build\bin\AdenixBrowserTests.exe
```

### 3. Optional: Bundle Official Tor Expert Bundle
To enable built-in Tor / `.onion` routing, download the official **Tor Expert Bundle** (`windows-x86_64`) from [torproject.org](https://www.torproject.org/download/tor/), verify its SHA-256 / PGP signature, and extract:
- `tor.exe` → `build\bin\resources\tor\tor.exe`
- `geoip`, `geoip6` → `build\bin\resources\tor\data\`

### 4. Build the Windows Installer (`.exe`)
```powershell
& "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" "scripts\installer\AdenixBrowser.iss"
```

---

## Building on Linux

See [`scripts/build_linux.sh`](scripts/build_linux.sh) and [`packaging/`](packaging/) for GTK3 + WebKitGTK 4.1 builds.

---

## Code signing policy

Official Windows releases are currently **unsigned**. We plan to reapply for free open-source code signing via [SignPath.io](https://about.signpath.io/) / [SignPath Foundation](https://signpath.org/) once the repository establishes broader community adoption.

- **Authors / Committers & Reviewers:** [adenix-id](https://github.com/adenix-id)
- **Approvers:** [adenix-id](https://github.com/adenix-id)
- **Privacy policy:** This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.
- Official Windows binaries are built reproducibly via GitHub Actions (`.github/workflows/windows-release.yml`) from this public repository.

---

## Documentation

- [Architecture](docs/ARCHITECTURE.md)
- [Build and Release](docs/BUILD_AND_RELEASE.md)
- [Memory Policy](docs/MEMORY_POLICY.md)
- [Privacy Boundaries](docs/PRIVACY_BOUNDARIES.md)
- [Security Model](docs/SECURITY_MODEL.md)
- [Threat Model](docs/THREAT_MODEL.md)
- [Tor Security](docs/TOR_SECURITY.md)
- [VPN Architecture](docs/VPN_ARCHITECTURE.md)
- [Download Routing](docs/DOWNLOAD_ROUTING.md)
- [Keyboard Shortcuts](docs/ADENIX_KEYBOARD_SHORTCUTS.md)
