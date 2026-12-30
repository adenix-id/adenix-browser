# Adenix Browser — Memory Policy & Tab Lifecycle Specification

## 1. Core Principles

1. **Active Tab Supremacy:** The active tab is never throttled, suspended, or discarded. Full rendering, audio, and script performance is guaranteed.
2. **Conservative Gradual Deallocation:** Inactive tabs progress through graduated memory-saving states (`MemoryUsageTargetLevel::LOW` → `TrySuspend()` → Discard) rather than immediate abrupt eviction or aggressive `EmptyWorkingSet` calls.
3. **Transparent Recovery:** When a discarded tab is clicked, its page is restored seamlessly without losing tab position or title.

---

## 2. Tab Lifecycle State Machine

```mermaid
stateDiagram-v2
    [*] --> Created
    Created --> Loading: Navigate(url)
    Loading --> Active: NavigationCompleted
    Active --> Inactive: User switches tab
    Inactive --> Active: User selects tab
    Inactive --> Suspended: Idle timeout reached
    Suspended --> Active: User selects tab (unfreezes)
    Suspended --> Discarded: High/Critical pressure (auto_discard=true)
    Discarded --> Loading: User selects tab (reloads)
    Active --> Closed: User closes tab
    Inactive --> Closed: User closes tab
    Suspended --> Closed: User closes tab
    Discarded --> Closed: User closes tab
    Closed --> [*]
```

---

## 3. Discard Eligibility Matrix

A tab is **eligible for discard** (`TabModel::IsDiscardEligible`) only if ALL of the following conditions evaluate to `true`:
- `auto_discard` is enabled (enabled by default; controllable via settings key `auto_discard`).
- Is NOT the active tab (`!tab->IsActive()`).
- Is NOT pinned by the user (`!tab->IsPinned()`).
- Is NOT marked Keep-Awake / realtime (`!tab->IsKeepAwake()`, e.g., `web.whatsapp.com`, `web.telegram.org`, `mail.google.com`, `discord.com`, `tradingview.com`).
- Is NOT playing media or audio (`!tab->IsPlayingAudio()`).
- Does NOT have an active download running (`!tab->HasActiveDownload()`).
- Is NOT currently `Loading`, `Discarded`, or `Closed`.
- Has been inactive for at least the tier's `minIdle` threshold (Balanced: `120s` at High / `30s` at Critical; UltraLean: `60s` at Moderate-High / `20s` at Critical).

---

## 4. RAM-Adaptive Sleep Timeouts & Presets

On initialization (`MemoryManager::Initialize()`), the **Balanced** smart sleep timeout adapts to total physical RAM:
- **≤ 4 GB RAM:** `120 s` (2 minutes)
- **≤ 8 GB RAM:** `240 s` (4 minutes)
- **> 8 GB RAM:** `360 s` (6 minutes)

Preset overrides (`MemoryManager::SetMemoryTarget`):
- **UltraLean:** `min(balancedTimeout, 120 s)` (further clamped to `45 s` during policy evaluation).
- **Balanced:** preserves the RAM-adaptive timeout above.
- **Performance:** `max(balancedTimeout, 1800 s)` (30 minutes).

---

## 5. System Memory Pressure Tiers

Thresholds below reflect the default **Balanced** preset (evaluated every `10 s` on Windows via `TIMER_MEMORY_EVAL`, every `15 s` on Linux). Pressure is computed from **system memory load** or **browser process-tree private working set** (falling back to working set if private is 0):

| Tier | Balanced Threshold | UltraLean Threshold | Performance Threshold | Action Taken |
| :--- | :--- | :--- | :--- | :--- |
| **Normal** | ≤ 60% sys / ≤ 500 MB tree | ≤ 45% sys / ≤ 320 MB tree | ≤ 70% sys / ≤ 750 MB tree | Standard background `LOW` memory target. Inactive tabs suspend after preset timeout. |
| **Moderate** | > 60% sys / > 500 MB tree | > 45% sys / > 320 MB tree | > 70% sys / > 750 MB tree | Suspend timeout capped to `90 s`. Under `UltraLean`, auto-discard activates (`60 s` min idle, 1 tab/cycle). |
| **High** | > 74% sys / > 800 MB tree | > 60% sys / > 520 MB tree | > 82% sys / > 1200 MB tree | Suspend timeout capped to `45 s`. Auto-discard closes the single oldest eligible background tab per tick. |
| **Critical** | > 84% sys / > 1200 MB tree | > 75% sys / > 800 MB tree | > 90% sys / > 1750 MB tree | Discard all eligible inactive tabs immediately. Invoke `EmptyWorkingSet` with a `15 s` cooldown to return unreferenced physical pages to Windows OS. |

### `EmptyWorkingSet` Discipline
To avoid Standby/pagefile thrashing and hard page faults on tab switching, `EmptyWorkingSet` is **not** called on tab close, manual suspend, or single-tab suspension/discard. Automatic trimming is restricted to **Critical** pressure emergencies (15-second cooldown), window minimize, and once per unfocused/system-idle episode.

### Hysteresis Control
State transitions upward require exceeding the threshold for 2 consecutive evaluations (except `Critical`, or `UltraLean` entering `Moderate+`, which respond immediately). Transitions downward require 2 consecutive evaluations below the current tier threshold.

---

## 6. Engine-Specific Memory Tuning
- **Windows (WebView2):** `--process-per-site`, RAM-adaptive `--renderer-process-limit` (`3`/`4`/`5`, capped at `3` in `UltraLean`), `--disk-cache-size` (`64`/`128`/`256 MB`), `--media-cache-size` (`16`/`32`/`64 MB`), adaptive `--force-gpu-mem-available-mb` (`256` on low-VRAM / ≤4 GB / `UltraLean`, `512` on ≤8 GB with <2 GB VRAM, uncapped on larger dGPUs/RAM), `--enable-zero-copy` gated off in `UltraLean`, `--disable-background-networking`, native `CalculateNativeWinOcclusion` throttling enabled, `SpareRendererForSitePerProcess` & `Prerender2` disabled, `BackForwardCache` enabled only in `Performance` mode with RAM ≥ 16 GB, and the `nexafetch` background service worker extension loaded only when `nexadown_enabled` is true.
- **Linux (WebKitGTK):** Per-view `enable-page-cache` toggles with `SetLowMemoryTarget()`, and shared `WebKitWebContext` cache model (`WEBKIT_CACHE_MODEL_WEB_BROWSER` vs `DOCUMENT_VIEWER`) is refcounted so downgrading one background tab does not degrade active foreground tabs.
- **SQLite & Favicon Cache:** SQLite page cache capped via `PRAGMA cache_size=-1536` (~1.5 MB). `DatabaseManager::GetAllFavicons(limit=128)` matches `MainWindow::kMaxFaviconCacheEntries` (128).
