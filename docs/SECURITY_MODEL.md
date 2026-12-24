# Adenix Browser — Security Model

## 1. Security Architecture Principles

Adenix Browser follows the principle of defense-in-depth across six distinct layers:

1. **Process Sandboxing:** Web content runs inside restricted Windows AppContainer / Low-Integrity processes managed by Chromium/WebView2 runtime.
2. **Strict Cryptographic Validation:** Standard WinINet / Schannel / Chromium TLS stack enforces X.509 certificate validation, revocation checking (CRL/OCSP), and modern cipher suites.
3. **Data Protection at Rest:** SQLite databases store non-sensitive metadata (bookmarks, history) with parameterized queries to prevent SQL injection. Sensitive credentials utilize Windows DPAPI (`CryptProtectData`).
4. **Isolated Profiles:**
   - Standard Profile (`%LOCALAPPDATA%\Adenix\AdenixBrowser\Profiles\Default`)
   - Private Profile (Temporary in-memory directory, wiped on session exit)
   - Onion Profile (`%LOCALAPPDATA%\Adenix\AdenixBrowser\Profiles\Onion`, separate cache, cookies, and strict proxy configuration)
5. **IPC Security:** All inter-process communication with external helpers (e.g. NexaFect downloader) enforces access control lists (ACLs) on Named Pipes and shared secret handshakes.
6. **No Silent Downgrades:** Any navigation or connection that fails security validation displays a clear blocking error page.
