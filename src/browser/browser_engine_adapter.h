#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <memory>
#include <functional>
#include <filesystem>
#include "../utils/platform_compat.h"

namespace adenix {

namespace BrowsingDataKinds {
constexpr uint32_t History         = 1u << 0;
constexpr uint32_t Cookies         = 1u << 1;
constexpr uint32_t AllSite         = 1u << 2;
constexpr uint32_t DiskCache       = 1u << 3;
constexpr uint32_t DownloadHistory = 1u << 4;
constexpr uint32_t AllProfile      = 1u << 5;
}

class IBrowserView {
public:
    virtual ~IBrowserView() = default;

    virtual void Navigate(const std::wstring& url) = 0;
    virtual void GoBack() = 0;
    virtual void GoForward() = 0;
    virtual void Reload() = 0;
    virtual void ReloadBypassingCache() { Reload(); }
    virtual void Stop() = 0;

    virtual bool CanGoBack() const = 0;
    virtual bool CanGoForward() const = 0;

    // Memory management controls
    virtual bool Suspend() = 0;
    virtual bool Resume() = 0;
    virtual bool IsSuspended() const = 0;
    virtual void SetLowMemoryTarget(bool low) = 0;

    // Audio mute controls
    virtual void SetMuted(bool muted) { (void)muted; }
    virtual bool IsMuted() const { return false; }

    // Window management
    virtual void SetBounds(const RECT& bounds) = 0;
    virtual void SetVisible(bool visible) = 0;
    virtual void ForceRepaint() {}
    virtual void NotifyParentPositionChanged() = 0;
    virtual void Close() = 0;

    // Shields & Privacy controls
    virtual void SetShieldsEnabled(bool enabled) = 0;
    virtual bool IsShieldsEnabled() const = 0;
    virtual void SetOnTrackerBlocked(std::function<void(const std::wstring& trackerUrl)> callback) = 0;

    // Global keyboard accelerator hook
    virtual void SetOnAcceleratorKey(std::function<bool(UINT key, bool isCtrl, bool isShift, bool isAlt)> callback) = 0;

    // Download interception (NexaDown handoff) & live native download updates
    virtual void SetOnDownloadStarting(std::function<bool(const std::wstring& url, const std::wstring& suggestedFilename)> callback) = 0;
    virtual void SetOnDownloadStartingWithContext(
        std::function<bool(const std::wstring& url, const std::wstring& suggestedFilename,
                           const std::wstring& referrer, const std::wstring& cookies,
                           const std::wstring& userAgent)> callback) {
        (void)callback;
    }
    virtual void SetOnDownloadUpdated(std::function<void(uint64_t downloadId, bool isNewDownload, bool isCompleted)> callback) { (void)callback; }

    // Web message exchange for internal pages (adenix://history, adenix://bookmarks, adenix://extensions)
    virtual void SetOnWebMessageReceived(std::function<void(const std::wstring& messageJson)> callback) = 0;
    virtual void PostWebMessageJson(const std::wstring& messageJson) = 0;

    // Browser Extensions Management (WebView2 ICoreWebView2Profile7)
    struct BrowserExtensionItem {
        std::wstring id;
        std::wstring name;
        bool isEnabled;
        std::wstring popupUrl;
        std::wstring iconUrl;
    };
    virtual void AddExtension(const std::wstring& folderPath,
                              std::function<void(bool success, const std::wstring& extId, const std::wstring& extName, const std::wstring& error)> callback) = 0;
    virtual void GetExtensions(std::function<void(bool success, const std::vector<BrowserExtensionItem>& extensions)> callback) = 0;
    virtual void SetExtensionEnabled(const std::wstring& extId, bool enabled, std::function<void(bool success)> callback) = 0;
    virtual void RemoveExtension(const std::wstring& extId, std::function<void(bool success)> callback) = 0;

    // Focus, Zoom & DevTools
    virtual void Focus() = 0;
    virtual void ZoomIn() = 0;
    virtual void ZoomOut() = 0;
    virtual void ResetZoom() = 0;
    virtual void SetZoomFactor(double factor) = 0;
    virtual double GetZoomFactor() const = 0;
    virtual void SetOnZoomChanged(std::function<void(double factor)> callback) = 0;
    virtual void OpenDevTools() = 0;
    virtual void ShowPrintUI() = 0;
    virtual void ShowSaveAsUI() {}
    virtual void ShowFindInPage() = 0;
    virtual void FindInPage(const std::wstring& term, bool forward = true, bool matchCase = false) {
        (void)term; (void)forward; (void)matchCase;
    }
    virtual void StopFindInPage() {}
    virtual void ExecuteScript(const std::wstring& script, std::function<void(const std::wstring& resultJson)> callback = nullptr) = 0;

    // User-Agent Switcher & Header Overrides
    virtual void SetUserAgentOverride(const std::wstring& userAgent) = 0;
    virtual std::wstring GetUserAgentOverride() const = 0;

    // Viewport & Device Metrics Emulation (DevTools Protocol)
    virtual void SetDeviceMetricsOverride(int width, int height, double deviceScaleFactor, bool mobile, bool touch, int orientationAngle = 0) = 0;
    virtual void ClearDeviceMetricsOverride(std::function<void()> onCompleted = nullptr) = 0;
    virtual bool IsDeviceMetricsOverridden() const = 0;

    // Theme & Preferred Color Scheme
    virtual void SetTheme(bool isDark) = 0;

    // NexaDown / NexaFetch Integration Toggle
    virtual void SetNexaDownEnabled(bool enabled) = 0;
    virtual bool IsNexaDownEnabled() const = 0;

    // Built-in WA Privacy Blur Extension Toggle (per user profile)
    virtual void SetWhatsAppBlurEnabled(bool enabled) { (void)enabled; }
    virtual bool IsWhatsAppBlurEnabled() const { return false; }
    virtual void SetWaBlurPopupTrusted(bool trusted) { (void)trusted; }
    virtual void SetWaBlurExpectedExtensionId(const std::wstring& extId) { (void)extId; }

    // Download storage folder & Browsing Data management
    virtual void SetDefaultDownloadFolderPath(const std::wstring& folder) = 0;
    virtual bool HasActiveNativeDownload() const { return false; }
    virtual void ClearDownloadHistory(std::function<void(bool)> callback = nullptr) = 0;
    virtual void ClearBrowsingData(uint32_t dataKindsMask, int64_t sinceUnixSeconds = 0, std::function<void(bool)> callback = nullptr) {
        (void)dataKindsMask; (void)sinceUnixSeconds;
        if (callback) callback(false);
    }
    virtual void ClearCookiesForHost(const std::wstring& host, std::function<void(bool)> callback = nullptr) {
        (void)host;
        if (callback) callback(false);
    }

    // Screenshot Capture via CDP Page.captureScreenshot & PDF export
    virtual void CaptureScreenshot(std::function<void(bool success, const std::string& base64Png)> callback) = 0;
    virtual void CaptureScreenshotViewport(std::function<void(bool success, const std::string& base64Png)> callback) {
        CaptureScreenshot(std::move(callback));
    }
    virtual void CaptureScreenshotClip(int x, int y, int w, int h,
                                       std::function<void(bool success, const std::string& base64Png)> callback) {
        CaptureScreenshotClipEx(x, y, w, h, false, std::move(callback));
    }
    virtual void CaptureScreenshotClipEx(int x, int y, int w, int h, bool beyondViewport,
                                         std::function<void(bool success, const std::string& base64Png)> callback) {
        (void)x; (void)y; (void)w; (void)h; (void)beyondViewport;
        CaptureScreenshot(std::move(callback));
    }
    virtual void PrintToPdf(const std::wstring& outputPath, std::function<void(bool success)> callback = nullptr) {
        (void)outputPath;
        if (callback) callback(false);
    }

    // Security / Network / Font / Cache controls
    virtual void SetHttpsOnlyEnabled(bool enabled) { (void)enabled; }
    virtual void SetCacheDisabled(bool disabled) { (void)disabled; }
    virtual void SetNetworkThrottling(bool offline, double latencyMs, double downloadBps, double uploadBps) {
        (void)offline; (void)latencyMs; (void)downloadBps; (void)uploadBps;
    }
    virtual void SetDefaultFontSize(int px) { (void)px; }
    virtual void SetPasswordAutosaveEnabled(bool autosave, bool autosignin) {
        (void)autosave;
        (void)autosignin;
    }
    virtual void AllowHttpDowngradeHostOnce(const std::wstring& host) { (void)host; }

    // Execute arbitrary CDP method
    virtual void CallDevToolsMethod(const std::wstring& method, const std::wstring& paramsJson, std::function<void(bool success, const std::wstring& resultJson)> callback = nullptr) = 0;

    // Geo-location emulation (Timezone, Locale, Geolocation, Accept-Language via CDP)
    virtual void SetGeoEmulation(const std::string& timezoneId,
                                 const std::string& locale,
                                 const std::string& acceptLanguage,
                                 double latitude, double longitude,
                                 bool clear = false) {
        (void)timezoneId; (void)locale; (void)acceptLanguage;
        (void)latitude; (void)longitude; (void)clear;
    }

    // Advanced window & media callbacks
    virtual void* GetNativeWebViewHandle() { return nullptr; }
    virtual void SetOnCreatePopupTab(std::function<void(const std::wstring& targetUrl, std::function<void(std::shared_ptr<IBrowserView>)> onReady)> callback) {
        (void)callback;
    }
    virtual void SetTrackingPreventionLevel(int level) { (void)level; }
    virtual void SetOnNewWindowRequested(std::function<void(const std::wstring& targetUrl)> callback) = 0;
    virtual void SetOnOpenLinkInNewTab(std::function<void(const std::wstring& targetUrl)> callback) = 0;
    virtual void SetOnOpenLinkInNewWindow(std::function<void(const std::wstring& targetUrl)> callback) = 0;
    virtual void SetOnOpenLinkInNewPrivateWindow(std::function<void(const std::wstring& targetUrl)> callback) = 0;
    virtual void SetOnFullScreenChanged(std::function<void(bool isFullScreen)> callback) = 0;
    virtual void SetOnAudioStateChanged(std::function<void(bool isPlaying)> callback) = 0;
    virtual void SetOnTranslatePage(std::function<void(const std::wstring& targetLang)> callback) = 0;
    virtual void SetOnPermissionRequested(std::function<void(const std::wstring& origin, int permissionKind, std::function<void(bool allow, bool saveInProfile)> respond)> callback) = 0;
    virtual void SetOnBasicAuthenticationRequested(std::function<void(const std::wstring& uri, const std::wstring& challenge, std::function<void(const std::wstring& user, const std::wstring& pass, bool cancel)> respond)> callback) = 0;
    virtual void SetOnStatusBarTextChanged(std::function<void(const std::wstring& text)> callback) { (void)callback; }
    virtual void SetOnWindowCloseRequested(std::function<void()> callback) { (void)callback; }

    // Callbacks
    virtual void SetOnNavigationStarting(std::function<void(const std::wstring& url)> callback) = 0;
    virtual void SetOnNavigationCompleted(std::function<void(bool success, int httpStatusCode)> callback) = 0;
    virtual void SetOnTitleChanged(std::function<void(const std::wstring& title)> callback) = 0;
    virtual void SetOnSourceChanged(std::function<void(const std::wstring& url)> callback) = 0;
    virtual void SetOnLoadingChanged(std::function<void(bool isLoading)> callback) = 0;
    virtual void SetOnFaviconReceived(std::function<void(const std::wstring& pageUrl, const std::vector<uint8_t>& pngBytes)> callback) = 0;

    struct NavHistoryItem {
        int offset = 0; // negative for back (-1, -2, ...), positive for forward (+1, +2, ...)
        std::wstring title;
        std::wstring url;
    };

    virtual std::vector<NavHistoryItem> GetBackForwardHistory(bool /*forward*/, int /*maxItems*/ = 12) const { return {}; }
    virtual void GoToHistoryOffset(int /*offset*/) {}
    virtual void SetPasswordCaptureNonce(const std::wstring& /*nonce*/) {}
    virtual void SetOnRelatedViewCreated(std::function<void(std::shared_ptr<IBrowserView>, const std::wstring&)> /*callback*/) {}

    virtual std::wstring GetCurrentUrl() const = 0;
    virtual std::wstring GetCurrentTitle() const = 0;
    virtual bool WasLastWebMessageTrustedInternal() const { return false; }
    virtual bool IsPrivateOrProxyContext() const { return false; }
    virtual void SetDeleteProfileOnClose(bool /*del*/) {}
};

struct EngineProcessInfo {
    uint32_t pid = 0;
    int kind = -1; // 0=Browser, 1=Renderer, 2=Utility, 3=SandboxHelper, 4=Gpu, 5=PpapiPlugin, 6=PpapiBroker
};

class IBrowserEngineAdapter {
public:
    virtual ~IBrowserEngineAdapter() = default;

    virtual bool Initialize(const std::filesystem::path& userDataDir,
                            std::function<void(bool success)> onInitComplete,
                            const std::wstring& extraBrowserArgs = L"") = 0;
    virtual bool IsInitialized() const = 0;

    virtual void CreateBrowserView(HWND parentWindow,
                                   const std::filesystem::path& profileDir,
                                   const std::wstring& initialUrl,
                                   std::function<void(std::shared_ptr<IBrowserView>)> onViewCreated,
                                   bool isPrivate = false,
                                   bool isCleanIncognito = false,
                                   const std::wstring& customProfileName = L"") = 0;

    virtual void Shutdown() = 0;
    virtual std::wstring GetEngineVersion() const = 0;
    virtual void SetOnBrowserProcessExited(std::function<void()> callback) { (void)callback; }
    virtual void SetNetworkProxy(const std::string& /*proxyUri*/) {}
    virtual void SetTorProxyUri(const std::string& /*socksUri*/) {}
    virtual std::vector<EngineProcessInfo> GetEngineProcessInfos() const { return {}; }
};

// Factory function
std::unique_ptr<IBrowserEngineAdapter> CreateDefaultBrowserEngine();

} // namespace adenix
