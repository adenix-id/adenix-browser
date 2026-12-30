# Adenix Browser — Integrated VPN Architecture

## 1. Product Objective & Strategy

The integrated VPN module provides browser users with immediate visibility and control over network encryption and routing.
In accordance with non-negotiable development rules:
- Connection states are NEVER fabricated. The UI displays "Connected" only after the active provider confirms a live connection.
- The interface distinguishes between **Browser-level proxy routing** and **System-wide tunnel routing**.
- A provider abstraction (`IVpnProvider`) decouples the UI from specific protocols (e.g. WireGuard, OpenVPN, HTTPS proxy).
- A documented `MockVpnProvider` is provided for deterministic unit and UI testing.

---

## 2. Architecture & State Model

```mermaid
stateDiagram-v2
    [*] --> Disconnected
    Disconnected --> Connecting: Connect(Server)
    Connecting --> Connected: HandshakeSuccess
    Connecting --> Error: HandshakeFailed / Timeout
    Connected --> Disconnecting: Disconnect()
    Connected --> Reconnecting: NetworkInterruption
    Reconnecting --> Connected: NetworkRestored
    Reconnecting --> Error: Timeout
    Disconnecting --> Disconnected: DisconnectedSuccess
    Error --> Disconnected: Reset
```

### Components:
- `IVpnProvider`: Pure virtual interface declaring `ConnectAsync`, `DisconnectAsync`, `GetState`, `GetDiagnostics`.
- `VpnManager`: Manages active provider instance, state notifications, credentials via Windows Credential Locker/DPAPI, and kill switch rules.
- `MockVpnProvider`: Deterministic in-memory simulation for test suites and offline verification.
- `WireGuardVpnProvider`: Production adapter interface for Windows WireGuard service.
