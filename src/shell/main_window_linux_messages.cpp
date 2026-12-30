#ifndef _WIN32

#include "main_window_linux.h"

#include "../downloads/download_accelerator_linux.h"
#include "../downloads/download_manager.h"
#include "../localization/localization_manager.h"
#include "../profiles/browser_importer.h"
#include "../profiles/profile_manager.h"
#include "../profiles/profile_shortcut.h"
#include "../storage/database_manager.h"
#include "../tor/tor_manager.h"
#include "../translate/page_translator.h"
#include "../utils/platform_utils.h"

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <regex>
#include <sstream>

namespace adenix {

namespace {

std::wstring EscapeJson(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
            case L'"': out += L"\\\""; break;
            case L'\\': out += L"\\\\"; break;
            case L'\b': out += L"\\b"; break;
            case L'\f': out += L"\\f"; break;
            case L'\n': out += L"\\n"; break;
            case L'\r': out += L"\\r"; break;
            case L'\t': out += L"\\t"; break;
            default:
                if (c < 0x20) {
                    wchar_t buf[8];
                    swprintf(buf, 8, L"\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    return out;
}

std::wstring GetJsonVal(const std::wstring& json, const std::wstring& key) {
    std::wstring needle = L"\"" + key + L"\"";
    size_t pos = json.find(needle);
    if (pos == std::wstring::npos) return L"";
    pos = json.find(L':', pos + needle.size());
    if (pos == std::wstring::npos) return L"";
    ++pos;
    while (pos < json.size() && (json[pos] == L' ' || json[pos] == L'\t' || json[pos] == L'\r' || json[pos] == L'\n')) ++pos;
    if (pos >= json.size()) return L"";

    if (json[pos] == L'"') {
        ++pos;
        std::wstring out;
        while (pos < json.size()) {
            wchar_t c = json[pos++];
            if (c == L'"') break;
            if (c == L'\\' && pos < json.size()) {
                wchar_t esc = json[pos++];
                switch (esc) {
                    case L'"': out.push_back(L'"'); break;
                    case L'\\': out.push_back(L'\\'); break;
                    case L'/': out.push_back(L'/'); break;
                    case L'n': out.push_back(L'\n'); break;
                    case L'r': out.push_back(L'\r'); break;
                    case L't': out.push_back(L'\t'); break;
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    if (json[pos] == L'[' || json[pos] == L'{') {
        wchar_t open = json[pos];
        wchar_t close = (open == L'[') ? L']' : L'}';
        size_t start = pos;
        int depth = 0;
        bool inStr = false, esc = false;
        while (pos < json.size()) {
            wchar_t c = json[pos++];
            if (esc) { esc = false; continue; }
            if (c == L'\\' && inStr) { esc = true; continue; }
            if (c == L'"') { inStr = !inStr; continue; }
            if (!inStr) {
                if (c == open) ++depth;
                else if (c == close) {
                    --depth;
                    if (depth == 0) return json.substr(start, pos - start);
                }
            }
        }
        return L"";
    }

    size_t start = pos;
    while (pos < json.size() && json[pos] != L',' && json[pos] != L'}' && json[pos] != L']' &&
           json[pos] != L' ' && json[pos] != L'\t' && json[pos] != L'\r' && json[pos] != L'\n') {
        ++pos;
    }
    return json.substr(start, pos - start);
}

std::wstring PickFolderDialog(GtkWidget* parent, const char* title, bool isIndo = true) {
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        title, GTK_WINDOW(parent), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL,
        isIndo ? "_Pilih" : "_Select", GTK_RESPONSE_ACCEPT, nullptr);
    std::wstring res;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (fn) {
            res = platform::Utf8ToWide(fn);
            g_free(fn);
        }
    }
    gtk_widget_destroy(dlg);
    return res;
}

std::wstring PickFileDialog(GtkWidget* parent, const char* title, bool save, const char* defaultName = nullptr, bool isIndo = true) {
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        title, GTK_WINDOW(parent),
        save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
        isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL,
        save ? (isIndo ? "_Simpan" : "_Save") : (isIndo ? "_Pilih" : "_Open"), GTK_RESPONSE_ACCEPT, nullptr);
    if (save && defaultName) {
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), defaultName);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    }
    std::wstring res;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (fn) {
            res = platform::Utf8ToWide(fn);
            g_free(fn);
        }
    }
    gtk_widget_destroy(dlg);
    return res;
}

bool ExtractZipArchive(const std::filesystem::path& zipPath, const std::filesystem::path& destDir) {
    std::error_code ec;
    std::filesystem::create_directories(destDir, ec);
    pid_t pid = ::fork();
    if (pid == 0) {
        std::string z = zipPath.string();
        std::string d = destDir.string();
        char* const argv[] = {
            const_cast<char*>("unzip"),
            const_cast<char*>("-oq"),
            const_cast<char*>(z.c_str()),
            const_cast<char*>("-d"),
            const_cast<char*>(d.c_str()),
            nullptr
        };
        ::execvp("unzip", argv);
        ::_exit(127);
    }
    if (pid < 0) return false;
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) && (WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == 1);
}

std::filesystem::path FindManifestDir(const std::filesystem::path& root) {
    std::error_code ec;
    if (std::filesystem::exists(root / "manifest.json", ec)) return root;
    for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
        if (it->is_regular_file(ec) && it->path().filename() == "manifest.json") {
            return it->path().parent_path();
        }
    }
    return {};
}

} // namespace

std::vector<IBrowserView::BrowserExtensionItem> MainWindow::GetCleanInstalledExtensions() {
    std::vector<IBrowserView::BrowserExtensionItem> out;
    auto active = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    auto view = active ? active->GetBrowserView() : nullptr;
    if (view) {
        view->GetExtensions([&](bool ok, const std::vector<IBrowserView::BrowserExtensionItem>& list) {
            if (ok) out = list;
        });
    }
    if (out.empty()) {
        IBrowserView::BrowserExtensionItem nexa;
        nexa.id = L"nexafetch";
        nexa.name = L"NexaFetch Download Manager";
        nexa.isEnabled = isNexaDownEnabled_;
        nexa.popupUrl = L"adenix-ext://nexafetch/popup.html";
        nexa.iconUrl = L"adenix-ext://nexafetch/icons/icon-48.png";
        out.push_back(nexa);
    }
    return out;
}

void MainWindow::RefreshExtensionsList(std::shared_ptr<IBrowserView> view) {
    if (!view) return;
    auto exts = GetCleanInstalledExtensions();
    std::wostringstream oss;
    oss << L"{\"type\":\"installedExtensionsResult\",\"nexadownEnabled\":"
        << (isNexaDownEnabled_ ? L"true" : L"false")
        << L",\"waBlurEnabled\":" << (waBlurEnabled_ ? L"true" : L"false")
        << L",\"extensions\":[";
    for (size_t i = 0; i < exts.size(); ++i) {
        if (i > 0) oss << L",";
        bool pinned = pinnedExtensionIds_.count(exts[i].id) > 0;
        bool isEn = (exts[i].id == L"wa_privacy_blur") ? waBlurEnabled_
                  : ((exts[i].id == L"nexafetch") ? isNexaDownEnabled_ : exts[i].isEnabled);
        oss << L"{\"id\":\"" << EscapeJson(exts[i].id)
            << L"\",\"name\":\"" << EscapeJson(exts[i].name)
            << L"\",\"isEnabled\":" << (isEn ? L"true" : L"false")
            << L",\"enabled\":" << (isEn ? L"true" : L"false")
            << L",\"pinned\":" << (pinned ? L"true" : L"false")
            << L",\"popupUrl\":\"" << EscapeJson(exts[i].popupUrl)
            << L"\",\"iconUrl\":\"" << EscapeJson(exts[i].iconUrl) << L"\"}";
    }
    oss << L"]}";
    view->PostWebMessageJson(oss.str());
}

void MainWindow::SendExtensionsMenuData(std::shared_ptr<IBrowserView> view) {
    if (!view) return;
    auto exts = GetCleanInstalledExtensions();
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_);
    bool isIndo = (currentLanguage_ != "en-US");
    std::wostringstream oss;
    oss << L"if (window.setExtensionsList) window.setExtensionsList({"
        << L"\"isDark\":" << (isDark ? L"true" : L"false")
        << L",\"isIndo\":" << (isIndo ? L"true" : L"false")
        << L",\"pinnedIds\":[";
    bool firstPin = true;
    for (const auto& pid : pinnedExtensionIds_) {
        if (!firstPin) oss << L",";
        firstPin = false;
        oss << L"\"" << EscapeJson(pid) << L"\"";
    }
    oss << L"],\"extensions\":[";
    for (size_t i = 0; i < exts.size(); ++i) {
        if (i > 0) oss << L",";
        oss << L"{\"id\":\"" << EscapeJson(exts[i].id)
            << L"\",\"name\":\"" << EscapeJson(exts[i].name)
            << L"\",\"isEnabled\":" << (exts[i].isEnabled ? L"true" : L"false")
            << L",\"popupUrl\":\"" << EscapeJson(exts[i].popupUrl)
            << L"\",\"iconUrl\":\"" << EscapeJson(exts[i].iconUrl) << L"\"}";
    }
    oss << L"]});";
    view->ExecuteScript(oss.str(), nullptr);
}

std::wstring MainWindow::GetDownloadHistoryJson() {
    auto all = DownloadManager::Instance().GetAllDownloads();
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_);
    bool isIndo = (currentLanguage_ == "id-ID");

    bool hasExternalNexa = !GetNexaFetchExePath().empty();
    std::wostringstream oss;
    oss << L"{\"type\":\"downloadsList\","
        << L"\"isDark\":" << (isDark ? L"true" : L"false") << L","
        << L"\"isIndo\":" << (isIndo ? L"true" : L"false") << L","
        << L"\"nexadownEnabled\":" << ((isNexaDownEnabled_ && hasExternalNexa) ? L"true" : L"false") << L","
        << L"\"builtInAccelerator\":" << ((!hasExternalNexa) ? L"true" : L"false") << L","
        << L"\"items\":[";
    bool first = true;
    for (auto it = all.rbegin(); it != all.rend(); ++it) {
        const auto& dl = *it;
        if (!dl) continue;
        std::wstring idStr = std::to_wstring(dl->id);
        if (deletedDownloadIds_.count(idStr) > 0) continue;

        int stateInt = 0;
        if (dl->state == DownloadState::Completed) stateInt = 1;
        else if (dl->state == DownloadState::Cancelled) stateInt = 2;
        else if (dl->state == DownloadState::Failed) stateInt = 3;
        else if (dl->state == DownloadState::Paused) stateInt = 4;

        std::error_code ec;
        bool exists = !dl->targetPath.empty() && std::filesystem::exists(dl->targetPath, ec);
        int segs = DownloadAcceleratorLinux::Instance().GetSegmentCount(dl->id);

        if (!first) oss << L",";
        first = false;
        oss << L"{"
            << L"\"id\":" << dl->id << L","
            << L"\"filename\":\"" << EscapeJson(dl->originalFilename) << L"\","
            << L"\"path\":\"" << EscapeJson(dl->targetPath.wstring()) << L"\","
            << L"\"url\":\"" << EscapeJson(dl->url) << L"\","
            << L"\"totalBytes\":" << dl->totalBytes << L","
            << L"\"receivedBytes\":" << dl->receivedBytes << L","
            << L"\"state\":" << stateInt << L","
            << L"\"time\":" << dl->startTimeEpoch << L","
            << L"\"timestamp\":" << dl->startTimeEpoch << L","
            << L"\"speedBytesPerSec\":" << dl->speedBytesPerSec << L","
            << L"\"speed\":" << dl->speedBytesPerSec << L","
            << L"\"estimatedSecondsRemaining\":" << dl->estimatedSecondsRemaining << L","
            << L"\"eta\":" << dl->estimatedSecondsRemaining << L","
            << L"\"segments\":" << segs << L","
            << L"\"canResume\":" << (dl->canResume ? L"true" : L"false") << L","
            << L"\"isDangerous\":" << (dl->isDangerousExecutable ? L"true" : L"false") << L","
            << L"\"fileExists\":" << (exists ? L"true" : L"false")
            << L"}";
    }
    oss << L"]}";
    return oss.str();
}

void MainWindow::BroadcastDownloadsUpdate() {
    lastDownloadsBroadcast_ = std::chrono::steady_clock::now();
    std::wstring payload = GetDownloadHistoryJson();
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView() && t->GetUrl().find(L"adenix://downloads") == 0) {
                t->GetBrowserView()->PostWebMessageJson(payload);
            }
        }
    }
    if (auto popView = activeDownloadsPopupView_.lock()) {
        popView->PostWebMessageJson(payload);
    }
}

void MainWindow::BroadcastDownloadsUpdateThrottled(bool force) {
    auto now = std::chrono::steady_clock::now();
    if (!force && lastDownloadsBroadcast_.time_since_epoch().count() > 0 &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - lastDownloadsBroadcast_).count() < 180) {
        return;
    }
    BroadcastDownloadsUpdate();
}

void MainWindow::HandleWebMessage(const std::wstring& jsonMessage, std::shared_ptr<IBrowserView> view) {
    if (!view || jsonMessage.empty()) return;
    std::wstring action = GetJsonVal(jsonMessage, L"action");
    if (action.empty()) return;

    // Security check: external web pages may ONLY send nonce-verified translation messages
    std::wstring srcUrl = view->GetCurrentUrl();
    bool isInternal = (srcUrl.rfind(L"adenix://", 0) == 0 || srcUrl.rfind(L"adenix-ext://", 0) == 0 || srcUrl.empty());

    if (action == L"pageTranslationRestored") {
        if (GetJsonVal(jsonMessage, L"nonce") == translateNonce_) {
            isCurrentPageTranslated_ = false;
            QueueChromeRedraw();
        }
        return;
    }
    if (action == L"pageTranslated") {
        if (isInternal || GetJsonVal(jsonMessage, L"nonce") == translateNonce_) {
            isCurrentPageTranslated_ = true;
            QueueChromeRedraw();
        }
        return;
    }
    if (action == L"translateDynamicBatch") {
        if (GetJsonVal(jsonMessage, L"nonce") != translateNonce_) return;
        std::wstring targetLang = GetJsonVal(jsonMessage, L"targetLang");
        uint64_t gen = 0;
        int startIdx = 0;
        try { gen = std::stoull(GetJsonVal(jsonMessage, L"gen")); } catch (...) {}
        try { startIdx = std::stoi(GetJsonVal(jsonMessage, L"startIdx")); } catch (...) {}
        auto texts = translate::ParseJsonStringArray(GetJsonVal(jsonMessage, L"texts"));
        auto active = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
        if (!texts.empty() && active) {
            RunTranslateWorker(active, view, gen, targetLang.empty() ? currentTranslateTargetLang_ : targetLang,
                               std::move(texts), startIdx, true);
        }
        return;
    }

    if (action == L"passwordFormSubmitted") {
        if (isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_) return;
        if (GetJsonVal(jsonMessage, L"nonce") != passwordNonce_) return;
        bool autoSave = (DatabaseManager::Instance().GetSetting("password_autosave", "true") != "false");
        if (!autoSave) return;
        std::wstring origin = GetJsonVal(jsonMessage, L"origin");
        std::wstring username = GetJsonVal(jsonMessage, L"username");
        std::wstring password = GetJsonVal(jsonMessage, L"password");
        if (!origin.empty() && !password.empty()) {
            ShowSavePasswordPrompt(origin, username, password);
        }
        return;
    }

    if (!isInternal) return;

    // Navigation & internal page shortcuts
    if (action == L"openNewBackgroundTab" || action == L"openNewActiveTab") {
        std::wstring url = GetJsonVal(jsonMessage, L"url");
        std::wstring title = GetJsonVal(jsonMessage, L"title");
        if (!url.empty()) CreateNewTab(url, action == L"openNewActiveTab", title);
        return;
    }
    if (action == L"navigate") {
        std::wstring url = GetJsonVal(jsonMessage, L"url");
        if (!url.empty()) NavigateCurrentTab(url);
        return;
    }
    if (action == L"openExtensions") { NavigateCurrentTab(L"adenix://extensions"); return; }
    if (action == L"openSettings") { NavigateCurrentTab(L"adenix://settings"); return; }
    if (action == L"openDownloads") { NavigateCurrentTab(L"adenix://downloads"); return; }
    if (action == L"openHistory") { NavigateCurrentTab(L"adenix://history"); return; }
    if (action == L"openBookmarks") { NavigateCurrentTab(L"adenix://bookmarks"); return; }
    if (action == L"openPasswords") { NavigateCurrentTab(L"adenix://passwords"); return; }
    if (action == L"openAi") { NavigateCurrentTab(L"adenix://ai"); return; }
    if (action == L"openAnycastBypass") {
        if (!secureDnsEnabled_) {
            secureDnsEnabled_ = true;
            DatabaseManager::Instance().SetSetting("secure_dns_enabled", "true");
            ApplyNetworkRoutingState();
            UpdateToolbarState();
        }
        ShowDnsVpnPopup();
        return;
    }
    if (action == L"openGeoBypass") {
        ShowLocationMenu();
        return;
    }
    if (action == L"openSiteSettings") {
        ShowSiteInfoPopup();
        return;
    }
    if (action == L"closeDownloadsPopup" || action == L"closeExtensionsMenu") {
        if (action == L"closeDownloadsPopup" && activeDownloadsPopover_) {
            gtk_popover_popdown(GTK_POPOVER(activeDownloadsPopover_));
        }
        return;
    }
    if (action == L"downloadsPopupInteract") {
        downloadsPopupInteracted_ = true;
        if (downloadsAutoCloseTimerId_ > 0) {
            g_source_remove(downloadsAutoCloseTimerId_);
            downloadsAutoCloseTimerId_ = 0;
        }
        return;
    }
    if (action == L"close") {
        if (tabManager_) {
            const auto& tabs = tabManager_->GetTabs();
            for (size_t i = 0; i < tabs.size(); ++i) {
                if (tabs[i] && tabs[i]->GetBrowserView() == view) {
                    CloseTabByIndex(static_cast<int>(i));
                    return;
                }
            }
        }
        return;
    }
    if (action == L"permissionPromptReady" || action == L"permissionResponse") {
        // Handled per-popover in MainWindow::HandlePermissionRequested
        return;
    }
    if (action == L"getWaBlurState") {
        view->PostWebMessageJson(L"{\"type\":\"waBlurStateResult\",\"enabled\":" +
                                 std::wstring(waBlurEnabled_ ? L"true" : L"false") + L"}");
        return;
    }
    if (action == L"toggleWaBlur") {
        std::wstring en = GetJsonVal(jsonMessage, L"enable");
        bool next = en.empty() ? !waBlurEnabled_ : (en == L"true" || en == L"1");
        ToggleWaBlur(next);
        RefreshExtensionsList(view);
        return;
    }
    if (action == L"getScreenshotFolderPath" || action == L"browseScreenshotFolderPath" || action == L"resetScreenshotFolderPath") {
        bool wasReset = false;
        if (action == L"browseScreenshotFolderPath") {
            bool isIndo = (currentLanguage_ == "id-ID");
            std::wstring chosen = PickFolderDialog(window_, isIndo ? "Pilih Folder Screenshot" : "Choose Screenshot Folder", isIndo);
            if (chosen.empty()) return;
            SetScreenshotFolderPath(chosen);
        } else if (action == L"resetScreenshotFolderPath") {
            SetScreenshotFolderPath(L"");
            wasReset = true;
        }
        std::wstring custom = platform::Utf8ToWide(DatabaseManager::Instance().GetSetting("custom_screenshot_folder", ""));
        std::wstring resolved = GetDefaultScreenshotFolderPath();
        std::wostringstream oss;
        oss << L"if (window.onScreenshotFolderPathLoaded) window.onScreenshotFolderPathLoaded({customPath:'"
            << EscapeJson(custom) << L"',resolvedPath:'" << EscapeJson(resolved)
            << L"',wasReset:" << (wasReset ? L"true" : L"false") << L"});";
        view->ExecuteScript(oss.str(), nullptr);
        return;
    }

    // Theme, Language, UI Toggles
    if (action == L"setTheme") {
        std::wstring th = GetJsonVal(jsonMessage, L"theme");
        SetTheme(th == L"light" ? AppTheme::Light : AppTheme::Dark);
        return;
    }
    if (action == L"setLanguage") {
        std::string lang = platform::WideToUtf8(GetJsonVal(jsonMessage, L"language"));
        if (!lang.empty()) SetLanguage(lang);
        return;
    }
    if (action == L"getLanguage") {
        std::wostringstream oss;
        oss << L"{\"type\":\"languageStateResult\",\"language\":\""
            << platform::Utf8ToWide(currentLanguage_)
            << L"\",\"theme\":\"" << (currentTheme_ == AppTheme::Light ? L"light" : L"dark")
            << L"\"}";
        view->PostWebMessageJson(oss.str());
        return;
    }
    if (action == L"toggleSidebar") { ToggleSidebar(); return; }
    if (action == L"toggleShields") { ToggleShields(); return; }
    if (action == L"checkForUpdates") { CheckForUpdates(true); return; }
    if (action == L"getPrivateState") {
        view->PostWebMessageJson(L"{\"type\":\"privateStateResult\",\"isPrivate\":" +
                                 std::wstring(isPrivateMode_ ? L"true" : L"false") + L",\"isTor\":" +
                                 std::wstring(isTorMode_ ? L"true" : L"false") + L"}");
        return;
    }

    // Bookmarks bar
    if (action == L"getBookmarksBarState") {
        view->PostWebMessageJson(L"{\"type\":\"bookmarksBarStateResult\",\"enabled\":" +
                                 std::wstring(bookmarksBarVisible_ ? L"true" : L"false") + L"}");
        return;
    }
    if (action == L"toggleBookmarksBar") {
        std::wstring en = GetJsonVal(jsonMessage, L"enable");
        if (!en.empty()) SetBookmarksBarVisible(en == L"true" || en == L"1");
        else ToggleBookmarksBar();
        view->PostWebMessageJson(L"{\"type\":\"bookmarksBarStateResult\",\"enabled\":" +
                                 std::wstring(bookmarksBarVisible_ ? L"true" : L"false") + L"}");
        return;
    }

    // Translate settings & Speed Dials
    if (action == L"getTranslateSettings") {
        std::wostringstream oss;
        oss << L"if (window.onTranslateSettingsLoaded) window.onTranslateSettingsLoaded({ autoTranslate: "
            << (autoTranslateEnabled_ ? L"true" : L"false")
            << L", targetLang: '" << EscapeJson(currentTranslateTargetLang_) << L"' });";
        view->ExecuteScript(oss.str(), nullptr);
        return;
    }
    if (action == L"setAutoTranslate") {
        autoTranslateEnabled_ = (GetJsonVal(jsonMessage, L"enabled") == L"true");
        DatabaseManager::Instance().SetSetting("translate_auto", autoTranslateEnabled_ ? "true" : "false");
        return;
    }
    if (action == L"setTranslateTargetLang") {
        std::wstring lang = GetJsonVal(jsonMessage, L"targetLang");
        if (!lang.empty() && lang != L"restore") {
            currentTranslateTargetLang_ = lang;
            DatabaseManager::Instance().SetSetting("translate_target_lang", platform::WideToUtf8(lang));
        }
        return;
    }
    if (action == L"saveSpeedDials") {
        std::wstring dials = GetJsonVal(jsonMessage, L"data");
        if (!dials.empty()) DatabaseManager::Instance().SetSetting("speed_dials", platform::WideToUtf8(dials));
        return;
    }
    if (action == L"getSpeedDials") {
        std::string saved = DatabaseManager::Instance().GetSetting("speed_dials");
        if (!saved.empty()) {
            view->ExecuteScript(L"if (window.onSpeedDialsLoaded) window.onSpeedDialsLoaded(" + platform::Utf8ToWide(saved) + L");", nullptr);
        }
        return;
    }

    // NexaFetch / Download folder
    if (action == L"toggleNexaDown") {
        std::wstring en = GetJsonVal(jsonMessage, L"enable");
        isNexaDownEnabled_ = en.empty() ? !isNexaDownEnabled_ : (en == L"true" || en == L"1");
        DatabaseManager::Instance().SetSetting("nexadown_enabled", isNexaDownEnabled_ ? "true" : "false");
        if (tabManager_) {
            for (const auto& t : tabManager_->GetTabs()) {
                if (t && t->GetBrowserView()) t->GetBrowserView()->SetNexaDownEnabled(isNexaDownEnabled_);
            }
        }
        RefreshExtensionsList(view);
        BroadcastDownloadsUpdate();
        return;
    }
    if (action == L"getNexaDownState") {
        view->PostWebMessageJson(L"{\"type\":\"nexaDownStateResult\",\"enabled\":" +
                                 std::wstring(isNexaDownEnabled_ ? L"true" : L"false") + L"}");
        return;
    }
    if (action == L"launchNexaFetch") { LaunchNexaFetchApp(); return; }
    if (action == L"getNexaFetchPath" || action == L"browseNexaFetchPath" || action == L"resetNexaFetchPath") {
        bool wasReset = false;
        if (action == L"browseNexaFetchPath") {
            bool isIndo = (currentLanguage_ != "en-US");
            std::wstring chosen = PickFileDialog(window_, isIndo ? "Pilih Binary NexaFetch" : "Select NexaFetch Executable", false, nullptr, isIndo);
            if (chosen.empty()) return;
            DatabaseManager::Instance().SetSetting("nexafetch_custom_path", platform::WideToUtf8(chosen));
        } else if (action == L"resetNexaFetchPath") {
            DatabaseManager::Instance().SetSetting("nexafetch_custom_path", "");
            wasReset = true;
        }
        std::wstring custom = platform::Utf8ToWide(DatabaseManager::Instance().GetSetting("nexafetch_custom_path", ""));
        std::wstring resolved = GetNexaFetchExePath();
        std::wostringstream oss;
        oss << L"if (window.onNexaFetchPathLoaded) window.onNexaFetchPathLoaded({customPath:'"
            << EscapeJson(custom) << L"',resolvedPath:'" << EscapeJson(resolved)
            << L"',wasReset:" << (wasReset ? L"true" : L"false") << L"});";
        view->ExecuteScript(oss.str(), nullptr);
        return;
    }
    if (action == L"getDownloadFolderPath" || action == L"browseDownloadFolderPath" || action == L"resetDownloadFolderPath") {
        bool wasReset = false;
        if (action == L"browseDownloadFolderPath") {
            bool isIndo = (currentLanguage_ != "en-US");
            std::wstring chosen = PickFolderDialog(window_, isIndo ? "Pilih Folder Unduhan Default" : "Choose Default Downloads Folder", isIndo);
            if (chosen.empty()) return;
            SetDownloadFolderPath(chosen);
        } else if (action == L"resetDownloadFolderPath") {
            SetDownloadFolderPath(L"");
            wasReset = true;
        }
        std::wstring custom = platform::Utf8ToWide(DatabaseManager::Instance().GetSetting("custom_download_folder", ""));
        std::wstring resolved = GetDefaultDownloadFolderPath();
        std::wostringstream oss;
        oss << L"if (window.onDownloadFolderPathLoaded) window.onDownloadFolderPathLoaded({customPath:'"
            << EscapeJson(custom) << L"',resolvedPath:'" << EscapeJson(resolved)
            << L"',wasReset:" << (wasReset ? L"true" : L"false") << L"});";
        view->ExecuteScript(oss.str(), nullptr);
        return;
    }

    // Tor & Geo
    if (action == L"getTorEnabledState") {
        view->PostWebMessageJson(L"{\"type\":\"torEnabledStateResult\",\"enabled\":" +
                                 std::wstring(isTorEnabled_ ? L"true" : L"false") + L"}");
        return;
    }
    if (action == L"setTorEnabled") {
        SetTorEnabled(GetJsonVal(jsonMessage, L"enabled") == L"true");
        return;
    }
    if (action == L"openTorTab") {
        std::wstring target = GetJsonVal(jsonMessage, L"url");
        if (target.empty()) target = L"https://check.torproject.org";
        if (isTorMode_) CreateNewTab(target, true);
        else LaunchNewWindow(false, false, true, target, activeProfileId_);
        return;
    }
    if (action == L"getTorStatus") {
        bool connected = TorManager::Instance().IsTorServiceAvailable();
        std::wostringstream oss;
        oss << L"{\"type\":\"torStatusResult\",\"connected\":" << (connected ? L"true" : L"false")
            << L",\"socksPort\":" << TorManager::Instance().GetTorSocksPort()
            << L",\"isIndo\":" << (currentLanguage_ == "id-ID" ? L"true" : L"false") << L"}";
        view->PostWebMessageJson(oss.str());
        return;
    }
    if (action == L"retryTorConnection") {
        if (TorManager::Instance().StartTorProcess() || TorManager::Instance().IsTorServiceAvailable()) {
            NavigateCurrentTab(L"https://check.torproject.org");
        } else {
            HandleWebMessage(L"{\"action\":\"getTorStatus\"}", view);
        }
        return;
    }

    // History
    if (action == L"getHistory" || action == L"deleteHistoryItem" || action == L"clearHistory" || action == L"clearHistoryRange") {
        if (isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_) {
            view->PostWebMessageJson(L"{\"type\":\"historyList\",\"items\":[],\"isPrivate\":true}");
            return;
        }
        if (action == L"deleteHistoryItem") {
            try { DatabaseManager::Instance().DeleteHistoryItem(std::stoll(GetJsonVal(jsonMessage, L"id"))); } catch (...) {}
        } else if (action == L"clearHistory" || action == L"clearHistoryRange") {
            std::wstring range = GetJsonVal(jsonMessage, L"range");
            int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            int64_t sinceSec = 0;
            if (range == L"hour") sinceSec = nowSec - 3600;
            else if (range == L"24h") sinceSec = nowSec - 86400;
            else if (range == L"7d") sinceSec = nowSec - 7 * 86400;
            else if (range == L"4w") sinceSec = nowSec - 28 * 86400;

            bool doHistory = (action == L"clearHistory") || (GetJsonVal(jsonMessage, L"clearHistory") != L"false");
            bool doCookies = (GetJsonVal(jsonMessage, L"clearCookies") == L"true");
            bool doCache = (GetJsonVal(jsonMessage, L"clearCache") == L"true");
            bool doDownloads = (GetJsonVal(jsonMessage, L"clearDownloads") == L"true");
            if (doHistory) {
                if (sinceSec > 0) DatabaseManager::Instance().ClearHistoryAfter(sinceSec);
                else DatabaseManager::Instance().ClearHistory();
            }
            if (doDownloads) DownloadManager::Instance().ClearSessionHistory();
            uint32_t mask = 0;
            if (doCookies) mask |= BrowsingDataKinds::Cookies | BrowsingDataKinds::AllSite;
            if (doCache) mask |= BrowsingDataKinds::DiskCache;
            if (mask != 0) view->ClearBrowsingData(mask, sinceSec, nullptr);
        }
        auto items = DatabaseManager::Instance().SearchHistory(GetJsonVal(jsonMessage, L"query"), 150);
        bool didClear = (action == L"clearHistory" || action == L"clearHistoryRange");
        std::wostringstream oss;
        oss << L"{\"type\":\"historyList\",\"items\":[";
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) oss << L",";
            oss << L"{\"id\":" << items[i].id << L",\"title\":\"" << EscapeJson(items[i].title)
                << L"\",\"url\":\"" << EscapeJson(items[i].url) << L"\",\"time\":" << items[i].visitedAt
                << L",\"count\":" << items[i].visitCount << L"}";
        }
        oss << L"],\"cleared\":" << (didClear ? L"true" : L"false") << L"}";
        view->PostWebMessageJson(oss.str());
        return;
    }

    // Bookmarks
    if (action == L"getBookmarks" || action == L"addBookmark" || action == L"createBookmarkFolder" ||
        action == L"deleteBookmark" || action == L"editBookmark") {
        int64_t parentId = 0;
        try {
            std::wstring pStr = GetJsonVal(jsonMessage, L"parentId");
            if (!pStr.empty()) parentId = std::stoll(pStr);
        } catch (...) {}
        bool all = (GetJsonVal(jsonMessage, L"all") == L"true");

        if (action == L"addBookmark") {
            std::wstring title = GetJsonVal(jsonMessage, L"title");
            std::wstring url = GetJsonVal(jsonMessage, L"url");
            if (!url.empty()) { DatabaseManager::Instance().AddBookmark(title.empty() ? url : title, url, parentId); all = true; }
        } else if (action == L"createBookmarkFolder") {
            std::wstring title = GetJsonVal(jsonMessage, L"title");
            if (!title.empty()) { DatabaseManager::Instance().AddBookmark(title, L"", parentId); all = true; }
        } else if (action == L"deleteBookmark") {
            try { DatabaseManager::Instance().DeleteBookmark(std::stoll(GetJsonVal(jsonMessage, L"id"))); } catch (...) {}
            all = true;
        } else if (action == L"editBookmark") {
            try {
                DatabaseManager::Instance().UpdateBookmark(
                    std::stoll(GetJsonVal(jsonMessage, L"id")),
                    GetJsonVal(jsonMessage, L"title"),
                    GetJsonVal(jsonMessage, L"url"));
            } catch (...) {}
            all = true;
        }

        if (action != L"getBookmarks") { RebuildBookmarksBar(); UpdateToolbarState(); }

        auto items = all ? DatabaseManager::Instance().GetAllBookmarks() : DatabaseManager::Instance().GetBookmarks(parentId);
        std::wostringstream oss;
        oss << L"{\"type\":\"bookmarksList\",\"parentId\":" << parentId << L",\"items\":[";
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) oss << L",";
            bool isFolder = items[i].url.empty();
            std::wstring iconUri = isFolder ? L"" : GetFaviconDataUriForUrl(items[i].url);
            oss << L"{\"id\":" << items[i].id << L",\"parentId\":" << items[i].parentId
                << L",\"title\":\"" << EscapeJson(items[i].title) << L"\",\"url\":\"" << EscapeJson(items[i].url)
                << L"\",\"icon\":\"" << EscapeJson(iconUri)
                << L"\",\"isFolder\":" << (isFolder ? L"true" : L"false") << L",\"time\":" << items[i].createdAt << L"}";
        }
        oss << L"]}";
        view->PostWebMessageJson(oss.str());
        return;
    }

    if (action == L"exportBookmarks") {
        bool isIndo = (currentLanguage_ == "id-ID");
        std::wstring dst = PickFileDialog(window_, isIndo ? "Ekspor Markah HTML" : "Export Bookmarks HTML", true, "adenix-bookmarks.html", isIndo);
        if (!dst.empty()) {
            bool ok = BrowserImporter::ExportNetscapeBookmarksHtml(std::filesystem::path(dst));
            view->PostWebMessageJson(ok
                ? L"{\"type\":\"bookmarksExportResult\",\"success\":true}"
                : L"{\"type\":\"bookmarksExportResult\",\"success\":false}");
        }
        return;
    }

    if (action == L"importBookmarks") {
        bool isIndo = (currentLanguage_ == "id-ID");
        std::wstring src = PickFileDialog(window_, isIndo ? "Impor Markah HTML" : "Import Bookmarks HTML", false, nullptr, isIndo);
        if (!src.empty()) {
            std::ifstream in(std::filesystem::path(src), std::ios::binary);
            if (in.is_open()) {
                std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                BrowserImporter::ImportNetscapeBookmarksHtml(content);
                RebuildBookmarksBar();
                HandleWebMessage(L"{\"action\":\"getBookmarks\",\"all\":\"true\"}", view);
            }
        }
        return;
    }

    if (action == L"importBrowserData") {
        std::wstring src = GetJsonVal(jsonMessage, L"source");
        ExternalBrowserKind kind = ExternalBrowserKind::Chrome;
        if (src == L"edge") kind = ExternalBrowserKind::Edge;
        else if (src == L"firefox") kind = ExternalBrowserKind::Firefox;
        auto summary = BrowserImporter::ImportFromBrowser(kind, true, true);
        bool ok = summary.sourceFound && summary.errorMessage.empty();
        RebuildBookmarksBar();
        UpdateToolbarState();
        std::wostringstream oss;
        oss << L"{\"type\":\"importBrowserDataResult\",\"success\":" << (ok ? L"true" : L"false")
            << L",\"bookmarksImported\":" << summary.bookmarksImported
            << L",\"historyImported\":" << summary.historyImported
            << L",\"error\":\"" << EscapeJson(summary.errorMessage) << L"\"}";
        view->PostWebMessageJson(oss.str());
        return;
    }

    if (action == L"exportProfileData") {
        bool isIndo = (currentLanguage_ == "id-ID");
        std::wstring chosen = PickFileDialog(window_, isIndo ? "Ekspor Data Profil" : "Export Profile Data", true, "adenix-profile-export.json", isIndo);
        if (!chosen.empty()) {
            bool ok = BrowserImporter::ExportProfileDataJson(std::filesystem::path(chosen));
            view->PostWebMessageJson(ok
                ? L"{\"type\":\"exportProfileDataResult\",\"success\":true}"
                : L"{\"type\":\"exportProfileDataResult\",\"success\":false}");
        }
        return;
    }

    // Settings
    if (action == L"getSettings") {
        BrowserProfile activeProf;
        ProfileManager::Instance().GetProfile(activeProfileId_, &activeProf);
        std::string themeMode = DatabaseManager::Instance().GetSetting("theme_mode", currentTheme_ == AppTheme::Light ? "light" : "dark");
        std::string homepage = DatabaseManager::Instance().GetSetting("homepage_url", "");
        std::string wallpaper = DatabaseManager::Instance().GetSetting("wallpaper_url", "");
        std::string scFolder = platform::WideToUtf8(GetDefaultScreenshotFolderPath());
        std::wstring effectiveThemeStr = (currentTheme_ == AppTheme::Light && !isPrivateMode_ && !isCleanIncognitoMode_ && !isTorMode_) ? L"light" : L"dark";
        std::wstring effectiveThemeModeStr = (isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_)
            ? L"dark" : EscapeJson(platform::Utf8ToWide(themeMode));

        std::wostringstream oss;
        oss << L"{\"type\":\"settingsLoaded\","
            << L"\"theme\":\"" << effectiveThemeStr << L"\","
            << L"\"themeMode\":\"" << effectiveThemeModeStr << L"\","
            << L"\"uiStyle\":\"" << platform::Utf8ToWide(UiStyleToString(uiStyle_)) << L"\","
            << L"\"colorPreset\":\"" << platform::Utf8ToWide(ColorPresetToString(colorPreset_)) << L"\","
            << L"\"toolbarBadgesPref\":" << toolbarBadgesPref_ << L","
            << L"\"verticalTabsOnLeft\":" << (verticalTabsOnLeft_ ? L"true" : L"false") << L","
            << L"\"compactMode\":" << (compactMode_ ? L"true" : L"false") << L","
            << L"\"httpsOnly\":" << (httpsOnlyMode_ ? L"true" : L"false") << L","
            << L"\"verticalTabs\":" << (verticalTabsMode_ ? L"true" : L"false") << L","
            << L"\"confirmCloseMultipleTabs\":" << (confirmCloseMultipleTabs_ ? L"true" : L"false") << L","
            << L"\"homepageUrl\":\"" << EscapeJson(platform::Utf8ToWide(homepage)) << L"\","
            << L"\"wallpaperUrl\":\"" << EscapeJson(platform::Utf8ToWide(wallpaper)) << L"\","
            << L"\"fontSize\":" << pageFontSizePx_ << L","
            << L"\"defaultZoom\":" << static_cast<int>(std::llround(defaultZoomFactor_ * 100.0)) << L","
            << L"\"screenshotFolder\":\"" << EscapeJson(platform::Utf8ToWide(scFolder)) << L"\","
            << L"\"language\":\"" << platform::Utf8ToWide(currentLanguage_) << L"\","
            << L"\"shieldsEnabled\":" << (shieldsUp_ ? L"true" : L"false") << L","
            << L"\"adblockEnabled\":" << (shieldsUp_ ? L"true" : L"false") << L","
            << L"\"startupMode\":\"" << platform::Utf8ToWide(DatabaseManager::Instance().GetSetting("startup_mode", "newtab")) << L"\","
            << L"\"searchEngine\":\"" << platform::Utf8ToWide(DatabaseManager::Instance().GetSetting("search_engine", "google")) << L"\","
            << L"\"memoryTarget\":\"" << platform::Utf8ToWide(DatabaseManager::Instance().GetSetting("memory_target", "balanced")) << L"\","
            << L"\"smartSleep\":" << (DatabaseManager::Instance().GetSetting("smart_sleep", "true") != "false" ? L"true" : L"false") << L","
            << L"\"autoDiscard\":" << (DatabaseManager::Instance().GetSetting("auto_discard", "true") != "false" ? L"true" : L"false") << L","
            << L"\"bookmarksBar\":" << (bookmarksBarVisible_ ? L"true" : L"false") << L","
            << L"\"nexadownEnabled\":" << (isNexaDownEnabled_ ? L"true" : L"false") << L","
            << L"\"torEnabled\":" << (isTorEnabled_ ? L"true" : L"false") << L","
            << L"\"trackingPrevention\":\"" << std::to_wstring(trackingPreventionLevel_) << L"\","
            << L"\"clearCookiesOnExit\":" << (clearCookiesOnExit_ ? L"true" : L"false") << L","
            << L"\"hardwareAcceleration\":" << (DatabaseManager::Instance().GetSetting("hardware_acceleration", "true") != "false" ? L"true" : L"false") << L","
            << L"\"secureDnsEnabled\":" << (secureDnsEnabled_ ? L"true" : L"false") << L","
            << L"\"dnsProvider\":" << currentDnsProvider_ << L","
            << L"\"activeProfileId\":\"" << EscapeJson(platform::Utf8ToWide(activeProfileId_)) << L"\","
            << L"\"activeProfileName\":\"" << EscapeJson(activeProf.name.empty() ? L"Default" : activeProf.name) << L"\","
            << L"\"activeProfileEmoji\":\"" << EscapeJson(activeProf.avatarEmoji.empty() ? L"👤" : activeProf.avatarEmoji) << L"\","
            << L"\"activeProfileLocked\":" << (activeProf.isLocked ? L"true" : L"false") << L","
            << L"\"version\":\"1.3.47\"}";
        view->PostWebMessageJson(oss.str());
        return;
    }

    if (action == L"setSetting") {
        std::string k = platform::WideToUtf8(GetJsonVal(jsonMessage, L"key"));
        std::string v = platform::WideToUtf8(GetJsonVal(jsonMessage, L"value"));
        if (!k.empty()) {
            DatabaseManager::Instance().SetSetting(k, v);
            if (k == "shields_enabled" || k == "adblock") {
                bool en = (v == "true" || v == "1");
                if (en != shieldsUp_) ToggleShields();
            } else if (k == "smart_sleep" && memoryManager_) {
                memoryManager_->SetSmartSleepEnabled(v == "true" || v == "1");
            } else if (k == "auto_discard" && memoryManager_) {
                memoryManager_->SetAutoDiscardEnabled(v == "true" || v == "1");
            } else if (k == "memory_target" && memoryManager_) {
                if (v == "ultra" || v == "ultralean") memoryManager_->SetMemoryTarget(MemoryTargetPreset::UltraLean);
                else if (v == "performance") memoryManager_->SetMemoryTarget(MemoryTargetPreset::Performance);
                else memoryManager_->SetMemoryTarget(MemoryTargetPreset::Balanced);
            } else if (k == "tracking_prevention") {
                try { trackingPreventionLevel_ = std::clamp(std::stoi(v), 0, 3); } catch (...) {}
                if (tabManager_) {
                    for (const auto& t : tabManager_->GetTabs()) {
                        if (t && t->GetBrowserView()) t->GetBrowserView()->SetTrackingPreventionLevel(trackingPreventionLevel_);
                    }
                }
            } else if (k == "clear_cookies_on_exit") {
                clearCookiesOnExit_ = (v == "true" || v == "1");
            } else if (k == "secure_dns_enabled") {
                secureDnsEnabled_ = (v == "true" || v == "1");
                ApplyNetworkRoutingState();
                UpdateToolbarState();
            } else if (k == "dns_provider") {
                try { currentDnsProvider_ = std::clamp(std::stoi(v), 0, 3); } catch (...) {}
                ApplyNetworkRoutingState();
            } else if (k == "theme_mode") {
                SetTheme(v == "light" ? AppTheme::Light : AppTheme::Dark);
            } else if (k == "ui_style") {
                SetUiStyle(StringToUiStyle(v), false);
            } else if (k == "color_preset") {
                SetColorPreset(StringToColorPreset(v), false);
            } else if (k == "show_toolbar_badges") {
                if (v == "true" || v == "1") toolbarBadgesPref_ = 1;
                else if (v == "false" || v == "0") toolbarBadgesPref_ = 0;
                else toolbarBadgesPref_ = -1;
                LayoutTopChrome();
                QueueChromeRedraw();
            } else if (k == "vertical_tabs_side") {
                SetVerticalTabsOnLeft(v != "right", false);
            } else if (k == "compact_mode") {
                SetCompactMode(v == "true" || v == "1", false);
            } else if (k == "vertical_tabs") {
                bool wantVt = (v == "true" || v == "1");
                if (wantVt != verticalTabsMode_) ToggleVerticalTabsPane();
            } else if (k == "https_only") {
                httpsOnlyMode_ = (v == "true" || v == "1");
                if (tabManager_) {
                    for (const auto& t : tabManager_->GetTabs()) {
                        if (t && t->GetBrowserView()) t->GetBrowserView()->SetHttpsOnlyEnabled(httpsOnlyMode_);
                    }
                }
            } else if (k == "font_size") {
                try { pageFontSizePx_ = std::clamp(std::stoi(v), 9, 36); } catch (...) {}
                if (tabManager_) {
                    for (const auto& t : tabManager_->GetTabs()) {
                        if (t && t->GetBrowserView()) t->GetBrowserView()->SetDefaultFontSize(pageFontSizePx_);
                    }
                }
            } else if (k == "default_zoom") {
                try {
                    int dzPct = std::clamp(std::stoi(v), 50, 200);
                    defaultZoomFactor_ = static_cast<double>(dzPct) / 100.0;
                    currentZoomFactor_ = defaultZoomFactor_;
                    if (tabManager_) {
                        for (const auto& t : tabManager_->GetTabs()) {
                            if (t && t->GetBrowserView()) t->GetBrowserView()->SetZoomFactor(defaultZoomFactor_);
                        }
                    }
                    UpdateToolbarState();
                } catch (...) {}
            } else if (k == "confirm_close_multiple_tabs") {
                confirmCloseMultipleTabs_ = (v == "true" || v == "1");
            } else if (k == "language") {
                SetLanguage(v);
            }
        }
        return;
    }

    if (action == L"quickClearCookies" || action == L"quickClearCache") {
        uint32_t mask = (action == L"quickClearCookies")
            ? (BrowsingDataKinds::Cookies | BrowsingDataKinds::AllSite)
            : BrowsingDataKinds::DiskCache;
        std::wstring kind = (action == L"quickClearCookies") ? L"cookies" : L"cache";
        view->ClearBrowsingData(mask, 0, [view, kind](bool ok) {
            if (view) {
                view->PostWebMessageJson(L"{\"type\":\"quickClearResult\",\"kind\":\"" + kind +
                                         L"\",\"success\":" + (ok ? L"true" : L"false") + L"}");
            }
        });
        return;
    }

    // Realtime Sites
    if (action == L"getRealtimeSites" || action == L"setRealtimeSite" || action == L"deleteRealtimeSite") {
        std::wstring host = GetOriginKeyFromUrl(GetJsonVal(jsonMessage, L"host"));
        if (host.empty()) host = GetJsonVal(jsonMessage, L"host");
        if (action == L"setRealtimeSite" && !host.empty()) {
            DatabaseManager::Instance().SetRealtimeSite(host, GetJsonVal(jsonMessage, L"enabled") == L"true");
        } else if (action == L"deleteRealtimeSite" && !host.empty()) {
            DatabaseManager::Instance().DeleteRealtimeSite(host);
        }
        auto entries = DatabaseManager::Instance().GetAllRealtimeSites();
        std::wostringstream oss;
        oss << L"{\"type\":\"realtimeSitesList\",\"isIndo\":" << (currentLanguage_ == "id-ID" ? L"true" : L"false") << L",\"items\":[";
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i > 0) oss << L",";
            oss << L"{\"host\":\"" << EscapeJson(entries[i].host) << L"\",\"enabled\":"
                << (entries[i].enabled ? L"true" : L"false") << L",\"updatedAt\":" << entries[i].updatedAt << L"}";
        }
        oss << L"]}";
        view->PostWebMessageJson(oss.str());
        return;
    }

    // Profiles
    if (action == L"getProfiles") {
        auto profiles = ProfileManager::Instance().GetProfiles();
        std::wostringstream oss;
        oss << L"{\"type\":\"profilesList\",\"activeProfileId\":\"" << EscapeJson(platform::Utf8ToWide(activeProfileId_))
            << L"\",\"isIndo\":" << (currentLanguage_ == "id-ID" ? L"true" : L"false") << L",\"items\":[";
        for (size_t i = 0; i < profiles.size(); ++i) {
            if (i > 0) oss << L",";
            auto profDir = ProfileManager::Instance().GetProfileDirectory(profiles[i].id);
            std::string avatarDataUrl = LoadProfileCustomAvatarDataUrl(profiles[i], profDir);
            std::error_code ec;
            bool hasShortcut = std::filesystem::exists(platform::GetDesktopDir() / ("AdenixBrowser-" + profiles[i].id + ".desktop"), ec);
            oss << L"{\"id\":\"" << EscapeJson(platform::Utf8ToWide(profiles[i].id))
                << L"\",\"name\":\"" << EscapeJson(profiles[i].name)
                << L"\",\"emoji\":\"" << EscapeJson(profiles[i].avatarEmoji)
                << L"\",\"color\":\"" << EscapeJson(platform::Utf8ToWide(profiles[i].colorHex))
                << L"\",\"avatarImage\":\"" << EscapeJson(platform::Utf8ToWide(profiles[i].avatarImage))
                << L"\",\"avatarDataUrl\":\"" << EscapeJson(platform::Utf8ToWide(avatarDataUrl))
                << L"\",\"isLocked\":" << (profiles[i].isLocked ? L"true" : L"false")
                << L",\"isActive\":" << (profiles[i].id == activeProfileId_ ? L"true" : L"false")
                << L",\"hasShortcut\":" << (hasShortcut ? L"true" : L"false")
                << L",\"path\":\"" << EscapeJson(profDir.wstring()) << L"\"}";
        }
        oss << L"]}";
        view->PostWebMessageJson(oss.str());
        return;
    }
    if (action == L"createProfile") {
        BrowserProfile created;
        std::string avatarImg = platform::WideToUtf8(GetJsonVal(jsonMessage, L"avatarImage"));
        std::string avatarB64 = platform::WideToUtf8(GetJsonVal(jsonMessage, L"avatarBase64"));
        bool ok = ProfileManager::Instance().CreateProfile(
            GetJsonVal(jsonMessage, L"name"), GetJsonVal(jsonMessage, L"emoji"),
            platform::WideToUtf8(GetJsonVal(jsonMessage, L"color")),
            GetJsonVal(jsonMessage, L"password"), &created, avatarImg);
        std::filesystem::path scPath;
        if (ok) {
            auto profDir = ProfileManager::Instance().GetProfileDirectory(created.id);
            if (!avatarB64.empty()) {
                std::string savedTag;
                if (SaveProfileCustomAvatarDataUrl(profDir, avatarB64, &savedTag)) {
                    ProfileManager::Instance().SetProfileAvatarImage(created.id, savedTag);
                }
            }
            if (GetJsonVal(jsonMessage, L"createShortcut") == L"true") {
                CreateDesktopShortcutForProfile(created.id, &scPath);
            }
        }
        view->PostWebMessageJson(L"{\"type\":\"profileOpResult\",\"op\":\"create\",\"success\":" +
                                 std::wstring(ok ? L"true" : L"false") + L"}");
        HandleWebMessage(L"{\"action\":\"getProfiles\"}", view);
        return;
    }
    if (action == L"updateProfile") {
        std::string id = platform::WideToUtf8(GetJsonVal(jsonMessage, L"id"));
        std::string avatarImg = platform::WideToUtf8(GetJsonVal(jsonMessage, L"avatarImage"));
        std::string avatarB64 = platform::WideToUtf8(GetJsonVal(jsonMessage, L"avatarBase64"));
        bool hasAvatar = (jsonMessage.find(L"\"avatarImage\"") != std::wstring::npos);
        if (!avatarB64.empty()) {
            std::string savedTag;
            if (SaveProfileCustomAvatarDataUrl(ProfileManager::Instance().GetProfileDirectory(id), avatarB64, &savedTag)) {
                avatarImg = savedTag;
                hasAvatar = true;
            }
        }
        bool ok = ProfileManager::Instance().UpdateProfile(
            id, GetJsonVal(jsonMessage, L"name"), GetJsonVal(jsonMessage, L"emoji"),
            platform::WideToUtf8(GetJsonVal(jsonMessage, L"color")), hasAvatar ? &avatarImg : nullptr);
        if (ok && id == activeProfileId_) {
            cachedProfileAvatarKey_.clear();
            ApplyActiveThemePalette();
        }
        UpdateToolbarState();
        view->PostWebMessageJson(L"{\"type\":\"profileOpResult\",\"op\":\"update\",\"success\":" +
                                 std::wstring(ok ? L"true" : L"false") + L"}");
        HandleWebMessage(L"{\"action\":\"getProfiles\"}", view);
        return;
    }
    if (action == L"createProfileShortcut") {
        std::string id = platform::WideToUtf8(GetJsonVal(jsonMessage, L"id"));
        if (id.empty()) id = activeProfileId_;
        std::filesystem::path scPath;
        bool ok = CreateDesktopShortcutForProfile(id, &scPath);
        view->PostWebMessageJson(L"{\"type\":\"profileOpResult\",\"op\":\"shortcut\",\"success\":" +
                                 std::wstring(ok ? L"true" : L"false") + L",\"shortcutPath\":\"" + EscapeJson(scPath.wstring()) + L"\"}");
        HandleWebMessage(L"{\"action\":\"getProfiles\"}", view);
        return;
    }
    if (action == L"setProfilePassword") {
        bool ok = ProfileManager::Instance().SetProfilePassword(
            platform::WideToUtf8(GetJsonVal(jsonMessage, L"id")),
            GetJsonVal(jsonMessage, L"currentPassword"),
            GetJsonVal(jsonMessage, L"newPassword"));
        view->PostWebMessageJson(L"{\"type\":\"profileOpResult\",\"op\":\"password\",\"success\":" +
                                 std::wstring(ok ? L"true" : L"false") + L"}");
        HandleWebMessage(L"{\"action\":\"getProfiles\"}", view);
        return;
    }
    if (action == L"switchProfile") {
        LaunchProfileWindow(platform::WideToUtf8(GetJsonVal(jsonMessage, L"id")));
        return;
    }
    if (action == L"deleteProfile") {
        std::string id = platform::WideToUtf8(GetJsonVal(jsonMessage, L"id"));
        BrowserProfile prof;
        bool ok = false;
        if (id != activeProfileId_ && id != "default" && ProfileManager::Instance().GetProfile(id, &prof)) {
            if (!prof.isLocked || ProfileManager::Instance().VerifyProfilePassword(id, GetJsonVal(jsonMessage, L"password"))) {
                ok = ProfileManager::Instance().DeleteProfile(id);
                if (ok) {
                    std::error_code ec;
                    std::filesystem::remove(platform::GetDesktopDir() / ("AdenixBrowser-" + id + ".desktop"), ec);
                }
            }
        }
        view->PostWebMessageJson(L"{\"type\":\"profileOpResult\",\"op\":\"delete\",\"success\":" +
                                 std::wstring(ok ? L"true" : L"false") + L"}");
        HandleWebMessage(L"{\"action\":\"getProfiles\"}", view);
        return;
    }

    // Passwords
    if (action == L"getSavedPasswords" || action == L"savePassword" || action == L"deletePassword" ||
        action == L"clearAllPasswords" || action == L"addNeverSaveSite" || action == L"removeNeverSaveSite") {
        if (isPrivateMode_ || isTorMode_) {
            view->PostWebMessageJson(L"{\"type\":\"savedPasswordsResult\",\"items\":[],\"neverSave\":[],\"isPrivate\":true}");
            return;
        }
        if (action == L"savePassword") {
            DatabaseManager::Instance().SavePassword(
                GetJsonVal(jsonMessage, L"origin"), GetJsonVal(jsonMessage, L"username"), GetJsonVal(jsonMessage, L"password"));
        } else if (action == L"deletePassword") {
            try { DatabaseManager::Instance().DeletePassword(std::stoll(GetJsonVal(jsonMessage, L"id"))); } catch (...) {}
        } else if (action == L"clearAllPasswords") {
            DatabaseManager::Instance().ClearAllPasswords();
        } else if (action == L"addNeverSaveSite") {
            DatabaseManager::Instance().AddNeverSaveSite(GetJsonVal(jsonMessage, L"origin"));
        } else if (action == L"removeNeverSaveSite") {
            DatabaseManager::Instance().RemoveNeverSaveSite(GetJsonVal(jsonMessage, L"origin"));
        }
        auto items = DatabaseManager::Instance().GetSavedPasswords(GetJsonVal(jsonMessage, L"query"), false);
        auto never = DatabaseManager::Instance().GetNeverSaveSites();
        bool autoSave = (DatabaseManager::Instance().GetSetting("password_autosave", "true") != "false");
        bool autoSign = (DatabaseManager::Instance().GetSetting("password_autosignin", "false") == "true");
        std::wostringstream oss;
        oss << L"{\"type\":\"savedPasswordsResult\",\"autosave\":" << (autoSave ? L"true" : L"false")
            << L",\"autosignin\":" << (autoSign ? L"true" : L"false") << L",\"items\":[";
        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) oss << L",";
            oss << L"{\"id\":" << items[i].id << L",\"origin\":\"" << EscapeJson(items[i].origin)
                << L"\",\"username\":\"" << EscapeJson(items[i].username)
                << L"\",\"updatedAt\":" << items[i].updatedAt << L"}";
        }
        oss << L"],\"neverSave\":[";
        for (size_t i = 0; i < never.size(); ++i) {
            if (i > 0) oss << L",";
            oss << L"\"" << EscapeJson(never[i]) << L"\"";
        }
        oss << L"]}";
        view->PostWebMessageJson(oss.str());
        return;
    }
    if (action == L"revealPassword") {
        int64_t id = 0;
        std::wstring revealed;
        if (!isPrivateMode_ && !isTorMode_) {
            try {
                id = std::stoll(GetJsonVal(jsonMessage, L"id"));
                revealed = DatabaseManager::Instance().RevealPassword(id);
            } catch (...) {}
        }
        view->PostWebMessageJson(L"{\"type\":\"revealPasswordResult\",\"id\":" + std::to_wstring(id) +
                                 L",\"password\":\"" + EscapeJson(revealed) + L"\"}");
        return;
    }

    // New Tab Stats
    if (action == L"getNewTabStats") {
        std::string se = DatabaseManager::Instance().GetSetting("search_engine", "google");
        std::string wp = DatabaseManager::Instance().GetSetting("wallpaper_url", "");
        auto metrics = memoryManager_ ? memoryManager_->GetCurrentMetrics() : MemoryMetrics{};
        size_t bytes = metrics.processTreePrivateWorkingSetBytes > 0
            ? metrics.processTreePrivateWorkingSetBytes
            : metrics.workingSetBytes;
        std::wstring ramText = bytes > 0 ? MemoryManager::FormatBytes(bytes) : L"< 150 MB";
        std::wostringstream oss;
        oss << L"{\"type\":\"newTabStatsResult\",\"trackersBlocked\":" << blockedTrackersCount_
            << L",\"ramUsage\":\"" << EscapeJson(ramText)
            << L"\",\"searchEngine\":\"" << platform::Utf8ToWide(se)
            << L"\",\"wallpaperUrl\":\"" << EscapeJson(platform::Utf8ToWide(wp))
            << L"\",\"uiStyle\":\"" << platform::Utf8ToWide(UiStyleToString(uiStyle_))
            << L"\",\"colorPreset\":\"" << platform::Utf8ToWide(ColorPresetToString(colorPreset_))
            << L"\",\"isDark\":" << ((currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_) ? L"true" : L"false")
            << L",\"isIndo\":" << (currentLanguage_ == "id-ID" ? L"true" : L"false") << L"}";
        view->PostWebMessageJson(oss.str());
        return;
    }

    // Extensions
    if (action == L"getInstalledExtensions") { RefreshExtensionsList(view); return; }
    if (action == L"loadUnpackedExtension") {
        bool isIndo = (currentLanguage_ != "en-US");
        std::wstring folder = PickFolderDialog(window_, isIndo ? "Pilih Folder Ekstensi (Unpacked)" : "Select Unpacked Extension Folder", isIndo);
        if (!folder.empty()) {
            std::filesystem::path manifestDir = FindManifestDir(std::filesystem::path(folder));
            std::wstring targetDir = manifestDir.empty() ? folder : manifestDir.wstring();
            view->AddExtension(targetDir, [this, view, isIndo](bool ok, const std::wstring&, const std::wstring& name, const std::wstring& err) {
                std::wstring msg = ok
                    ? ((isIndo ? L"Ekstensi berhasil dipasang: " : L"Extension installed: ") + name)
                    : (err.empty() ? (isIndo ? L"Gagal memasang ekstensi." : L"Failed to install extension.") : err);
                view->PostWebMessageJson(L"{\"type\":\"extensionOperationResult\",\"success\":" +
                                         std::wstring(ok ? L"true" : L"false") + L",\"message\":\"" + EscapeJson(msg) + L"\"}");
                RefreshExtensionsList(view);
            });
        }
        return;
    }
    if (action == L"installExtensionPackage") {
        bool isIndo = (currentLanguage_ != "en-US");
        std::wstring pkg = PickFileDialog(window_, isIndo ? "Pilih Paket Ekstensi (.zip / .crx)" : "Select Extension Package (.zip / .crx)", false, nullptr, isIndo);
        if (!pkg.empty()) {
            std::filesystem::path src(pkg);
            std::filesystem::path destRoot = platform::GetUserDataRootDir() / "Extensions" / src.stem();
            if (ExtractZipArchive(src, destRoot)) {
                std::filesystem::path manifestDir = FindManifestDir(destRoot);
                if (!manifestDir.empty()) {
                    view->AddExtension(manifestDir.wstring(), [this, view, isIndo](bool ok, const std::wstring&, const std::wstring& name, const std::wstring& err) {
                        std::wstring msg = ok
                            ? ((isIndo ? L"Paket ekstensi dipasang: " : L"Extension package installed: ") + name)
                            : (err.empty() ? (isIndo ? L"Gagal memasang paket ekstensi." : L"Failed to install extension package.") : err);
                        view->PostWebMessageJson(L"{\"type\":\"extensionOperationResult\",\"success\":" +
                                                 std::wstring(ok ? L"true" : L"false") + L",\"message\":\"" + EscapeJson(msg) + L"\"}");
                        RefreshExtensionsList(view);
                    });
                    return;
                }
            }
            std::wstring errMsg = isIndo
                ? L"Gagal mengekstrak paket ekstensi atau manifest.json tidak ditemukan."
                : L"Failed to extract extension package or manifest.json not found.";
            view->PostWebMessageJson(L"{\"type\":\"extensionOperationResult\",\"success\":false,\"message\":\"" + EscapeJson(errMsg) + L"\"}");
        }
        return;
    }
    if (action == L"installCuratedExtension") {
        bool isIndo = (currentLanguage_ != "en-US");
        std::wstring extId = GetJsonVal(jsonMessage, L"id");
        std::wstring extName = GetJsonVal(jsonMessage, L"name");
        if (!extId.empty()) {
            CreateNewTab(L"https://chromewebstore.google.com/detail/" + extId, true);
        }
        std::wstring msg = isIndo
            ? (L"WebKitGTK Linux mendukung ekstensi unpacked/ZIP. Halaman " + (extName.empty() ? extId : extName) + L" dibuka di tab baru.")
            : (L"Linux WebKitGTK supports unpacked/ZIP extensions. Opened " + (extName.empty() ? extId : extName) + L" in a new tab.");
        view->PostWebMessageJson(L"{\"type\":\"extensionOperationResult\",\"success\":true,\"message\":\"" + EscapeJson(msg) + L"\"}");
        return;
    }
    if (action == L"toggleExtension") {
        std::wstring id = GetJsonVal(jsonMessage, L"id");
        bool en = (GetJsonVal(jsonMessage, L"enabled") == L"true");
        view->SetExtensionEnabled(id, en, [this, view](bool) { RefreshExtensionsList(view); });
        return;
    }
    if (action == L"removeExtension") {
        std::wstring id = GetJsonVal(jsonMessage, L"id");
        view->RemoveExtension(id, [this, view](bool) { RefreshExtensionsList(view); });
        return;
    }
    if (action == L"openExtensionPopup") {
        ShowExtensionPopup(GetJsonVal(jsonMessage, L"id"), GetJsonVal(jsonMessage, L"popupUrl"), nullptr);
        return;
    }
    if (action == L"extensionsMenuReady") {
        SendExtensionsMenuData(view);
        return;
    }
    if (action == L"togglePinExtension") {
        std::wstring id = GetJsonVal(jsonMessage, L"id");
        bool pin = (GetJsonVal(jsonMessage, L"isPinned") == L"true");
        if (!id.empty()) {
            if (pin) pinnedExtensionIds_.insert(id);
            else pinnedExtensionIds_.erase(id);
            std::string joined;
            for (const auto& pid : pinnedExtensionIds_) {
                if (!joined.empty()) joined.push_back(',');
                joined += platform::WideToUtf8(pid);
            }
            DatabaseManager::Instance().SetSetting("pinned_extensions", joined);
            QueueChromeRedraw();
        }
        return;
    }
    if (action == L"launchExtensionAction") {
        std::wstring id = GetJsonVal(jsonMessage, L"id");
        std::wstring popupUrl = GetJsonVal(jsonMessage, L"popupUrl");
        if (!popupUrl.empty()) ShowExtensionPopup(id, popupUrl, nullptr);
        else CreateNewTab(L"adenix://extensions", true);
        return;
    }
    if (action == L"extensionCtxAction") {
        std::wstring actType = GetJsonVal(jsonMessage, L"actionType");
        std::wstring id = GetJsonVal(jsonMessage, L"id");
        if (actType == L"manage") {
            CreateNewTab(L"adenix://extensions", true);
        } else if (actType == L"openTab") {
            for (const auto& ext : GetCleanInstalledExtensions()) {
                if (ext.id == id && !ext.popupUrl.empty()) {
                    CreateNewTab(ext.popupUrl, true, ext.name);
                    break;
                }
            }
        } else if (actType == L"remove" && !id.empty()) {
            view->RemoveExtension(id, [this, view](bool) { SendExtensionsMenuData(view); });
        }
        return;
    }
    if (action == L"openExtensionsPage") {
        CreateNewTab(L"adenix://extensions", true);
        return;
    }
    if (action == L"openWebStore") {
        CreateNewTab(L"https://chromewebstore.google.com/", true);
        return;
    }

    // Downloads
    if (action == L"getDownloads" || action == L"downloadsPopupReady") {
        view->PostWebMessageJson(GetDownloadHistoryJson());
        return;
    }
    if (action == L"pauseDownload") {
        try { DownloadManager::Instance().RequestPause(std::stoull(GetJsonVal(jsonMessage, L"id"))); } catch (...) {}
        BroadcastDownloadsUpdate();
        return;
    }
    if (action == L"resumeDownload") {
        try { DownloadManager::Instance().RequestResume(std::stoull(GetJsonVal(jsonMessage, L"id"))); } catch (...) {}
        BroadcastDownloadsUpdate();
        return;
    }
    if (action == L"cancelDownload") {
        try { DownloadManager::Instance().RequestCancel(std::stoull(GetJsonVal(jsonMessage, L"id"))); } catch (...) {}
        BroadcastDownloadsUpdate();
        return;
    }
    if (action == L"openDownloadFile") {
        std::wstring path = GetJsonVal(jsonMessage, L"path");
        if (path.empty()) return;
        std::filesystem::path target(path);
        std::filesystem::path configuredDir(GetDefaultDownloadFolderPath());
        std::filesystem::path dmDir = DownloadManager::Instance().GetDefaultDownloadDir();
        bool safe = DownloadManager::IsSafePath(target, configuredDir) ||
                    DownloadManager::IsSafePath(target, dmDir);
        if (!safe) {
            std::error_code ec;
            auto canonTarget = std::filesystem::weakly_canonical(target, ec);
            if (!ec) {
                for (const auto& dl : DownloadManager::Instance().GetAllDownloads()) {
                    if (dl && !dl->targetPath.empty()) {
                        auto canonDl = std::filesystem::weakly_canonical(dl->targetPath, ec);
                        if (!ec && canonDl == canonTarget) { safe = true; break; }
                    }
                }
            }
        }
        if (!safe) return;
        std::error_code ec;
        if (!std::filesystem::exists(target, ec) || std::filesystem::is_directory(target, ec)) return;
        if (DownloadManager::IsPotentiallyDangerousExtension(target)) {
            bool isIndo = (currentLanguage_ == "id-ID");
            GtkWidget* dlg = gtk_message_dialog_new(
                GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
                isIndo ? "File \"%s\" berpotensi mengeksekusi kode di sistem Anda.\nTetap buka file ini?"
                       : "File \"%s\" may be executable or harmful.\nOpen this file anyway?",
                target.filename().c_str());
            gtk_dialog_add_buttons(GTK_DIALOG(dlg),
                                   isIndo ? "Batal" : "Cancel", GTK_RESPONSE_CANCEL,
                                   isIndo ? "Tetap Buka" : "Open Anyway", GTK_RESPONSE_ACCEPT, nullptr);
            int resp = gtk_dialog_run(GTK_DIALOG(dlg));
            gtk_widget_destroy(dlg);
            if (resp != GTK_RESPONSE_ACCEPT) return;
        }
        platform::OpenWithSystemDefault(target);
        return;
    }
    if (action == L"openDownloadFolder") {
        std::wstring path = GetJsonVal(jsonMessage, L"path");
        std::filesystem::path configuredDir(GetDefaultDownloadFolderPath());
        std::filesystem::path dmDir = DownloadManager::Instance().GetDefaultDownloadDir();
        std::filesystem::path target = configuredDir.empty() ? dmDir : configuredDir;
        if (!path.empty()) {
            std::filesystem::path raw(path);
            bool safe = DownloadManager::IsSafePath(raw, configuredDir) ||
                        DownloadManager::IsSafePath(raw, dmDir);
            if (!safe) {
                std::error_code ec;
                auto canonRaw = std::filesystem::weakly_canonical(raw, ec);
                if (!ec) {
                    for (const auto& dl : DownloadManager::Instance().GetAllDownloads()) {
                        if (dl && !dl->targetPath.empty()) {
                            auto canonDl = std::filesystem::weakly_canonical(dl->targetPath, ec);
                            if (!ec && canonDl == canonRaw) { safe = true; break; }
                        }
                    }
                }
            }
            if (!safe) return;
            target = raw.parent_path();
        }
        platform::OpenWithSystemDefault(target);
        return;
    }
    if (action == L"clearDownloads") {
        deletedDownloadIds_.clear();
        DatabaseManager::Instance().SetSetting("deleted_downloads", "");
        DownloadManager::Instance().ClearSessionHistory();
        BroadcastDownloadsUpdate();
        return;
    }
    if (action == L"deleteDownload") {
        std::wstring id = GetJsonVal(jsonMessage, L"id");
        if (!id.empty()) {
            deletedDownloadIds_.insert(id);
            std::string joined;
            for (const auto& did : deletedDownloadIds_) {
                if (!joined.empty()) joined.push_back(',');
                joined += platform::WideToUtf8(did);
            }
            DatabaseManager::Instance().SetSetting("deleted_downloads", joined);
        }
        BroadcastDownloadsUpdate();
        return;
    }
    if (action == L"retryDownload") {
        std::wstring url = GetJsonVal(jsonMessage, L"url");
        if (!url.empty() && (url.rfind(L"http://", 0) == 0 || url.rfind(L"https://", 0) == 0)) {
            if (!isTorMode_) {
                AcceleratedDownloadRequest req;
                req.url = url;
                req.targetDir = std::filesystem::path(GetDefaultDownloadFolderPath());
                req.maxSegments = 8;
                auto alive = aliveFlag_;
                req.onUpdated = [this, alive](uint64_t dlId, bool isNew, bool isFinished) {
                    struct RetryUiMsg {
                        MainWindow* win;
                        std::shared_ptr<std::atomic<bool>> alive;
                        uint64_t id;
                        bool isNew;
                        bool isFinished;
                    };
                    auto* m = new RetryUiMsg{this, alive, dlId, isNew, isFinished};
                    g_idle_add(+[](gpointer data) -> gboolean {
                        auto* msg = reinterpret_cast<RetryUiMsg*>(data);
                        if (*msg->alive) msg->win->OnDownloadUpdated(msg->id, msg->isNew, msg->isFinished);
                        delete msg;
                        return G_SOURCE_REMOVE;
                    }, m);
                };
                DownloadAcceleratorLinux::Instance().StartDownload(req);
            } else if (void* native = view->GetNativeWebViewHandle()) {
                std::string utf8 = platform::WideToUtf8(url);
                WebKitDownload* dl = webkit_web_view_download_uri(WEBKIT_WEB_VIEW(native), utf8.c_str());
                if (dl) g_object_unref(dl);
            }
        }
        return;
    }
}

} // namespace adenix

#endif // !_WIN32
