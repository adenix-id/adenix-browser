#include "browser_app.h"
#include "../shell/main_window.h"
#include "../utils/app_logger.h"
#include "../storage/database_manager.h"
#include "../profiles/profile_manager.h"
#include "../profiles/profile_shortcut.h"
#include "../localization/localization_manager.h"
#include "../downloads/download_manager.h"
#include "../tor/tor_manager.h"
#include "../integrations/nexafect/nexafect_client.h"
#include "../navigation/navigation_controller.h"
#include <ole2.h>
#include <shlobj.h>
#include <shellapi.h>
#include <thread>

namespace adenix {

namespace {
bool IsProcessPidAlive(DWORD pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        // ERROR_ACCESS_DENIED means an elevated instance with this PID IS still running!
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && (code == STILL_ACTIVE);
    CloseHandle(h);
    return alive;
}

void CleanupStaleEphemeralProfiles(const std::filesystem::path& profilesRoot) {
    std::error_code ec;
    if (!std::filesystem::exists(profilesRoot, ec) || ec) return;
    // Also clean legacy single "Private" dir ONLY if no other Private window is running
    for (const auto& entry : std::filesystem::directory_iterator(profilesRoot, ec)) {
        if (!entry.is_directory(ec)) continue;
        std::wstring name = entry.path().filename().wstring();
        const wchar_t* prefix = nullptr;
        if (name.rfind(L"Private_", 0) == 0) prefix = L"Private_";
        else if (name.rfind(L"CleanIncognito_", 0) == 0) prefix = L"CleanIncognito_";
        else if (name.rfind(L"Onion_", 0) == 0) prefix = L"Onion_";
        else if (name.rfind(L"AnycastFallback_", 0) == 0) prefix = L"AnycastFallback_";
        else if (name.rfind(L"Recovery_", 0) == 0) prefix = L"Recovery_";
        if (prefix) {
            try {
                std::wstring rest = name.substr(wcslen(prefix));
                size_t sep = rest.find(L'_');
                std::wstring pidPart = (sep != std::wstring::npos) ? rest.substr(0, sep) : rest;
                DWORD pid = static_cast<DWORD>(std::stoul(pidPart));
                if (!IsProcessPidAlive(pid)) {
                    std::filesystem::remove_all(entry.path(), ec);
                }
            } catch (...) {
                std::filesystem::remove_all(entry.path(), ec);
            }
        }
    }
}

HWND FindExistingWindowForProfile(const std::string& profileId, bool includeClosing = false) {
    HWND found = nullptr;
    uintptr_t targetHash = ComputeProfileWindowHash(profileId);
    struct SearchCtx { HWND found; uintptr_t hash; bool includeClosing; } ctx{nullptr, targetHash, includeClosing};
    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* sc = reinterpret_cast<SearchCtx*>(lParam);
        wchar_t cls[64] = {};
        if (GetClassNameW(hwnd, cls, 64) > 0 && wcscmp(cls, L"AdenixBrowserMainWindowClass") == 0) {
            if (!GetPropW(hwnd, L"AdenixBrowserPrivateMode")) {
                if (!sc->includeClosing && GetPropW(hwnd, L"AdenixWindowClosing") != nullptr) {
                    return TRUE;
                }
                HANDLE hProf = GetPropW(hwnd, L"AdenixBrowserProfileHash");
                if (hProf != nullptr && reinterpret_cast<uintptr_t>(hProf) == sc->hash) {
                    sc->found = hwnd;
                    return FALSE;
                }
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    found = ctx.found;
    return found;
}
} // namespace

BrowserApp::BrowserApp(HINSTANCE hInstance)
    : hInstance_(hInstance) {
    HRESULT hr = OleInitialize(nullptr);
    comInitialized_ = (hr == S_OK || hr == S_FALSE);
}

BrowserApp::~BrowserApp() {
    // Explicitly release MainWindow and all in-process child windows + WebView2 COM objects BEFORE OleUninitialize!
    mainWindow_.reset();
    MainWindow::ReleaseInProcessWindows();
    TorManager::Instance().StopTorProcess();
    DatabaseManager::Instance().Close();
    ProfileManager::Instance().Close();
    if (comInitialized_) {
        OleUninitialize();
        comInitialized_ = false;
    }
}

bool BrowserApp::InitializeDirectories(bool isIsolatedMode, const std::string& profileId) {
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData))) {
        userDataDir_ = std::filesystem::path(localAppData) / "Adenix" / "AdenixBrowser";
        CoTaskMemFree(localAppData);
    } else {
        userDataDir_ = "profiles";
    }

    std::error_code ec;
    if (!ProfileManager::Instance().IsInitialized()) {
        ProfileManager::Instance().Initialize(userDataDir_);
    }
    std::filesystem::path profilesRoot = userDataDir_ / "Profiles";
    std::filesystem::create_directories(profilesRoot / "Default", ec);
    // Run synchronous fast cleanup of dead leftover ephemeral dirs without orphaned detached thread races
    CleanupStaleEphemeralProfiles(profilesRoot);
    std::filesystem::create_directories(userDataDir_ / "Cache", ec);
    std::filesystem::create_directories(userDataDir_ / "Logs", ec);
    AppLogger::Initialize(userDataDir_ / "Logs");

    // Initialize per-profile Database (or isolated DB for Private, Clean Incognito, and Tor)
    DatabaseManager::Instance().SetPrivateIsolation(isIsolatedMode);
    if (isIsolatedMode) {
        DatabaseManager::Instance().SetHistoryRecordingEnabled(false);
    }
    std::filesystem::path dbPath;
    if (!profileId.empty()) {
        dbPath = ProfileManager::Instance().IsInitialized()
            ? (ProfileManager::Instance().GetProfileDirectory(profileId) / "adenix.db")
            : (profilesRoot / "Default" / "adenix.db");
    }
    // If profileId is empty (e.g. --tor/--clean-incognito while active profile is locked), OpenReadOnly falls back to empty :memory:
    bool dbOk = isIsolatedMode
        ? DatabaseManager::Instance().OpenReadOnly(dbPath)
        : DatabaseManager::Instance().Open(dbPath);
    if (!dbOk) {
        AppLogger::LogWarning(L"Storage", L"Failed to open profile SQLite DB: " + dbPath.wstring());
    }

    // Resolve resources/locales relative to executable first so CWD doesn't break launches
    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
    std::filesystem::path localesDir = exeDir / "resources" / "locales";
    if (!std::filesystem::exists(localesDir, ec) || ec) {
        localesDir = exeDir.parent_path().parent_path() / "resources" / "locales";
    }
    if (!std::filesystem::exists(localesDir, ec) || ec) {
        localesDir = "resources/locales";
    }
    std::string savedLang = DatabaseManager::Instance().GetSetting("language", "id-ID");
    LocalizationManager::Instance().Initialize(localesDir, savedLang);

    // Initialize Downloads
    std::string customDl = DatabaseManager::Instance().GetSetting("custom_download_folder", "");
    std::filesystem::path dlPath;
    if (!customDl.empty()) {
        int needed = MultiByteToWideChar(CP_UTF8, 0, customDl.c_str(), -1, nullptr, 0);
        if (needed > 1) {
            std::wstring wCustom(needed - 1, 0);
            MultiByteToWideChar(CP_UTF8, 0, customDl.c_str(), -1, wCustom.data(), needed);
            dlPath = wCustom;
        }
    }
    if (dlPath.empty()) {
        PWSTR pPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &pPath)) && pPath) {
            dlPath = pPath;
            CoTaskMemFree(pPath);
        } else {
            dlPath = userDataDir_ / "Downloads";
        }
    }
    DownloadManager::Instance().Initialize(dlPath);
    {
        std::string sortCat = DatabaseManager::Instance().GetSetting("download_sort_by_category", "0");
        DownloadManager::Instance().SetSortByCategory(sortCat == "1" || sortCat == "true");
        const DownloadCategory cats[] = {
            DownloadCategory::Video,
            DownloadCategory::Audio,
            DownloadCategory::Document,
            DownloadCategory::Image,
            DownloadCategory::Archive,
            DownloadCategory::Program,
        };
        for (DownloadCategory cat : cats) {
            std::string settingKey = "custom_download_folder_" + DownloadManager::CategoryKey(cat);
            std::string catDirUtf8 = DatabaseManager::Instance().GetSetting(settingKey, "");
            if (!catDirUtf8.empty()) {
                int needed = MultiByteToWideChar(CP_UTF8, 0, catDirUtf8.c_str(), -1, nullptr, 0);
                if (needed > 1) {
                    std::wstring wDir(static_cast<size_t>(needed - 1), 0);
                    MultiByteToWideChar(CP_UTF8, 0, catDirUtf8.c_str(), -1, wDir.data(), needed);
                    DownloadManager::Instance().SetCategoryDir(cat, wDir);
                }
            }
        }
    }

    // Initialize Tor
    TorManager::Instance().Initialize(userDataDir_);

    // Initialize NexaFect IPC
    NexaFectIntegrationManager::Instance().Initialize();

    return true;
}

int BrowserApp::Run(int nCmdShow, const std::wstring& cmdLine) {
    (void)cmdLine;
    bool isTor = false;
    bool isPrivate = false;
    bool isCleanIncognito = false;
    bool isNewWindow = false;
    bool isAppMode = false;
    bool isAnycastFallback = false;
    std::string requestedProfileId;
    std::wstring targetUrl;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        // Exact token-based parsing so URLs/paths containing "-tor" or "-private" never mis-trigger modes
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (arg.empty()) continue;
            if (_wcsicmp(arg.c_str(), L"--clean-incognito") == 0 ||
                _wcsicmp(arg.c_str(), L"-clean-incognito") == 0) {
                isCleanIncognito = true;
                isPrivate = true;
                continue;
            }
            if (_wcsnicmp(arg.c_str(), L"--profile=", 10) == 0 ||
                (_wcsicmp(arg.c_str(), L"--profile") == 0 && i + 1 < argc)) {
                std::wstring wProf = (_wcsnicmp(arg.c_str(), L"--profile=", 10) == 0)
                    ? arg.substr(10)
                    : std::wstring(argv[++i]);
                int need = WideCharToMultiByte(CP_UTF8, 0, wProf.c_str(), -1, nullptr, 0, nullptr, nullptr);
                if (need > 1) {
                    std::string pUtf8(need - 1, '\0');
                    WideCharToMultiByte(CP_UTF8, 0, wProf.c_str(), -1, pUtf8.data(), need, nullptr, nullptr);
                    requestedProfileId = ProfileManager::SanitizeProfileId(pUtf8);
                }
                continue;
            }
            if (_wcsicmp(arg.c_str(), L"--private") == 0 ||
                _wcsicmp(arg.c_str(), L"-private") == 0 ||
                _wcsicmp(arg.c_str(), L"/private") == 0 ||
                _wcsicmp(arg.c_str(), L"--incognito") == 0 ||
                _wcsicmp(arg.c_str(), L"-incognito") == 0 ||
                _wcsicmp(arg.c_str(), L"/incognito") == 0 ||
                _wcsicmp(arg.c_str(), L"--inprivate") == 0 ||
                _wcsicmp(arg.c_str(), L"-inprivate") == 0 ||
                _wcsicmp(arg.c_str(), L"/inprivate") == 0) {
                isPrivate = true;
                continue;
            }
            if (_wcsicmp(arg.c_str(), L"--tor") == 0 ||
                _wcsicmp(arg.c_str(), L"-tor") == 0 ||
                _wcsicmp(arg.c_str(), L"/tor") == 0) {
                isTor = true;
                isPrivate = true;
                continue;
            }
            if (_wcsicmp(arg.c_str(), L"--anycast-fallback") == 0) {
                isAnycastFallback = true;
                isNewWindow = true;
                continue;
            }
            if (_wcsicmp(arg.c_str(), L"--new-window") == 0 ||
                _wcsicmp(arg.c_str(), L"-new-window") == 0 ||
                _wcsicmp(arg.c_str(), L"/new-window") == 0) {
                isNewWindow = true;
                continue;
            }
            if (_wcsnicmp(arg.c_str(), L"--app=", 6) == 0) {
                std::wstring appUrl = arg.substr(6);
                if (!appUrl.empty()) {
                    auto appCat = NavigationController::ClassifyInput(appUrl);
                    if (appCat == UrlCategory::StandardHttps || appCat == UrlCategory::StandardHttp) {
                        std::wstring normalized = NavigationController::NormalizeToUrl(appUrl);
                        if (NavigationController::IsSafeWebNavigationScheme(normalized)) {
                            targetUrl = normalized;
                            isAppMode = true;
                            isNewWindow = true;
                        }
                    }
                }
                continue;
            }
            if (arg[0] == L'-' || arg[0] == L'/') {
                continue;
            }
            // Only skip the executable path if someone passed it without scheme as argv[1]
            std::wstring lowerArg = arg;
            for (auto& c : lowerArg) c = static_cast<wchar_t>(::towlower(c));
            bool hasHttpScheme = (lowerArg.rfind(L"http://", 0) == 0 || lowerArg.rfind(L"https://", 0) == 0);
            if (!hasHttpScheme && arg.size() >= 4 && _wcsicmp(arg.c_str() + arg.size() - 4, L".exe") == 0) {
                continue;
            }
            if (targetUrl.empty()) {
                auto cat = NavigationController::ClassifyInput(arg);
                if (cat != UrlCategory::InvalidOrUnsafe && cat != UrlCategory::SearchQuery) {
                    targetUrl = NavigationController::NormalizeToUrl(arg);
                } else if (arg.find(L'.') != std::wstring::npos &&
                           arg.find(L'\\') == std::wstring::npos &&
                           arg.find(L'/') == std::wstring::npos) {
                    targetUrl = L"https://" + arg;
                } else {
                    std::error_code ec;
                    if (std::filesystem::exists(arg, ec) && !ec) {
                        targetUrl = NavigationController::NormalizeToUrl(arg);
                    }
                }
            }
        }
        LocalFree(argv);
    }

    // Bootstrap ProfileManager first to resolve requested/active profile ID and password lock
    PWSTR baseLocalApp = nullptr;
    std::filesystem::path baseRoot;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &baseLocalApp)) && baseLocalApp) {
        baseRoot = std::filesystem::path(baseLocalApp) / "Adenix" / "AdenixBrowser";
        CoTaskMemFree(baseLocalApp);
    } else {
        baseRoot = "profiles";
    }
    ProfileManager::Instance().Initialize(baseRoot);

    std::string activeProfileId = requestedProfileId.empty()
        ? ProfileManager::Instance().GetActiveProfileId()
        : requestedProfileId;
    BrowserProfile checkProf;
    if (!ProfileManager::Instance().GetProfile(activeProfileId, &checkProf)) {
        activeProfileId = "default";
        ProfileManager::Instance().GetProfile(activeProfileId, &checkProf);
    }

    // If launched via main app shortcut (no --profile flag) while a non-default profile is already running
    // and Default isn't open yet, open Default cleanly alongside it without overwriting the persisted active profile preference.
    if (requestedProfileId.empty() && targetUrl.empty() && !isNewWindow &&
        !isPrivate && !isCleanIncognito && !isTor &&
        activeProfileId != "default" &&
        FindExistingWindowForProfile(activeProfileId) != nullptr &&
        FindExistingWindowForProfile("default") == nullptr) {
        activeProfileId = "default";
        ProfileManager::Instance().GetProfile(activeProfileId, &checkProf);
    }

    // Bind distinct AppUserModelID per profile/mode before creating any window so Taskbar shortcuts & icons isolate cleanly
    if (isTor) {
        SetCurrentProcessExplicitAppUserModelID(L"Adenix.Browser.Tor");
    } else if (isCleanIncognito) {
        SetCurrentProcessExplicitAppUserModelID(L"Adenix.Browser.CleanIncognito");
    } else if (isPrivate) {
        SetCurrentProcessExplicitAppUserModelID(L"Adenix.Browser.Private");
    } else {
        SetCurrentProcessExplicitAppUserModelID(BuildProfileAppUserModelId(activeProfileId).c_str());
    }

    // Forward external URLs to an existing NORMAL window matching the target profile
    if (!isNewWindow && !isPrivate && !isCleanIncognito && !isTor) {
        HWND existingHwnd = FindExistingWindowForProfile(activeProfileId);
        if (existingHwnd) {
            if (!targetUrl.empty()) {
                COPYDATASTRUCT cds{};
                cds.dwData = 1; // 1 = Navigate or Open Tab
                cds.cbData = static_cast<DWORD>((targetUrl.size() + 1) * sizeof(wchar_t));
                cds.lpData = const_cast<wchar_t*>(targetUrl.c_str());
                SendMessageW(existingHwnd, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds));
            }
            if (IsIconic(existingHwnd)) {
                ShowWindow(existingHwnd, SW_RESTORE);
            }
            SetForegroundWindow(existingHwnd);
            return 0;
        }
    }

    // Wait briefly if a previous window for this persistent profile is mid-closing so EBWebView locks settle cleanly
    if (!isCleanIncognito && !isTor) {
        for (int w = 0; w < 24; ++w) {
            HWND closingHwnd = FindExistingWindowForProfile(activeProfileId, true);
            if (!closingHwnd || GetPropW(closingHwnd, L"AdenixWindowClosing") == nullptr) {
                break;
            }
            Sleep(30);
        }
    }

    // Enforce Startup Profile Password Lock before initializing or revealing WebView2 tabs
    if (!isCleanIncognito && !isTor && checkProf.isLocked) {
        MainWindow tempPrompt(hInstance_);
        std::wstring msg = L"Profil \"" + checkProf.name + L"\" terkunci.\nMasukkan kata sandi untuk melanjutkan / Enter password to unlock:";
        std::wstring entered = tempPrompt.ShowPasswordPromptDialog(L"🔒 Adenix Profile Lock", msg);
        if (entered.empty() || !ProfileManager::Instance().VerifyProfilePassword(activeProfileId, entered)) {
            if (!entered.empty()) {
                tempPrompt.ShowAdenixDialog(
                    L"Adenix Profile Lock",
                    L"Kata sandi profil salah / Incorrect profile password.",
                    AdenixDialogType::Error,
                    L"OK");
            }
            return 0;
        }
    }

    if (!isCleanIncognito && !isTor && requestedProfileId.empty()) {
        ProfileManager::Instance().SetActiveProfileId(activeProfileId);
    }

    // Never reveal a locked profile's bookmarks/settings inside unauthenticated --clean-incognito or --tor sessions
    std::string dirProfileId = activeProfileId;
    if ((isCleanIncognito || isTor) && checkProf.isLocked) {
        dirProfileId.clear();
    }

    if (!InitializeDirectories(isPrivate || isCleanIncognito || isTor, dirProfileId)) {
        return 1;
    }

    mainWindow_ = std::make_unique<MainWindow>(hInstance_);
    mainWindow_->SetActiveProfileId(activeProfileId);
    if (!targetUrl.empty()) {
        mainWindow_->SetInitialUrl(targetUrl);
    }
    if (isTor) {
        mainWindow_->SetTorMode(true);
    } else if (isCleanIncognito) {
        mainWindow_->SetCleanIncognitoMode(true);
    } else if (isPrivate) {
        mainWindow_->SetPrivateMode(true);
    }
    if (isAnycastFallback) {
        mainWindow_->SetAnycastFallbackMode(true);
    }
    if (isAppMode) {
        mainWindow_->SetAppMode(true);
    }

    if (!mainWindow_->Create(1280, 820)) {
        AppLogger::LogError(L"Startup", L"MainWindow::Create failed.");
        return 1;
    }
    if (mainWindow_->GetHwnd()) {
        SetPropW(mainWindow_->GetHwnd(), L"AdenixBrowserProfileHash",
                 reinterpret_cast<HANDLE>(ComputeProfileWindowHash(activeProfileId)));
    }

    if (nCmdShow == 0) {
        nCmdShow = SW_SHOWNORMAL;
    }
    mainWindow_->Show(nCmdShow);

    MSG msg;
    BOOL gm = 0;
    while ((gm = GetMessage(&msg, nullptr, 0, 0)) > 0) {
        try {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        } catch (const std::exception& ex) {
            std::string whatStr = ex.what() ? ex.what() : "(empty)";
            std::wstring wWhat(whatStr.begin(), whatStr.end());
            AppLogger::LogError(L"UIMessageLoop", L"Exception in UI message dispatch: " + wWhat);
        } catch (...) {
            AppLogger::LogError(L"UIMessageLoop", L"Unknown exception in UI message dispatch");
        }
    }
    if (gm == -1) {
        AppLogger::LogError(L"UIMessageLoop", L"GetMessage failed with LastError=" + std::to_wstring(GetLastError()));
    }

    mainWindow_.reset();
    return static_cast<int>(msg.wParam);
}

} // namespace adenix
