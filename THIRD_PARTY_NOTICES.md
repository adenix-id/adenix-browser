# Third-Party Software Notices

Adenix Browser uses the following third-party open-source components and platform SDKs:

---

### 1. SQLite
- **URL:** https://www.sqlite.org/
- **License:** Public Domain
- **Notice:** SQLite source code (`third_party/sqlite`) has been dedicated to the public domain by its authors.

### 2. Tor (optional runtime bundle)
- **URL:** https://www.torproject.org/
- **Version (reference):** 0.4.9.15 (official Tor Expert Bundle, fetched separately and verified by checksum during release packaging)
- **License:** GNU General Public License v3.0 (https://www.gnu.org/licenses/gpl-3.0.en.html) / BSD components (Libevent, OpenSSL, zlib).
- **Notice:** Tor is redistributed unmodified from official Tor Project releases.

### 3. Microsoft Edge WebView2 SDK
- **URL:** https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.2903.40
- **Copyright:** (c) Microsoft Corporation. All rights reserved.
- **License:** Microsoft Software License Terms for the WebView2 SDK.
- **Notice:** SDK binaries are restored directly from official NuGet during build and are not committed to this repository. WebView2 Runtime itself is a Microsoft Windows system/runtime component.

### 4. Inno Setup 6 (installer tool)
- **URL:** https://jrsoftware.org/isinfo.php
- **License:** Inno Setup License (open source, used to compile the Windows GUI installer).
