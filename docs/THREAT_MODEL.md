# Adenix Browser — Threat Model & Security Architecture

## 1. Scope & Assets

This threat model analyzes the security boundaries of Adenix Browser on Windows 11 x64, including the embedded engine, native shell, local SQLite storage, VPN module, Onion Mode, and NexaFect integration.

### Core Assets
1. **User Identity & Credentials:** Passwords, authentication cookies, session tokens.
2. **Browsing Data:** Navigation history, bookmarks, cached files, downloads.
3. **Local System Integrity:** Filesystem, registry, executing processes.
4. **Network & Anonymity State:** User IP address, DNS queries, VPN/Onion routing.

---

## 2. Threat Analysis & Mitigations

| Threat | Impact | Mitigation Strategy |
| :--- | :--- | :--- |
| **Malicious Website / Exploit** | Attempted code execution in renderer | Full Chromium sandboxing enabled (`--no-sandbox` strictly prohibited). Least-privilege Windows user token. |
| **TLS MITM / Invalid Certificate** | Eavesdropping, credential interception | Strict certificate verification. Insecure HTTPS certificates are rejected without silent bypass. |
| **Download Path Traversal** | Malicious file writes to system folders | Canonicalization of all download target paths (`std::filesystem::weakly_canonical`). Safe folder containment checks. |
| **Dangerous Executable Execution** | Accidental malware execution | Downloaded files are never executed automatically. Warning displayed for executable extensions (`.exe`, `.msi`, `.bat`, `.cmd`, `.vbs`, `.ps1`). |
| **Profile Data Extraction** | Unauthorized reading of stored passwords | Sensitive tokens encrypted using Windows Data Protection API (DPAPI - `CryptProtectData`). In-memory isolation for private profiles. |
| **Onion Mode Clearnet Leakage** | De-anonymization via DNS or direct socket | Onion Mode operates in a dedicated, isolated profile. All requests routed through configured Tor proxy. WebRTC local IP candidates disabled in Onion Mode. |
| **NexaFect IPC Injection** | Malicious processes invoking downloader | Authenticated IPC token handshake. Rejection of dangerous URL schemes (`javascript:`, `data:`, `file:`, `adenix:`). Strict message size limits. |
| **Telemetry / Tracking Exposure** | Unintended data leakage to third parties | Zero telemetry by default. Zero ads on new tab page. Onion URLs excluded from local history and search suggestions. |
