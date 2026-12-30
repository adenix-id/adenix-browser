# Adenix Browser — Tor & Onion Service Security Specification

## 1. Important Security Limitations

A Chromium-based browser routed through a Tor SOCKS proxy is NOT an automatic replacement for the official Tor Browser.
Adenix Browser clearly communicates to users:
1. Onion Mode routes traffic through the Tor network, enabling access to `.onion` services.
2. It does not provide the exhaustive browser-fingerprint defenses found in the Firefox-based Tor Browser bundle.
3. Users requiring state-level censorship circumvention or strict anonymity are advised to use the official Tor Browser.

---

## 2. Onion Mode Architecture & Isolation

- **Dedicated Profile:** Onion Mode operates in a dedicated profile directory (`%LOCALAPPDATA%\Adenix\AdenixBrowser\Profiles\Onion`).
- **No Shared State:** Cookies, local storage, indexedDB, and cache are strictly isolated from normal browsing.
- **No History Persistence:** Navigation to `.onion` domains is excluded from the permanent SQLite history database.
- **Zero Telemetry:** No URL suggestions, search completions, or crash reports transmit `.onion` domains.
- **Proxy Boundary Enforcement:** SOCKS5 proxy routing (`127.0.0.1:9050` / `9150`) is enforced with remote DNS resolution to prevent local DNS leakage.
- **WebRTC IP Leak Protection:** WebRTC local candidate gathering is disabled in the Onion Mode profile options.
