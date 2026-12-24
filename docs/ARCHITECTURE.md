# ADENIX BROWSER — MODULAR C++20 TARGET ARCHITECTURE

**Specification Version:** 2.0.0-PROPOSED  
**Audience:** Adenix Core Architecture & Engineering Team  
**Date:** November 2, 2026  

---

## 1. Architectural Principles

1. **Strict Modularity & Decoupling:** Every subsystem is encapsulated behind a pure virtual C++20 interface. No direct dependencies between sibling subsystems.
2. **Native Win32 UI Retention:** Retain pure Win32 GDI/HWND windowing for the shell. It provides the lowest practical memory overhead (< 25 MB shell baseline) and instantaneous startup on Windows 11.
3. **WebView2 as Primary Visual Engine:** Microsoft Edge WebView2 remains the visual rendering engine. All views are isolated through proper profile management.
4. **Lightpanda as Headless Automation Engine:** Lightpanda is integrated exclusively as an optional, headless execution context for background AI scraping, page summarization, or automation tasks. It **never** renders visual browser tabs.
5. **Zero Plaintext Sensitive Storage:** Windows DPAPI (`CryptProtectData`) is mandated for credentials, tokens, and session secrets.
6. **Strict Origin Security:** All internal pages are served over `https://adenix.local/` via virtual host mapping. WebMessages are origin-checked before executing any privileged action.

---

## 2. System Architecture Diagram

```mermaid
graph TD
    subgraph UI_Layer["Native Windows 11 Shell (Win32 GDI / DWM)"]
        Frame[MainWindow Frame]
        TabStrip[TabStrip Component]
        Toolbar[Toolbar Component]
        Omnibox[Omnibox & Suggestions]
        Sidebar[Sidebar Flyout Component]
        DnsPopup[DNS Selector Popup]
    end

    subgraph Core_Services["Core Application Services"]
        AppCore[Application Core]
        TabMgr[Tab Manager]
        NavCtrl[Navigation Controller]
        ProfileMgr[Profile Manager]
        SessionMgr[Session Manager]
        MemMgr[RAM-First Memory Manager]
        Diag[Diagnostics & Telemetry]
    end

    subgraph Engine_Layer["Browser Engine Adapters"]
        EngineAdapter[IBrowserEngineAdapter]
        WV2Adapter[WebView2 Browser Engine]
        LPAdapter[Lightpanda Headless Adapter]
    end

    subgraph Security_Network["Security & Networking"]
        ShieldsMgr[Security & Shields Manager]
        NetMgr[Network & DNS Manager]
        TorMgr[Tor Isolation Manager]
        VpnMgr[VPN Service Manager]
    end

    subgraph Storage_Integrations["Storage & External Integrations"]
        StorageMgr[SQLite Storage Manager]
        DlMgr[Download Manager]
        NexaIPC[NexaFetch Named Pipe Client]
        ExtMgr[Extension Manager]
        AiMgr[AI Companion Manager]
    end

    Frame --> TabStrip
    Frame --> Toolbar
    Frame --> Omnibox
    Frame --> Sidebar

    TabStrip --> TabMgr
    Omnibox --> NavCtrl
    Toolbar --> ShieldsMgr
    Toolbar --> NetMgr

    TabMgr --> EngineAdapter
    EngineAdapter --> WV2Adapter
    WV2Adapter --> ProfileMgr

    AiMgr -. Optional Headless Tasks .-> LPAdapter

    WV2Adapter --> DlMgr
    DlMgr --> NexaIPC

    TabMgr --> SessionMgr
    SessionMgr --> StorageMgr
    NavCtrl --> StorageMgr

    MemMgr -. Policy & Trimming .-> WV2Adapter
```

---

## 3. Independent Subsystem Specifications

### 3.1 Application Core (`src/core/`)
- **Responsibilities:**
  - `wWinMain` lifecycle, DPI awareness context (`DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2`).
  - Single-instance mutex validation (`CreateMutexW`).
  - Main STA message loop with accelerator table dispatch.
  - Dependency Injection container registering singleton and transient services.

### 3.2 Browser Engine Adapter (`src/browser/`)
- **Responsibilities:**
  - `IBrowserEngineAdapter` and `IBrowserView` pure abstract interfaces.
  - `WebView2BrowserView`: Complete RAII event token management. Each registered event is stored in an array of tokens and unregistered during `Close()`.
  - Virtual Host Name Mapping (`SetVirtualHostNameToFolderMapping`): Maps `https://adenix.local/` to local application asset folders.
  - Secure permission management (`add_PermissionRequested`): Prompts user or applies policy for camera, microphone, geolocation, and notifications.

### 3.3 Tab Manager (`src/tabs/`)
- **Responsibilities:**
  - Complete lifecycle tracking: `Created`, `Loading`, `Active`, `Inactive`, `Suspended`, `Discarded`, `Crashed`, `Closed`.
  - Tab history navigation stack, tab pinning, tab audio state indicators.
  - TabPresenter decoupled from view pointers via strong ID references (`TabId = uint32_t`).

### 3.4 Navigation Controller (`src/navigation/`)
- **Responsibilities:**
  - Input categorization (`StandardHttps`, `StandardHttp`, `InternalAdenix`, `OnionService`, `SearchQuery`, `FileLocal`, `InvalidOrUnsafe`).
  - Search query normalization with configurable engines (Google, DuckDuckGo, Bing).
  - URL sanitization, domain extraction, and punycode validation.

### 3.5 Profile Manager (`src/profiles/`)
- **Responsibilities:**
  - Genuine multi-profile isolation:
    - `Default`: Standard persistent profile with cookies, cache, local storage.
    - `Private`: Ephemeral incognito profile that discards all state on window close.
    - `Onion`: Isolated Tor browsing profile with SOCKS5 proxy routing.
  - Utilizes `ICoreWebView2Environment10::CreateCoreWebView2ControllerOptions` with distinct profile names or isolated user data directories.

### 3.6 Session Manager (`src/sessions/`)
- **Responsibilities:**
  - Periodic tab state serialization to SQLite (`sessions` and `session_tabs`).
  - Clean shutdown marker tracking (`MarkCleanShutdown`).
  - Crash recovery: Lazily restores previous session tabs into `Discarded` state, consuming near-zero RAM upon recovery.

### 3.7 Download Manager (`src/downloads/`)
- **Responsibilities:**
  - Directly handles `ICoreWebView2_4::add_DownloadStarting`.
  - Path traversal defense (`weakly_canonical` sandbox validation).
  - Deduplication and filename sanitization.
  - Fallback local downloading when external downloader is not available.

### 3.8 NexaFetch Integration (`src/integrations/nexafetch/`)
- **Responsibilities:**
  - Genuine Windows Named Pipe IPC client connecting to `\\.\pipe\NexaFetchIpc`.
  - Cryptographic token authentication and version negotiation handshake.
  - Seamless download task handoff with progress feedback via IPC.

### 3.9 Extension Manager (`src/extensions/`)
- **Responsibilities:**
  - Wraps `ICoreWebView2Profile7::GetBrowserExtensions` to list, enable, disable, and uninstall extensions.
  - Manages unpacked sideloaded extensions (e.g. NexaFetch helper).

### 3.10 Security & Shields Manager (`src/security/`)
- **Responsibilities:**
  - High-performance domain and URL matching (compressed trie / hash set).
  - Surrogate JavaScript injection for blocked tracker scripts (preventing site breakage).
  - Popunder blocking: Intercepts `window.open` and synthetic click-traps.
  - WebMessage origin whitelist validator: strictly allows messages from `https://adenix.local/`.

### 3.11 Network & DNS Manager (`src/network/`)
- **Responsibilities:**
  - DNS-Over-HTTPS configuration (`secure` mode with ECH).
  - Dynamic DNS provider switching (Cloudflare, Google, AdGuard, Quad9).
  - Background asynchronous DNS latency ping measurement.

### 3.12 VPN Manager (`src/vpn/`)
- **Responsibilities:**
  - Pluggable `IVpnProvider` interface.
  - Native integration with Windows Wintun driver or WireGuard protocol.
  - System-level Killswitch enforcement and DNS leak prevention.

### 3.13 Tor Manager (`src/tor/`)
- **Responsibilities:**
  - Tor v3 onion address validation (56 chars base32).
  - Tor service connectivity monitoring (`127.0.0.1:9050`).
  - Enforces window-level isolation: Tor sessions are strictly segregated into dedicated Tor window instances.

### 3.14 AI Manager (`src/ai/`)
- **Responsibilities:**
  - Central coordinator for AI browser assistance (summarization, translation, page analysis).
  - Dispatches tasks to local inference or secure cloud APIs.

### 3.15 Lightpanda Adapter (`src/automation/lightpanda/`)
- **Responsibilities:**
  - Optional headless AI automation engine.
  - Executes background scraping, DOM structure extraction, and synthetic interaction without spawning Chromium GUI instances.
  - **Constraint:** Strictly headless automation; never used for visual browsing tabs.

### 3.16 Resource Manager (`src/resources/`)
- **Responsibilities:**
  - Embeds and serves internal icons, SVGs, HTML pages, and stylesheets.
  - Localization string dictionary management with thread-safe read/write locking.

### 3.17 Storage Manager (`src/storage/`)
- **Responsibilities:**
  - Embedded SQLite 3.45.1 wrapper with WAL mode and memory-mapped I/O.
  - Tables: `history`, `bookmarks`, `settings`, `sessions`, `session_tabs`.
  - Windows DPAPI credential protection for sensitive settings.

### 3.18 Diagnostics & Telemetry (`src/diagnostics/`)
- **Responsibilities:**
  - Internal crash dump handling (local only, zero external telemetry upload).
  - High-resolution process tree memory metrics collection via targeted Job Object queries on a background thread.
