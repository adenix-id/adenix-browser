#pragma once

#ifndef _WIN32
#include "main_window_linux.h"
#else

#include "../browser/browser_engine_adapter.h"
#include "../memory/memory_manager.h"
#include "../tabs/tab_manager.h"
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace Gdiplus {
class Bitmap;
}

namespace adenix {

enum class AppTheme { Dark, Light };
enum class UiStyle { Helium, Chrome, Firefox, Edge, Safari, Adenix };
enum class ColorPreset { Midnight, Slate, Ocean, Emerald, Rose, Amber };
enum class TabSizingMode { AutoCompact, FixedScroll };

struct ThemeColors {
  COLORREF bgDark;
  COLORREF bgToolbar;
  COLORREF bgTabActive;
  COLORREF bgTabInactive;
  COLORREF bgOmnibox;
  COLORREF bgHover;
  COLORREF textMain;
  COLORREF textSub;
  COLORREF accent;       // Adenix Cyan (#00D2FF)
  COLORREF accentPurple; // Adenix Electric Violet (#7C3AED)
  COLORREF shieldsGreen; // Adenix Shields Emerald (#10B981)
  COLORREF border;
  COLORREF ramBadge;
};

struct OmniboxSuggestion {
  enum class Type { History, Bookmark, Search, Tab, ClosedTab, Calculator };
  Type type = Type::History;
  std::wstring title;
  std::wstring url;
  uint32_t tabId = 0;
};

enum class AdenixDialogType { Info, Success, Warning, Error, Question, Update };

struct AdenixDialogOptions {
  std::wstring title;
  std::wstring message;
  AdenixDialogType type = AdenixDialogType::Info;
  std::wstring primaryBtnText;   // Returns IDYES / IDOK
  std::wstring secondaryBtnText; // Returns IDNO / IDCANCEL
  std::wstring tertiaryBtnText;  // Returns IDRETRY
  bool isUpdateDownload = false;
  std::wstring downloadUrl;
};

class MainWindow {
  friend LRESULT CALLBACK DnsPopupWndProc(HWND, UINT, WPARAM, LPARAM);
  friend LRESULT CALLBACK OmniboxSuggestionsWndProc(HWND, UINT, WPARAM, LPARAM);
  friend LRESULT CALLBACK AddressBarSubclassProc(HWND, UINT, WPARAM, LPARAM,
                                                 UINT_PTR, DWORD_PTR);
  friend LRESULT CALLBACK CustomDialogWndProc(HWND, UINT, WPARAM, LPARAM);

public:
  MainWindow(HINSTANCE hInstance);
  ~MainWindow();

  bool Create(int width = 1200, int height = 800);
  void Show(int nCmdShow = SW_SHOW);
  void SetSharedEngineAdapter(std::shared_ptr<IBrowserEngineAdapter> adapter);
  std::shared_ptr<IBrowserEngineAdapter> GetEngineAdapter() const {
    return engineAdapter_;
  }
  static void ReleaseInProcessWindows();
  HWND GetHwnd() const { return hwnd_; }
  HWND GetAddressBarHwnd() const { return hwndAddressBar_; }
  HWND GetHwndSuggestionsPopup() const { return hwndSuggestionsPopup_; }
  int GetSelectedSuggestionIndex() const { return selectedSuggestionIndex_; }
  bool IsOmniboxSuggestionsVisible() const;
  bool IsUpdatingAddressBarFromSuggestion() const {
    return isUpdatingAddressBarFromSuggestion_;
  }
  bool IsProgrammaticUrlChange() const { return isProgrammaticUrlChange_; }
  void ShowOmniboxSuggestions(const std::wstring &query);
  void HideOmniboxSuggestions();
  void SelectNextSuggestion(int delta);
  void ExecuteSuggestion(int index);
  TabManager *GetTabManager() const { return tabManager_.get(); }

  void SetTheme(AppTheme theme);
  void ToggleTheme();
  AppTheme GetTheme() const { return currentTheme_; }
  void SetLanguage(const std::string &lang);
  std::string GetLanguage() const { return currentLanguage_; }

  void NavigateCurrentTab(const std::wstring &input);
  std::wstring GetHomepageUrl() const;
  static std::wstring FormatAddressBarUrl(const std::wstring &url);
  void SetAddressBarText(const std::wstring &text, bool force = false);
  bool HasViewCreationFailedForTab(uint32_t tabId) const {
    return failedViewTabIds_.count(tabId) > 0;
  }
  bool IsAddressBarUserEditing() const { return isAddressBarUserEditing_; }
  void SetAddressBarUserEditing(bool editing) { isAddressBarUserEditing_ = editing; }
  void SetSelectAllOnMouseUp(bool v) { selectAllOnMouseUp_ = v; }
  bool ConsumeSelectAllOnMouseUp() {
    bool was = selectAllOnMouseUp_;
    selectAllOnMouseUp_ = false;
    return was;
  }
  void UpdateMemoryBadge();

  // Tab actions
  void CreateNewTab(const std::wstring &url = L"adenix://newtab",
                    bool activate = true, const std::wstring &title = L"",
                    bool insertAfterActive = true,
                    uint32_t afterTabId = 0);
  void CloseCurrentTab();
  void NextTab();
  void PreviousTab();
  void FocusAddressBar();
  HWND GetHwndAddressBar() const { return hwndAddressBar_; }
  bool IsAddressBarFocused() const;
  bool IsCaretBrowsingEnabled() const { return caretBrowsingEnabled_; }
  int GetTopBarHeight() const {
    if (isAppMode_) {
      return Sx(38);
    }
    return tabStripHeight_ + toolbarHeight_ +
           (bookmarksBarVisible_ ? bookmarksBarHeight_ : 0);
  }
  RECT GetSidebarRect(int w, int h) const {
    int topH = GetTopBarHeight();
    return IsSidebarOnLeft() ? RECT{0, topH, sidebarWidth_, h}
                             : RECT{w - sidebarWidth_, topH, w, h};
  }
  void ReloadCurrentTab(bool bypassCache = false);

  // Context menu & Hibernation
  void OnTabContextMenu(int x, int y);
  void OnEmptyTabStripContextMenu(int screenX, int screenY);
  void HibernateTab(size_t tabIndex);
  void HibernateAllOtherTabs();
  void SyncWebView2ProcessRoles();
  void CreateBurnTab(int minutes = 15, const std::wstring &url = L"adenix://newtab");
  void UpdateBurnTimerState();
  void TickBurnTabs();
  bool IsNativeLazyNewTabActive() const;
  void EnsureEngineInitializedForNavigation();
  void RenderNativeNewTab(HDC hdc, const RECT &contentRect);
  void HandleNativeNewTabClick(int x, int y);
  int HitTestNativeNewTab(int x, int y) const;
  void CloseOtherTabs(size_t keepTabIndex);
  void CloseTabsToRight(size_t fromTabIndex);
  bool CloseTabById(uint32_t tabId);
  bool ReopenRecentlyClosedAt(size_t revIndex);
  const std::vector<std::pair<std::wstring, std::wstring>> &
  GetRecentlyClosedTabs() const {
    return recentlyClosedTabs_;
  }
  bool IsTabSearchOpen() const { return isTabSearchOpen_; }
  void SetTabSearchOpen(bool open) { isTabSearchOpen_ = open; }
  void ToggleSplitViewWithTab(uint32_t tabId);
  bool IsSplitViewActive() const;
  uint32_t GetSplitTabId() const { return splitTabId_; }
  void ClearSplitTab() {
    if (splitTabId_ != 0) {
      splitTabId_ = 0;
      if (hwnd_ && IsWindow(hwnd_)) {
        LayoutChildren();
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
    }
  }
  std::shared_ptr<TabModel> GetActiveSplitTab() const;
  HICON LookupTabFavicon(const std::wstring &url) { return GetFaviconForUrl(url); }
  void OnFaviconReceivedForTest(const std::wstring &pageUrl,
                                const std::vector<uint8_t> &pngBytes) {
    OnFaviconReceived(pageUrl, pngBytes);
  }
  std::shared_ptr<Gdiplus::Bitmap> GetFaviconBitmapForUrlForTest(const std::wstring &url) {
    return GetFaviconBitmapForUrl(url);
  }
  size_t GetFaviconCacheSizeForTest() const { return faviconCache_.size(); }
  static size_t GetMaxFaviconCacheEntriesForTest() { return kMaxFaviconCacheEntries; }
  void ShowTabSearchDialog();
  bool ShowTabGroupDialog(std::wstring &ioTitle, uint32_t &ioColorRgb);
  void ShowTaskManagerDialog();
  void ShowQrCodeDialog(const std::wstring &url = L"");
  void ShowReadingListDialog();
  void AddActiveTabToReadingList(const std::wstring &customTitle = L"",
                                 const std::wstring &customUrl = L"");
  void InstallCurrentSiteAsApp();
  static bool TryEvaluateMathExpression(const std::wstring &expr,
                                        std::wstring &outFormatted);
  static bool PatchExtensionManifestForTest(const std::filesystem::path &manifestDir,
                                            const std::string &b64Key = "");
  static bool DownloadAndExtractExtensionForTest(const std::wstring &extId,
                                                 const std::filesystem::path &targetDir,
                                                 std::filesystem::path &outManifestDir,
                                                 std::wstring &outError);

  // Global keyboard accelerator & downloads
  bool HandleAcceleratorKey(UINT key, bool isCtrl, bool isShift, bool isAlt);
  bool HandleDownloadStarting(const std::wstring &url,
                              const std::wstring &suggestedFilename,
                              const std::wstring &viewReferrer = L"",
                              const std::wstring &cookies = L"",
                              const std::wstring &userAgent = L"");
  void OnDownloadUpdated(uint64_t downloadId, bool isNewDownload,
                         bool isCompleted);
  void ShowDownloadsPopup(bool autoOpened = false);
  void HideDownloadsPopup();
  bool IsDownloadsPopupOpen() const {
    return hwndDownloadsPopup_ && IsWindow(hwndDownloadsPopup_) &&
           IsWindowVisible(hwndDownloadsPopup_);
  }
  std::shared_ptr<IBrowserView> GetDownloadsPopupView() const {
    return downloadsPopupView_;
  }
  void SendDownloadsPopupData();
  void BroadcastDownloadsUpdate();
  static LRESULT CALLBACK DownloadsPopupWndProc(HWND hwnd, UINT uMsg,
                                                WPARAM wParam, LPARAM lParam);
  void HandleWebMessage(const std::wstring &jsonMessage,
                        std::shared_ptr<IBrowserView> view);

  void ToggleShields();
  bool IsShieldsUp() const { return shieldsUp_; }
  int GetBlockedTrackersCount() const { return blockedTrackersCount_; }

  void ToggleSidebar();
  void TogglePrivateMode();
  void SetPrivateMode(bool privateMode);
  bool IsPrivateMode() const { return isPrivateMode_; }
  void SetCleanIncognitoMode(bool cleanMode);
  bool IsCleanIncognitoMode() const { return isCleanIncognitoMode_; }
  void SetActiveProfileId(const std::string &profileId);
  std::string GetActiveProfileId() const { return activeProfileId_; }
  void HandleEngineBrowserProcessExited();
  bool
  CreateDesktopShortcutForProfile(const std::string &profileId,
                                  std::filesystem::path *outPath = nullptr);
  std::filesystem::path GetBaseLogoPngPath() const;
  std::filesystem::path ResolveWindowIconPath() const;
  void SetUserDataDir(const std::filesystem::path &userDataDir) {
    userDataDir_ = userDataDir;
  }
  void SetTorMode(bool torMode);
  bool IsTorMode() const { return isTorMode_; }
  void SetAnycastFallbackMode(bool fallbackMode) {
    isAnycastFallbackMode_ = fallbackMode;
  }
  bool IsAnycastFallbackMode() const { return isAnycastFallbackMode_; }
  void SetTorEnabled(bool enabled);
  bool IsTorEnabled() const { return isTorEnabled_; }
  void SetAppMode(bool appMode) {
    isAppMode_ = appMode;
    if (appMode) bookmarksBarVisible_ = false;
  }
  bool IsAppMode() const { return isAppMode_; }
  void SetInitialUrl(const std::wstring &url) { initialUrl_ = url; }
  std::wstring GetInitialUrl() const { return initialUrl_; }
  void RestoreRecentlyClosedTab();
  void ShowAppMenu();
  void ShowBackHistoryMenu(int x, int y);
  void ShowForwardHistoryMenu(int x, int y);
  void LaunchNexaFetchApp();
  std::wstring BrowseForNexaFetchExe();
  std::wstring GetNexaFetchExePath();
  std::wstring GetDefaultDownloadFolderPath();
  std::wstring BrowseForDownloadFolder();
  void SetDownloadFolderPath(const std::wstring &folder);
  std::wstring GetDefaultScreenshotFolderPath();
  std::wstring BrowseForScreenshotFolder();
  void SetScreenshotFolderPath(const std::wstring &folder);
  void SetWaBlurEnabledForProfile(bool enabled);
  void BroadcastWaBlurPopupState();
  void ToggleBookmarkActiveTab();
  void ToggleBookmarksBar();
  void SetBookmarksBarVisible(bool visible);
  bool IsBookmarksBarVisible() const { return bookmarksBarVisible_; }
  void CheckForUpdates(bool isManual = true);
  void ShowHelpMenu();
  UINT ShowModernMenu(HMENU hMenu, UINT flags, int screenX, int screenY);

  // Modern Themed Modal Dialogs
  int ShowAdenixDialog(const AdenixDialogOptions &options);
  int ShowAdenixDialog(const std::wstring &title, const std::wstring &message,
                       AdenixDialogType type = AdenixDialogType::Info,
                       const std::wstring &primaryBtn = L"",
                       const std::wstring &secondaryBtn = L"",
                       const std::wstring &tertiaryBtn = L"");
  static LRESULT CALLBACK CustomDialogWndProc(HWND hwnd, UINT uMsg,
                                              WPARAM wParam, LPARAM lParam);
  std::wstring ShowPasswordPromptDialog(const std::wstring &title,
                                        const std::wstring &message,
                                        bool confirmPassword = false,
                                        bool maskPassword = true,
                                        const std::wstring &initialValue = L"",
                                        const std::wstring &okButtonText = L"",
                                        bool *outAccepted = nullptr);
  void HandlePermissionRequested(
      const std::wstring &origin, int permissionKind,
      std::function<void(bool allow, bool saveInProfile)> respond);
  void ShowAuthDialog(const std::wstring &uri, const std::wstring &challenge,
                      std::function<void(const std::wstring &user,
                                         const std::wstring &pass, bool cancel)>
                          respond);
  static LRESULT CALLBACK AuthDialogWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                            LPARAM lParam);

  // Zoom Controls & Percentage Popup
  void ZoomIn();
  void ZoomOut();
  void ResetZoom();
  int GetCurrentZoomPercent() const;
  void ShowDnsPopup();
  void ShowZoomPopup();
  void HideZoomPopup();
  void UpdateZoomDisplay(double factor);
  static LRESULT CALLBACK ZoomPopupWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                           LPARAM lParam);

  // Translation (Google Translate in-page & auto-translate)
  void ShowTranslatePopup();
  void HideTranslatePopup();
  static LRESULT CALLBACK TranslatePopupWndProc(HWND hwnd, UINT uMsg,
                                                WPARAM wParam, LPARAM lParam);
  void TranslateTab(std::shared_ptr<TabModel> tab,
                    const std::wstring &targetLang);
  void TranslateCurrentPage(const std::wstring &targetLang);
  void RestoreOriginalPage();
  void RunTranslateWorker(std::weak_ptr<TabModel> weakTab,
                          std::weak_ptr<IBrowserView> weakView, uint64_t gen,
                          const std::wstring &targetLang,
                          std::vector<std::wstring> texts, int startIdx,
                          bool isDynamic);
  void OnPageLoaded(std::shared_ptr<TabModel> tab);

  // Site Info & Shields / Cookie Cleaner Popup (Images 1 & 2)
  void ShowSiteInfoPopup();
  void HideSiteInfoPopup();
  bool IsSiteInfoPopupOpen() const {
    return hwndSiteInfoPopup_ && IsWindow(hwndSiteInfoPopup_);
  }
  HWND GetSiteInfoPopupHwnd() const { return hwndSiteInfoPopup_; }
  struct SitePermEntry {
    std::wstring type;
    std::wstring label;
    std::wstring icon;
    bool allowed = false;
    bool persistent = false;
  };
  std::vector<SitePermEntry> CollectSitePermissions(
      const std::wstring &host, const std::wstring &fullUrl = L"") const;
  void RefreshActiveHostPermissionsFlag();
  int GetOmniboxContentLeft() const;
  void EnsureActiveTabVisible();
  int GetTabScrollTarget() const { return tabScrollTarget_; }
  int GetTabScrollOffset() const { return tabScrollOffset_; }
  HWND GetScreenshotToastHwnd() const { return hwndScreenshotToast_; }
  void HideScreenshotToast();
  HWND GetScreenshotCaptureBarHwnd() const { return hwndCaptureBar_; }
  void ShowScreenshotCaptureBar();
  void HideScreenshotCaptureBar();
  void ToggleScreenshotCaptureBar();
  void RepositionScreenshotCaptureBar();
  static LRESULT CALLBACK ScreenshotCaptureBarWndProc(HWND hwnd, UINT uMsg,
                                                      WPARAM wParam, LPARAM lParam);
  struct PngSliceCrop {
    std::vector<unsigned char> pngBytes;
    double topFrac = 0.0;
    double bottomFrac = 1.0;
  };
  static bool StitchPngSlicesVerticallyWithCrops(
      const std::vector<PngSliceCrop> &slices,
      std::vector<unsigned char> &outPng);
  static bool StitchPngSlicesVertically(
      const std::vector<std::vector<unsigned char>> &slices,
      std::vector<unsigned char> &outPng);
  static LRESULT CALLBACK SiteInfoPopupWndProc(HWND hwnd, UINT uMsg,
                                               WPARAM wParam, LPARAM lParam);

  // Chrome-style Permission Prompt Bubble (Camera, Mic, Geolocation)
  struct PendingPermissionRequest {
    uint64_t requestId = 0;
    std::wstring origin;
    std::wstring host;
    int permissionKind =
        0; // 1: Mic, 2: Camera, 3: Geolocation, 4: Notification
    std::function<void(bool allow, bool saveInProfile)> respond;
    bool answered = false;
    bool hasDeferredAnswer = false;
    bool deferredAllow = false;
    bool deferredSaveInProfile = false;
  };
  void ShowPermissionPopup(
      const std::wstring &origin, int permissionKind,
      std::function<void(bool allow, bool saveInProfile)> respond);
  void ResolveCurrentPermissionPopup(bool allow, const std::wstring &remember);
  void HidePermissionPopup(bool userDismissed = false, bool clearQueue = false);
  bool IsPermissionPopupOpen() const {
    return hwndPermissionPopup_ && IsWindow(hwndPermissionPopup_);
  }
  std::shared_ptr<PendingPermissionRequest> GetCurrentPendingPermission() const {
    return currentPendingPermission_;
  }
  size_t GetPendingPermissionQueueSize() const {
    return pendingPermissionQueue_.size();
  }
  void SendPermissionPromptData();
  static LRESULT CALLBACK PermissionPopupWndProc(HWND hwnd, UINT uMsg,
                                                 WPARAM wParam, LPARAM lParam);
  void DetectMediaDevices();

  // Extension Management
  std::wstring PickExtensionFolder();
  std::wstring PickExtensionPackageFile();
  void PromptOpenLocalFile();
  void RefreshExtensionsList(std::shared_ptr<IBrowserView> view);
  void EnsureInstalledExtensionsLoaded(std::shared_ptr<IBrowserView> view,
                                       std::function<void()> onReady = nullptr);
  std::vector<IBrowserView::BrowserExtensionItem> GetCleanInstalledExtensions();
  void ShowExtensionsMenu();
  void HideExtensionsMenu();
  void SendExtensionsMenuData();
  static LRESULT CALLBACK ExtensionsMenuWndProc(HWND hwnd, UINT uMsg,
                                                WPARAM wParam, LPARAM lParam);
  void ShowExtensionPopup(const std::wstring &extId,
                          const std::wstring &popupUrl);
  void CloseExtensionPopup();
  void ShowExtensionSidePanel(const std::wstring &extId,
                              const std::wstring &panelUrl,
                              const std::wstring &extName);
  void CloseExtensionSidePanel();
  void RenderExtensionSidePanelHeader(HDC hdc, const RECT &panelRect);
  static LRESULT CALLBACK ExtensionPopupWndProc(HWND hwnd, UINT uMsg,
                                                WPARAM wParam, LPARAM lParam);

  static const WORD IDM_TAB_NEW = 2001;
  static const WORD IDM_TAB_RELOAD = 2002;
  static const WORD IDM_TAB_DUPLICATE = 2003;
  static const WORD IDM_TAB_HIBERNATE = 2004;
  static const WORD IDM_TAB_CLOSE = 2005;
  static const WORD IDM_TAB_CLOSE_OTHERS = 2006;
  static const WORD IDM_TAB_TOGGLE_REALTIME = 2007;
  static const WORD IDM_TAB_TOGGLE_PIN = 2008;
  static const WORD IDM_TAB_TOGGLE_MUTE = 2009;
  static const WORD IDM_TAB_CLOSE_RIGHT = 2010;
  static const WORD IDM_TAB_SPLIT_VIEW = 2011;
  static const WORD IDM_TAB_GROUP_NEW = 2012;
  static const WORD IDM_TAB_GROUP_UNGROUP = 2013;
  static const WORD IDM_TAB_GROUP_TOGGLE_COLLAPSE = 2014;
  static const WORD IDM_TAB_GROUP_EDIT = 2015;
  static const WORD IDM_TAB_ADD_TO_READING_LIST = 2016;
  static const WORD IDM_TAB_GROUP_CLOSE_ALL = 2017;
  static const WORD IDM_TAB_BURN_NOW = 2018;
  static const WORD IDM_TAB_BURN_CANCEL = 2019;
  static const WORD IDM_TAB_MOVE_NEW_WINDOW = 2020;
  static const WORD IDM_TAB_MOVE_START = 2021;
  static const WORD IDM_TAB_MOVE_END = 2022;
  static const WORD IDM_TAB_TOGGLE_MUTE_SITE = 2023;
  static const WORD IDM_TAB_BOOKMARK = 2024;
  static const WORD IDM_TAB_BOOKMARK_ALL = 2025;
  static const WORD IDM_TAB_COPY_LINK = 2026;
  static const WORD IDM_TAB_CLOSE_DUPLICATES = 2027;
  static const WORD IDM_TAB_CLOSE_LEFT = 2028;
  static const WORD IDM_TAB_REOPEN_CLOSED = 2029;
  static const WORD IDM_TAB_TOGGLE_VERTICAL = 2030;
  static const WORD IDM_TAB_GROUP_ADD_EXISTING_BASE = 2100;
  static const WORD IDM_TAB_GROUP_ADD_EXISTING_MAX = 2149;

  // App Hamburger Menu Commands
  static const WORD IDM_MENU_NEW_TAB = 3001;
  static const WORD IDM_MENU_NEW_WINDOW = 3002;
  static const WORD IDM_MENU_NEW_PRIVATE = 3003;
  static const WORD IDM_MENU_NEW_CLEAN_INCOGNITO = 3038;
  static const WORD IDM_MENU_NEW_TOR = 3004;
  static const WORD IDM_MENU_OPEN_FILE = 3029;
  static const WORD IDM_MENU_FIND = 3030;
  static const WORD IDM_MENU_PRINT = 3031;
  static const WORD IDM_MENU_SAVE_AS = 3032;
  static const WORD IDM_MENU_VIEW_SOURCE = 3033;
  static const WORD IDM_MENU_AI = 3005;
  static const WORD IDM_MENU_SHIELDS = 3006;
  static const WORD IDM_MENU_SIDEBAR = 3007;
  static const WORD IDM_MENU_PASSWORDS = 3008;
  static const WORD IDM_MENU_HISTORY = 3009;
  static const WORD IDM_MENU_BOOKMARKS = 3010;
  static const WORD IDM_MENU_DOWNLOADS = 3011;
  static const WORD IDM_MENU_EXTENSIONS = 3012;
  static const WORD IDM_MENU_CLEAR_DATA = 3013;
  static const WORD IDM_MENU_SETTINGS = 3014;
  static const WORD IDM_MENU_DEVTOOLS = 3015;
  static const WORD IDM_MENU_TASKMGR = 3016;
  static const WORD IDM_MENU_NEXAFETCH = 3017;
  static const WORD IDM_MENU_ABOUT = 3052;
  static const WORD IDM_MENU_TOGGLE_THEME = 3053;
  static const WORD IDM_MENU_LANG_ID = 3060;
  static const WORD IDM_MENU_LANG_EN = 3061;
  static const WORD IDM_MENU_LANG_MS = 3062;
  static const WORD IDM_MENU_LANG_ES = 3063;
  static const WORD IDM_MENU_LANG_PT = 3064;
  static const WORD IDM_MENU_LANG_ZH = 3065;
  static const WORD IDM_MENU_LANG_JA = 3066;
  static const WORD IDM_MENU_ZOOM_IN = 3070;
  static const WORD IDM_MENU_ZOOM_OUT = 3071;
  static const WORD IDM_MENU_ZOOM_RESET = 3072;
  static const WORD IDM_MENU_HELP = 3078;
  static const WORD IDM_MENU_HELP_DOCS = 3079;
  static const WORD IDM_MENU_CHECK_UPDATES = 3080;
  static const WORD IDM_MENU_HELP_WEB = 3081;
  static const WORD IDM_MENU_PROFILES = 3085;
  static const WORD IDM_MENU_NEW_PROFILE = 3086;
  static const WORD IDM_MENU_CREATE_PROFILE_SHORTCUT = 3087;
  static const WORD IDM_MENU_READER_MODE = 3088;
  static const WORD IDM_MENU_PIP = 3089;
  static const WORD IDM_MENU_TAB_SEARCH = 3090;
  static const WORD IDM_MENU_QR_CODE = 3091;
  static const WORD IDM_MENU_READING_LIST = 3092;
  static const WORD IDM_MENU_INSTALL_APP = 3093;
  static const WORD IDM_MENU_SPLIT_VIEW_TOGGLE = 3094;
  static const WORD IDM_MENU_NEW_BURN_5 = 3160;
  static const WORD IDM_MENU_NEW_BURN_15 = 3161;
  static const WORD IDM_MENU_NEW_BURN_30 = 3162;
  static const WORD IDM_MENU_NEW_BURN_60 = 3163;
  static const WORD IDM_PROFILE_SWITCH_BASE = 3200;
  static const WORD IDM_PROFILE_SWITCH_MAX = 3249;
  static const UINT WM_UPDATE_CHECK_RESULT = WM_APP + 101;
  static const UINT WM_ADENIX_DEFER_CLOSE_POPUP = WM_APP + 102;
  static const UINT WM_TRANSLATE_DISPATCH = WM_APP + 103;
  static const UINT WM_ADENIX_DEFERRED_STARTUP = WM_APP + 104;
  static const UINT WM_ADENIX_RELEASE_CHILD_WINDOW = WM_APP + 105;
  static const UINT WM_ADENIX_GEO_TOR_READY = WM_APP + 106;
  static const UINT WM_ADENIX_DEFER_CLOSE_TAB = WM_APP + 107;
  static const WORD IDM_MENU_EXIT = 3018;

  // Quick Viewport & DevTools Emulation Commands
  static const WORD IDM_MENU_TOGGLE_BOOKMARKS_BAR = 3035;
  static const WORD IDM_MENU_VIEWPORT = 3019;
  static const WORD IDM_VP_RESET = 3020;
  static const WORD IDM_VP_GALAXY_S25 = 3021;
  static const WORD IDM_VP_PIXEL8 = 3022;
  static const WORD IDM_VP_ANDROID = 3022; // backwards-compatible alias
  static const WORD IDM_VP_IPHONE14 = 3023;
  static const WORD IDM_VP_IPHONE14_PROMAX = 3024;
  static const WORD IDM_VP_RESPONSIVE = 3025;
  static const WORD IDM_VP_IPADAIR = 3026;
  static const WORD IDM_VP_DESKTOP1080 = 3027;
  static const WORD IDM_VP_ROTATE = 3036;
  static const WORD IDM_VP_SCREENSHOT = 3037;
  static const WORD IDM_VP_SCREENSHOT_FOLDER = 3095;
  static const WORD IDM_MENU_SAVE_PDF = 3096;
  static const WORD IDM_MENU_SCREENSHOT_VISIBLE = 3097;
  static const WORD IDM_MENU_SCREENSHOT_REGION = 3098;
  static const WORD IDM_MENU_READ_ALOUD = 3099;
  static const WORD IDM_MENU_IMPORT_BROWSER_DATA = 3100;
  static const WORD IDM_MENU_EXPORT_PROFILE_DATA = 3101;
  static const WORD IDM_MENU_VERTICAL_TABS = 3102;
  static const WORD IDM_MENU_COMPACT_MODE = 3103;
  static const WORD IDM_MENU_HTTPS_ONLY = 3104;
  static const WORD IDM_UISTYLE_HELIUM = 3105;
  static const WORD IDM_UISTYLE_CHROME = 3106;
  static const WORD IDM_UISTYLE_FIREFOX = 3107;
  static const WORD IDM_UISTYLE_EDGE = 3108;
  static const WORD IDM_UISTYLE_ADENIX = 3109;
  static const WORD IDM_UISTYLE_SAFARI = 3112;
  static const WORD IDM_MENU_CARET_BROWSING = 3113;
  static const WORD IDM_MENU_SHOW_APP_MENU = 3114;
  static const WORD IDM_MENU_TOGGLE_TOOLBAR_BADGES = 3110;
  static const WORD IDM_MENU_VERTICAL_TABS_SIDE = 3111;
  static const WORD IDM_COLOR_PRESET_BASE = 3120;
  static const WORD IDM_COLOR_PRESET_MAX = 3129;
  static const WORD IDM_MENU_SCREENSHOT_FULL_DIRECT = 3130;
  static const WORD IDM_MENU_SCREENSHOT_SCROLL_LIMIT = 3131;
  static const WORD IDM_UISCALE_AUTO = 3140;
  static const WORD IDM_UISCALE_100 = 3141;
  static const WORD IDM_UISCALE_125 = 3142;
  static const WORD IDM_UISCALE_140 = 3143;
  static const WORD IDM_UISCALE_150 = 3144;
  static const WORD IDM_UISCALE_175 = 3145;
  static const WORD IDM_UISCALE_200 = 3146;
  static const WORD IDM_UISCALE_250 = 3147;
  static const WORD IDM_UISCALE_300 = 3148;
  static const WORD IDM_UISCALE_350 = 3149;
  static const WORD IDM_UISCALE_400 = 3150;

  void SetUiStyle(UiStyle style, bool persist = true);
  UiStyle GetUiStyle() const { return uiStyle_; }
  void SetColorPreset(ColorPreset preset, bool persist = true);
  ColorPreset GetColorPreset() const { return colorPreset_; }
  void SetUiScale(const std::string &scaleStr, bool persist = true);
  std::string GetUiScaleSetting() const { return uiScaleSetting_; }
  float GetEffectiveUiScale() const { return effectiveUiScale_; }
  float ComputeEffectiveUiScale() const;
  int Sx(int basePx) const {
    return (std::max)(1, static_cast<int>(static_cast<double>(basePx) * effectiveUiScale_ + 0.5));
  }
  int Sx0(int basePx) const {
    return static_cast<int>(static_cast<double>(basePx) * effectiveUiScale_ + 0.5);
  }
  int GetCaptionBtnWidth() const { return Sx(46); }
  int GetCaptionTotalWidth() const { return GetCaptionBtnWidth() * 3; }
  int GetToolbarBtnY() const { return tabStripHeight_ + Sx(compactMode_ ? 4 : 6); }
  int GetToolbarBtnH() const { return Sx(compactMode_ ? 30 : 32); }
  int GetRightBtnStride() const { return Sx(36); }
  int GetPinShift() const {
    return static_cast<int>(pinnedExtensionsCache_.size()) * GetRightBtnStride();
  }
  bool AreSecondaryToolbarBadgesVisible() const {
    if (toolbarBadgesPref_ == 0) {
      return false;
    }
    if (toolbarBadgesPref_ == -1 && uiStyle_ != UiStyle::Adenix) {
      return false;
    }
    return clientWidth_ >= Sx(890) + GetPinShift();
  }
  bool IsSidebarOnLeft() const {
    return sidebarVisible_ && !isAppMode_ && verticalTabsMode_ &&
           verticalTabsOnLeft_;
  }
  int GetContentLeft() const {
    return IsSidebarOnLeft() ? sidebarWidth_ : 0;
  }
  int GetExtSidePanelWidth(int w) const {
    if (!extSidePanelOpen_ || isAppMode_ || isFullScreen_) return 0;
    int desired = Sx(360);
    int maxAllowed = (std::max)(Sx(260), (w * 42) / 100);
    int minAllowed = Sx(260);
    if (w < Sx(620)) return (std::max)(0, w / 2);
    return std::clamp(desired, minAllowed, maxAllowed);
  }
  RECT GetExtSidePanelRect(int w, int h) const {
    int panelW = GetExtSidePanelWidth(w);
    if (panelW <= 0) return {0, 0, 0, 0};
    int panelRight = (sidebarVisible_ && !isAppMode_ && !IsSidebarOnLeft())
                         ? (w - sidebarWidth_)
                         : w;
    int panelLeft = (std::max)(0, panelRight - panelW);
    return {panelLeft, GetTopBarHeight(), panelRight, h};
  }
  int GetContentRight(int w) const {
    int right = (sidebarVisible_ && !isAppMode_ && !IsSidebarOnLeft())
                    ? (w - sidebarWidth_)
                    : w;
    return (std::max)(GetContentLeft(), right - GetExtSidePanelWidth(w));
  }
  int GetFullOmniboxRight() const {
    int pinShift = GetPinShift();
    int extraRightWidth =
        Sx(AreSecondaryToolbarBadgesVisible() ? 524 : 240) + pinShift;
    return Sx(160) + (std::max)(Sx(120), clientWidth_ - extraRightWidth - Sx(160));
  }
  int GetOmniboxLeft() const {
    int fullRight = GetFullOmniboxRight();
    int baseLeft = Sx(168);
    int fullSpan = (std::max)(Sx(120), fullRight - baseLeft);
    if (uiStyle_ == UiStyle::Safari && fullSpan > Sx(620)) {
      int aquaW = (std::min)(fullSpan, (std::max)(Sx(560), (fullSpan * 72) / 100));
      return baseLeft + (fullSpan - aquaW) / 2;
    }
    return baseLeft;
  }
  int GetOmniboxWidth() const {
    int fullRight = GetFullOmniboxRight();
    int baseLeft = Sx(168);
    int fullSpan = (std::max)(Sx(120), fullRight - baseLeft);
    if (uiStyle_ == UiStyle::Safari && fullSpan > Sx(620)) {
      return (std::min)(fullSpan, (std::max)(Sx(560), (fullSpan * 72) / 100));
    }
    int pinShift = GetPinShift();
    int extraRightWidth =
        Sx(AreSecondaryToolbarBadgesVisible() ? 524 : 240) + pinShift;
    return (std::max)(Sx(120), clientWidth_ - extraRightWidth - Sx(160));
  }
  int GetOmniboxRight() const {
    int fullRight = GetFullOmniboxRight();
    int baseLeft = Sx(168);
    int fullSpan = (std::max)(Sx(120), fullRight - baseLeft);
    if (uiStyle_ == UiStyle::Safari && fullSpan > Sx(620)) {
      return GetOmniboxLeft() + GetOmniboxWidth();
    }
    return fullRight;
  }

  // Quick User-Agent Switcher Commands
  static const WORD IDM_MENU_UA_SWITCHER = 3028;
  static const WORD IDM_UA_DEFAULT = 3040;
  static const WORD IDM_UA_IPHONE = 3041;
  static const WORD IDM_UA_ANDROID = 3042;
  static const WORD IDM_UA_MAC = 3043;
  static const WORD IDM_UA_GOOGLEBOT = 3044;
  static const WORD IDM_UA_GOOGLEBOT_MOBILE = 3045;

  struct TabLayoutInfo {
    int tabWidth = 216;
    int pinnedTabWidth = 48;
    int tabHeight = 38;
    int tabTop = 5;
    int tabBottom = 43;
    bool isOverflow = false;
    int viewportLeft = 10;
    int viewportRight = 0;
    RECT scrollLeftBtnRect = {0, 0, 0, 0};
    RECT scrollRightBtnRect = {0, 0, 0, 0};
    RECT tabSearchBtnRect = {0, 0, 0, 0};
    RECT verticalTabBtnRect = {0, 0, 0, 0};
    RECT newTabBtnRect = {0, 0, 0, 0};
    RECT minBtnRect = {0, 0, 0, 0};
    RECT maxBtnRect = {0, 0, 0, 0};
    RECT closeBtnRect = {0, 0, 0, 0};
    int totalTabsWidth = 0;
    int maxScrollOffset = 0;
  };
  struct TabStripVisualItem {
    int tabIndex = -1;
    uint32_t groupId = 0;
    bool isGroupHeader = false;
    bool isPinned = false;
    RECT rect = {0, 0, 0, 0};
    RECT closeRect = {0, 0, 0, 0};
  };
  void SetTabSizingMode(TabSizingMode mode);
  TabSizingMode GetTabSizingMode() const { return tabSizingMode_; }
  void SetDownloadPopupAutoCloseSec(int sec);
  int GetDownloadPopupAutoCloseSec() const { return downloadPopupAutoCloseSec_; }
  bool IsDownloadsPopupAutoOpened() const { return isDownloadsPopupAutoOpened_; }
  bool IsDownloadsPopupHovered() const { return isDownloadsPopupHovered_; }
  void SetBypassForegroundCheckForTest(bool bypass) { bypassForegroundCheckForTest_ = bypass; }
  std::vector<TabStripVisualItem> ComputeTabStripVisualItems(const TabLayoutInfo &layout) const;
  TabLayoutInfo GetTabLayoutInfo(int curW) const;
  int GetTabStripHeight() const { return tabStripHeight_; }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam,
                                  LPARAM lParam);

private:
  LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
  void OnPaint(HDC hdc);
  void OnResize(int width, int height);
  void OnCommand(WORD id);
  void OnTabClicked(int x, int y);
  void OnTabMiddleClicked(int x, int y);
  void OnToolbarClicked(int x, int y);
  void ToggleSecureDns();
  void SetDnsProvider(int providerIndex);
  void ShowLocationMenu();
  void RenderLocationBadge(HDC hdc, const RECT &rect);
  void SwitchTabGeoCountry(std::shared_ptr<TabModel> tab,
                           const std::wstring &targetUrl,
                           const std::string &countryCode,
                           bool saveDomainRule = false,
                           bool isAutoAttempt = false);
  std::string LookupGeoSiteRule(const std::wstring &url) const;
  void SaveGeoSiteRule(const std::wstring &url, const std::string &countryCode);
  void RemoveGeoSiteRule(const std::wstring &url);
  void OnSidebarClicked(int x, int y);
  void OnMouseMove(int x, int y);
  void OnMouseLeave();

  void ShowViewportMenu(POINT *optPt = nullptr);
  void ShowUserAgentMenu();
  void ApplyViewportPreset(int presetIdx);
  void RotateViewport();
  void ResetViewport();
  void CaptureFullPageScreenshot();
  void ShowScreenshotToast(const std::filesystem::path &fullPath,
                           const std::vector<unsigned char> &pngBytes);
  static LRESULT CALLBACK ScreenshotToastWndProc(HWND hwnd, UINT uMsg,
                                                   WPARAM wParam, LPARAM lParam);
  void SetUserAgentProfile(int profileIdx);
  void SetFullScreen(bool isFull);
  void ToggleFullScreen();

  struct ViewportStudioRects {
    RECT barRect = {0, 0, 0, 0};
    RECT deviceBtnRect = {0, 0, 0, 0};
    RECT widthBoxRect = {0, 0, 0, 0};
    RECT heightBoxRect = {0, 0, 0, 0};
    RECT dprBtnRect = {0, 0, 0, 0};
    RECT throttleBtnRect = {0, 0, 0, 0};
    RECT uaBtnRect = {0, 0, 0, 0};
    RECT rotateBtnRect = {0, 0, 0, 0};
    RECT screenshotBtnRect = {0, 0, 0, 0};
    RECT closeBtnRect = {0, 0, 0, 0};
    RECT phoneFrameRect = {0, 0, 0, 0};
    RECT webViewRect = {0, 0, 0, 0};
    int targetCssW = 0;
    int targetCssH = 0;
  };
  ViewportStudioRects GetViewportStudioRects(int contentWidth,
                                             int contentHeight,
                                             int topBarH) const;
  void RenderViewportStudio(HDC hdc, int contentWidth, int contentHeight,
                            int topBarH);
  void OnViewportStudioClicked(int x, int y);

  void RenderTabStrip(HDC hdc, const RECT &rect);
  void CloseTabByIndex(int index);
  void RenderToolbar(HDC hdc, const RECT &rect);
  void RenderBookmarksBar(HDC hdc, const RECT &rect);
  void OnBookmarkBarClicked(int x, int y);
  void OnBookmarkBarMiddleClicked(int x, int y);
  void ShowBookmarkFolderMenu(int64_t folderId, const std::wstring &folderTitle,
                              int screenX, int screenY);
  void RefreshBookmarkBarItems();
  int GetBookmarkDropIndex(int x, bool &intoFolder) const;
  void CancelDrag();
  void HandleDragMove(int x, int y);
  void HandleDragEnd(int x, int y);
  void RenderVerticalTabsPanel(HDC hdc, const RECT &rect);
  void RenderSidebar(HDC hdc, const RECT &rect);
  void RenderMemoryBadge(HDC hdc, const RECT &rect);
  void RenderVpnBadge(HDC hdc, const RECT &rect);
  void RenderShieldsBadge(HDC hdc, const RECT &rect);

  void LayoutChildren();
  void AttachViewForActiveTab();
  void UpdateOsWindowTitle();
  void ToggleMuteTab(size_t tabIndex);
  void ViewCurrentPageSource();
  void ToggleReaderMode();
  void OpenHelpPage();
  void CycleFocusPanel(bool reverse = false);
  void ToggleCaretBrowsing();
  void ApplyCaretBrowsingToView(const std::shared_ptr<IBrowserView> &view,
                                bool showToast = false);
  void TogglePictureInPicture();
  enum class ScreenshotCaptureMode { FullPage, UntilScrollLimit, VisibleArea, PresetRegion };
  void CaptureScreenshotWithMode(ScreenshotCaptureMode mode);
  void ExportPageToPdf();
  void ToggleReadAloud();
  void ShowImportBrowserDataDialog();
  void ToggleVerticalTabsPane();
  void ToggleVerticalTabsCollapsed();
  void ApplyCompactAndLayoutSettings();
  bool IsEffectiveDarkTheme() const {
    return currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ ||
           isCleanIncognitoMode_;
  }
  bool ConfirmWindowClose();
  void UpdateTabHoverPreviewWindow();
  void HideTabHoverPreviewWindow();
  static LRESULT CALLBACK TabHoverPreviewWndProc(HWND hwnd, UINT uMsg,
                                                   WPARAM wParam, LPARAM lParam);
  static AppTheme DetectWindowsSystemTheme();
  void BindBrowserViewCallbacks(const std::shared_ptr<TabModel> &tab,
                                const std::shared_ptr<IBrowserView> &view,
                                bool isSplitPane = false);

  struct UpdateCheckResult {
    bool success = false;
    bool isManual = true;
    bool hasUpdate = false;
    std::wstring currentVersion = L"1.3.55";
    std::wstring latestVersion = L"";
    std::wstring downloadUrl = L"https://adenix.biz.id";
    std::wstring releaseNotes = L"";
  };
  void HandleUpdateCheckResult(const UpdateCheckResult &result);

  // Favicon management & high-efficiency caching (bounded LRU, crisp rendering)
  struct FaviconCacheEntry {
    HICON hIcon = nullptr;
    std::shared_ptr<Gdiplus::Bitmap> bitmap;
    uint64_t lastUsedSeq = 0;
  };
  void OnFaviconReceived(const std::wstring &pageUrl,
                         const std::vector<uint8_t> &pngBytes);
  HICON GetFaviconForUrl(const std::wstring &url);
  std::shared_ptr<Gdiplus::Bitmap> GetFaviconBitmapForUrl(const std::wstring &url);
  std::wstring GetFaviconDataUriForUrl(const std::wstring &url);
  void InitDefaultFavicons();
  void LoadPersistedFavicons();
  void BackfillBookmarkFaviconsFromChromium();
  void CleanupFavicons();
  void EvictOldFaviconsLocked();
  static std::wstring GetHostFromUrl(const std::wstring &url);
  static std::wstring GetOriginKeyFromUrl(const std::wstring &url);

  HINSTANCE hInstance_;
  HWND hwnd_ = nullptr;
  HWND hwndAddressBar_ = nullptr;
  HFONT hFontMain_ = nullptr;
  HFONT hFontSmall_ = nullptr;
  HFONT hFontBold_ = nullptr;
  HFONT hFontTab_ = nullptr;
  HFONT hFontTabBold_ = nullptr;
  HFONT hFontBadge_ = nullptr;
  HFONT hFontNav_ = nullptr;
  HFONT hFontBookmarks_ = nullptr;

  HBRUSH hBrushOmnibox_ = nullptr;
  HBRUSH hBrushToolbar_ = nullptr;
  HICON hIcon_ = nullptr;
  HICON hIconSm_ = nullptr;
  HICON hProfileAvatarIcon_ = nullptr;
  std::shared_ptr<Gdiplus::Bitmap> profileAvatarBitmap_;
  std::string cachedProfileAvatarKey_;

  void ApplyActiveThemePalette();
  HICON EnsureProfileAvatarButtonIcon();
  Gdiplus::Bitmap *EnsureProfileAvatarBitmap();

  AppTheme currentTheme_ = AppTheme::Dark;
  UiStyle uiStyle_ = UiStyle::Helium;
  ColorPreset colorPreset_ = ColorPreset::Midnight;
  int toolbarBadgesPref_ = -1; // -1 = Auto per UI style, 0 = Hidden, 1 = Shown
  bool verticalTabsOnLeft_ = true;
  ThemeColors colors_;

  std::unique_ptr<TabManager> tabManager_;
  std::unique_ptr<MemoryManager> memoryManager_;
  std::shared_ptr<IBrowserEngineAdapter> engineAdapter_;

  // Hover tracking
  int hoveredTab_ = -1;
  bool hoveredTabClose_ = false;
  int hoveredBtn_ =
      0; // 1: Back, 2: Forward, 3: Reload, 4: Home, 5: NewTab, 6: RAM, 7: VPN,
         // 8: Shields, 9: Sidebar, 10: Menu, 11: NexaFetch, 20: Downloads
  int hoveredCaptionBtn_ = 0; // 0: None, 1: Min, 2: Max, 3: Close
  int hoveredScrollBtn_ = 0;  // 0: None, 1: Left (<), 2: Right (>)
  int hoveredSidebarBtn_ = 0; // 1: AI, 2: Bookmarks, 3: History, 4: Downloads,
                              // 5: Extensions, 6: Settings
  int hoveredVerticalTabIndex_ = -1;
  bool hoveredVerticalPlus_ = false;
  bool hoveredVerticalFlip_ = false;
  bool hoveredVerticalCollapse_ = false;
  bool isTrackingMouse_ = false;
  int tabScrollOffset_ = 0;

  bool IsOverTabOrPlusButton(int x, int y) const;

  // Sidebar & Private Mode states
  bool sidebarVisible_ = false;
  int sidebarWidth_ = 48;
  bool isPrivateMode_ = false;
  bool isCleanIncognitoMode_ = false;
  bool isTorMode_ = false;
  bool isTorEnabled_ = false;
  bool isAppMode_ = false;
  uint32_t splitTabId_ = 0;
  float splitRatio_ = 0.5f;
  bool isDraggingSplitDivider_ = false;
  bool compactMode_ = false;
  TabSizingMode tabSizingMode_ = TabSizingMode::AutoCompact;
  bool verticalTabsMode_ = false;
  bool verticalTabsCollapsed_ = false;
  bool httpsOnlyMode_ = false;
  bool caretBrowsingEnabled_ = false;
  bool panelFocusAddressBar_ = false;
  bool followSystemTheme_ = false;
  bool isReadingAloud_ = false;
  int pageFontSizePx_ = 16;
  int viewportThrottleIdx_ = 0;
  std::wstring lastFindTerm_;
  bool hIconOwned_ = false;
  bool hIconSmOwned_ = false;
  uint32_t hoveredGroupId_ = 0;
  std::unordered_set<std::wstring> bookmarkedUrlsCache_;
  void RefreshBookmarkedUrlsCache();
  std::string activeProfileId_ = "default";
  void ShowProfileMenu();
  void LaunchProfileWindow(const std::string &profileId,
                           const std::wstring &initialUrl = L"");
  void
  CreatePopupTab(const std::wstring &targetUrl,
                 std::function<void(std::shared_ptr<IBrowserView>)> onReady);
  std::unordered_map<uint32_t,
                     std::function<void(std::shared_ptr<IBrowserView>)>>
      pendingPopupCallbacks_;
  int trackingPreventionLevel_ = 1; // 0=none, 1=basic, 2=balanced, 3=strict
  bool clearCookiesOnExit_ = false;
  std::wstring initialUrl_;
  bool isFullScreen_ = false;
  WINDOWPLACEMENT wpPrev_{};
  bool secureDnsEnabled_ = true;
  bool isNexaDownEnabled_ = true;
  bool isWaBlurEnabled_ = false;
  std::string currentLanguage_ = "id-ID";
  HWND hwndDnsPopup_ = nullptr;
  int currentDnsProvider_ =
      0; // 0: Cloudflare (1.1.1.1), 1: Google (8.8.8.8), 2: AdGuard, 3: Quad9
  int hoveredDnsPopupItem_ =
      -1; // -1: none, 0: close, 1: toggle, 2..5: providers
  std::vector<std::pair<std::wstring, std::wstring>> recentlyClosedTabs_;

  // Omnibox suggestions state
  HWND hwndSuggestionsPopup_ = nullptr;
  std::vector<OmniboxSuggestion> omniboxSuggestions_;
  int selectedSuggestionIndex_ = -1;
  int hoveredSuggestionIndex_ = -1;
  bool isUpdatingAddressBarFromSuggestion_ = false;
  bool isProgrammaticUrlChange_ = false;
  bool isAddressBarUserEditing_ = false;
  bool selectAllOnMouseUp_ = false;
  uint32_t lastSyncedAddressTabId_ = 0;
  std::wstring lastTypedAddressBarText_;

  // Adenix Shields state
  bool shieldsUp_ = true;
  int blockedTrackersCount_ = 18;

  // Viewport Emulation hover & per-tab sync helpers
  int hoveredViewportStudioBtn_ = 0;
  void SyncTabRealtimeState(const std::shared_ptr<TabModel> &tab);

  // Bookmarks Toolbar state
  struct BookmarkBarItem {
    int64_t id = 0;
    std::wstring title;
    std::wstring url;
    bool isFolder = false;
    RECT rect = {0, 0, 0, 0};
  };
  std::vector<BookmarkBarItem> bookmarkBarItems_;
  int hoveredBookmarkBarIndex_ = -1;
  bool bookmarksBarVisible_ = true;
  int bookmarksBarHeight_ = 28;
  bool hasBookmarkOverflow_ = false;
  int firstBookmarkOverflowIndex_ = -1;
  RECT bookmarkBarOverflowRect_ = {0, 0, 0, 0};
  void ShowBookmarkOverflowMenu(int screenX, int screenY);

  struct BookmarkClipboardItem {
    bool valid = false;
    bool isCut = false;
    bool isFolder = false;
    int64_t id = 0;
    std::wstring title;
    std::wstring url;
  };
  BookmarkClipboardItem bookmarkClipboard_;

  bool ShowBookmarkPromptDialog(bool isFolder, bool isEdit,
                                std::wstring &ioTitle, std::wstring &ioUrl);
  void OnBookmarksBarContextMenu(int x, int y);

  // Drag & Drop (Tabs & Bookmarks)
  enum class DragMode { None, Tab, Bookmark };
  DragMode dragMode_ = DragMode::None;
  bool isMouseDown_ = false;
  bool isDragging_ = false;
  POINT dragMouseDownPoint_ = {0, 0};
  POINT dragCurrentPoint_ = {0, 0};
  int dragSourceIndex_ = -1;
  int dragDropBookmarkIndex_ = -1;
  bool dragDropBookmarkIntoFolder_ = false;
  bool IsPointInSidebar(int x, int y) const {
    if (!sidebarVisible_ || isAppMode_ || y <= GetTopBarHeight()) {
      return false;
    }
    return IsSidebarOnLeft() ? (x >= 0 && x < sidebarWidth_)
                             : (x >= clientWidth_ - sidebarWidth_);
  }

  // UI Layout metrics
  std::string uiScaleSetting_ = "auto";
  float effectiveUiScale_ = 1.0f;
  void RebuildUiFonts();
  int tabStripHeight_ = 40;
  int toolbarHeight_ = 44;
  int clientWidth_ = 1200;
  int clientHeight_ = 800;

  // Zoom UI & Popup state
  HWND hwndZoomPopup_ = nullptr;
  int hoveredZoomPopupBtn_ = 0;
  double defaultZoomFactor_ = 1.0;
  double currentZoomFactor_ = 1.0;
  int currentZoomPct_ = 100;

  // Translation state (Google Translate in-page & auto-translate)
  bool autoTranslateEnabled_ = false;
  std::wstring currentTranslateTargetLang_ = L"id";
  bool isCurrentPageTranslated_ = false;
  HWND hwndTranslatePopup_ = nullptr;
  int hoveredTranslatePopupBtn_ = 0;
  bool isTranslateLangMenuOpen_ = false;
  std::wstring translateNonce_;
  std::shared_ptr<std::atomic<bool>> aliveFlag_ =
      std::make_shared<std::atomic<bool>>(true);

  // Site Info & Shields / Cookie Cleaner Popup state
  HWND hwndSiteInfoPopup_ = nullptr;
  enum class SiteInfoViewMode { Main, ClearCookies };
  SiteInfoViewMode siteInfoViewMode_ = SiteInfoViewMode::Main;
  int hoveredSiteInfoBtn_ = 0;

  // Chrome-style Permission Prompt & Firefox/Chrome Site Info state
  bool activeHostHasPermissions_ = false;
  bool isTabSearchOpen_ = false;
  HWND hwndPermissionPopup_ = nullptr;
  std::shared_ptr<IBrowserView> permPromptView_;
  std::shared_ptr<PendingPermissionRequest> currentPendingPermission_;
  std::deque<std::shared_ptr<PendingPermissionRequest>> pendingPermissionQueue_;
  uint64_t nextPermissionRequestId_ = 1;
  void PresentPermissionRequest(const std::shared_ptr<PendingPermissionRequest> &req);
  bool TryResolvePermissionFromSaved(
      const std::wstring &origin, int permissionKind,
      const std::function<void(bool allow, bool saveInProfile)> &respond);
  void AdvancePermissionQueue();
  void ClearPendingPermissionQueue();
  std::map<std::wstring, std::map<std::wstring, std::wstring>>
      sessionPermissions_;
  int hoveredPermissionBtn_ = 0; // 0: none, 1: Allow site, 2: Allow this time,
                                 // 3: Never allow, 4: Close (X)
  std::wstring detectedCameraName_ = L"USB2.0 HD UVC WebCam";
  std::wstring detectedMicrophoneName_ = L"Microphone (Default Audio Device)";

  void BringNexaFetchWindowToFront();

  // Timer IDs
  static const UINT_PTR TIMER_MEMORY_EVAL = 101;
  static const UINT_PTR TIMER_SESSION_SAVE = 102;
  static const UINT_PTR TIMER_ZOOM_POPUP_AUTO_CLOSE = 208;
  static const UINT_PTR TIMER_DOWNLOAD_AUTO_CLOSE = 209;
  static const UINT_PTR TIMER_DOWNLOAD_UI = 210;
  static const UINT_PTR TIMER_HOVER_ANIM = 211;
  static const UINT_PTR TIMER_BRING_NEXAFETCH = 212;
  static const UINT_PTR TIMER_BURN_TICK = 213;
  static const UINT_PTR TIMER_CAPTURE_SLICE = 885;
  std::function<void()> pendingCaptureSliceFn_;

  // Smooth 100 FPS Time-Delta Chrome/Firefox Animations & Cached Backbuffer
  HDC cachedBackDC_ = nullptr;
  HBITMAP cachedBackBmp_ = nullptr;
  HGDIOBJ cachedBackOldBmp_ = nullptr;
  int cachedBackW_ = 0;
  int cachedBackH_ = 0;
  void CleanupPaintBackBuffer();

  std::unordered_map<int, float> btnHoverAnim_;
  std::unordered_map<int, float> captionHoverAnim_;
  std::vector<float> tabHoverAnim_;
  std::vector<float> tabCloseHoverAnim_;
  std::vector<float> bookmarkHoverAnim_;
  std::vector<float> sidebarHoverAnim_;
  float omniboxFocusAnim_ = 0.0f;
  int tabScrollTarget_ = 0;
  float tabScrollAnim_ = 0.0f;
  float activeTabBarXAnim_ = 0.0f;
  float activeTabBarWAnim_ = 0.0f;
  bool activeTabBarAnimInit_ = false;
  float tabLoadingSpinDeg_ = 0.0f;
  ULONGLONG loadingSpinStartMs_ = 0;
  long long lastAnimQpc_ = 0;
  void StartHoverAnimation();
  void StepHoverAnimations();
  float GetBtnHoverAlpha(int btnId) const;
  float GetCaptionHoverAlpha(int btnId) const;
  float GetTabHoverAlpha(size_t idx) const;
  float GetTabCloseHoverAlpha(size_t idx) const;
  float GetBookmarkHoverAlpha(size_t idx) const;
  float GetSidebarHoverAlpha(int btnId) const;

  // Smart idle memory saver (zero impact on active web apps)
  bool isAppForeground_ = true;
  bool idleTrimApplied_ = false;
  bool isInIdleLowMemoryMode_ = false;
  std::chrono::steady_clock::time_point lastAppDeactivateTime_ = std::chrono::steady_clock::now();
  std::chrono::steady_clock::time_point lastBrowserActivityTime_ = std::chrono::steady_clock::now();
  void MarkBrowserActivity();
  void ApplyIdleMemorySaverIfEligible();
  void WakeFromIdleMemorySaver();

  // Downloads Bubble Flyout state
  HWND hwndDownloadsPopup_ = nullptr;
  HWND hwndTabPreviewPopup_ = nullptr;
  HWND hwndScreenshotToast_ = nullptr;
  HWND hwndCaptureBar_ = nullptr;
  int tabPreviewShownIdx_ = -1;
  std::shared_ptr<IBrowserView> downloadsPopupView_ = nullptr;
  bool isDownloadsPopupAutoOpened_ = false;
  bool isDownloadsPopupHovered_ = false;
  bool downloadsPopupPhysicalHoverSeen_ = false;
  bool downloadsPopupActivatedOnce_ = false;
  bool bypassForegroundCheckForTest_ = false;
  int downloadPopupAutoCloseSec_ = 5;
  bool hasUnseenCompletedDownload_ = false;
  bool downloadUiDirty_ = false;
  bool downloadUiTimerActive_ = false;
  ULONGLONG lastDownloadBroadcastTick_ = 0;
  float downloadSpinnerAngle_ = 0.0f;

  // Favicon cache (bounded LRU for low RAM) & GDI+ token
  static constexpr size_t kMaxFaviconCacheEntries = 128;
  std::unordered_map<std::wstring, FaviconCacheEntry> faviconCache_;
  uint64_t faviconUseSeq_ = 0;
  ULONG_PTR gdiplusToken_ = 0;

  // Extension tracking & cache
  std::unordered_map<std::wstring, std::filesystem::path> extensionPathCache_;
  std::unordered_set<std::wstring> sessionLoadedExtensionPaths_;

  // Dedicated Chrome-Style Extension Popup UI
  HWND hExtPopupWnd_ = nullptr;
  std::shared_ptr<IBrowserView> extPopupView_ = nullptr;
  std::wstring currentExtPopupId_ = L"";

  // Docked right-side Extension Side Panel (Chrome-style, e.g. Muse from Meta)
  bool extSidePanelOpen_ = false;
  std::shared_ptr<IBrowserView> extSidePanelView_ = nullptr;
  std::wstring extSidePanelId_;
  std::wstring extSidePanelUrl_;
  std::wstring extSidePanelTitle_;
  RECT extSidePanelCloseBtnRect_{};
  RECT extSidePanelPopoutBtnRect_{};
  int hoveredExtSidePanelBtn_ = 0;

  // Dedicated Chrome-Style Extensions Dropdown Menu (Images 2 & 3)
  HWND hwndExtensionsMenu_ = nullptr;
  std::shared_ptr<IBrowserView> extMenuView_ = nullptr;
  std::unordered_set<std::wstring> pinnedExtensionIds_;

  // Pinned extensions toolbar support
  struct PinnedExtensionItem {
    std::wstring id;
    std::wstring name;
    std::wstring popupUrl;
    HICON hIcon = nullptr;
  };
  void UpdatePinnedExtensionsCache();
  void CleanupPinnedExtensionsCache();
  void UpdateWindowIcons();
  void OnDeferredStartup();
  void LaunchNewWindow(bool isPrivate, bool isCleanIncognito, bool isTor,
                       const std::wstring &targetUrl = L"",
                       const std::string &targetProfileId = "");
  static void LaunchAdenixProcess(const std::wstring &params);
  std::vector<PinnedExtensionItem> pinnedExtensionsCache_;

  bool usingSharedEngine_ = false;
  bool isEngineInitializing_ = false;
  bool deferredStartupDone_ = false;
  bool sessionExtensionsChecked_ = false;
  bool isAnycastFallbackMode_ = false;
  std::wstring cleanIncognitoProfileName_;

  std::filesystem::path userDataDir_;
  std::vector<std::shared_ptr<IBrowserEngineAdapter>> extraFallbackEngines_;
  std::vector<std::filesystem::path> extraFallbackDirs_;
  uint64_t anycastFallbackSeq_ = 0;
  bool smartGeoAutoSwitch_ = true;
  std::string customGeoProxyUrl_;
  std::unordered_set<std::wstring> deletedDownloadIds_;

  // Lazy WebView2 / Native GDI+ New Tab state (zero cold-start & zero per-tab New Tab overhead)
  bool lazyWebViewNewTab_ = true;
  bool hasCustomWallpaper_ = false;
  bool lazyEngineInitDeferred_ = false;
  std::filesystem::path pendingEngineUserDataDir_;
  std::wstring pendingEngineExtraArgs_;
  bool burnTimerActive_ = false;
  uint32_t burnProfileSeq_ = 0;

  struct NativeSpeedDialItem {
    std::wstring title;
    std::wstring url;
    COLORREF badgeColor = RGB(59, 130, 246);
    RECT rect{};
  };
  RECT nativeNewTabSearchRect_{};
  std::vector<NativeSpeedDialItem> nativeSpeedDialItems_;
  int hoveredNativeNewTabItem_ = 0; // 0=none, 1=search pill, 100+i=speed dial i
  std::unordered_set<uint32_t> pendingViewTabIds_;
  std::unordered_set<uint32_t> failedViewTabIds_;
  RECT viewRecoveryButtonRect_{0, 0, 0, 0};
  std::vector<std::shared_ptr<IBrowserView>> backgroundDownloadViews_;
  std::wstring GetDownloadHistoryJson();
  void PushDownloadsJsonToView(const std::shared_ptr<IBrowserView> &view,
                               const std::wstring &json);
  void SyncActiveDownloadTabFlags();
  void RefreshActiveBrowserViewsSurface(bool forceRepaint);
  HMONITOR lastMonitor_ = nullptr;
  bool wasMinimized_ = false;
  std::wstring hoveredLinkStatusText_;
  std::vector<uint32_t> deferredCloseTabIds_;
  bool deferredWindowClose_ = false;
};

} // namespace adenix
#endif // _WIN32
