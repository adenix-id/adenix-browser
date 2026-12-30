#include <arpa/inet.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <netinet/in.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <gtk/gtk.h>

#include "browser/browser_engine_adapter.h"
#include "downloads/download_accelerator_linux.h"
#include "downloads/download_manager.h"
#include "integrations/nexafect/nexafect_client.h"
#include "localization/localization_manager.h"
#include "memory/memory_manager.h"
#include "navigation/navigation_controller.h"
#include "network/secure_dns_proxy_linux.h"
#include "profiles/browser_importer.h"
#include "profiles/profile_manager.h"
#include "profiles/profile_shortcut.h"
#include "sessions/session_manager.h"
#include "shell/main_window.h"
#include "shields/shields_engine.h"
#include "storage/database_manager.h"
#include "tabs/tab_manager.h"
#include "tabs/tab_model.h"
#include "tor/tor_manager.h"
#include "translate/page_translator.h"
#include "utils/app_logger.h"
#include "utils/platform_utils.h"
#include "utils/qr_generator.h"
#include "vpn/vpn_manager.h"

using namespace adenix;

int g_passedTests = 0;
int g_failedTests = 0;

#define TEST_ASSERT(cond, msg)                                                              \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::cerr << "[-] FAILED: " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            g_failedTests++;                                                                \
            return;                                                                         \
        }                                                                                   \
    } while (0)

#define RUN_TEST(testFunc)                                         \
    do {                                                           \
        std::cout << "[*] Running " << #testFunc << "... ";        \
        int prevFailures = g_failedTests;                          \
        testFunc();                                                \
        if (g_failedTests == prevFailures) {                       \
            std::cout << "PASSED\n";                               \
            g_passedTests++;                                       \
        }                                                          \
    } while (0)

void TestUrlClassifier() {
    TEST_ASSERT(NavigationController::ClassifyInput(L"https://example.com") == UrlCategory::StandardHttps, "https url");
    TEST_ASSERT(NavigationController::ClassifyInput(L"http://example.org") == UrlCategory::StandardHttp, "http url");
    TEST_ASSERT(NavigationController::ClassifyInput(L"adenix://newtab") == UrlCategory::InternalAdenix, "internal url");
    TEST_ASSERT(NavigationController::ClassifyInput(L"javascript:alert(1)") == UrlCategory::InvalidOrUnsafe, "javascript rejected");
    TEST_ASSERT(NavigationController::ClassifyInput(L"data:text/html,test") == UrlCategory::InvalidOrUnsafe, "data url rejected");
    TEST_ASSERT(NavigationController::ClassifyInput(L"best low ram browser 2026") == UrlCategory::SearchQuery, "search query");
    TEST_ASSERT(NavigationController::ClassifyInput(L"duckduckgo.com") == UrlCategory::StandardHttps, "domain without scheme");
    TEST_ASSERT(NavigationController::ClassifyInput(L"http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion") == UrlCategory::OnionService, "onion url");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"duckduckgo.com") == L"https://duckduckgo.com", "normalize domain");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"localhost:8080") == L"http://localhost:8080", "normalize localhost");
    TEST_ASSERT(NavigationController::ClassifyInput(L"/home/user/doc.pdf") == UrlCategory::FileLocal, "linux local path");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"/home/user/doc.pdf") == L"file:///home/user/doc.pdf", "normalize linux path");
}

void TestTabLifecycleAndManager() {
    TabManager mgr;
    auto t1 = mgr.CreateTab(L"https://site1.com", L"Site 1", true);
    auto t2 = mgr.CreateTab(L"https://site2.com", L"Site 2", false);
    TEST_ASSERT(mgr.GetTabCount() == 2, "tab count 2");
    TEST_ASSERT(mgr.GetActiveTab()->GetId() == t1->GetId(), "t1 active");
    mgr.SelectTab(t2->GetId());
    TEST_ASSERT(mgr.GetActiveTab()->GetId() == t2->GetId(), "t2 active");
    auto dup = mgr.DuplicateTab(t2->GetId());
    TEST_ASSERT(mgr.GetTabCount() == 3 && dup->GetUrl() == L"https://site2.com", "duplicate tab");
    mgr.CloseTab(t2->GetId());
    auto restored = mgr.ReopenLastClosedTab();
    TEST_ASSERT(restored != nullptr && restored->GetUrl() == L"https://site2.com", "reopen closed tab");
    uint32_t gid = mgr.CreateTabGroup({t1->GetId()}, L"Work", 0x00D2FF);
    TEST_ASSERT(gid != 0 && t1->GetGroupId() == gid, "tab group assign");
}

void TestMemoryManager() {
    MemoryManager mem;
    mem.Initialize();
    TEST_ASSERT(mem.IsAutoDiscardEnabled(), "auto_discard defaults to true");
    mem.SetMemoryTarget(MemoryTargetPreset::Balanced);
    uint64_t balancedTimeout = mem.GetSleepTimeoutSeconds();
    TEST_ASSERT(balancedTimeout == 120 || balancedTimeout == 240 || balancedTimeout == 360,
                "balanced sleep timeout is RAM-adaptive (120/240/360s)");
    auto m = mem.GetCurrentMetrics();
    TEST_ASSERT(m.systemTotalPhysicalBytes > 0, "linux system RAM detected");
    TEST_ASSERT(m.workingSetBytes > 0, "linux process RSS detected");
    TEST_ASSERT(m.processTreeWorkingSetBytes >= m.workingSetBytes,
                "linux GetAllDescendantPids / processTree RSS populated");
    TEST_ASSERT(MemoryManager::FormatBytes(1024 * 1024 * 50) == L"50.0 MB", "format bytes");

    std::vector<std::shared_ptr<TabModel>> tabs;
    auto a = std::make_shared<TabModel>(1, L"https://active.com", L"A");
    a->SetActive(true);
    auto b = std::make_shared<TabModel>(2, L"https://idle.com", L"B");
    b->SetActive(false);
    auto wa = std::make_shared<TabModel>(3, L"https://web.whatsapp.com/", L"WhatsApp");
    wa->SetActive(false);
    tabs.push_back(a);
    tabs.push_back(b);
    tabs.push_back(wa);
    mem.SetSmartSleepEnabled(true);
    mem.SetSleepTimeoutSeconds(0);
    bool suspended = false;
    bool waSuspended = false;
    mem.EvaluateMemoryPolicy(tabs, [&](std::shared_ptr<TabModel> t) {
        if (t->GetId() == 2) suspended = true;
        if (t->GetId() == 3) waSuspended = true;
    }, nullptr);
    TEST_ASSERT(suspended, "idle tab suspended");
    TEST_ASSERT(!waSuspended, "realtime whatsapp tab protected from suspend");
}

void TestDatabaseAndEncryptedVault() {
    std::filesystem::path testDb = std::filesystem::temp_directory_path() / "adenix_linux_test.db";
    std::error_code ec;
    std::filesystem::remove(testDb, ec);

    DatabaseManager& db = DatabaseManager::Instance();
    TEST_ASSERT(db.Open(testDb), "open sqlite db");
    TEST_ASSERT(db.AddBookmark(L"Adenix", L"https://adenix.biz.id"), "add bookmark");
    TEST_ASSERT(db.IsBookmarked(L"https://adenix.biz.id"), "is bookmarked");
    TEST_ASSERT(db.RecordVisit(L"https://linuxmint.com", L"Linux Mint"), "record visit");
    TEST_ASSERT(!db.SearchHistory(L"mint").empty(), "search history");
    TEST_ASSERT(db.SetSetting("theme", "dark") && db.GetSetting("theme") == "dark", "settings roundtrip");

    // AES-256-GCM Encrypted Password Vault on Linux
    TEST_ASSERT(db.SavePassword(L"https://example.com", L"habil", L"SuperSecret!2026"), "save encrypted password");
    auto pws = db.GetSavedPasswords();
    TEST_ASSERT(pws.size() == 1 && pws[0].username == L"habil", "list saved passwords");
    TEST_ASSERT(db.RevealPassword(pws[0].id) == L"SuperSecret!2026", "decrypt saved password via OpenSSL AES-GCM");

    // Reading list & favicon limit
    TEST_ASSERT(db.AddReadingListItem(L"Linux Guide", L"https://kernel.org"), "add reading list");
    TEST_ASSERT(!db.GetReadingList(true).empty(), "get reading list");
    db.SaveFavicon(L"adenix.biz.id", {0x89, 0x50, 0x4E, 0x47});
    db.SaveFavicon(L"kernel.org", {0x89, 0x50, 0x4E, 0x47});
    auto fav1 = db.GetAllFavicons(1);
    TEST_ASSERT(fav1.size() == 1, "GetAllFavicons respects limit=1");
    auto favAll = db.GetAllFavicons();
    TEST_ASSERT(favAll.size() == 2, "GetAllFavicons default limit returns saved favicons");

    db.Close();
    std::filesystem::remove(testDb, ec);
}

void TestProfileManagerAndAvatars() {
    std::filesystem::path root = std::filesystem::temp_directory_path() / "adenix_linux_profiles_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    ProfileManager& pm = ProfileManager::Instance();
    TEST_ASSERT(pm.Initialize(root), "ProfileManager init");
    BrowserProfile work;
    TEST_ASSERT(pm.CreateProfile(L"Kerja", L"💼", "#7C3AED", L"pass123", &work), "create locked profile");
    TEST_ASSERT(pm.VerifyProfilePassword(work.id, L"pass123"), "verify right password");
    TEST_ASSERT(!pm.VerifyProfilePassword(work.id, L"wrong"), "reject wrong password");
    TEST_ASSERT(ExtractProfileInitials(L"Habil Studio") == L"HS", "extract initials");

    std::vector<uint8_t> png;
    TEST_ASSERT(RenderProfileAvatarPngBytes(work, pm.GetProfileDirectory(work.id), 48, png) && !png.empty(), "render avatar PNG via Cairo");

    TEST_ASSERT(!pm.DeleteProfile("default"), "cannot delete default");
    TEST_ASSERT(pm.DeleteProfile(work.id), "delete profile");
    pm.Close();
    std::filesystem::remove_all(root, ec);
}

void TestLocalizationAndShields() {
    LocalizationManager& lm = LocalizationManager::Instance();
    lm.Initialize("resources/locales", "en-US");
    TEST_ASSERT(lm.GetString("app_name") == L"Adenix Browser", "en-US app_name");
    lm.SetLocale("id-ID");
    TEST_ASSERT(lm.GetString("new_tab") == L"Tab Baru", "id-ID new_tab");

    ShieldsEngine::Initialize();
    TEST_ASSERT(ShieldsEngine::GetRuleCount() > 20, "shields rules loaded");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://doubleclick.net/ads.js"), "ad blocked");
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://github.com/torvalds/linux"), "clean site allowed");
}

void TestDownloadsVpnTorNexaFetchQr() {
    auto& dm = DownloadManager::Instance();
    std::filesystem::path dlDir = std::filesystem::temp_directory_path() / "adenix_dl_test";
    dm.Initialize(dlDir);
    TEST_ASSERT(DownloadManager::IsSafePath(dlDir / "a.zip", dlDir), "safe download path");
    TEST_ASSERT(!DownloadManager::IsSafePath(dlDir / ".." / "evil.sh", dlDir), "traversal blocked");
    uint64_t id = dm.CreateDownload(L"https://example.com/a.zip", L"a.zip", 1000);
    dm.UpdateProgress(id, 500, 1000);
    TEST_ASSERT(dm.GetDownload(id)->progressPercent == 50.0, "download progress 50%");

    VpnManager& vm = VpnManager::Instance();
    vm.Initialize(std::make_unique<MockVpnProvider>());
    TEST_ASSERT(vm.Connect("sg-01") && vm.GetState() == VpnConnectionState::Connected, "vpn connect");
    TEST_ASSERT(vm.Disconnect(), "vpn disconnect");

    TorManager& tm = TorManager::Instance();
    tm.Initialize(std::filesystem::temp_directory_path() / "adenix_tor_test");
    TEST_ASSERT(TorManager::IsValidOnionV3Address(L"duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion"), "valid v3 onion");
    TEST_ASSERT(!TorManager::IsValidOnionV3Address(L"short.onion"), "invalid onion");

    NexaFectIntegrationManager& nm = NexaFectIntegrationManager::Instance();
    nm.Initialize(std::make_unique<MockNexaFectClient>());
    std::string tid;
    TEST_ASSERT(nm.TryHandoffDownload(L"https://example.com/file.zip", L"file.zip", L"https://example.com", "normal", &tid), "nexafetch handoff");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"http://secret56charonionaddress.onion/a.zip", "onion"), "onion handoff blocked");

    // QR Generator & Math calculator
    QrMatrix qr = EncodeQrCodeUtf8("https://adenix.biz.id");
    TEST_ASSERT(qr.size >= 21, "QR generated");
    std::wstring mathOut;
    TEST_ASSERT(MainWindow::TryEvaluateMathExpression(L"2 + 3 * 4", mathOut) && mathOut == L"14", "omnibox math eval");

    // Page translator JSON parser
    std::wstring srcLang, translated;
    TEST_ASSERT(translate::ParseGoogleTranslateDj1Response(
        R"({"sentences":[{"trans":"Halo dunia"}],"src":"en"})", srcLang, translated) &&
        srcLang == L"en" && translated == L"Halo dunia", "translator parser");
}

void TestWebKitEngineIfDisplayAvailable() {
    int argc = 0;
    char** argv = nullptr;
    if (!gtk_init_check(&argc, &argv)) {
        std::cout << "(skipped: headless no DISPLAY) ";
        return;
    }
    auto engine = CreateDefaultBrowserEngine();
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "adenix_wk_test";
    bool initOk = false;
    engine->Initialize(dir, [&](bool ok) { initOk = ok; });
    TEST_ASSERT(initOk && engine->IsInitialized(), "WebKitGTK engine init");
    TEST_ASSERT(engine->GetEngineVersion().find(L"WebKitGTK") == 0, "engine version");

    std::shared_ptr<IBrowserView> view;
    engine->CreateBrowserView(nullptr, dir, L"adenix://newtab", [&](std::shared_ptr<IBrowserView> v) { view = v; });
    TEST_ASSERT(view != nullptr, "WebKitBrowserView created");
    std::shared_ptr<IBrowserView> view2;
    engine->CreateBrowserView(nullptr, dir, L"adenix://help", [&](std::shared_ptr<IBrowserView> v) { view2 = v; });
    TEST_ASSERT(view2 != nullptr, "second WebKitBrowserView (help) created");
    // Exercise SetLowMemoryTarget refcount & unlocked cache model update across shared context
    view2->SetLowMemoryTarget(true);
    view->SetLowMemoryTarget(true);
    view->SetLowMemoryTarget(false);
    view2->SetLowMemoryTarget(false);
    view2->SetLowMemoryTarget(true);
    view->SetUserAgentOverride(L"CustomTestUA/1.0");
    TEST_ASSERT(view->GetUserAgentOverride() == L"CustomTestUA/1.0", "UA override");
    view->ZoomIn();
    TEST_ASSERT(view->GetZoomFactor() > 1.05, "zoom in");
    view->ResetZoom();
    view2->Close();
    view->Close();
    engine->Shutdown();
}

void TestMainWindowGuiIfDisplayAvailable() {
    int argc = 0;
    char** argv = nullptr;
    if (!gtk_init_check(&argc, &argv)) {
        std::cout << "(skipped: headless no DISPLAY) ";
        return;
    }
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "adenix_win_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ProfileManager::Instance().Initialize(dir);
    DatabaseManager::Instance().Open(dir / "adenix.db");
    DownloadManager::Instance().Initialize(dir / "dl");

    MainWindow win(nullptr);
    win.SetUserDataDir(dir);
    TEST_ASSERT(win.Create(1024, 700), "MainWindow::Create succeeded");
    TEST_ASSERT(win.GetHwnd() != nullptr, "GTK window handle valid");
    TEST_ASSERT(win.GetTabManager()->GetTabCount() >= 1, "initial tab created");
    TEST_ASSERT(win.HandleAcceleratorKey('H', true, false, false), "Ctrl+H handled");
    TEST_ASSERT(win.HandleAcceleratorKey('J', true, false, false), "Ctrl+J handled");
    TEST_ASSERT(win.HandleAcceleratorKey('F', true, false, false), "Ctrl+F handled");
    TEST_ASSERT(win.HandleAcceleratorKey(0x7A, false, false, false), "F11 handled");
    TEST_ASSERT(win.HandleAcceleratorKey(0x1B, false, false, false), "Esc handled");
    size_t tabsBeforeF1 = win.GetTabManager()->GetTabCount();
    TEST_ASSERT(win.HandleAcceleratorKey(0x70, false, false, false), "F1 handled");
    TEST_ASSERT(win.GetTabManager()->GetTabCount() == tabsBeforeF1 + 1, "F1 opens adenix://help tab");
    TEST_ASSERT(win.GetTabManager()->GetActiveTab()->GetUrl() == L"adenix://help", "active tab is adenix://help");
    TEST_ASSERT(win.HandleAcceleratorKey(0x70, false, false, false), "second F1 handled");
    TEST_ASSERT(win.GetTabManager()->GetTabCount() == tabsBeforeF1 + 1, "second F1 reuses existing adenix://help tab");
    win.ToggleTheme();
    win.ToggleTheme();
    auto exts = win.GetCleanInstalledExtensions();
    TEST_ASSERT(!exts.empty(), "NexaFetch builtin extension present");

    // Pump GTK events briefly to verify zero runtime crashes
    while (gtk_events_pending()) gtk_main_iteration_do(FALSE);

    SecureDnsProxy::Instance().Stop();
    DatabaseManager::Instance().Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(dir, ec);
}

void TestSecureDnsProxyAndDoH() {
    auto& proxy = SecureDnsProxy::Instance();
    TEST_ASSERT(proxy.Start(0), "SecureDnsProxy started");
    TEST_ASSERT(proxy.IsRunning(), "SecureDnsProxy running");
    TEST_ASSERT(proxy.GetPort() > 0, "SecureDnsProxy bound to ephemeral port");
    TEST_ASSERT(proxy.GetProxyUri().rfind("http://127.0.0.1:", 0) == 0, "proxy URI format");
    proxy.SetProvider(1);
    TEST_ASSERT(proxy.GetProvider() == 1, "provider switched to Google DNS");
    proxy.SetProvider(0);
    auto lit = proxy.ResolveHostViaDoH("1.1.1.1");
    TEST_ASSERT(lit.size() == 1 && lit[0] == "1.1.1.1", "IP literal passthrough");
    proxy.Stop();
    TEST_ASSERT(!proxy.IsRunning(), "SecureDnsProxy stopped cleanly");
}

void TestDownloadAcceleratorLinux() {
    // Prepare deterministic 1.2 MB payload to trigger 4-segment parallel Range download
    const size_t kSize = 1200 * 1024;
    std::string payload(kSize, '\0');
    for (size_t i = 0; i < kSize; ++i) {
        payload[i] = static_cast<char>((i * 31 + 17) & 0xFF);
    }

    int listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT(listenFd >= 0, "local HTTP test socket created");
    int opt = 1;
    ::setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    TEST_ASSERT(::bind(listenFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0, "bind loopback");
    TEST_ASSERT(::listen(listenFd, 32) == 0, "listen loopback");
    socklen_t alen = sizeof(addr);
    ::getsockname(listenFd, reinterpret_cast<struct sockaddr*>(&addr), &alen);
    uint16_t port = ntohs(addr.sin_port);

    std::atomic<bool> stopServer{false};
    std::atomic<bool> throttleMode{false};
    std::atomic<int> rangeRequests{0};
    std::thread serverThread([&]() {
        while (!stopServer.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listenFd, &rfds);
            struct timeval tv{0, 100000};
            int r = ::select(listenFd + 1, &rfds, nullptr, nullptr, &tv);
            if (r <= 0) continue;
            int cfd = ::accept(listenFd, nullptr, nullptr);
            if (cfd < 0) continue;
            std::thread([&, cfd]() {
                char reqBuf[4096];
                ssize_t n = ::recv(cfd, reqBuf, sizeof(reqBuf) - 1, 0);
                if (n > 0) {
                    reqBuf[n] = '\0';
                    std::string req(reqBuf, static_cast<size_t>(n));
                    size_t rPos = req.find("Range: bytes=");
                    if (req.find("GET /auth-only ") == 0) {
                        std::string h = "HTTP/1.1 403 Forbidden\r\nContent-Length: 9\r\nConnection: close\r\n\r\nForbidden";
                        ::send(cfd, h.data(), h.size(), MSG_NOSIGNAL);
                    } else if (req.find("GET /html-wall ") == 0) {
                        std::string h = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 19\r\nConnection: close\r\n\r\n<html>Login</html>\n";
                        ::send(cfd, h.data(), h.size(), MSG_NOSIGNAL);
                    } else if (rPos != std::string::npos) {
                        rangeRequests.fetch_add(1);
                        size_t lineEnd = req.find("\r\n", rPos);
                        std::string rng = req.substr(rPos + 13, lineEnd - (rPos + 13));
                        size_t dash = rng.find('-');
                        size_t start = std::stoull(rng.substr(0, dash));
                        size_t end = (dash + 1 < rng.size()) ? std::stoull(rng.substr(dash + 1)) : (kSize - 1);
                        if (end >= kSize) end = kSize - 1;
                        size_t len = (end >= start) ? (end - start + 1) : 0;
                        std::ostringstream hdr;
                        hdr << "HTTP/1.1 206 Partial Content\r\n"
                            << "Accept-Ranges: bytes\r\n"
                            << "Content-Range: bytes " << start << "-" << end << "/" << kSize << "\r\n"
                            << "Content-Length: " << len << "\r\n"
                            << "Content-Disposition: attachment; filename=\"sample_parallel.bin\"\r\n"
                            << "Connection: close\r\n\r\n";
                        std::string h = hdr.str();
                        ::send(cfd, h.data(), h.size(), MSG_NOSIGNAL);
                        size_t sent = 0;
                        while (sent < len && !stopServer.load()) {
                            size_t step = throttleMode.load() ? std::min<size_t>(16384, len - sent) : (len - sent);
                            ssize_t w = ::send(cfd, payload.data() + start + sent, step, MSG_NOSIGNAL);
                            if (w <= 0) break;
                            sent += static_cast<size_t>(w);
                            if (throttleMode.load()) std::this_thread::sleep_for(std::chrono::milliseconds(30));
                        }
                    } else {
                        std::ostringstream hdr;
                        hdr << "HTTP/1.1 200 OK\r\n"
                            << "Accept-Ranges: bytes\r\n"
                            << "Content-Length: " << kSize << "\r\n"
                            << "Connection: close\r\n\r\n";
                        std::string h = hdr.str();
                        ::send(cfd, h.data(), h.size(), MSG_NOSIGNAL);
                        ::send(cfd, payload.data(), payload.size(), MSG_NOSIGNAL);
                    }
                }
                ::close(cfd);
            }).detach();
        }
    });

    std::filesystem::path dir = std::filesystem::temp_directory_path() / "adenix_dl_acc_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    DownloadManager::Instance().Initialize(dir);

    struct TestCleanup {
        std::atomic<bool>& stop;
        int fd;
        std::thread& th;
        std::filesystem::path dirPath;
        ~TestCleanup() {
            DownloadAcceleratorLinux::Instance().Shutdown();
            stop.store(true);
            ::close(fd);
            if (th.joinable()) th.join();
            std::error_code cleanEc;
            std::filesystem::remove_all(dirPath, cleanEc);
        }
    } cleanup{stopServer, listenFd, serverThread, dir};

    std::wstring testUrl = L"http://127.0.0.1:" + std::to_wstring(port) + L"/file.bin";

    // 1. Multi-segment parallel download & byte-for-byte integrity
    {
        AcceleratedDownloadRequest req;
        req.url = testUrl;
        req.suggestedFilename = L"parallel.bin";
        req.targetDir = dir;
        req.maxSegments = 4;

        uint64_t id = DownloadAcceleratorLinux::Instance().StartDownload(req);
        TEST_ASSERT(id > 0, "accelerated download started");
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().WaitForIdle(id, 10000), "parallel download settled");
        auto item = DownloadManager::Instance().GetDownload(id);
        TEST_ASSERT(item && item->state == DownloadState::Completed, "parallel download completed");
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().GetSegmentCount(id) == 4, "used 4 parallel segments");
        TEST_ASSERT(rangeRequests.load() >= 5, "probe + 4 Range worker requests executed");
        TEST_ASSERT(std::filesystem::exists(item->targetPath), "final file exists");
        std::ifstream ifs(item->targetPath, std::ios::binary);
        std::string got((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        TEST_ASSERT(got == payload, "parallel downloaded bytes match 100%");
    }

    // 2. Real Pause & Resume under throttled stream
    {
        throttleMode.store(true);
        AcceleratedDownloadRequest req;
        req.url = testUrl;
        req.suggestedFilename = L"resumable.bin";
        req.targetDir = dir;
        req.maxSegments = 4;

        uint64_t id = DownloadAcceleratorLinux::Instance().StartDownload(req);
        TEST_ASSERT(id > 0, "resumable download started");
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        TEST_ASSERT(DownloadManager::Instance().RequestPause(id), "pause requested");
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().WaitForIdle(id, 5000), "paused cleanly");
        auto pausedItem = DownloadManager::Instance().GetDownload(id);
        TEST_ASSERT(pausedItem && pausedItem->state == DownloadState::Paused && pausedItem->canResume, "state is Paused with canResume");

        throttleMode.store(false);
        TEST_ASSERT(DownloadManager::Instance().RequestResume(id), "resume requested");
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().WaitForIdle(id, 10000), "resumed download settled");
        auto item = DownloadManager::Instance().GetDownload(id);
        TEST_ASSERT(item && item->state == DownloadState::Completed, "resumed download completed");
        std::ifstream ifs(item->targetPath, std::ios::binary);
        std::string got((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        TEST_ASSERT(got == payload, "paused+resumed bytes match 100%");
    }

    // 3. Real Cancel + .adenixpart cleanup
    {
        throttleMode.store(true);
        AcceleratedDownloadRequest req;
        req.url = testUrl;
        req.suggestedFilename = L"cancellable.bin";
        req.targetDir = dir;
        req.maxSegments = 4;

        uint64_t id = DownloadAcceleratorLinux::Instance().StartDownload(req);
        TEST_ASSERT(id > 0, "cancellable download started");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        TEST_ASSERT(DownloadManager::Instance().RequestCancel(id), "cancel requested");
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().WaitForIdle(id, 5000), "cancelled cleanly");
        auto item = DownloadManager::Instance().GetDownload(id);
        TEST_ASSERT(item && item->state == DownloadState::Cancelled, "state is Cancelled");
        TEST_ASSERT(!std::filesystem::exists(item->targetPath.string() + ".adenixpart"), ".adenixpart cleaned up");
        throttleMode.store(false);
    }

    // 4. Seamless fallback on 403 Forbidden & HTML login wall with zero ghost DownloadManager entries
    {
        std::atomic<bool> fb403{false};
        AcceleratedDownloadRequest req403;
        req403.url = L"http://127.0.0.1:" + std::to_wstring(port) + L"/auth-only";
        req403.suggestedFilename = L"secret.zip";
        req403.targetDir = dir;
        req403.onAuthFallback = [&](uint64_t, const std::wstring&) { fb403.store(true); };
        uint64_t id403 = DownloadAcceleratorLinux::Instance().StartDownload(req403);
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().WaitForIdle(id403, 5000), "403 fallback settled");
        TEST_ASSERT(fb403.load(), "403 triggered fallback callback");
        TEST_ASSERT(DownloadManager::Instance().GetDownload(id403) == nullptr, "403 ghost entry removed");

        std::atomic<bool> fbHtml{false};
        AcceleratedDownloadRequest reqHtml;
        reqHtml.url = L"http://127.0.0.1:" + std::to_wstring(port) + L"/html-wall";
        reqHtml.suggestedFilename = L"archive.tar.gz";
        reqHtml.targetDir = dir;
        reqHtml.onAuthFallback = [&](uint64_t, const std::wstring&) { fbHtml.store(true); };
        uint64_t idHtml = DownloadAcceleratorLinux::Instance().StartDownload(reqHtml);
        TEST_ASSERT(DownloadAcceleratorLinux::Instance().WaitForIdle(idHtml, 5000), "HTML wall fallback settled");
        TEST_ASSERT(fbHtml.load(), "HTML login wall triggered fallback callback");
        TEST_ASSERT(DownloadManager::Instance().GetDownload(idHtml) == nullptr, "HTML wall ghost entry removed");
    }
}

void TestLinuxWindowsParityFeatures() {
    // 1. AppLogger initialization & file writing
    std::filesystem::path logDir = std::filesystem::temp_directory_path() / ("adenix_test_logs_" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(logDir, ec);
    AppLogger::Initialize(logDir);
    AppLogger::InstallFatalHandlers();
    AppLogger::LogInfo(L"TEST", L"Linux Parity Log Entry");
    TEST_ASSERT(std::filesystem::exists(AppLogger::GetMainLogPath(), ec), "AppLogger creates adenix.log on Linux");
    std::filesystem::remove_all(logDir, ec);

    // 2. UiStyle & ColorPreset round-trip conversions
    TEST_ASSERT(MainWindow::StringToUiStyle("chrome") == UiStyle::Chrome, "UiStyle chrome parse");
    TEST_ASSERT(MainWindow::StringToUiStyle("firefox") == UiStyle::Firefox, "UiStyle firefox parse");
    TEST_ASSERT(MainWindow::StringToUiStyle("aqua") == UiStyle::Safari, "UiStyle aqua parse");
    TEST_ASSERT(MainWindow::StringToUiStyle("adenix") == UiStyle::Adenix, "UiStyle adenix parse");
    TEST_ASSERT(MainWindow::UiStyleToString(UiStyle::Safari) == "aqua", "UiStyle Safari serializes to aqua");
    TEST_ASSERT(MainWindow::StringToColorPreset("emerald") == ColorPreset::Emerald, "ColorPreset emerald parse");
    TEST_ASSERT(MainWindow::ColorPresetToString(ColorPreset::Amber) == "amber", "ColorPreset amber serialize");

    // 3. 7-Language Localization loading
    std::filesystem::path locDir = platform::ResolveResourcesDir() / "locales";
    LocalizationManager& lm = LocalizationManager::Instance();
    for (const char* lang : {"id-ID", "en-US", "ms-MY", "es-ES", "pt-BR", "zh-CN", "ja-JP"}) {
        lm.Initialize(locDir, lang);
        TEST_ASSERT(lm.GetCurrentLocale() == lang, "Initialize 7-language locale");
        TEST_ASSERT(!lm.GetStringUtf8("new_tab").empty(), "Locale provides new_tab string");
    }

    // 4. BrowserImporter (Netscape XSS rejection + Chromium + Firefox + JSON export)
    std::filesystem::path impDir = std::filesystem::temp_directory_path() / ("adenix_test_imp_" + std::to_string(::getpid()));
    std::filesystem::remove_all(impDir, ec);
    std::filesystem::create_directories(impDir, ec);
    DatabaseManager& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(impDir / "imp.db"), "Open importer test DB");

    std::string html =
        "<DL><DT><H3>Engineering</H3><DL>"
        "<DT><A HREF=\"https://cppreference.com/\">C++ Docs</A>"
        "<DT><A HREF=\"javascript:alert(1)\">XSS</A>"
        "</DL></DL>";
    int count = BrowserImporter::ImportNetscapeBookmarksHtml(html);
    TEST_ASSERT(count == 2 && db.IsBookmarked(L"https://cppreference.com/") && !db.IsBookmarked(L"javascript:alert(1)"),
                "Netscape importer imports valid URL and blocks javascript:");
    TEST_ASSERT(BrowserImporter::ExportNetscapeBookmarksHtml(impDir / "out.html"), "Export Netscape HTML");
    TEST_ASSERT(BrowserImporter::ExportProfileDataJson(impDir / "profile.json"), "Export Profile JSON");

    std::filesystem::path malProf = impDir / "MalChrome";
    std::filesystem::create_directories(malProf, ec);
    {
        std::ofstream f(malProf / "Bookmarks", std::ios::binary | std::ios::trunc);
        f << R"({"version":1,"roots":{"bookmark_bar":{"type":"folder","children":[}]}}})";
    }
    auto malRes = BrowserImporter::ImportFromChromiumProfile(malProf, true, false);
    TEST_ASSERT(malRes.sourceFound, "Malformed Chromium Bookmarks handles errors without hang");

    // 5. Private OpenReadOnly & Download popup heuristics & NexaFect env token check
    db.Close();
    TEST_ASSERT(db.OpenReadOnly(impDir / "imp.db"), "OpenReadOnly opens DB on Linux");
    db.SetPrivateIsolation(true);
    db.SetPrivateIsolation(false);
    db.Close();
    std::filesystem::remove_all(impDir, ec);

    TEST_ASSERT(NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://cdn.example.com/archive.zip"),
                "ShouldTreatPopupAsDownloadStream identifies binary downloads");
    TEST_ASSERT(!NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://accounts.google.com/o/oauth2/auth"),
                "ShouldTreatPopupAsDownloadStream preserves OAuth popups");
}

void TestBrutalStressAndSecurityTorture() {
    std::error_code ec;
    // 1. AppLogger concurrent 2 MB log-rotation stress (4 threads x 350 KB+ lines)
    {
        std::filesystem::path logDir = std::filesystem::temp_directory_path() / ("adenix_stress_logs_" + std::to_string(::getpid()));
        std::filesystem::remove_all(logDir, ec);
        AppLogger::Initialize(logDir);
        std::wstring bigMsg(1024, L'A');
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&, t]() {
                for (int i = 0; i < 650; ++i) {
                    AppLogger::LogInfo(L"STRESS" + std::to_wstring(t), bigMsg);
                }
            });
        }
        for (auto& w : workers) w.join();
        std::cout << "[log-done] " << std::flush;
        std::filesystem::path mainLog = AppLogger::GetMainLogPath();
        std::filesystem::path prevLog = mainLog.string() + ".prev";
        TEST_ASSERT(std::filesystem::exists(mainLog, ec), "Stress log exists");
        TEST_ASSERT(std::filesystem::exists(prevLog, ec), "AppLogger rotated >2MB log to .prev cleanly");
        TEST_ASSERT(std::filesystem::file_size(mainLog, ec) <= 2300000ULL, "Rotated active log remains bounded");
        std::filesystem::remove_all(logDir, ec);
    }

    // 2. Download path traversal & symlink escape blocking
    {
        std::filesystem::path safeRoot = std::filesystem::temp_directory_path() / ("adenix_safe_dl_" + std::to_string(::getpid()));
        std::filesystem::create_directories(safeRoot, ec);
        TEST_ASSERT(DownloadManager::IsSafePath(safeRoot / "report.pdf", safeRoot), "Allow normal file inside dl dir");
        TEST_ASSERT(!DownloadManager::IsSafePath(safeRoot, safeRoot), "Reject dl dir itself");
        TEST_ASSERT(!DownloadManager::IsSafePath(safeRoot / ".." / "etc" / "passwd", safeRoot), "Block parent traversal");
        TEST_ASSERT(!DownloadManager::IsSafePath(std::filesystem::path("/etc/shadow"), safeRoot), "Block absolute escape");
        TEST_ASSERT(!DownloadManager::IsSafePath(safeRoot / "evil.txt:Zone.Identifier", safeRoot), "Block colon stream tricks");
        std::filesystem::remove_all(safeRoot, ec);
    }

    // 3. GUI + 12-tab chaos + 36 style/palette combos + 7 locales + WebMessage fuzz + Capture/PDF + P0 Private isolation
    int argc = 0;
    char** argv = nullptr;
    if (!gtk_init_check(&argc, &argv)) {
        std::cout << "(GUI stress skipped: headless no DISPLAY) ";
        return;
    }

    auto pumpGtkMs = [](int ms) {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) {
            while (gtk_events_pending()) gtk_main_iteration_do(FALSE);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    };

    std::filesystem::path dir = std::filesystem::temp_directory_path() / ("adenix_stress_win_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    ProfileManager::Instance().Initialize(dir);
    DatabaseManager::Instance().Open(dir / "adenix.db");
    DownloadManager::Instance().Initialize(dir / "dl");

    int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    ::setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in saddr{};
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    saddr.sin_port = 0;
    TEST_ASSERT(::bind(lfd, reinterpret_cast<struct sockaddr*>(&saddr), sizeof(saddr)) == 0, "stress HTTP bind");
    TEST_ASSERT(::listen(lfd, 16) == 0, "stress HTTP listen");
    socklen_t slen = sizeof(saddr);
    ::getsockname(lfd, reinterpret_cast<struct sockaddr*>(&saddr), &slen);
    uint16_t port = ntohs(saddr.sin_port);
    std::atomic<bool> stopSrv{false};
    std::thread srvThread([&]() {
        std::string htmlBody = "<!doctype html><html><body style='margin:0;height:4000px;background:linear-gradient(#111827,#2563eb);color:#fff'><h1>Adenix Torture Page</h1></body></html>";
        std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " +
                           std::to_string(htmlBody.size()) + "\r\nConnection: close\r\n\r\n" + htmlBody;
        while (!stopSrv.load()) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(lfd, &fds);
            struct timeval tv{0, 50000};
            if (::select(lfd + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
            int c = ::accept(lfd, nullptr, nullptr);
            if (c >= 0) {
                char req[1024];
                ssize_t r = ::recv(c, req, sizeof(req), 0);
                (void)r;
                ssize_t s = ::send(c, resp.data(), resp.size(), 0);
                (void)s;
                ::close(c);
            }
        }
        ::close(lfd);
    });
    struct SrvGuard {
        std::atomic<bool>& stop;
        std::thread& th;
        ~SrvGuard() { stop.store(true); if (th.joinable()) th.join(); }
    } srvGuard{stopSrv, srvThread};

    {
        MainWindow win(nullptr);
        win.SetUserDataDir(dir);
        TEST_ASSERT(win.Create(1100, 740), "Stress MainWindow::Create succeeded");
        win.Show(1);
        pumpGtkMs(120);
        std::cout << "[win-created] " << std::flush;

        // Open 11 extra tabs (total >= 12 concurrent live WebKitGTK tabs)
        const std::vector<std::wstring> urls = {
            L"adenix://settings", L"adenix://downloads", L"adenix://bookmarks",
            L"adenix://extensions", L"adenix://history", L"adenix://passwords",
            L"adenix://profiles", L"adenix://ai", L"adenix://tor",
            L"http://127.0.0.1:" + std::to_wstring(port) + L"/tall",
            L"http://127.0.0.1:" + std::to_wstring(port) + L"/wa"
        };
        for (const auto& u : urls) win.CreateNewTab(u, true);
        pumpGtkMs(250);
        std::cout << "[12tabs] " << std::flush;
        TEST_ASSERT(win.GetTabManager()->GetTabCount() >= 12, "12 concurrent tabs created");

        // Rapidly switch tabs 60x & verify none lose WebKitView handle (no blank/unrealized tab bugs)
        for (int i = 0; i < 60; ++i) {
            if (i % 2 == 0) win.NextTab();
            else win.PreviousTab();
            auto active = win.GetTabManager()->GetActiveTab();
            TEST_ASSERT(active && active->GetBrowserView() && active->GetBrowserView()->GetNativeWebViewHandle() != nullptr,
                        "Active tab view stays valid & mounted across rapid switch");
            if (i % 10 == 0) pumpGtkMs(20);
        }
        std::cout << "[switch60] " << std::flush;

        // Cycle ALL 6 UiStyles x ALL 6 ColorPresets x CompactMode x VerticalTabs Left/Right
        const UiStyle allStyles[] = {UiStyle::Helium, UiStyle::Chrome, UiStyle::Firefox, UiStyle::Edge, UiStyle::Safari, UiStyle::Adenix};
        const ColorPreset allPresets[] = {ColorPreset::Midnight, ColorPreset::Slate, ColorPreset::Ocean, ColorPreset::Emerald, ColorPreset::Rose, ColorPreset::Amber};
        for (UiStyle st : allStyles) {
            for (ColorPreset cp : allPresets) {
                win.SetUiStyle(st, false);
                win.SetColorPreset(cp, false);
            }
        }
        win.SetCompactMode(true, false);
        win.ToggleVerticalTabsPane();
        pumpGtkMs(60);
        win.SetVerticalTabsOnLeft(false, false);
        pumpGtkMs(40);
        win.SetVerticalTabsOnLeft(true, false);
        win.ToggleVerticalTabsPane();
        win.SetCompactMode(false, false);
        std::cout << "[styles36] " << std::flush;

        // Cycle all 7 languages under 12 live tabs
        for (const char* lang : {"en-US", "ms-MY", "es-ES", "pt-BR", "zh-CN", "ja-JP", "id-ID"}) {
            win.SetLanguage(lang);
            pumpGtkMs(15);
        }
        TEST_ASSERT(win.GetLanguage() == "id-ID", "7-language stress cycle ends cleanly");
        std::cout << "[langs7] " << std::flush;

        // WA Privacy Blur, Split View, Hibernate, Floating Capture HUD, Maximize/Unmaximize
        win.ToggleWaBlur(true);
        TEST_ASSERT(win.IsWaBlurEnabled(), "WA Blur toggled on");
        win.HandleAcceleratorKey('X', false, false, true); // Alt+X
        TEST_ASSERT(!win.IsWaBlurEnabled(), "Alt+X toggled WA Blur off");
        win.HandleAcceleratorKey('S', true, false, true);  // Ctrl+Alt+S Split View
        TEST_ASSERT(win.IsSplitViewActive(), "Ctrl+Alt+S activated split view");
        win.HandleAcceleratorKey('S', true, false, true);  // Toggle off
        TEST_ASSERT(!win.IsSplitViewActive(), "Ctrl+Alt+S exited split view");
        win.HibernateTab(0);
        win.ShowFloatingCaptureBar();
        pumpGtkMs(60);
        win.HandleAcceleratorKey(0x1B, false, false, false); // Esc closes HUD
        win.ToggleMaximize();
        pumpGtkMs(40);
        win.ToggleMaximize();
        pumpGtkMs(40);
        std::cout << "[hud+max] " << std::flush;

        // WebMessage Security Boundary & Malformed JSON Torture
        auto settingsTab = win.GetTabManager()->GetTabs()[1];
        auto internalView = settingsTab ? settingsTab->GetBrowserView() : nullptr;
        TEST_ASSERT(internalView != nullptr, "Internal view present for message fuzzing");

        std::string largeTrash(131072, 'Z');
        const std::vector<std::wstring> fuzzPayloads = {
            L"", L"{", L"{{{{{", L"null", L"[]", L"{\"action\":\"\"}",
            L"{\"action\":12345}", L"{\"action\":\"nonExistentAction\"}",
            L"{\"action\":\"openDownloadFile\",\"path\":\"../../../../etc/passwd\"}",
            L"{\"action\":\"openDownloadFolder\",\"path\":\"/etc/shadow\"}",
            L"{\"action\":\"deleteDownload\",\"id\":\"not_a_number\"}",
            L"{\"action\":\"pauseDownload\",\"id\":\"99999999999999999999\"}",
            L"{\"action\":\"setSetting\",\"key\":\"ui_style\",\"value\":\"invalid<script>alert(1)</script>\"}",
            L"{\"action\":\"getSettings\"}",
            L"{\"action\":\"getNewTabStats\"}",
            L"{\"action\":\"getWaBlurState\"}",
            L"{\"action\":\"toggleWaBlur\",\"enable\":\"true\"}",
            L"{\"action\":\"getScreenshotFolderPath\"}",
            L"{\"action\":\"resetScreenshotFolderPath\"}",
            L"{\"action\":\"downloadsPopupInteract\"}",
            L"{\"action\":\"getDownloads\"}",
            L"{\"action\":\"getInstalledExtensions\"}",
            L"{\"action\":\"getProfiles\"}",
            L"{\"action\":\"nonstop\",\"blob\":\"" + platform::Utf8ToWide(largeTrash) + L"\"}"
        };
        for (int round = 0; round < 5; ++round) {
            for (const auto& p : fuzzPayloads) {
                win.HandleWebMessage(p, internalView);
            }
        }

        // Verify external page origin CANNOT call privileged internal actions!
        std::shared_ptr<IBrowserView> externalView;
        win.GetEngineAdapter()->CreateBrowserView(
            nullptr, dir, L"http://127.0.0.1:" + std::to_wstring(port) + L"/tall",
            [&](std::shared_ptr<IBrowserView> v) { externalView = v; }, false, false, L"");
        pumpGtkMs(250);
        TEST_ASSERT(externalView != nullptr, "External HTTP view created");
        std::string beforeLang = DatabaseManager::Instance().GetSetting("language", "id-ID");
        win.HandleWebMessage(L"{\"action\":\"setSetting\",\"key\":\"language\",\"value\":\"en-US\"}", externalView);
        win.HandleWebMessage(L"{\"action\":\"setLanguage\",\"language\":\"en-US\"}", externalView);
        TEST_ASSERT(DatabaseManager::Instance().GetSetting("language", "id-ID") == beforeLang,
                    "P0 Security: external origin cannot alter browser settings/language");
        std::cout << "[fuzz+sec] " << std::flush;

        // Verify real PrintToPdf + Viewport PNG Snapshot on local HTTP page
        std::filesystem::path pdfPath = dir / "stress_export.pdf";
        std::atomic<int> pdfState{0}; // 1=ok, -1=fail
        externalView->PrintToPdf(pdfPath.wstring(), [&](bool ok) { pdfState.store(ok ? 1 : -1); });
        auto dlDead = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (pdfState.load() == 0 && std::chrono::steady_clock::now() < dlDead) {
            pumpGtkMs(25);
        }
        TEST_ASSERT(pdfState.load() == 1 && std::filesystem::exists(pdfPath, ec), "PrintToPdf generated real PDF file");
        {
            std::ifstream pifs(pdfPath, std::ios::binary);
            char magic[5] = {0};
            pifs.read(magic, 5);
            TEST_ASSERT(std::string(magic, 5) == "%PDF-", "PrintToPdf output starts with valid %PDF- header");
        }

        // Verify CaptureScreenshotViewport on the LIVE mounted tall HTTP tab in MainWindow
        auto tallTab = win.GetTabManager()->GetTabs()[10];
        TEST_ASSERT(tallTab && tallTab->GetBrowserView(), "Mounted tall HTTP tab present");
        win.GetTabManager()->SelectTab(tallTab->GetId());
        win.NextTab();
        win.PreviousTab();
        pumpGtkMs(300);
        std::atomic<int> snapState{0};
        std::string snapB64;
        tallTab->GetBrowserView()->CaptureScreenshotViewport([&](bool ok, const std::string& b64) {
            snapB64 = b64;
            snapState.store(ok ? 1 : -1);
        });
        auto snapDead = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (snapState.load() == 0 && std::chrono::steady_clock::now() < snapDead) {
            pumpGtkMs(25);
        }
        TEST_ASSERT(snapState.load() == 1 && snapB64.size() > 100, "CaptureScreenshotViewport returned valid PNG payload");
        externalView->Close();

        // P0 Download privacy check on Private/CleanIncognito/Tor flags
        win.SetPrivateMode(true);
        TEST_ASSERT(!win.HandleDownloadStarting(L"https://cdn.example.com/file.zip", L"file.zip"),
                    "P0 Private mode blocks external NexaFetch handoff");
        win.SetCleanIncognitoMode(true);
        TEST_ASSERT(!win.HandleDownloadStarting(L"https://cdn.example.com/file.zip", L"file.zip"),
                    "P0 Clean Incognito blocks external NexaFetch handoff");
        win.SetTorMode(true);
        TEST_ASSERT(!win.HandleDownloadStarting(L"https://cdn.example.com/file.zip", L"file.zip"),
                    "P0 Tor mode blocks external NexaFetch handoff");

        pumpGtkMs(80);
    }

    stopSrv.store(true);
    srvThread.join();
    SecureDnsProxy::Instance().Stop();
    DatabaseManager::Instance().Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(dir, ec);
}

int main() {
    std::cout << "=== Adenix Browser Linux Test Suite ===\n";
    RUN_TEST(TestUrlClassifier);
    RUN_TEST(TestTabLifecycleAndManager);
    RUN_TEST(TestMemoryManager);
    RUN_TEST(TestDatabaseAndEncryptedVault);
    RUN_TEST(TestProfileManagerAndAvatars);
    RUN_TEST(TestLocalizationAndShields);
    RUN_TEST(TestDownloadsVpnTorNexaFetchQr);
    RUN_TEST(TestSecureDnsProxyAndDoH);
    RUN_TEST(TestDownloadAcceleratorLinux);
    RUN_TEST(TestLinuxWindowsParityFeatures);
    RUN_TEST(TestWebKitEngineIfDisplayAvailable);
    RUN_TEST(TestMainWindowGuiIfDisplayAvailable);
    RUN_TEST(TestBrutalStressAndSecurityTorture);

    std::cout << "\nSummary: " << g_passedTests << " passed, " << g_failedTests << " failed.\n";
    return g_failedTests == 0 ? 0 : 1;
}
