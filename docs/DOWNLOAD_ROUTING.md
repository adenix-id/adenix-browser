# Adenix Browser — Download Routing Policy

## 1. Routing Decision Matrix

Adenix Browser evaluates download requests against profile origin, file safety, and active network configurations:

| Origin Context | Default Route | Security Controls | User Override Option |
| :--- | :--- | :--- | :--- |
| **Normal Profile (Clearnet)** | NexaFect (if connected) or Internal Download Manager | Safe folder validation, collision renaming, executable warning. | Yes (Toggle in Settings or per-download dialog). |
| **VPN Active Profile** | Device VPN or NexaFect (disclosing route) | Warns if NexaFect does not inherit the browser VPN tunnel. | Yes. |
| **Onion Mode Profile** | **Internal Download Manager ONLY** | External handoff blocked to prevent de-anonymization. File saved inside Onion profile destination. | Only with explicit bypass confirmation. |
| **Private Profile** | Internal Download Manager | No download history recorded in database. Temp cache erased. | Yes. |

---

## 2. File Safety Controls

1. Target directory must reside within authorized user directories (e.g. `%USERPROFILE%\Downloads`).
2. Directory traversal patterns (`../` or `..\`) are stripped and canonicalized.
3. Potentially executable extensions (`.exe`, `.msi`, `.bat`, `.cmd`, `.scr`, `.vbs`, `.ps1`) trigger a prominent confirmation prompt before download execution.
