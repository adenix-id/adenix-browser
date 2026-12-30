# Adenix Browser — Project Roadmap & Phase Tracker

| Phase | Milestone | Deliverables | Status |
| :---: | :--- | :--- | :---: |
| **0** | **Repository & Environment Audit** | Environment audit, dependency plan, engine evaluation, initial threat model, and architecture. | **Complete** |
| **1** | **Engine Proof-of-Concept & Core Adapter** | `IBrowserEngineAdapter`, `WebView2BrowserEngineAdapter`, minimal native window, live page navigation, clean shutdown, memory telemetry. | **Complete** |
| **2** | **Native Browser Shell** | Dark/Light themes, custom tab strip, Omnibox address bar, navigation controls, new-tab page (`adenix://newtab`), Indonesian/English localization. | **Complete** |
| **3** | **Persistence & Downloads** | Embedded SQLite 3.54.1, bookmarks, history, session serialization, lazy session restore, download manager with collision handling. | **Complete** |
| **4** | **RAM-First Memory Manager** | Tab lifecycle state machine, `put_IsSuspended` tab sleep, multi-tier discard policy, working set trimming, live memory metrics UI. | **Complete** |
| **5** | **Privacy, Permissions & Profiles** | Profile isolation (Standard, Private, Onion), permission manager, clear browsing data, strict certificate checking. | **Complete** |
| **6** | **Feature Expansions (VPN, Tor, NexaFect)**| Integrated VPN manager (`IVpnProvider`, mock test double), Onion Mode (.onion routing, isolated profile), NexaFect IPC downloader integration. | **Complete** |
| **7** | **Test Suites & Automated Verification** | Comprehensive unit, integration, security, and benchmark test suites (`AdenixBrowserTests.exe`). Verified test results. | **Complete** |
| **8** | **Installer & Release Packaging** | Packaging script, version metadata, license documentation, third-party notices, and release bundle. | **Complete** |
