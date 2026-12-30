# ADENIX BROWSER WINDOWS — KEYBOARD SHORTCUTS REFERENCE

Audited directly against [`MainWindow::HandleAcceleratorKey`](../src/shell/main_window.cpp), [`AddressBarSubclassProc`](../src/shell/main_window.cpp), and WebView2 accelerator forwarding (`src/browser/browser_engine_adapter.cpp`).

> **Notes:**  
> - `AddressBarSubclassProc` handles both `WM_KEYDOWN` and `WM_SYSKEYDOWN` so `Alt+D`, `Alt+Left`, `Alt+Right`, and `Alt+Home` work reliably even while keyboard focus is inside the native omnibox `EDIT` control.  
> - `Ctrl+B` is intentionally **not** intercepted globally so rich-text web editors retain standard Bold formatting; use `Ctrl+Shift+B` for Bookmarks Bar.

| Shortcut | Action | Handler / Behavior | Status |
|---|---|---|---|
| `Ctrl+T` | New Tab | `CreateNewTab()` | Implemented |
| `Ctrl+N` | New Window | `LaunchNewWindow()` | Implemented |
| `Ctrl+Shift+N` | New Clean Incognito Window | Launches clean isolated Incognito window | Implemented |
| `Ctrl+Shift+P` | New Private Window | Launches standard Private window (`IDM_MENU_NEW_PRIVATE`) | Implemented |
| `Ctrl+Alt+Shift+N` | New Tor Window | Launches Tor window when `isTorEnabled_` is true | Implemented |
| `Ctrl+W` / `Ctrl+F4` | Close Current Tab | `CloseCurrentTab()` (preserves pinned safety rules where configured) | Implemented |
| `Ctrl+Shift+W` | Close Current Window | Posts `WM_CLOSE` to main window | Implemented |
| `Ctrl+Shift+T` | Reopen Closed Tab | `RestoreRecentlyClosedTab()` | Implemented |
| `Ctrl+Tab` / `Ctrl+PgDn` | Next Tab | Cycles forward through open tabs | Implemented |
| `Ctrl+Shift+Tab` / `Ctrl+PgUp` | Previous Tab | Cycles backward through open tabs | Implemented |
| `Ctrl+1` .. `Ctrl+8` | Select Tab 1..8 | Direct index selection | Implemented |
| `Ctrl+9` | Select Last Tab | Jumps to final tab | Implemented |
| `Ctrl+Shift+A` | Search Open & Closed Tabs | Opens Tab Search dialog | Implemented |
| `Ctrl+Alt+S` | Toggle Split View | `IDM_MENU_SPLIT_VIEW_TOGGLE` | Implemented |
| `Ctrl+L` / `Ctrl+K` / `Ctrl+E` / `Alt+D` | Focus Address Bar | Focuses & selects omnibox text | Implemented |
| `Alt+Left` / `Browser Back` | Back | Navigates back cleanly | Implemented |
| `Alt+Right` / `Browser Forward` | Forward | Navigates forward cleanly | Implemented |
| `F5` / `Ctrl+R` / `Browser Refresh` | Reload Tab | `ReloadCurrentTab(false)` | Implemented |
| `Ctrl+Shift+R` / `Ctrl+F5` | Hard Reload | `ReloadCurrentTab(true)` | Implemented |
| `Esc` | Layered Cancel / Stop | Order: Exit Fullscreen -> Close Popups -> Close Find Bar -> Stop Navigation -> Hide Suggestions | Implemented |
| `Browser Stop` | Stop Loading | Stops active navigation | Implemented |
| `Alt+Home` / `Browser Home` | Open Homepage | Navigates to configured homepage (`GetHomepageUrl()`) | Implemented |
| `Ctrl+D` | Bookmark Current Page | `ToggleBookmarkActiveTab()` | Implemented |
| `Ctrl+Shift+B` | Toggle Bookmarks Toolbar | `ToggleBookmarksBar()` | Implemented |
| `Ctrl+Shift+O` | Open Bookmark Manager | Navigates to `adenix://bookmarks` | Implemented |
| `Ctrl+Shift+Y` | Reading List | Opens Reading List | Implemented |
| `Ctrl+H` | History | Navigates to `adenix://history` | Implemented |
| `Ctrl+J` | Downloads | Navigates to `adenix://downloads` | Implemented |
| `Ctrl+F` | Find in Page | Opens WebView2 Find Bar (`ShowFindInPage()`) | Implemented |
| `Ctrl+G` / `F3` | Find Next Match | Jumps to next Find match (or opens Find Bar if closed) | Implemented |
| `Ctrl+Shift+G` / `Shift+F3` | Find Previous Match | Jumps to previous Find match | Implemented |
| `Ctrl++` / `Ctrl+Num+` | Zoom In | `ZoomIn()` | Implemented |
| `Ctrl+-` / `Ctrl+Num-` | Zoom Out | `ZoomOut()` | Implemented |
| `Ctrl+0` / `Ctrl+Num0` | Reset Zoom (100%) | `ResetZoom()` | Implemented |
| `Ctrl+P` | Print Page | `ShowPrintUI()` | Implemented |
| `Ctrl+Shift+S` | Capture Full-Page Screenshot | `CaptureFullPageScreenshot()` | Implemented |
| `Ctrl+S` | Save Page As | `ShowSaveAsUI()` | Implemented |
| `Ctrl+O` | Open Local File | `PromptOpenLocalFile()` | Implemented |
| `Ctrl+U` | View Page Source | Opens `view-source:<url>` tab | Implemented |
| `F11` | Fullscreen Toggle | `ToggleFullScreen()` | Implemented |
| `F12` / `Ctrl+Shift+I` / `Ctrl+Shift+J` / `Ctrl+Shift+C` | Developer Tools | Opens WebView2 DevTools Window | Implemented |
| `Ctrl+Shift+Delete` | Clear Browsing Data | Opens Clear Data modal in `adenix://history?clear=1` | Implemented |
| `Shift+Esc` | Browser Task Manager | Opens real-time Process & Tab RAM/CPU dialog | Implemented |
| `Ctrl+Shift+L` | Toggle Dark / Light Theme | `ToggleTheme()` | Implemented |
| `Ctrl+Alt+R` | Reader Mode | `ToggleReaderMode()` | Implemented |
| `Ctrl+Shift+M` | Video Picture-in-Picture | `TogglePictureInPicture()` | Implemented |
| `Alt+T` | Translate Page | Triggers in-page translation | Implemented |
| `F1` | Help & Updates | Opens Help / Updates menu | Implemented |
