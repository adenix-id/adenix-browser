#pragma once

#include "../browser/browser_engine_adapter.h"
#include "../memory/memory_manager.h"
#include "../tabs/tab_manager.h"
#include "../utils/platform_compat.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

typedef struct _GtkWidget GtkWidget;
typedef struct _GtkCssProvider GtkCssProvider;
typedef struct _GtkListBox GtkListBox;
typedef struct _GdkPixbuf GdkPixbuf;
typedef struct _cairo cairo_t;

namespace adenix {

enum class AppTheme { Dark, Light };

enum class UiStyle { Helium, Chrome, Firefox, Edge, Safari, Adenix };
enum class ColorPreset { Midnight, Slate, Ocean, Emerald, Rose, Amber };

struct RgbColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

struct ThemeColors {
    RgbColor bgDark;
    RgbColor bgToolbar;
    RgbColor bgTabActive;
    RgbColor bgTabInactive;
    RgbColor bgOmnibox;
    RgbColor bgHover;
    RgbColor textMain;
    RgbColor textSub;
    RgbColor accent;
    RgbColor accentPurple;
    RgbColor shieldsGreen;
    RgbColor border;
    RgbColor ramBadge;
};

struct OmniboxSuggestion {
    enum class Type { History, Bookmark, Search, Tab, ClosedTab, Calculator };
    Type type = Type::History;
    std::wstring title;
    std::wstring url;
    uint32_t tabId = 0;
};

class MainWindow {
public:
    explicit MainWindow(void* instanceHandle = nullptr);
    ~MainWindow();

    bool Create(int width = 1280, int height = 840);
    void Show(int nCmdShow = 1);
    void CloseWindow();
    void ToggleMaximize();

    void SetSharedEngineAdapter(std::shared_ptr<IBrowserEngineAdapter> adapter);
    std::shared_ptr<IBrowserEngineAdapter> GetEngineAdapter() const { return engineAdapter_; }
    HWND GetHwnd() const { return window_; }
    TabManager* GetTabManager() const { return tabManager_.get(); }

    void SetTheme(AppTheme theme);
    void ToggleTheme();
    AppTheme GetTheme() const { return currentTheme_; }
    void SetUiStyle(UiStyle style, bool persist = true);
    UiStyle GetUiStyle() const { return uiStyle_; }
    void SetColorPreset(ColorPreset preset, bool persist = true);
    ColorPreset GetColorPreset() const { return colorPreset_; }
    void ToggleVerticalTabsPane();
    void SetVerticalTabsOnLeft(bool onLeft, bool persist = true);
    void SetCompactMode(bool compact, bool persist = true);
    bool IsVerticalTabsMode() const { return verticalTabsMode_; }
    bool IsVerticalTabsOnLeft() const { return verticalTabsOnLeft_; }
    bool IsCompactMode() const { return compactMode_; }
    bool ShouldShowToolbarBadges() const;
    static std::string UiStyleToString(UiStyle s);
    static UiStyle StringToUiStyle(const std::string& str);
    static std::string ColorPresetToString(ColorPreset p);
    static ColorPreset StringToColorPreset(const std::string& str);
    void SetLanguage(const std::string& lang);
    std::string GetLanguage() const { return currentLanguage_; }

    void NavigateCurrentTab(const std::wstring& input);
    void SetAddressBarText(const std::wstring& text);
    void UpdateMemoryBadge();

    // Tab actions
    void CreateNewTab(const std::wstring& url = L"adenix://newtab",
                      bool activate = true,
                      const std::wstring& title = L"");
    void CloseCurrentTab();
    void CloseTabByIndex(int index);
    void NextTab();
    void PreviousTab();
    void FocusAddressBar();
    void ReloadCurrentTab(bool bypassCache = false);
    void RestoreRecentlyClosedTab();

    // Context menu, hibernation, split view, chrome features
    void HibernateTab(size_t tabIndex);
    void CloseOtherTabs(size_t keepTabIndex);
    void CloseTabsToRight(size_t fromTabIndex);
    void ToggleMuteTab(size_t tabIndex);
    void ToggleSplitViewWithTab(uint32_t tabId);
    bool IsSplitViewActive() const;
    std::shared_ptr<TabModel> GetActiveSplitTab() const;

    void ShowTabSearchDialog();
    bool ShowTabGroupDialog(std::wstring& ioTitle, uint32_t& ioColorRgb);
    void ShowTaskManagerDialog();
    void ShowQrCodeDialog(const std::wstring& url = L"");
    void ShowReadingListDialog();
    void AddActiveTabToReadingList(const std::wstring& customTitle = L"",
                                   const std::wstring& customUrl = L"");
    void InstallCurrentSiteAsApp();
    static bool TryEvaluateMathExpression(const std::wstring& expr, std::wstring& outFormatted);

    // Accelerators, downloads & web messages
    bool HandleAcceleratorKey(UINT key, bool isCtrl, bool isShift, bool isAlt);
    bool HandleDownloadStarting(const std::wstring& url,
                                const std::wstring& suggestedFilename,
                                const std::wstring& viewReferrer = L"",
                                const std::wstring& cookies = L"",
                                const std::wstring& userAgent = L"");
    void OnDownloadUpdated(uint64_t downloadId, bool isNewDownload, bool isCompleted);
    void HandleWebMessage(const std::wstring& jsonMessage, std::shared_ptr<IBrowserView> view);

    // Shields, Sidebar, Modes, Profiles
    void ToggleShields();
    bool IsShieldsUp() const { return shieldsUp_; }
    int GetBlockedTrackersCount() const { return blockedTrackersCount_; }

    void ToggleSidebar();
    void TogglePrivateMode();
    void SetPrivateMode(bool privateMode);
    bool IsPrivateMode() const { return isPrivateMode_; }
    void SetCleanIncognitoMode(bool cleanMode);
    bool IsCleanIncognitoMode() const { return isCleanIncognitoMode_; }
    void SetActiveProfileId(const std::string& profileId);
    std::string GetActiveProfileId() const { return activeProfileId_; }
    bool CreateDesktopShortcutForProfile(const std::string& profileId,
                                         std::filesystem::path* outPath = nullptr);
    void SetUserDataDir(const std::filesystem::path& userDataDir) { userDataDir_ = userDataDir; }
    void SetTorMode(bool torMode);
    bool IsTorMode() const { return isTorMode_; }
    void SetTorEnabled(bool enabled);
    bool IsTorEnabled() const { return isTorEnabled_; }
    void SetAppMode(bool appMode) {
        isAppMode_ = appMode;
        if (appMode) bookmarksBarVisible_ = false;
    }
    bool IsAppMode() const { return isAppMode_; }
    void SetInitialUrl(const std::wstring& url) { initialUrl_ = url; }
    std::wstring GetInitialUrl() const { return initialUrl_; }

    // Bookmarks, Zoom, Translate, Viewport, UA, Extensions, Updates
    void ToggleBookmarkActiveTab();
    void ToggleBookmarksBar();
    void SetBookmarksBarVisible(bool visible);
    bool IsBookmarksBarVisible() const { return bookmarksBarVisible_; }
    void ZoomIn();
    void ZoomOut();
    void ResetZoom();
    int GetCurrentZoomPercent() const;

    void TranslateTab(std::shared_ptr<TabModel> tab, const std::wstring& targetLang);
    void TranslateCurrentPage(const std::wstring& targetLang);
    void RestoreOriginalPage();

    void ApplyViewportPreset(int presetIdx);
    void RotateViewport();
    void ResetViewport();
    void CaptureFullPageScreenshot();
    void CaptureVisibleViewportScreenshot();
    void CaptureUntilCurrentScrollScreenshot();
    void OpenHelpPage();
    void ShowFloatingCaptureBar();
    void HideFloatingCaptureBar();
    void ExportCurrentPageToPdf();
    std::wstring GetDefaultScreenshotFolderPath() const;
    void SetScreenshotFolderPath(const std::wstring& folder);
    void ToggleWaBlur(bool enable);
    bool IsWaBlurEnabled() const { return waBlurEnabled_; }
    void RefreshWaBlurOnAllTabs();
    void SetUserAgentProfile(int profileIdx);
    void ToggleFullScreen();
    void SetFullScreen(bool isFull);
    void ToggleReaderMode();
    void TogglePictureInPicture();
    void ViewCurrentPageSource();
    void PromptOpenLocalFile();
    void CheckForUpdates(bool isManual = true);
    void ShowAboutDialog();

    void LaunchNexaFetchApp();
    std::wstring GetNexaFetchExePath();
    std::wstring GetDefaultDownloadFolderPath();
    void SetDownloadFolderPath(const std::wstring& folder);

    std::vector<IBrowserView::BrowserExtensionItem> GetCleanInstalledExtensions();
    void RefreshExtensionsList(std::shared_ptr<IBrowserView> view);

    // Popups & Menus (anchorRect optional in chromeCanvas coordinates)
    void ShowAppMenu(const RECT* anchorRect = nullptr);
    void ShowSiteInfoPopup(const RECT* anchorRect = nullptr);
    void ShowZoomPopup(const RECT* anchorRect = nullptr);
    void ShowTranslatePopup(const RECT* anchorRect = nullptr);
    void ShowDownloadsPopup(const RECT* anchorRect = nullptr);
    void ShowExtensionsMenu(const RECT* anchorRect = nullptr);
    void ShowDnsVpnPopup(const RECT* anchorRect = nullptr);
    void ShowLocationMenu(const RECT* anchorRect = nullptr);
    void ShowViewportMenu(const RECT* anchorRect = nullptr);
    void ShowUserAgentMenu(const RECT* anchorRect = nullptr);
    void ShowProfileMenu(const RECT* anchorRect = nullptr);
    void ShowFindBar();
    void HideFindBar();

    // Permissions & Auth
    void HandlePermissionRequested(const std::wstring& origin, int permissionKind,
                                   std::function<void(bool allow, bool saveInProfile)> respond);
    void ShowAuthDialog(const std::wstring& uri, const std::wstring& challenge,
                        std::function<void(const std::wstring& user, const std::wstring& pass, bool cancel)> respond);

    static void LaunchAdenixProcess(const std::vector<std::string>& args);

private:
    struct TabLayoutInfo {
        int tabWidth = 190;
        int tabHeight = 34;
        int tabTop = 5;
        int tabBottom = 39;
        bool isOverflow = false;
        int viewportLeft = 42;
        int viewportRight = 0;
        RECT scrollLeftBtnRect = {0, 0, 0, 0};
        RECT scrollRightBtnRect = {0, 0, 0, 0};
        RECT tabSearchBtnRect = {0, 0, 0, 0};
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

    struct BookmarkBarItem {
        int64_t id = 0;
        std::wstring title;
        std::wstring url;
        bool isFolder = false;
        RECT rect = {0, 0, 0, 0};
    };

    int GetTopBarHeight() const {
        if (isAppMode_) return 42;
        return tabStripHeight_ + toolbarHeight_ + (bookmarksBarVisible_ ? bookmarksBarHeight_ : 0);
    }
    int GetOmniboxWidth() const {
        int extraRightWidth = ShouldShowToolbarBadges() ? 524 : 264;
        return std::max(220, clientWidth_ - extraRightWidth - 160);
    }
    int GetOmniboxRight() const { return 160 + GetOmniboxWidth(); }
    void UpdateChromeMetrics();
    void ApplyVerticalTabsPlacement();

    TabLayoutInfo GetTabLayoutInfo(int curW) const;
    std::vector<TabStripVisualItem> ComputeTabStripVisualItems(const TabLayoutInfo& layout) const;
    void EnsureActiveTabVisible();

    // Custom Cairo rendering (pixel-exact match to Windows MainWindow)
    void ApplyActiveThemePalette();
    void ApplyThemeCss();
    void BuildUi();
    void LayoutTopChrome();
    void QueueChromeRedraw();
    void DrawChromeCanvas(cairo_t* cr, int width, int height);
    void RenderTabStripCairo(cairo_t* cr, int width);
    void RenderToolbarCairo(cairo_t* cr, int width);
    void RenderShieldsBadgeCairo(cairo_t* cr, const RECT& rect);
    void RenderVpnBadgeCairo(cairo_t* cr, const RECT& rect);
    void RenderLocationBadgeCairo(cairo_t* cr, const RECT& rect);
    void RenderBookmarksBarCairo(cairo_t* cr, int width);
    void RenderSidebarCairo(cairo_t* cr, int width, int height);
    void RenderVerticalTabsCairo(cairo_t* cr, int width, int height);
    void OnVerticalTabsMouseMove(int x, int y);
    void OnVerticalTabsClick(int x, int y, unsigned int button);
    void OnVerticalTabsScroll(double deltaY);

    // Chrome hit-testing & mouse interaction
    void OnChromeMouseMove(int x, int y);
    void OnChromeMouseLeave();
    bool OnChromeButtonPress(int x, int y, unsigned int button, unsigned int clickType, uint32_t eventTime, double rootX, double rootY);
    bool OnChromeButtonRelease(int x, int y, unsigned int button);
    void OnChromeToolbarClick(int x, int y);
    void OnChromeTabClick(int x, int y, unsigned int button);
    void OnChromeBookmarkClick(int x, int y, unsigned int button);
    void OnSidebarMouseMove(int x, int y);
    void OnSidebarClick(int x, int y);
    bool IsOverInteractiveTabArea(int x, int y) const;

    // 60 FPS smooth hover & focus animations
    void StartHoverAnimation();
    bool StepHoverAnimations();
    float GetBtnHoverAlpha(int btnId) const;
    float GetCaptionHoverAlpha(int btnId) const;
    float GetTabHoverAlpha(size_t idx) const;
    float GetBookmarkHoverAlpha(size_t idx) const;

    // Legacy compatibility helpers
    void RebuildTabStrip();
    void RebuildBookmarksBar();
    void UpdateToolbarState();
    void UpdateOsWindowTitle();
    void ApplyLocalizedChromeTexts();
    void AttachViewForActiveTab();
    void EnsureTabViewMounted(std::shared_ptr<TabModel> tab);
    void WireViewCallbacks(std::shared_ptr<TabModel> tab, std::shared_ptr<IBrowserView> view);
    void ShowTabContextMenu(size_t tabIndex, const RECT& anchorRect);
    void ShowEmptyTabStripContextMenu(int x, int y);
    void ShowBackHistoryMenu(const RECT& anchorRect);
    void ShowForwardHistoryMenu(const RECT& anchorRect);
    void ShowBookmarkPromptPopup(const RECT* anchorRect = nullptr);
    void ShowSavePasswordPrompt(const std::wstring& origin, const std::wstring& username, const std::wstring& password);
    void SendExtensionsMenuData(std::shared_ptr<IBrowserView> view);
    void CreateRelatedPopupTab(std::shared_ptr<IBrowserView> popupView, const std::wstring& url);
    void TryAutofillSavedPassword(std::shared_ptr<IBrowserView> view, const std::wstring& pageUrl);
    void SaveGeoSiteRule(const std::wstring& host, const std::string& countryCode);
    std::string LookupGeoSiteRule(const std::wstring& host) const;
    void RemoveGeoSiteRule(const std::wstring& host);
    void ShowBookmarkFolderMenu(int64_t folderId, const RECT& anchorRect);
    void ShowBookmarkOverflowMenu(const RECT& anchorRect);
    void ShowBookmarkItemContextMenu(int64_t bmId, const std::wstring& title, const std::wstring& url, bool isFolder, const RECT& anchorRect);
    bool ShowBookmarkEditDialog(bool isFolder, bool isEdit, std::wstring& ioTitle, std::wstring& ioUrl);
    std::wstring ShowPasswordPromptDialog(const std::wstring& title, const std::wstring& message, bool* outAccepted = nullptr);

    void UpdateOmniboxSuggestions(const std::wstring& query);
    void HideOmniboxSuggestions();
    void ExecuteOmniboxSuggestion(int index);

    void BroadcastDownloadsUpdate();
    void BroadcastDownloadsUpdateThrottled(bool force = false);
    std::wstring GetDownloadHistoryJson();
    std::string LocUtf8(const std::string& key, const std::string& fallback) const;
    void SaveCapturedPngResult(const std::vector<uint8_t>& pngBytes, const std::string& suffix);
    void CaptureStitchedScrollRange(bool fullDocument);
    std::wstring GetFaviconDataUriForUrl(const std::wstring& url);
    void OnFaviconReceived(const std::wstring& pageUrl, const std::vector<uint8_t>& pngBytes);
    GdkPixbuf* GetFaviconPixbufForUrl(const std::wstring& url);
    GdkPixbuf* EnsureProfileAvatarPixbuf();
    static std::wstring GetHostFromUrl(const std::wstring& url);
    static std::wstring GetOriginKeyFromUrl(const std::wstring& url);

    void RunTranslateWorker(std::weak_ptr<TabModel> weakTab,
                            std::weak_ptr<IBrowserView> weakView,
                            uint64_t gen,
                            const std::wstring& targetLang,
                            std::vector<std::wstring> texts,
                            int startIdx,
                            bool isDynamic);

    void SwitchTabGeoCountry(std::shared_ptr<TabModel> tab, const std::string& countryCode);
    void ApplyNetworkRoutingState();
    void LaunchProfileWindow(const std::string& profileId, const std::wstring& initialUrl = L"");
    void LaunchNewWindow(bool isPrivate, bool isCleanIncognito, bool isTor,
                         const std::wstring& targetUrl = L"", const std::string& targetProfileId = "");
    void ShowExtensionPopup(const std::wstring& extId, const std::wstring& popupUrl, const RECT* anchorRect = nullptr);
    void SaveCurrentSession();

    // Core state & dynamic geometry constants
    int tabStripHeight_ = 44;
    int toolbarHeight_ = 52;
    int bookmarksBarHeight_ = 34;
    const int sidebarWidth_ = 48;
    const int verticalTabsWidth_ = 228;
    int clientWidth_ = 1280;
    int clientHeight_ = 840;
    bool isMaximized_ = false;

    AppTheme currentTheme_ = AppTheme::Dark;
    UiStyle uiStyle_ = UiStyle::Helium;
    ColorPreset colorPreset_ = ColorPreset::Midnight;
    ThemeColors colors_{};
    std::string currentLanguage_ = "id-ID";
    bool verticalTabsMode_ = false;
    bool verticalTabsOnLeft_ = true;
    bool compactMode_ = false;
    int toolbarBadgesPref_ = -1; // -1 = auto, 0 = hidden, 1 = always
    bool httpsOnlyMode_ = false;
    int pageFontSizePx_ = 16;
    bool confirmCloseMultipleTabs_ = false;
    bool waBlurEnabled_ = false;
    std::string activeProfileId_ = "default";
    std::filesystem::path userDataDir_;
    std::wstring initialUrl_;

    bool isPrivateMode_ = false;
    bool isCleanIncognitoMode_ = false;
    bool isTorMode_ = false;
    bool isTorEnabled_ = false;
    bool isAppMode_ = false;
    bool isFullScreen_ = false;
    bool sidebarVisible_ = false;
    bool bookmarksBarVisible_ = true;
    bool shieldsUp_ = true;
    int blockedTrackersCount_ = 18;
    bool isNexaDownEnabled_ = true;
    bool secureDnsEnabled_ = true;
    int currentDnsProvider_ = 0;
    int trackingPreventionLevel_ = 1;
    bool clearCookiesOnExit_ = false;
    bool autoTranslateEnabled_ = false;
    std::wstring currentTranslateTargetLang_ = L"id";
    bool isCurrentPageTranslated_ = false;
    std::wstring translateNonce_;
    std::wstring passwordNonce_;
    std::string activeGeoCountry_ = "direct";
    uint32_t splitTabId_ = 0;
    bool usingSharedEngine_ = false;
    bool programmaticUrlChange_ = false;
    double defaultZoomFactor_ = 1.0;
    double currentZoomFactor_ = 1.0;
    int currentZoomPct_ = 100;
    float downloadSpinnerAngle_ = 0.0f;

    // Hover & animation state (exact parity with Windows)
    int hoveredTab_ = -1;
    bool hoveredTabClose_ = false;
    int hoveredBtn_ = 0;
    int hoveredCaptionBtn_ = 0;
    int hoveredScrollBtn_ = 0;
    int hoveredSidebarBtn_ = 0;
    int hoveredBookmarkBarIndex_ = -1;
    uint32_t hoveredGroupId_ = 0;
    int tabScrollOffset_ = 0;

    std::unordered_map<int, float> btnHoverAnim_;
    std::unordered_map<int, float> captionHoverAnim_;
    std::vector<float> tabHoverAnim_;
    std::vector<float> bookmarkHoverAnim_;
    float omniboxFocusAnim_ = 0.0f;
    unsigned int hoverAnimTimerId_ = 0;

    // Tab drag reorder & frameless titlebar drag/double-click state
    bool isTabMouseDown_ = false;
    bool isTabDragging_ = false;
    int tabDragStartX_ = 0;
    int tabDragStartY_ = 0;
    int tabDragSourceIdx_ = -1;
    bool pendingWindowDrag_ = false;
    int dragStartX_ = 0;
    int dragStartY_ = 0;
    double dragStartRootX_ = 0.0;
    double dragStartRootY_ = 0.0;
    uint32_t dragStartTime_ = 0;
    uint32_t lastTitlebarClickTime_ = 0;
    int lastTitlebarClickX_ = 0;
    int lastTitlebarClickY_ = 0;

    // Bookmarks bar state
    std::vector<BookmarkBarItem> bookmarkBarItems_;
    bool hasBookmarkOverflow_ = false;
    int firstBookmarkOverflowIndex_ = -1;
    RECT bookmarkBarOverflowRect_ = {0, 0, 0, 0};

    std::unique_ptr<TabManager> tabManager_;
    std::unique_ptr<MemoryManager> memoryManager_;
    std::shared_ptr<IBrowserEngineAdapter> engineAdapter_;
    std::weak_ptr<IBrowserView> activeDownloadsPopupView_;
    std::shared_ptr<std::atomic<bool>> aliveFlag_ = std::make_shared<std::atomic<bool>>(true);

    std::unordered_set<std::wstring> bookmarkedUrlsCache_;
    std::unordered_set<std::wstring> deletedDownloadIds_;
    std::unordered_set<std::wstring> pinnedExtensionIds_;
    std::unordered_map<std::wstring, std::vector<uint8_t>> faviconBytesCache_;
    std::unordered_map<std::wstring, GdkPixbuf*> faviconPixbufCache_;
    GdkPixbuf* profileAvatarPixbuf_ = nullptr;
    std::string cachedProfileAvatarKey_;

    std::vector<OmniboxSuggestion> omniboxSuggestions_;
    int selectedSuggestionIdx_ = -1;
    bool hasUnseenCompletedDownload_ = false;
    int verticalTabScrollOffset_ = 0;
    int hoveredVerticalTab_ = -1;
    bool hoveredVerticalTabClose_ = false;
    std::chrono::steady_clock::time_point lastDownloadsBroadcast_{};
    bool downloadsPopupInteracted_ = false;
    GtkWidget* activeDownloadsPopover_ = nullptr;
    unsigned int downloadsAutoCloseTimerId_ = 0;

    // GTK3 Widgets (Frameless + Custom Cairo Chrome)
    GtkWidget* window_ = nullptr;
    GtkCssProvider* cssProvider_ = nullptr;
    GtkWidget* rootVBox_ = nullptr;
    GtkWidget* topChromeOverlay_ = nullptr;
    GtkWidget* chromeCanvas_ = nullptr;
    GtkWidget* addressEntry_ = nullptr;
    GtkWidget* captureHudBox_ = nullptr;
    GtkWidget* captureHudLabel_ = nullptr;
    unsigned int captureHudTimerId_ = 0;
    std::atomic<bool> captureInProgress_{false};

    GtkWidget* viewportStudioBar_ = nullptr;
    GtkWidget* viewportStudioLabel_ = nullptr;
    GtkWidget* studioDeviceBtn_ = nullptr;
    GtkWidget* studioRotateBtn_ = nullptr;
    GtkWidget* findBarBox_ = nullptr;
    GtkWidget* findLabel_ = nullptr;
    GtkWidget* findEntry_ = nullptr;
    GtkWidget* findMatchCaseCheck_ = nullptr;

    GtkWidget* bodyHBox_ = nullptr;
    GtkWidget* verticalTabsCanvas_ = nullptr;
    GtkWidget* sidebarCanvas_ = nullptr;
    GtkWidget* contentOverlay_ = nullptr;
    GtkWidget* webViewHost_ = nullptr;
    GtkWidget* tabNotebook_ = nullptr;
    GtkWidget* statusOverlayLabel_ = nullptr;

    GtkWidget* suggestionsPopover_ = nullptr;
    GtkWidget* suggestionsListBox_ = nullptr;

    unsigned int memoryTimerId_ = 0;
    unsigned int sessionTimerId_ = 0;
    unsigned int omniboxDebounceTimerId_ = 0;
    std::wstring pendingOmniboxQuery_;
    std::wstring lastRecordedHistoryUrl_;
    int lastLayoutW_ = -1;
    int lastLayoutH_ = -1;
    int lastLayoutAddrW_ = -1;
    bool lastLayoutAppMode_ = false;
    bool lastLayoutFullScreen_ = false;
};

} // namespace adenix
