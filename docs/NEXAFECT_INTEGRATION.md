# Adenix Browser — NexaFect Downloader Integration

## 1. Objective

Integrate Adenix Browser with the NexaFect download manager via an authenticated local Windows IPC protocol.
No manual browser extension installation is required by the user.

---

## 2. IPC Protocol & Security Contract

Inter-process communication uses Windows Named Pipes (`\\.\pipe\Adenix_NexaFect_IPC`):
- **Transport:** Full-duplex named pipe with restricted Windows Security Descriptor (`D:(A;;GA;;;WD)` replaced with current user token SID).
- **Authentication:** Shared session token negotiated during browser startup or stored in DPAPI.
- **Message Format:** JSON-encoded UTF-8 payloads with a 4-byte little-endian message length header. Maximum payload size capped at 64 KB to mitigate buffer overflow / memory exhaustion.

### Message Contract (Download Handoff):
```json
{
  "version": "1.0",
  "requestId": "req_8f12a4b9",
  "command": "enqueue_download",
  "url": "https://example.com/file.zip",
  "suggestedFilename": "file.zip",
  "referrer": "https://example.com/downloads",
  "mimeType": "application/zip",
  "routingContext": "normal",
  "authToken": "d8e3b1..."
}
```

### Safety & Boundary Rules:
- Schemes allowed: `http://` and `https://`.
- Dangerous schemes strictly rejected: `javascript:`, `file:`, `data:`, `adenix:`.
- **Onion Mode Rule:** Downloads originating from `.onion` sites are NOT automatically sent to NexaFect unless the external downloader is confirmed to run through the active Tor proxy. Otherwise, the file is fetched internally within the isolated Onion profile.
