#ifndef _WIN32

#include "browser_app.h"
#include "../downloads/download_accelerator_linux.h"
#include "../downloads/download_manager.h"
#include "../integrations/nexafect/nexafect_client.h"
#include "../localization/localization_manager.h"
#include "../navigation/navigation_controller.h"
#include "../network/secure_dns_proxy_linux.h"
#include "../profiles/profile_manager.h"
#include "../shields/shields_engine.h"
#include "../storage/database_manager.h"
#include "../tor/tor_manager.h"
#include "../utils/app_logger.h"
#include "../utils/platform_utils.h"
#include "../vpn/vpn_manager.h"
#include "../shell/main_window.h"

#include <gio/gio.h>
#include <gio/gunixsocketaddress.h>
#include <gtk/gtk.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <signal.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace adenix {

namespace {

void CleanupStaleIsolatedTempDirs() {
    std::error_code ec;
    std::filesystem::path tmpRoot = std::filesystem::temp_directory_path(ec);
    if (ec || tmpRoot.empty()) return;
    const std::string prefix = "AdenixIsolated_";
    for (const auto& entry : std::filesystem::directory_iterator(tmpRoot, ec)) {
        if (!entry.is_directory()) continue;
        std::string name = entry.path().filename().string();
        if (name.rfind(prefix, 0) != 0) continue;
        std::string pidStr = name.substr(prefix.size());
        if (pidStr.empty()) continue;
        char* endPtr = nullptr;
        long pidVal = std::strtol(pidStr.c_str(), &endPtr, 10);
        if (!endPtr || *endPtr != '\0' || pidVal <= 1) continue;
        pid_t pid = static_cast<pid_t>(pidVal);
        if (pid == ::getpid()) continue;
        if (::kill(pid, 0) != 0 && errno == ESRCH) {
            std::filesystem::remove_all(entry.path(), ec);
        }
    }
}

std::filesystem::path GetSingleInstanceSocketPath(const std::string& profileId) {
    const char* xdgRuntime = std::getenv("XDG_RUNTIME_DIR");
    std::error_code ec;
    std::filesystem::path baseDir = (xdgRuntime && *xdgRuntime)
        ? std::filesystem::path(xdgRuntime)
        : std::filesystem::temp_directory_path(ec);
    std::string sid = ProfileManager::SanitizeProfileId(profileId);
    if (sid.empty()) sid = "default";
    return baseDir / ("adenix-" + sid + ".sock");
}

bool TryForwardToRunningInstance(const std::filesystem::path& sockPath, const std::wstring& initialUrl) {
    std::error_code ec;
    if (!std::filesystem::exists(sockPath, ec)) return false;
    GSocketAddress* addr = g_unix_socket_address_new(sockPath.c_str());
    if (!addr) return false;
    GSocketClient* client = g_socket_client_new();
    GSocketConnection* conn = g_socket_client_connect(client, G_SOCKET_CONNECTABLE(addr), nullptr, nullptr);
    g_object_unref(client);
    g_object_unref(addr);
    if (!conn) return false;

    std::string payload = "OPEN\t" + platform::WideToUtf8(initialUrl) + "\n";
    GOutputStream* out = g_io_stream_get_output_stream(G_IO_STREAM(conn));
    if (out) {
        gsize written = 0;
        g_output_stream_write_all(out, payload.data(), payload.size(), &written, nullptr, nullptr);
        g_output_stream_flush(out, nullptr, nullptr);
    }
    g_io_stream_close(G_IO_STREAM(conn), nullptr, nullptr);
    g_object_unref(conn);
    return true;
}

std::string NormalizeSupportedLocale(const std::string& raw) {
    static const char* kSupported[] = {"id-ID", "en-US", "ms-MY", "es-ES", "pt-BR", "zh-CN", "ja-JP"};
    for (const char* code : kSupported) {
        if (raw == code) return raw;
    }
    return "id-ID";
}

} // namespace

BrowserApp::BrowserApp(int argc, char** argv)
    : argc_(argc), argv_(argv) {}

BrowserApp::~BrowserApp() {
    mainWindow_.reset();
    DownloadAcceleratorLinux::Instance().Shutdown();
    SecureDnsProxy::Instance().Stop();
    TorManager::Instance().StopTorProcess();
    DatabaseManager::Instance().Close();
    ProfileManager::Instance().Close();
}

bool BrowserApp::InitializeDirectories(bool isIsolatedMode, const std::string& profileId) {
    std::filesystem::path root = platform::GetUserDataRootDir();
    std::error_code ec;
    std::filesystem::create_directories(root, ec);

    ProfileManager::Instance().Initialize(root);
    if (isIsolatedMode) {
        userDataDir_ = std::filesystem::temp_directory_path(ec) / ("AdenixIsolated_" + std::to_string(::getpid()));
        std::filesystem::create_directories(userDataDir_, ec);
    } else {
        std::string sid = ProfileManager::SanitizeProfileId(profileId);
        if (!ProfileManager::Instance().GetProfile(sid, nullptr)) sid = "default";
        ProfileManager::Instance().SetActiveProfileId(sid);
        userDataDir_ = ProfileManager::Instance().GetProfileDirectory(sid);
        std::filesystem::create_directories(userDataDir_, ec);
    }
    return true;
}

int BrowserApp::Run(int nCmdShow, const std::wstring& /*cmdLine*/) {
    AppLogger::Initialize();
    AppLogger::InstallFatalHandlers();
    CleanupStaleIsolatedTempDirs();

    int gtkArgc = argc_;
    char** gtkArgv = argv_;
    if (!gtk_init_check(&gtkArgc, &gtkArgv)) {
        return 1;
    }

    bool isPrivate = false;
    bool isCleanIncognito = false;
    bool isTor = false;
    bool isAppMode = false;
    bool forceNewWindow = false;
    bool anycastFallback = false;
    std::string requestedProfile;
    std::wstring initialUrl;
    bool stopOptionParsing = false;

    for (int i = 1; i < argc_; ++i) {
        if (!argv_ || !argv_[i]) continue;
        std::string arg(argv_[i]);
        if (!stopOptionParsing) {
            if (arg == "--") {
                stopOptionParsing = true;
                continue;
            }
            if (arg == "--private" || arg == "-private" || arg == "--incognito" || arg == "--inprivate") {
                isPrivate = true;
                continue;
            }
            if (arg == "--clean-incognito") {
                isPrivate = true;
                isCleanIncognito = true;
                continue;
            }
            if (arg == "--tor") {
                isTor = true;
                continue;
            }
            if (arg == "--new-window") {
                forceNewWindow = true;
                continue;
            }
            if (arg == "--anycast-fallback") {
                anycastFallback = true;
                continue;
            }
            if (arg == "--app") {
                isAppMode = true;
                continue;
            }
            if (arg.rfind("--app=", 0) == 0) {
                isAppMode = true;
                std::wstring appUrl = platform::Utf8ToWide(arg.substr(6));
                if (appUrl.rfind(L"http://", 0) == 0 || appUrl.rfind(L"https://", 0) == 0) {
                    initialUrl = appUrl;
                }
                continue;
            }
            if (arg.rfind("--profile=", 0) == 0) {
                requestedProfile = arg.substr(10);
                continue;
            }
            if (arg == "--profile" && i + 1 < argc_ && argv_[i + 1]) {
                requestedProfile = argv_[++i];
                continue;
            }
            if (!arg.empty() && arg[0] == '-') {
                continue;
            }
        }
        if (initialUrl.empty() && !arg.empty()) {
            std::wstring raw = platform::Utf8ToWide(arg);
            std::wstring normalized = NavigationController::NormalizeToUrl(raw);
            initialUrl = normalized.empty() ? raw : normalized;
        }
    }
    if (anycastFallback) {
        AppLogger::LogInfo(L"NET", L"--anycast-fallback active on startup");
    }

    bool isolated = (isCleanIncognito || isTor);
    std::filesystem::path root = platform::GetUserDataRootDir();
    std::error_code rootEc;
    std::filesystem::create_directories(root, rootEc);
    ProfileManager::Instance().Initialize(root);
    if (requestedProfile.empty()) {
        requestedProfile = ProfileManager::Instance().GetActiveProfileId();
    }

    // Single-instance forwarding per profile for normal top-level windows
    GSocketListener* singleInstanceListener = nullptr;
    std::filesystem::path sockPath;
    if (!isolated && !isPrivate && !isAppMode) {
        std::filesystem::path candidate = GetSingleInstanceSocketPath(requestedProfile);
        if (!forceNewWindow) {
            if (TryForwardToRunningInstance(candidate, initialUrl)) {
                return 0;
            }
            std::filesystem::remove(candidate, rootEc);
            sockPath = candidate;
        } else {
            // Even with --new-window, claim the listener socket if no live primary instance owns it yet
            bool aliveOwner = false;
            if (std::filesystem::exists(candidate, rootEc)) {
                if (GSocketAddress* addr = g_unix_socket_address_new(candidate.c_str())) {
                    GSocketClient* probe = g_socket_client_new();
                    if (GSocketConnection* conn = g_socket_client_connect(probe, G_SOCKET_CONNECTABLE(addr), nullptr, nullptr)) {
                        aliveOwner = true;
                        g_io_stream_close(G_IO_STREAM(conn), nullptr, nullptr);
                        g_object_unref(conn);
                    }
                    g_object_unref(probe);
                    g_object_unref(addr);
                }
            }
            if (!aliveOwner) {
                std::filesystem::remove(candidate, rootEc);
                sockPath = candidate;
            }
        }
    }

    // Enforce profile password lock on startup / CLI --profile launches!
    if (!isolated) {
        std::string sid = ProfileManager::SanitizeProfileId(requestedProfile);
        BrowserProfile targetProf;
        if (ProfileManager::Instance().GetProfile(sid, &targetProf) && targetProf.isLocked) {
            bool unlocked = false;
            std::string errText;
            for (int attempt = 0; attempt < 5; ++attempt) {
                GtkWidget* dlg = gtk_dialog_new_with_buttons(
                    "Profile Locked / Profil Terkunci", nullptr, GTK_DIALOG_MODAL,
                    "_Cancel", GTK_RESPONSE_CANCEL, "_Unlock", GTK_RESPONSE_OK, nullptr);
                gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_CENTER);
                gtk_window_set_default_size(GTK_WINDOW(dlg), 360, -1);
                GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
                gtk_widget_set_margin_start(box, 16);
                gtk_widget_set_margin_end(box, 16);
                gtk_widget_set_margin_top(box, 14);
                gtk_widget_set_margin_bottom(box, 10);
                std::string prompt = "Enter password for profile \"" + platform::WideToUtf8(targetProf.name) + "\":";
                gtk_box_pack_start(GTK_BOX(box), gtk_label_new(prompt.c_str()), FALSE, FALSE, 0);
                if (!errText.empty()) {
                    GtkWidget* errLbl = gtk_label_new(errText.c_str());
                    gtk_box_pack_start(GTK_BOX(box), errLbl, FALSE, FALSE, 0);
                }
                GtkWidget* entry = gtk_entry_new();
                gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
                gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
                gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
                gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
                gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
                gtk_widget_show_all(dlg);
                int resp = gtk_dialog_run(GTK_DIALOG(dlg));
                std::wstring entered = (resp == GTK_RESPONSE_OK)
                    ? platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(entry)))
                    : L"";
                gtk_widget_destroy(dlg);
                if (resp != GTK_RESPONSE_OK) {
                    return 0;
                }
                if (ProfileManager::Instance().VerifyProfilePassword(sid, entered)) {
                    unlocked = true;
                    break;
                }
                errText = "Incorrect password. Please try again.";
            }
            if (!unlocked) {
                return 0;
            }
        }
    }

    InitializeDirectories(isolated, requestedProfile);

    // P0: Open profile database ReadOnly when running in Private / Clean Incognito / Tor mode
    std::filesystem::path profileDbPath = ProfileManager::Instance().GetProfileDirectory(
        ProfileManager::SanitizeProfileId(requestedProfile)) / "adenix.db";
    if (isPrivate || isCleanIncognito || isTor) {
        std::filesystem::path dbToOpen = isolated ? profileDbPath : (userDataDir_ / "adenix.db");
        if (std::filesystem::exists(dbToOpen, rootEc)) {
            DatabaseManager::Instance().OpenReadOnly(dbToOpen);
        } else {
            DatabaseManager::Instance().Open(userDataDir_ / "adenix.db");
        }
        DatabaseManager::Instance().SetPrivateIsolation(true);
        DatabaseManager::Instance().SetHistoryRecordingEnabled(false);
    } else {
        DatabaseManager::Instance().Open(userDataDir_ / "adenix.db");
    }

    // Read persisted UI language from DB before initializing LocalizationManager (fixes §11 parity)
    std::string initialLocale = NormalizeSupportedLocale(DatabaseManager::Instance().GetSetting("language", "id-ID"));
    std::filesystem::path resDir = platform::ResolveResourcesDir();
    LocalizationManager::Instance().Initialize(resDir / "locales", initialLocale);
    ShieldsEngine::Initialize();

    std::string savedDlDir = DatabaseManager::Instance().GetSetting("custom_download_folder", "");
    DownloadManager::Instance().Initialize(
        savedDlDir.empty() ? platform::GetUserDownloadsDir() : std::filesystem::path(savedDlDir));

    VpnManager::Instance().Initialize(std::make_unique<MockVpnProvider>());
    NexaFectIntegrationManager::Instance().Initialize(std::make_unique<NexaFectHttpClient>());
    TorManager::Instance().Initialize(userDataDir_);

    mainWindow_ = std::make_unique<MainWindow>(nullptr);
    mainWindow_->SetActiveProfileId(requestedProfile);
    mainWindow_->SetUserDataDir(userDataDir_);
    if (isCleanIncognito) mainWindow_->SetCleanIncognitoMode(true);
    else if (isPrivate) mainWindow_->SetPrivateMode(true);
    if (isTor) mainWindow_->SetTorMode(true);
    if (isAppMode) mainWindow_->SetAppMode(true);
    if (!initialUrl.empty()) mainWindow_->SetInitialUrl(initialUrl);

    if (!mainWindow_->Create(1280, 840)) {
        return 1;
    }

    if (!sockPath.empty()) {
        singleInstanceListener = G_SOCKET_LISTENER(g_socket_service_new());
        GSocketAddress* addr = g_unix_socket_address_new(sockPath.c_str());
        GError* err = nullptr;
        if (addr && g_socket_listener_add_address(singleInstanceListener, addr,
                                                  G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT,
                                                  nullptr, nullptr, &err)) {
            auto onIncoming = +[](GSocketService*, GSocketConnection* conn, GObject*, gpointer ud) -> gboolean {
                auto* win = reinterpret_cast<MainWindow*>(ud);
                if (!win || !conn) return TRUE;
                GInputStream* in = g_io_stream_get_input_stream(G_IO_STREAM(conn));
                char buf[4096] = {0};
                gssize n = in ? g_input_stream_read(in, buf, sizeof(buf) - 1, nullptr, nullptr) : 0;
                std::string req = (n > 0) ? std::string(buf, static_cast<size_t>(n)) : "";
                if (req.rfind("OPEN\t", 0) == 0) {
                    std::string urlUtf8 = req.substr(5);
                    while (!urlUtf8.empty() && (urlUtf8.back() == '\n' || urlUtf8.back() == '\r')) {
                        urlUtf8.pop_back();
                    }
                    auto* payload = new std::pair<MainWindow*, std::string>(win, urlUtf8);
                    g_idle_add(+[](gpointer data) -> gboolean {
                        std::unique_ptr<std::pair<MainWindow*, std::string>> p(
                            reinterpret_cast<std::pair<MainWindow*, std::string>*>(data));
                        if (p->first && p->first->GetHwnd()) {
                            if (!p->second.empty()) {
                                p->first->CreateNewTab(platform::Utf8ToWide(p->second), true);
                            }
                            gtk_window_present(GTK_WINDOW(p->first->GetHwnd()));
                        }
                        return G_SOURCE_REMOVE;
                    }, payload);
                }
                return TRUE;
            };
            g_signal_connect(singleInstanceListener, "incoming", G_CALLBACK(onIncoming), mainWindow_.get());
            g_socket_service_start(G_SOCKET_SERVICE(singleInstanceListener));
        }
        if (err) g_error_free(err);
        if (addr) g_object_unref(addr);
    }

    mainWindow_->Show(nCmdShow);
    gtk_main();

    if (singleInstanceListener) {
        g_socket_service_stop(G_SOCKET_SERVICE(singleInstanceListener));
        g_socket_listener_close(singleInstanceListener);
        g_object_unref(singleInstanceListener);
        std::filesystem::remove(sockPath, rootEc);
    }

    // Release window, WebKit, Accelerator, Tor, and SQLite handles BEFORE cleaning up isolated temp directory
    mainWindow_.reset();
    DownloadAcceleratorLinux::Instance().Shutdown();
    SecureDnsProxy::Instance().Stop();
    TorManager::Instance().StopTorProcess();
    DatabaseManager::Instance().Close();
    ProfileManager::Instance().Close();

    if (isolated && !userDataDir_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(userDataDir_, ec);
    }
    return 0;
}

} // namespace adenix

#endif // !_WIN32
