# Adenix Browser — Quality Assurance & Test Plan

## 1. Test Levels

Adenix Browser is validated across four automated test tiers:
1. **Unit Tests:** Fast, isolated tests of URL parsing, memory policies, tab state transitions, database queries, and localization dictionaries.
2. **Integration Tests:** SQLite persistence, session save/restore, engine adapter lifecycle, IPC message handoff.
3. **Security Tests:** Path traversal prevention, invalid scheme rejection, profile isolation, and credential encryption.
4. **Performance & Memory Tests:** Cold startup duration, working set tracking, tab sleep reduction verification, reactivation latency.

---

## 2. Test Execution

The automated test runner is compiled as `AdenixBrowserTests.exe`:
```powershell
.\scripts\test.ps1
```
Or directly:
```powershell
.\build\bin\AdenixBrowserTests.exe
```

---

## 3. Test Suites

### Unit Test Suites
- `UrlClassifierTests`: Validates HTTP, HTTPS, `adenix://`, `file://`, `.onion`, and search query detection.
- `TabLifecycleTests`: Verifies state transitions (Created -> Loading -> Active <-> Inactive <-> Suspended -> Discarded).
- `MemoryPolicyTests`: Evaluates discard eligibility rules against active, pinned, playing audio, and idle tabs.
- `StorageTests`: Verifies SQLite schema migration, bookmark CRUD, history recording, and session serialization.
- `LocalizationTests`: Confirms Indonesian and English translation completeness and missing key fallbacks.
- `DownloadRoutingTests`: Verifies path sanitization, collision avoidance, and extension warnings.
- `VpnManagerTests`: Verifies provider state changes, error handling, and mock provider transitions.
- `TorRoutingTests`: Verifies `.onion` validation and rejection of clearnet leaks.
- `NexaFectIpcTests`: Verifies IPC token handshake, protocol version matching, payload parsing, and scheme rejection.
