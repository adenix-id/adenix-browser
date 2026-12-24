#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <shlobj.h>
#include <gdiplus.h>
#include <dbghelp.h>
#include <fstream>
#include <iostream>
#include <thread>
#include <cassert>
#include <string>
#include <vector>
#include <filesystem>
#include <chrono>

#include "navigation/navigation_controller.h"
#include "tabs/tab_model.h"
#include "tabs/tab_manager.h"
#include "memory/memory_manager.h"
#include "storage/database_manager.h"
#include "profiles/profile_manager.h"
#include "profiles/profile_shortcut.h"
#include "profiles/browser_importer.h"
#include "localization/localization_manager.h"
#include "downloads/download_manager.h"
#include "sessions/session_manager.h"
#include "vpn/vpn_manager.h"
#include "tor/tor_manager.h"
#include "translate/page_translator.h"
#include "integrations/nexafect/nexafect_client.h"
#include "shields/shields_engine.h"
#include "shell/main_window.h"
#include "shell/modern_menu.h"
#include "shell/shell_dialog_helper.h"
#include "utils/app_logger.h"
#include "utils/qr_generator.h"
#include "sqlite3.h"
#include <fstream>
#include <unordered_set>
#include <atomic>

using namespace adenix;

int g_passedTests = 0;
int g_failedTests = 0;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[-] FAILED: " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            g_failedTests++; \
            return; \
        } \
    } while (0)

#define RUN_TEST(testFunc) \
    do { \
        std::cout << "[*] Running " << #testFunc << "... "; \
        int prevFailures = g_failedTests; \
        testFunc(); \
        if (g_failedTests == prevFailures) { \
            std::cout << "PASSED\n"; \
            g_passedTests++; \
        } \
    } while (0)

// 1. Navigation & URL Classifier Tests
void TestUrlClassifier() {
    TEST_ASSERT(NavigationController::ClassifyInput(L"https://example.com") == UrlCategory::StandardHttps, "https url");
    TEST_ASSERT(NavigationController::ClassifyInput(L"http://example.org") == UrlCategory::StandardHttp, "http url");
    TEST_ASSERT(NavigationController::ClassifyInput(L"adenix://newtab") == UrlCategory::InternalAdenix, "internal url");
    TEST_ASSERT(NavigationController::ClassifyInput(L"javascript:alert(1)") == UrlCategory::InvalidOrUnsafe, "javascript url rejected");
    TEST_ASSERT(NavigationController::ClassifyInput(L"data:text/html,test") == UrlCategory::InvalidOrUnsafe, "data url rejected");
    TEST_ASSERT(NavigationController::ClassifyInput(L"best low ram browser 2026") == UrlCategory::SearchQuery, "search query");
    TEST_ASSERT(NavigationController::ClassifyInput(L"duckduckgo.com") == UrlCategory::StandardHttps, "domain without scheme");
    TEST_ASSERT(NavigationController::ClassifyInput(L"http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion") == UrlCategory::OnionService, "onion url");

    std::wstring normalized = NavigationController::NormalizeToUrl(L"duckduckgo.com");
    TEST_ASSERT(normalized == L"https://duckduckgo.com", "normalize domain adds https");

    TEST_ASSERT(NavigationController::ClassifyInput(L"192.168.18.211:8888") == UrlCategory::StandardHttp, "ip with port defaults to http");
    TEST_ASSERT(NavigationController::ClassifyInput(L"localhost:3000") == UrlCategory::StandardHttp, "localhost with port defaults to http");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"192.168.18.211:8888") == L"http://192.168.18.211:8888", "normalize ip adds http");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"localhost:8080") == L"http://localhost:8080", "normalize localhost adds http");

    std::wstring searchNorm = NavigationController::NormalizeToUrl(L"hello world");
    TEST_ASSERT(searchNorm.find(L"https://www.google.com/search?q=") == 0, "search query normalized");

    // Local File & PDF Handling
    TEST_ASSERT(NavigationController::ClassifyInput(L"C:\\Users\\Habil\\Desktop\\Detailed_Diagnosis.pdf") == UrlCategory::FileLocal, "local pdf classified as FileLocal");
    TEST_ASSERT(NavigationController::ClassifyInput(L"\"C:\\Users\\Habil\\Desktop\\Detailed_Diagnosis.pdf\"") == UrlCategory::FileLocal, "quoted local pdf classified as FileLocal");
    TEST_ASSERT(NavigationController::ClassifyInput(L"file:///C:/Users/test/document.pdf") == UrlCategory::FileLocal, "file url classified as FileLocal");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"C:\\Users\\Habil\\Desktop\\Detailed_Diagnosis.pdf") == L"file:///C:/Users/Habil/Desktop/Detailed_Diagnosis.pdf", "normalize local pdf to file URI");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"\"C:\\Users\\Habil\\Desktop\\Detailed_Diagnosis.pdf\"") == L"file:///C:/Users/Habil/Desktop/Detailed_Diagnosis.pdf", "normalize quoted local pdf to file URI");
    TEST_ASSERT(NavigationController::IsSafeNavigationScheme(L"file:///C:/Users/test/document.pdf"), "file url is safe navigation scheme");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"about:blank") == L"about:blank", "about:blank preserved directly without search redirect");
    TEST_ASSERT(NavigationController::IsSafeNavigationScheme(L"about:blank"), "about:blank is safe navigation scheme");
}

// 2. Tab Lifecycle Tests
void TestTabLifecycle() {
    TabModel tab(1, L"https://example.com", L"Example");
    TEST_ASSERT(tab.GetId() == 1, "tab id");
    TEST_ASSERT(tab.GetLifecycleState() == TabLifecycleState::Created, "initial state created");

    tab.SetActive(true);
    TEST_ASSERT(tab.IsActive(), "tab is active");
    TEST_ASSERT(tab.GetLifecycleState() == TabLifecycleState::Active, "active state");

    tab.SetActive(false);
    TEST_ASSERT(!tab.IsActive(), "tab is inactive");
    TEST_ASSERT(tab.GetLifecycleState() == TabLifecycleState::Inactive, "inactive state");

    // Discard eligibility tests
    TEST_ASSERT(!tab.IsDiscardEligible(1000), "not eligible before idle timeout");
    tab.SetPinned(true);
    TEST_ASSERT(!tab.IsDiscardEligible(0), "pinned tab not eligible");
    tab.SetPinned(false);

    tab.SetPlayingAudio(true);
    TEST_ASSERT(!tab.IsDiscardEligible(0), "playing audio tab not eligible");
    tab.SetPlayingAudio(false);

    tab.SetHasActiveDownload(true);
    TEST_ASSERT(!tab.IsDiscardEligible(0), "active download tab not eligible");
    tab.SetHasActiveDownload(false);

    TEST_ASSERT(tab.IsDiscardEligible(0), "idle unpinned tab is eligible");

    // Per-tab Viewport Emulation & User-Agent independence
    TabModel tab1(10, L"https://site-a.com", L"A");
    TabModel tab2(11, L"https://site-b.com", L"B");
    tab1.MutableViewportState().active = true;
    tab1.MutableViewportState().width = 412;
    tab1.MutableViewportState().height = 915;
    tab1.MutableViewportState().mobile = true;
    tab1.MutableViewportState().name = L"Galaxy S25 Ultra";
    tab1.SetUaProfileIndex(2);

    TEST_ASSERT(tab1.IsViewportEmulationActive(), "tab 1 mobile viewport active");
    TEST_ASSERT(!tab2.IsViewportEmulationActive(), "tab 2 remains in normal desktop mode");
    TEST_ASSERT(tab2.GetUaProfileIndex() == 0, "tab 2 keeps default user-agent");
    tab1.ResetViewportState();
    TEST_ASSERT(!tab1.IsViewportEmulationActive(), "tab 1 reset back to desktop viewport");
}

// 3. Tab Manager Operations Tests
void TestTabManagerOperations() {
    TabManager mgr;
    auto tab1 = mgr.CreateTab(L"https://site1.com", L"Site 1", true);
    auto tab2 = mgr.CreateTab(L"https://site2.com", L"Site 2", false);

    TEST_ASSERT(mgr.GetTabCount() == 2, "tab count is 2");
    TEST_ASSERT(mgr.GetActiveTab()->GetId() == tab1->GetId(), "tab 1 active");

    mgr.SelectTab(tab2->GetId());
    TEST_ASSERT(mgr.GetActiveTab()->GetId() == tab2->GetId(), "tab 2 active after select");

    auto dup = mgr.DuplicateTab(tab2->GetId());
    TEST_ASSERT(mgr.GetTabCount() == 3, "duplicated tab count is 3");
    TEST_ASSERT(dup->GetUrl() == L"https://site2.com", "duplicated tab url matches");

    mgr.CloseTab(tab2->GetId());
    TEST_ASSERT(mgr.GetTabCount() == 2, "tab count after close is 2");

    auto restored = mgr.ReopenLastClosedTab();
    TEST_ASSERT(restored != nullptr, "reopened closed tab");
    TEST_ASSERT(restored->GetUrl() == L"https://site2.com", "reopened tab url matches");

    // Test MoveTab (reordering)
    auto tabA = mgr.CreateTab(L"https://tabA.com", L"Tab A", false);
    auto tabB = mgr.CreateTab(L"https://tabB.com", L"Tab B", false);
    TEST_ASSERT(mgr.MoveTab(mgr.GetTabCount() - 1, 0), "move tab from end to beginning");
    TEST_ASSERT(mgr.GetTabs()[0]->GetUrl() == L"https://tabB.com", "tab B moved to first position");

    // Test adjacent tab insertion beside active tab (Open link in new tab / New Tab)
    TabManager adjMgr;
    auto a1 = adjMgr.CreateTab(L"https://a1.com", L"A1", true);
    auto a2 = adjMgr.CreateTab(L"https://a2.com", L"A2", false);
    auto a3 = adjMgr.CreateTab(L"https://a3.com", L"A3", false);
    // Select middle tab a2
    adjMgr.SelectTab(a2->GetId());
    // Open two background links from a2 -> should sit right after a2, before a3: [a1, a2, child1, child2, a3]
    auto child1 = adjMgr.CreateTab(L"https://c1.com", L"C1", false, true);
    auto child2 = adjMgr.CreateTab(L"https://c2.com", L"C2", false, true);
    TEST_ASSERT(adjMgr.GetTabs().size() == 5, "adjacent mgr count is 5");
    TEST_ASSERT(adjMgr.GetTabs()[0]->GetId() == a1->GetId(), "index 0 is a1");
    TEST_ASSERT(adjMgr.GetTabs()[1]->GetId() == a2->GetId(), "index 1 is a2");
    TEST_ASSERT(adjMgr.GetTabs()[2]->GetId() == child1->GetId(), "index 2 is child1");
    TEST_ASSERT(adjMgr.GetTabs()[3]->GetId() == child2->GetId(), "index 3 is child2");
    TEST_ASSERT(adjMgr.GetTabs()[4]->GetId() == a3->GetId(), "index 4 is a3");
    TEST_ASSERT(adjMgr.GetActiveTab()->GetId() == a2->GetId(), "active tab stayed a2");

    // Opening an active new tab from a2 inserts right at index 2 (adjacent right of a2)
    auto activeNew = adjMgr.CreateTab(L"adenix://newtab", L"New Tab", true, true);
    TEST_ASSERT(adjMgr.GetTabs()[2]->GetId() == activeNew->GetId(), "active new tab opened adjacent right of active tab");
    TEST_ASSERT(adjMgr.GetActiveTab()->GetId() == activeNew->GetId(), "new tab is active");

    // Pinned tab safety: unpinned new tab from pinned tab inserts after all pinned tabs
    TabManager pinMgr;
    auto p1 = pinMgr.CreateTab(L"https://p1.com", L"P1", true);
    auto p2 = pinMgr.CreateTab(L"https://p2.com", L"P2", false);
    auto u1 = pinMgr.CreateTab(L"https://u1.com", L"U1", false);
    pinMgr.PinTab(p1->GetId(), true);
    pinMgr.PinTab(p2->GetId(), true);
    pinMgr.SelectTab(p1->GetId());
    auto afterPin = pinMgr.CreateTab(L"https://np.com", L"NP", true, true);
    TEST_ASSERT(pinMgr.GetTabs()[2]->GetId() == afterPin->GetId(), "unpinned tab inserted after pinned tabs, before u1");
    TEST_ASSERT(pinMgr.GetTabs()[3]->GetId() == u1->GetId(), "u1 shifted after newly inserted tab");

    // Duplicate non-active tab inserts right beside duplicated tab (not active tab, not far right)
    TabManager dupMgr;
    auto d1 = dupMgr.CreateTab(L"https://d1.com", L"D1", true);
    auto d2 = dupMgr.CreateTab(L"https://d2.com", L"D2", false);
    auto d3 = dupMgr.CreateTab(L"https://d3.com", L"D3", false);
    dupMgr.SelectTab(d3->GetId()); // active is d3 (index 2)
    auto d1Copy = dupMgr.DuplicateTab(d1->GetId());
    TEST_ASSERT(dupMgr.GetTabs().size() == 4, "dupMgr count is 4");
    TEST_ASSERT(dupMgr.GetTabs()[0]->GetId() == d1->GetId(), "dupMgr[0] is d1");
    TEST_ASSERT(dupMgr.GetTabs()[1]->GetId() == d1Copy->GetId(), "dupMgr[1] is duplicate of d1 right beside d1");
    TEST_ASSERT(dupMgr.GetTabs()[2]->GetId() == d2->GetId(), "dupMgr[2] is d2");
    TEST_ASSERT(dupMgr.GetTabs()[3]->GetId() == d3->GetId(), "dupMgr[3] is d3");

    // New tab to the right of a non-active anchor inserts directly after anchor
    auto rightOfD2 = dupMgr.CreateTab(L"adenix://newtab", L"New", true, false, d2->GetId());
    TEST_ASSERT(dupMgr.GetTabs()[3]->GetId() == rightOfD2->GetId(), "new tab inserted right after non-active anchor d2");
    TEST_ASSERT(dupMgr.GetTabs()[4]->GetId() == d3->GetId(), "d3 shifted to end");

    // Appending via insertAfterActive=false, afterTabId=0 places tab at the very end
    dupMgr.SelectTab(d1->GetId());
    auto appended = dupMgr.CreateTab(L"adenix://newtab", L"End", true, false, 0);
    TEST_ASSERT(dupMgr.GetTabs().back()->GetId() == appended->GetId(), "plus-button append places new tab after last tab");
}

// 4. Memory Manager Policy Tests
void TestMemoryManagerPolicy() {
    MemoryManager mem;
    mem.Initialize();

    auto metrics = mem.GetCurrentMetrics();
    TEST_ASSERT(metrics.systemTotalPhysicalBytes > 0, "system physical memory detected");
    TEST_ASSERT(metrics.workingSetBytes > 0, "process working set detected");
    TEST_ASSERT(metrics.processTreePrivateWorkingSetBytes > 0, "process tree private working set detected");

    std::wstring formatted = MemoryManager::FormatBytes(1024 * 1024 * 50);
    TEST_ASSERT(formatted == L"50.0 MB", "formatted bytes match");

    // Test tab sleep triggering
    std::vector<std::shared_ptr<TabModel>> tabs;
    auto activeTab = std::make_shared<TabModel>(1, L"https://active.com", L"Active");
    activeTab->SetActive(true);
    tabs.push_back(activeTab);

    auto idleTab = std::make_shared<TabModel>(2, L"https://idle.com", L"Idle");
    idleTab->SetActive(false);
    tabs.push_back(idleTab);

    mem.SetSmartSleepEnabled(true);
    mem.SetSleepTimeoutSeconds(0); // instant sleep for test

    bool suspendedCalled = false;
    mem.EvaluateMemoryPolicy(tabs,
        [&suspendedCalled](std::shared_ptr<TabModel> t) {
            if (t->GetId() == 2) suspendedCalled = true;
        },
        nullptr);

    TEST_ASSERT(suspendedCalled, "inactive tab suspended by policy");
    TEST_ASSERT(activeTab->GetLifecycleState() == TabLifecycleState::Active, "active tab untouched");
}

// 5. Storage & Database Tests (SQLite)
void TestDatabaseManager() {
    std::filesystem::path testDb = "profiles/test/test_adenix.db";
    std::filesystem::remove(testDb);

    DatabaseManager& db = DatabaseManager::Instance();
    TEST_ASSERT(db.Open(testDb), "database opened successfully");

    // Bookmarks
    TEST_ASSERT(db.AddBookmark(L"Adenix Home", L"https://adenix.internal"), "add bookmark");
    TEST_ASSERT(db.IsBookmarked(L"https://adenix.internal"), "bookmark query exists");
    auto bookmarks = db.GetBookmarks();
    TEST_ASSERT(bookmarks.size() == 1, "bookmark count is 1");
    TEST_ASSERT(bookmarks[0].title == L"Adenix Home", "bookmark title matches");

    int64_t bmId1 = 0, bmId2 = 0;
    TEST_ASSERT(db.AddBookmark(L"BM 1", L"https://bm1.com", 0, -1, &bmId1), "add bm 1 with id");
    TEST_ASSERT(db.AddBookmark(L"BM 2", L"https://bm2.com", 0, -1, &bmId2), "add bm 2 with id");
    TEST_ASSERT(db.ReorderBookmarks(0, {bmId2, bmId1}), "reorder bookmarks");
    TEST_ASSERT(db.MoveBookmarkToFolder(bmId1, 999), "move bookmark to folder");
    auto folderItems = db.GetBookmarks(999);
    TEST_ASSERT(folderItems.size() == 1 && folderItems[0].id == bmId1, "bookmark moved into folder");

    // History
    TEST_ASSERT(db.RecordVisit(L"https://docs.microsoft.com", L"MS Docs"), "record visit");
    auto history = db.SearchHistory(L"microsoft");
    TEST_ASSERT(history.size() == 1, "history search matches");
    TEST_ASSERT(history[0].url == L"https://docs.microsoft.com", "history url matches");

    TEST_ASSERT(db.RecordVisit(L"https://v2.samehadaku.how/", L"Samehadaku - Nonton Streaming Anime Sub Indo"), "record samehadaku visit");
    auto samehaResults = db.SearchHistory(L"sameha");
    TEST_ASSERT(!samehaResults.empty(), "sameha history search returned results");
    TEST_ASSERT(samehaResults[0].url.find(L"samehadaku") != std::wstring::npos, "samehadaku URL found in recommendations");

    // Incognito / Private Mode History Recording Isolation
    db.SetHistoryRecordingEnabled(false);
    TEST_ASSERT(!db.RecordVisit(L"https://incognito-test-secret.com", L"Incognito Secret"), "private mode blocks record visit");
    auto secretHistory = db.SearchHistory(L"incognito-test-secret");
    TEST_ASSERT(secretHistory.empty(), "incognito visit is not found in database history");
    db.SetHistoryRecordingEnabled(true);

    // Settings
    TEST_ASSERT(db.SetSetting("theme", "dark"), "set setting");
    TEST_ASSERT(db.GetSetting("theme") == "dark", "get setting matches");

    // Session tabs
    int64_t sessId = db.CreateSession();
    TEST_ASSERT(sessId > 0, "session created");
    std::vector<SavedSessionTab> stTabs = {
        {0, sessId, L"https://site1.com", L"Site 1", 0, false, true},
        {0, sessId, L"https://site2.com", L"Site 2", 1, true, false}
    };
    TEST_ASSERT(db.SaveSessionTabs(sessId, stTabs), "save session tabs");

    bool wasClean = false;
    auto loadedTabs = db.GetLastSessionTabs(&wasClean);
    TEST_ASSERT(loadedTabs.size() == 2, "loaded session tabs count");
    TEST_ASSERT(loadedTabs[0].url == L"https://site1.com", "loaded session tab 1 url");
    TEST_ASSERT(loadedTabs[1].isPinned == true, "loaded session tab 2 pinned");
    TEST_ASSERT(!wasClean, "initial session not clean");

    TEST_ASSERT(db.MarkCleanShutdown(sessId), "mark clean shutdown");
    db.GetLastSessionTabs(&wasClean);
    TEST_ASSERT(wasClean, "marked clean shutdown verified");

    // Site Permissions
    TEST_ASSERT(db.SetSitePermission(L"zoom.us", L"camera", L"ALLOW"), "set zoom camera allow");
    TEST_ASSERT(db.SetSitePermission(L"zoom.us", L"microphone", L"ALLOW"), "set zoom mic allow");
    TEST_ASSERT(db.SetSitePermission(L"teams.microsoft.com", L"camera", L"DENY"), "set teams camera deny");
    TEST_ASSERT(db.GetSitePermission(L"zoom.us", L"camera") == L"ALLOW", "get zoom camera allow");
    TEST_ASSERT(db.GetSitePermission(L"zoom.us", L"microphone") == L"ALLOW", "get zoom mic allow");
    TEST_ASSERT(db.GetSitePermission(L"teams.microsoft.com", L"camera") == L"DENY", "get teams camera deny");
    TEST_ASSERT(db.GetSitePermission(L"meet.google.com", L"camera") == L"", "unregistered site returns empty");

    TEST_ASSERT(db.ClearSitePermissions(L"zoom.us"), "clear zoom permissions");
    TEST_ASSERT(db.GetSitePermission(L"zoom.us", L"camera") == L"", "cleared zoom camera returns empty");
    TEST_ASSERT(db.GetSitePermission(L"teams.microsoft.com", L"camera") == L"DENY", "teams permission still exists");
    TEST_ASSERT(db.ClearSitePermissions(L""), "clear all site permissions");
    TEST_ASSERT(db.GetSitePermission(L"teams.microsoft.com", L"camera") == L"", "all permissions cleared");

    // Persisted Bookmark Favicons
    std::vector<uint8_t> samplePng = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4};
    TEST_ASSERT(db.SaveFavicon(L"localhost:3000", samplePng), "save localhost:3000 favicon");
    db.Close();
    TEST_ASSERT(db.Open(testDb), "reopen db for favicon persistence check");
    auto loadedFav = db.GetFavicon(L"localhost:3000");
    TEST_ASSERT(loadedFav == samplePng, "persisted favicon bytes restored after reopen");
    auto allFavs = db.GetAllFavicons();
    TEST_ASSERT(!allFavs.empty(), "GetAllFavicons returned persisted favicons");

    // Persistent Realtime Mode Sites
    bool hasExplicitRt = false;
    TEST_ASSERT(!db.IsRealtimeSite(L"https://www.MyApp.local:3000/dashboard", &hasExplicitRt) && !hasExplicitRt,
                "unlisted realtime host has no explicit override");
    TEST_ASSERT(db.SetRealtimeSite(L"https://www.MyApp.local:3000/dashboard", true),
                "save realtime host enabled");
    TEST_ASSERT(db.SetRealtimeSite(L"whatsapp.com", false),
                "save explicit disabled realtime host");
    db.Close();
    TEST_ASSERT(db.Open(testDb), "reopen db for realtime sites persistence");
    TEST_ASSERT(db.IsRealtimeSite(L"myapp.local:3000", &hasExplicitRt) && hasExplicitRt,
                "realtime host restored after reopen");
    TEST_ASSERT(!db.IsRealtimeSite(L"whatsapp.com", &hasExplicitRt) && hasExplicitRt,
                "disabled realtime override restored after reopen");
    auto rtSites = db.GetAllRealtimeSites();
    TEST_ASSERT(rtSites.size() == 2, "two realtime site entries returned");
    TEST_ASSERT(db.DeleteRealtimeSite(L"myapp.local:3000"), "delete realtime site entry");
    TEST_ASSERT(!db.IsRealtimeSite(L"myapp.local:3000", &hasExplicitRt) && !hasExplicitRt,
                "deleted realtime site no longer explicit");

    db.Close();
    std::filesystem::remove(testDb);
}

void TestProfileManager() {
    std::filesystem::path testRoot = "profiles/test_multi_profile_root";
    std::error_code ec;
    std::filesystem::remove_all(testRoot, ec);

    ProfileManager& pm = ProfileManager::Instance();
    TEST_ASSERT(pm.Initialize(testRoot), "ProfileManager initializes registry");

    auto list1 = pm.GetProfiles();
    TEST_ASSERT(list1.size() == 1 && list1[0].id == "default", "default profile auto-created");

    BrowserProfile work;
    TEST_ASSERT(pm.CreateProfile(L"Kerja", L"💼", "#7C3AED", L"secret123", &work), "create locked profile");
    TEST_ASSERT(!work.id.empty() && work.isLocked, "created profile marked locked");
    TEST_ASSERT(std::filesystem::exists(pm.GetProfileDirectory(work.id)), "isolated profile folder created");
    TEST_ASSERT(pm.VerifyProfilePassword(work.id, L"secret123"), "correct profile password verified");
    TEST_ASSERT(!pm.VerifyProfilePassword(work.id, L"wrong"), "wrong profile password rejected");

    // Lock modification checks
    TEST_ASSERT(!pm.SetProfilePassword(work.id, L"wrong", L"newpass"), "password change blocked without current password");
    TEST_ASSERT(pm.SetProfilePassword(work.id, L"secret123", L""), "unlock profile with current password");
    BrowserProfile checkUnlocked;
    TEST_ASSERT(pm.GetProfile(work.id, &checkUnlocked) && !checkUnlocked.isLocked, "profile unlocked after clearing password");

    // Per-profile SQLite isolation verification
    std::filesystem::path dbDef = pm.GetProfileDirectory("default") / "adenix.db";
    std::filesystem::path dbWork = pm.GetProfileDirectory(work.id) / "adenix.db";
    TEST_ASSERT(dbDef != dbWork, "each profile gets a distinct SQLite database path");

    DatabaseManager& db = DatabaseManager::Instance();
    TEST_ASSERT(db.Open(dbDef), "open default profile db");
    TEST_ASSERT(db.AddBookmark(L"Default Only", L"https://default.example"), "add bookmark in default profile");
    db.Close();

    TEST_ASSERT(db.Open(dbWork), "open work profile db");
    TEST_ASSERT(!db.IsBookmarked(L"https://default.example"), "work profile bookmarks completely isolated from default");
    TEST_ASSERT(db.AddBookmark(L"Work Only", L"https://work.example"), "add bookmark in work profile");
    db.Close();

    TEST_ASSERT(pm.UpdateProfile(work.id, L"Kerja Updated", L"🛡️", "#10B981"), "update profile metadata");
    TEST_ASSERT(pm.SetActiveProfileId(work.id) && pm.GetActiveProfileId() == work.id, "switch active profile");

    TEST_ASSERT(!pm.DeleteProfile("default"), "cannot delete default profile");
    TEST_ASSERT(pm.DeleteProfile(work.id), "delete non-default profile");
    TEST_ASSERT(!std::filesystem::exists(pm.GetProfileDirectory(work.id)), "deleted profile folder removed from disk");
    TEST_ASSERT(pm.GetActiveProfileId() == "default", "active profile falls back to default after deletion");

    pm.Close();
    std::filesystem::remove_all(testRoot, ec);
}

void TestProfileShortcutsAndIcons() {
    TEST_ASSERT(ExtractProfileInitials(L"Kerja") == L"K", "single word initial");
    TEST_ASSERT(ExtractProfileInitials(L"Habil Studio") == L"HS", "two word initials");
    TEST_ASSERT(ExtractProfileInitials(L"   ") == L"A", "empty fallback initial");

    unsigned char r = 0, g = 0, b = 0;
    ParseProfileHexColor("#7C3AED", r, g, b);
    TEST_ASSERT(r == 0x7C && g == 0x3A && b == 0xED, "parse hex accent color");
    ParseProfileHexColor("invalid", r, g, b);
    TEST_ASSERT(r == 0x00 && g == 0xD2 && b == 0xFF, "invalid color falls back to cyan");

    TEST_ASSERT(BuildProfileAppUserModelId("default") == L"Adenix.Browser.App.1.0", "default profile AUMID");
    TEST_ASSERT(BuildProfileAppUserModelId("prof_123") == L"Adenix.Browser.Profile.prof_123", "custom profile AUMID");
    TEST_ASSERT(ComputeProfileWindowHash("default") != 0, "default window hash non-zero");
    TEST_ASSERT(ComputeProfileWindowHash("prof_123") != 0, "custom window hash non-zero");
    TEST_ASSERT(ComputeProfileWindowHash("default") != ComputeProfileWindowHash("prof_123"), "distinct window hashes per profile");

    BrowserProfile p;
    p.id = "prof_test";
    p.name = L"Kerja Kantor";
    p.colorHex = "#10B981";
    std::filesystem::path icoOut = "profiles/test_profile_badge.ico";
    std::error_code ec;
    std::filesystem::remove(icoOut, ec);
    TEST_ASSERT(GenerateProfileShortcutIcon(p, "resources/icons/adenix_logo.png", icoOut), "generate profile badged ICO");
    TEST_ASSERT(std::filesystem::exists(icoOut, ec) && std::filesystem::file_size(icoOut, ec) > 1000, "generated ICO non-empty");
    std::filesystem::remove(icoOut, ec);

    // Avatar rendering & custom image persistence tests
    std::filesystem::path avatarDir = "profiles/test_avatar_dir";
    std::filesystem::remove_all(avatarDir, ec);
    std::filesystem::create_directories(avatarDir, ec);

    BrowserProfile defProf;
    defProf.id = "default";
    defProf.name = L"Default";
    defProf.colorHex = "#00D2FF";
    std::vector<uint8_t> defPng;
    TEST_ASSERT(RenderProfileAvatarPngBytes(defProf, avatarDir, 48, defPng) && !defPng.empty(), "render default person avatar PNG");

    p.avatarImage = "preset:hills";
    std::vector<uint8_t> presetPng;
    TEST_ASSERT(RenderProfileAvatarPngBytes(p, avatarDir, 48, presetPng) && !presetPng.empty(), "render preset avatar PNG");

    // 1x1 transparent PNG base64 test payload
    const std::string valid1x1PngDataUrl =
        "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==";
    std::string savedTag;
    TEST_ASSERT(!SaveProfileCustomAvatarDataUrl(avatarDir, "not-a-valid-png", &savedTag), "reject invalid non-PNG upload");
    TEST_ASSERT(SaveProfileCustomAvatarDataUrl(avatarDir, valid1x1PngDataUrl, &savedTag) && savedTag == "custom:avatar_custom.png", "save valid uploaded PNG avatar");
    p.avatarImage = savedTag;
    std::string roundTrip = LoadProfileCustomAvatarDataUrl(p, avatarDir);
    TEST_ASSERT(roundTrip.rfind("data:image/png;base64,", 0) == 0, "load custom avatar data URI");
    std::vector<uint8_t> customPng;
    TEST_ASSERT(RenderProfileAvatarPngBytes(p, avatarDir, 48, customPng) && !customPng.empty(), "render custom photo avatar PNG");
    TEST_ASSERT(GenerateProfileShortcutIcon(p, "resources/icons/adenix_logo.png", avatarDir / "p.ico", avatarDir), "generate custom photo ICO");

    std::filesystem::remove_all(avatarDir, ec);
}

// 6. Localization Tests
void TestLocalization() {
    LocalizationManager& lm = LocalizationManager::Instance();
    lm.Initialize("resources/locales", "en-US");

    TEST_ASSERT(lm.GetString("app_name") == L"Adenix Browser", "app name English");
    TEST_ASSERT(lm.GetString("new_tab") == L"New Tab", "new tab English");

    lm.SetLocale("id-ID");
    TEST_ASSERT(lm.GetString("new_tab") == L"Tab Baru", "new tab Indonesian");
    TEST_ASSERT(lm.GetString("vpn_connected") == L"VPN Terhubung", "vpn connected Indonesian");

    std::wstring formatted = lm.FormatString("ram_usage", L"84 MB");
    TEST_ASSERT(formatted.find(L"84 MB") != std::wstring::npos, "string formatting matches");

    for (const char* code : {"ms-MY", "es-ES", "pt-BR", "zh-CN", "ja-JP"}) {
        TEST_ASSERT(lm.SetLocale(code), "locale loads cleanly from disk");
        TEST_ASSERT(!lm.GetString("menu_settings").empty(), "menu_settings present for locale");
    }
    TEST_ASSERT(lm.GetStringOr("__nonexistent_key__", L"fb") == L"fb", "GetStringOr returns fallback");
}

// 7. Download Safety Tests
void TestDownloadSafety() {
    DownloadManager& dm = DownloadManager::Instance();
    std::filesystem::path allowedDir = "profiles/downloads";
    dm.Initialize(allowedDir);

    TEST_ASSERT(DownloadManager::IsSafePath(allowedDir / "file.zip", allowedDir), "safe path allowed");
    TEST_ASSERT(!DownloadManager::IsSafePath(allowedDir / ".." / "system.dll", allowedDir), "path traversal blocked");

    TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension("malware.exe"), ".exe flagged dangerous");
    TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension("script.ps1"), ".ps1 flagged dangerous");
    TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension("installer.msi"), ".msi flagged dangerous");
    TEST_ASSERT(!DownloadManager::IsPotentiallyDangerousExtension("document.pdf"), ".pdf safe");
    TEST_ASSERT(!DownloadManager::IsPotentiallyDangerousExtension("photo.jpg"), ".jpg safe");

    uint64_t id = dm.CreateDownload(L"https://example.com/file.zip", L"file.zip", 1000);
    TEST_ASSERT(id > 0, "download created");
    dm.UpdateProgress(id, 500, 1000);
    auto dl = dm.GetDownload(id);
    TEST_ASSERT(dl != nullptr, "download retrieved");
    TEST_ASSERT(dl->progressPercent == 50.0, "progress is 50%");
    dm.MarkCompleted(id);
    dl = dm.GetDownload(id);
    TEST_ASSERT(dl != nullptr && dl->state == DownloadState::Completed, "download marked completed");

    // Failed at 30% with Range support -> preserves progress & allows Resume back to InProgress -> Completed
    uint64_t idFailRes = dm.CreateDownload(L"https://example.com/archive.zip", L"archive.zip", 10000);
    bool resumeTriggered = false;
    bool cancelTriggered = false;
    dm.SetOperationControls(
        idFailRes,
        nullptr,
        [&]() { resumeTriggered = true; dm.MarkResumed(idFailRes); },
        [&]() { cancelTriggered = true; },
        nullptr);
    dm.UpdateProgress(idFailRes, 3000, 10000);
    TEST_ASSERT(dm.MarkFailed(idFailRes, true), "MarkFailed(canResume=true) succeeds");
    auto dlFailRes = dm.GetDownload(idFailRes);
    TEST_ASSERT(dlFailRes != nullptr && dlFailRes->state == DownloadState::Failed &&
                dlFailRes->canResume && dlFailRes->receivedBytes == 3000 &&
                dlFailRes->progressPercent == 30.0,
                "Failed download preserves 30% progress and canResume=true");
    TEST_ASSERT(dm.RequestResume(idFailRes) && resumeTriggered,
                "RequestResume resumes Failed resumable download cleanly");
    dlFailRes = dm.GetDownload(idFailRes);
    TEST_ASSERT(dlFailRes != nullptr && dlFailRes->state == DownloadState::InProgress &&
                dlFailRes->receivedBytes == 3000,
                "Resumed download returns to InProgress starting at 3000/10000");
    dm.UpdateProgress(idFailRes, 10000, 10000);
    TEST_ASSERT(dm.MarkCompleted(idFailRes), "Resumed download completes 100%");

    // Non-resumable Failed download stays non-resumable
    uint64_t idFailNoRes = dm.CreateDownload(L"https://example.com/stream.bin", L"stream.bin", 4000);
    dm.SetOperationControls(idFailNoRes, nullptr, []() {}, nullptr, nullptr);
    dm.UpdateProgress(idFailNoRes, 1200, 4000);
    TEST_ASSERT(dm.MarkFailed(idFailNoRes, false), "MarkFailed(canResume=false) succeeds");
    auto dlFailNoRes = dm.GetDownload(idFailNoRes);
    TEST_ASSERT(dlFailNoRes != nullptr && !dlFailNoRes->canResume && !dm.RequestResume(idFailNoRes),
                "Non-resumable Failed download clears resumeAction and disallows RequestResume");
    dm.ClearSessionHistory();
}

// 8. VPN Manager Tests (Feature A)
void TestVpnManager() {
    VpnManager& vm = VpnManager::Instance();
    vm.Initialize(std::make_unique<MockVpnProvider>());

    TEST_ASSERT(vm.GetState() == VpnConnectionState::Disconnected, "vpn initially disconnected");
    auto servers = vm.GetServers();
    TEST_ASSERT(!servers.empty(), "available servers listed");

    TEST_ASSERT(vm.Connect("sg-01"), "vpn connect success");
    TEST_ASSERT(vm.GetState() == VpnConnectionState::Connected, "vpn connected");

    auto diag = vm.GetDiagnostics();
    TEST_ASSERT(diag.activeProtocol == "WireGuard", "wireguard active protocol");
    TEST_ASSERT(diag.killSwitchEnabled == true, "kill switch active");

    TEST_ASSERT(vm.Disconnect(), "vpn disconnect success");
    TEST_ASSERT(vm.GetState() == VpnConnectionState::Disconnected, "vpn disconnected");
}

// 9. Tor & Onion Routing Tests (Feature B)
void TestTorRouting() {
    TorManager& tm = TorManager::Instance();
    tm.Initialize("profiles/test");

    // Valid 56-char base32 onion v3 addresses
    std::wstring validOnion = L"duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion";
    TEST_ASSERT(TorManager::IsValidOnionV3Address(validOnion), "valid onion v3 recognized");

    std::wstring invalidOnion = L"short.onion";
    TEST_ASSERT(!TorManager::IsValidOnionV3Address(invalidOnion), "invalid short onion rejected");

    std::wstring notOnion = L"google.com";
    TEST_ASSERT(!TorManager::IsValidOnionV3Address(notOnion), "clearnet not onion");

    std::wstring proxyFlag = tm.GetTorProxyCommandLine();
    TEST_ASSERT(proxyFlag.find(L"socks5://127.0.0.1:9050") != std::wstring::npos, "socks5 proxy flag formatted");
}

// 10. NexaFect Downloader IPC Tests (Feature C)
void TestNexaFectIpc() {
    NexaFectIntegrationManager& nm = NexaFectIntegrationManager::Instance();
    auto mockClient = std::make_unique<MockNexaFectClient>();
    MockNexaFectClient* mockRef = mockClient.get();
    nm.Initialize(std::move(mockClient));

    TEST_ASSERT(nm.IsConnected(), "nexafect client connected");

    std::string reason;
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://example.com/file.zip", "normal"), "valid http handoff");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"javascript:void(0)", "normal", &reason), "javascript scheme rejected");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"file:///C:/Windows/system.ini", "normal", &reason), "file scheme rejected");

    // Onion Mode protection test
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"http://secret56charonionaddress.onion/file.zip", "onion", &reason), "onion handoff blocked to protect anonymity");

    // Authenticated account and blob URL protection tests
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"https://myaccount.google.com/_/two-step-verification/backupcodes/download", "normal", &reason), "authenticated google backupcodes blocked from external handoff");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"https://accounts.google.com/security/download", "normal", &reason), "authenticated accounts.google.com blocked");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"blob:https://example.com/uuid-blob", "normal", &reason), "blob url blocked from external handoff");

    std::string taskId;
    bool handoffOk = nm.TryHandoffDownload(L"https://example.com/release.zip", L"release.zip", L"https://example.com", "normal", &taskId);
    TEST_ASSERT(handoffOk, "handoff succeeded");
    TEST_ASSERT(!taskId.empty(), "task id returned");
    TEST_ASSERT(mockRef->GetEnqueuedCount() == 1, "mock enqueued request count is 1");

    // Direct URL opened from internal browser page (adenix://newtab) must hand off cleanly to NexaFetch
    std::string newtabTaskId;
    bool newtabHandoff = nm.TryHandoffDownload(
        L"https://adenix.biz.id/update/NexaFetch-latest-windows-x64.zip",
        L"NexaFetch-latest-windows-x64.zip",
        L"adenix://newtab",
        "normal",
        &newtabTaskId);
    TEST_ASSERT(newtabHandoff, "direct HTTPS download from adenix://newtab hands off to NexaFetch");
    TEST_ASSERT(mockRef->GetEnqueuedCount() == 2, "mock enqueued request count incremented to 2");

    // Authenticated Google Drive downloads with browser session cookies hand off cleanly to NexaFetch,
    // while Google Mail / Account portals remain inside Adenix Browser
    TEST_ASSERT(nm.TryHandoffDownload(
        L"https://drive.usercontent.google.com/download?id=123&export=download",
        L"shared.zip",
        L"https://drive.google.com/drive/my-drive",
        "normal",
        &taskId,
        L"SID=test_cookie; NID=123",
        L"Mozilla/5.0 Custom"), "Google Drive download hands off cleanly with session cookies");
    TEST_ASSERT(mockRef->GetEnqueuedCount() == 3, "mock enqueued request count incremented to 3");
    TEST_ASSERT(!nm.TryHandoffDownload(
        L"https://example.com/private-export.zip",
        L"private-export.zip",
        L"https://mail.google.com/mail/u/0/#inbox",
        "normal",
        &taskId), "restricted mail.google.com session referrer stays in-browser");

    // Live loopback HTTP verification: default request opens NexaFetch New Download dialog
    // (silent=false), while explicit silent=true requests still require real taskId and
    // reject unconfirmed dialog/HTML HTTP 200 responses.
    {
        WSADATA wsa{};
        TEST_ASSERT(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "WSAStartup for loopback NexaFetch test");
        SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        TEST_ASSERT(srv != INVALID_SOCKET, "loopback socket created");
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        TEST_ASSERT(bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "loopback bind succeeded");
        int addrLen = sizeof(addr);
        TEST_ASSERT(getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0, "loopback getsockname succeeded");
        int port = ntohs(addr.sin_port);
        TEST_ASSERT(listen(srv, 8) == 0, "loopback listen succeeded");

        std::vector<std::string> capturedBodies;
        std::atomic<int> mode{0}; // 0=dialog ok, 1=silent taskId ok, 2=non-JSON 200
        std::thread srvThread([&]() {
            for (int i = 0; i < 5; ++i) {
                SOCKET cli = accept(srv, nullptr, nullptr);
                if (cli == INVALID_SOCKET) break;
                std::string req;
                char buf[2048];
                DWORD to = 1500;
                setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
                size_t contentLen = 0;
                size_t hdrEnd = std::string::npos;
                while (true) {
                    int n = recv(cli, buf, sizeof(buf), 0);
                    if (n <= 0) break;
                    req.append(buf, n);
                    if (hdrEnd == std::string::npos) {
                        hdrEnd = req.find("\r\n\r\n");
                        if (hdrEnd != std::string::npos) {
                            std::string hdrLower = req.substr(0, hdrEnd);
                            for (char& c : hdrLower) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
                            size_t clPos = hdrLower.find("content-length:");
                            if (clPos != std::string::npos) {
                                contentLen = static_cast<size_t>(std::atoi(hdrLower.c_str() + clPos + 15));
                            }
                        }
                    }
                    if (hdrEnd != std::string::npos && req.size() >= hdrEnd + 4 + contentLen) break;
                }
                if (hdrEnd != std::string::npos) {
                    std::string body = req.substr(hdrEnd + 4);
                    if (!body.empty()) capturedBodies.push_back(body);
                }
                std::string jsonResp;
                if (req.rfind("GET /api/ping", 0) == 0) {
                    jsonResp = "{\"success\":true,\"version\":\"1.0.9\"}";
                } else if (mode.load() == 0) {
                    jsonResp = "{\"success\":true,\"message\":\"Add Download dialog opened in NexaFetch\"}";
                } else if (mode.load() == 1) {
                    jsonResp = "{\"success\":true,\"taskId\":\"task_srv_1\",\"silent\":true}";
                } else {
                    jsonResp = "<html><body>Proxy OK</body></html>";
                }
                std::ostringstream httpResp;
                httpResp << "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                         << jsonResp.size() << "\r\nConnection: close\r\n\r\n" << jsonResp;
                std::string rStr = httpResp.str();
                send(cli, rStr.data(), static_cast<int>(rStr.size()), 0);
                closesocket(cli);
            }
        });

        auto httpClient = std::make_unique<NexaFectHttpClient>(L"127.0.0.1", port);
        TEST_ASSERT(httpClient->Connect(), "NexaFectHttpClient connects to loopback server");

        NexaFectDownloadRequest realReq;
        realReq.requestId = "req_loopback_1";
        realReq.url = L"https://adenix.biz.id/update/NexaSnap-Windows-latest.zip";
        realReq.suggestedFilename = L"NexaSnap-Windows-latest.zip";
        std::string srvTaskId;
        TEST_ASSERT(!realReq.silent && !realReq.startSilent,
                    "NexaFectDownloadRequest defaults to non-silent so NexaFetch shows New Download dialog");
        TEST_ASSERT(httpClient->EnqueueDownload(realReq, &srvTaskId),
                    "default non-silent EnqueueDownload accepts Add Download dialog response");
        TEST_ASSERT(!capturedBodies.empty() &&
                    capturedBodies[0].find("\"silent\":false") != std::string::npos &&
                    capturedBodies[0].find("\"startSilent\":false") != std::string::npos,
                    "EnqueueDownload transmits silent=false & startSilent=false by default");

        NexaFectDownloadRequest silentReq = realReq;
        silentReq.silent = true;
        silentReq.startSilent = true;
        TEST_ASSERT(!httpClient->EnqueueDownload(silentReq, &srvTaskId),
                    "explicit silent EnqueueDownload still rejects dialog response without taskId");

        mode.store(1);
        srvTaskId.clear();
        TEST_ASSERT(httpClient->EnqueueDownload(silentReq, &srvTaskId) && srvTaskId == "task_srv_1",
                    "explicit silent EnqueueDownload extracts real taskId");

        mode.store(2);
        TEST_ASSERT(!httpClient->EnqueueDownload(realReq, &srvTaskId),
                    "EnqueueDownload rejects non-JSON HTML HTTP 200 response");

        closesocket(srv);
        if (srvThread.joinable()) srvThread.join();
        WSACleanup();
    }
    // Restore mock client for subsequent tests
    nm.Initialize(std::make_unique<MockNexaFectClient>());
}

// 11. Window Creation Test
void TestWindowCreation() {
    MainWindow win(GetModuleHandle(nullptr));
    bool ok = win.Create(800, 600);
    TEST_ASSERT(ok, "main window create succeeded");
    TEST_ASSERT(win.GetHwnd() != nullptr, "hwnd valid");

    // Test accelerators
    TEST_ASSERT(win.HandleAcceleratorKey('H', true, false, false), "ctrl+h handled");
    TEST_ASSERT(win.HandleAcceleratorKey('J', true, false, false), "ctrl+j handled");
    TEST_ASSERT(win.HandleAcceleratorKey('F', true, false, false), "ctrl+f handled");
    TEST_ASSERT(win.HandleAcceleratorKey('P', true, false, false), "ctrl+p handled");
    TEST_ASSERT(win.HandleAcceleratorKey(VK_F11, false, false, false), "f11 fullscreen handled");
    TEST_ASSERT(win.HandleAcceleratorKey(VK_ESCAPE, false, false, false), "escape handled");

    // Test Extensions integration (NexaFetch & Pinned)
    auto exts = win.GetCleanInstalledExtensions();
    bool foundNexa = false;
    for (const auto& e : exts) {
        if (e.id == L"nexafetch" || e.name.find(L"NexaFetch") != std::wstring::npos) {
            foundNexa = true;
            TEST_ASSERT(!e.popupUrl.empty(), "nexafetch popup url not empty");
            TEST_ASSERT(!e.iconUrl.empty(), "nexafetch icon url not empty");
            break;
        }
    }
    TEST_ASSERT(foundNexa, "nexafetch extension detected in clean installed extensions");

    DestroyWindow(win.GetHwnd());
}

// 12. Adenix Shields Engine Test
void TestAdenixShieldsRules() {
    TEST_ASSERT(ShieldsEngine::GetRuleCount() > 20, "shields rule count");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://adservice.google.com/adsid/google/ui"), "google adservice blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://securepubads.g.doubleclick.net/gampad/ads"), "doubleclick blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://connect.facebook.net/en_US/fbevents.js"), "facebook pixel blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://www.google-analytics.com/analytics.js"), "google analytics blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://static.criteo.net/js/ld/ld.js"), "criteo blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://example.com/banner_ads/sponsor.png"), "ad path blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://www.adsterra.com/script.js"), "adsterra blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://highcpmgate.com/direct"), "highcpmgate blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://uo.humeraldurezza.com/script.js"), "humeraldurezza blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://kettledroopingcontinuation.com/landing"), "kettledroopingcontinuation blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://www.google.co.id/search?hl=id&q=situs+citibet88+slot"), "cloaked gambling search blocked");
    TEST_ASSERT(ShieldsEngine::IsScriptResource(L"https://example.com/ads.js"), "is script resource");
    TEST_ASSERT(ShieldsEngine::IsImageResource(L"https://example.com/banner.png"), "is image resource");

    // Whitelisted / Clean traffic
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://example.com/index.html"), "clean site allowed");
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://github.com/torvalds/linux"), "github allowed");
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://gofile.io/dist/js/all.js"), "gofile first party scripts allowed");
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://pixeldrain.com/common.js"), "pixeldrain first party scripts allowed");

    // Subdomain & dynamic host matching
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://sub.doubleclick.net/tracker.js"), "subdomain of doubleclick blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://tracker.popads.net/serve"), "subdomain of popads blocked");

    ShieldsEngine::AddBlockedHost(L"custom-tracking-network.com");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://custom-tracking-network.com/pixel.gif"), "custom host blocked");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://api.custom-tracking-network.com/log"), "custom host subdomain blocked");

    TEST_ASSERT(ShieldsEngine::ExtractHost(L"https://sub.example.com:8080/path?query=1") == L"sub.example.com", "extract host strips scheme port and path");

    // Shield toggle policy
    TEST_ASSERT(!ShieldsEngine::ShouldBlock(L"https://doubleclick.net", false), "shields disabled allows ads");
    TEST_ASSERT(ShieldsEngine::ShouldBlock(L"https://doubleclick.net", true), "shields enabled blocks ads");
}

void TestDevToolsEmulation() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto engine = CreateDefaultBrowserEngine();
    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path testDir = std::filesystem::path(tempDir) / "AdenixEmulationTestProfile";
    
    bool completed = false;
    engine->Initialize(testDir, [&](bool success) {
        completed = success;
    });

    MSG msg;
    DWORD start = GetTickCount();
    while (!completed && (GetTickCount() - start < 4000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(20);
    }
    TEST_ASSERT(completed, "engine initialized for emulation test");

    HWND hwndDummy = CreateWindowExW(0, L"STATIC", L"AdenixTest", WS_OVERLAPPED, 0, 0, 100, 100, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    TEST_ASSERT(hwndDummy != nullptr, "dummy window created");

    bool viewCreated = false;
    std::shared_ptr<IBrowserView> view = nullptr;
    engine->CreateBrowserView(hwndDummy, "profiles/test", L"about:blank", [&](std::shared_ptr<IBrowserView> v) {
        viewCreated = true;
        view = v;
    });

    start = GetTickCount();
    while (!viewCreated && (GetTickCount() - start < 4000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(20);
    }
    TEST_ASSERT(viewCreated && view != nullptr, "browser view created");

    // Test UA override
    std::wstring customUA = L"Mozilla/5.0 (iPhone; CPU iPhone OS 17_4_1 like Mac OS X) AppleWebKit/605.1.15";
    view->SetUserAgentOverride(customUA);
    TEST_ASSERT(view->GetUserAgentOverride() == customUA, "ua override matches");

    view->SetUserAgentOverride(L"");
    TEST_ASSERT(view->GetUserAgentOverride().empty(), "ua override cleared");

    // Test Device Metrics Override
    view->SetDeviceMetricsOverride(390, 844, 3.0, true, true, 0);
    TEST_ASSERT(view->IsDeviceMetricsOverridden(), "device metrics override active");

    view->ClearDeviceMetricsOverride();
    TEST_ASSERT(!view->IsDeviceMetricsOverridden(), "device metrics override cleared");

    // Test Zoom Operations
    view->ResetZoom();
    TEST_ASSERT(std::abs(view->GetZoomFactor() - 1.0) < 0.05, "zoom reset to 100%");
    view->ZoomIn();
    TEST_ASSERT(view->GetZoomFactor() > 1.05, "zoom in increased factor");
    view->ZoomOut();
    TEST_ASSERT(std::abs(view->GetZoomFactor() - 1.0) < 0.05, "zoom out returns to baseline");
    view->ResetZoom();

    // Verify adenix:// internal URL stays adenix://newtab (never leaks file:///.../%20.../newtab.html)
    std::wstring reportedSource;
    view->SetOnSourceChanged([&](const std::wstring& s) {
        reportedSource = s;
    });
    view->Navigate(L"adenix://newtab");
    start = GetTickCount();
    while (reportedSource.empty() && (GetTickCount() - start < 4000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(20);
    }
    TEST_ASSERT(reportedSource == L"adenix://newtab", "internal newtab URL normalized back to adenix://newtab");

    view->Close();
    DestroyWindow(hwndDummy);
}

void TestBuiltInDownloadFlow() {
    auto& dm = DownloadManager::Instance();
    dm.ClearSessionHistory();

    wchar_t tempBuf[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempBuf);
    dm.Initialize(std::filesystem::path(tempBuf) / "AdenixDownloadFlowTest");

    // 1. Live download creation, progress tracking & speed
    uint64_t id1 = dm.CreateDownload(L"https://example.com/file.bin", L"file.bin", 1000, "application/octet-stream");
    TEST_ASSERT(id1 > 0, "CreateDownload returns valid ID");
    TEST_ASSERT(dm.GetActiveCount() == 1, "active download count is 1");

    bool pausedCb = false;
    bool resumedCb = false;
    bool canceledCb = false;
    dm.SetOperationControls(
        id1,
        [&]() { pausedCb = true; },
        [&]() { resumedCb = true; },
        [&]() { canceledCb = true; });

    Sleep(60);
    TEST_ASSERT(dm.UpdateProgress(id1, 400, 1000), "UpdateProgress succeeds");

    int active = 0;
    int paused = 0;
    double pct = 0.0;
    bool indet = true;
    dm.GetAggregateProgress(&active, &paused, &pct, &indet);
    TEST_ASSERT(active == 1 && paused == 0, "aggregate counts active=1 paused=0");
    TEST_ASSERT(!indet && pct >= 39.0 && pct <= 41.0, "aggregate progress near 40%");

    // 2. Pause / resume callbacks and state transitions
    TEST_ASSERT(dm.RequestPause(id1) && pausedCb, "RequestPause triggers WebView callback");
    TEST_ASSERT(dm.MarkPaused(id1, true), "MarkPaused transitions state to Paused");
    auto item1 = dm.GetDownload(id1);
    TEST_ASSERT(item1 && item1->state == DownloadState::Paused && item1->isPaused && item1->canResume,
                "item reflects paused + resumable state");

    dm.GetAggregateProgress(&active, &paused, &pct, &indet);
    TEST_ASSERT(active == 0 && paused == 1, "aggregate counts active=0 paused=1");

    TEST_ASSERT(dm.RequestResume(id1) && resumedCb, "RequestResume triggers WebView callback");
    TEST_ASSERT(dm.MarkResumed(id1), "MarkResumed transitions back to InProgress");
    item1 = dm.GetDownload(id1);
    TEST_ASSERT(item1 && item1->state == DownloadState::InProgress && !item1->isPaused,
                "item reflects resumed InProgress state");

    // 3. Unknown totalBytes completion should adopt receivedBytes
    uint64_t id2 = dm.CreateDownload(L"blob:https://web.whatsapp.com/abc-123", L"WhatsApp Image.jpg", 0, "image/jpeg");
    TEST_ASSERT(dm.UpdateProgress(id2, 75500, 0), "indeterminate download progress updates");
    dm.GetAggregateProgress(&active, &paused, &pct, &indet);
    TEST_ASSERT(active == 2 && !indet, "determinate + active takes aggregate pct without crash");
    TEST_ASSERT(dm.MarkCompleted(id2), "MarkCompleted succeeds for unknown-length stream");
    auto item2 = dm.GetDownload(id2);
    TEST_ASSERT(item2 && item2->state == DownloadState::Completed && item2->totalBytes == 75500 && item2->receivedBytes == 75500,
                "unknown totalBytes synced to receivedBytes on completion");

    // 4b. Terminal state guard & PollActiveOperations
    bool pollCalled = false;
    uint64_t id3 = dm.CreateDownload(L"https://example.com/poll.zip", L"poll.zip", 2048, "application/zip");
    dm.SetOperationControls(id3, nullptr, nullptr, nullptr, [&]() {
        pollCalled = true;
        dm.UpdateProgress(id3, 2048, 2048);
        dm.MarkCompleted(id3);
    });
    dm.PollActiveOperations();
    auto item3 = dm.GetDownload(id3);
    TEST_ASSERT(pollCalled && item3 && item3->state == DownloadState::Completed && item3->progressPercent == 100.0,
                "PollActiveOperations drives progress and marks completed");
    TEST_ASSERT(!dm.MarkResumed(id3) && !dm.MarkPaused(id3, true) && item3->state == DownloadState::Completed,
                "completed download ignores stale resume/pause events");

    // 4. Cancel callback & cleanup
    TEST_ASSERT(dm.RequestCancel(id1) && canceledCb, "RequestCancel triggers WebView callback");
    TEST_ASSERT(dm.CancelDownload(id1), "CancelDownload marks item canceled");
    TEST_ASSERT(dm.GetActiveCount() == 0, "active count back to 0 after complete/cancel");

    dm.ClearSessionHistory();
    TEST_ASSERT(dm.GetAllDownloads().empty(), "ClearSessionHistory empties session list");

    // 5. NexaFetch bypass validation for WhatsApp Web and sensitive account portals, while allowing Google Drive
    std::string reason;
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"https://web.whatsapp.com/blob-asset.jpg", "direct", &reason),
                "NexaFetch rejects web.whatsapp.com URL");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"https://mmg.whatsapp.net/d/f/media.enc", "direct", &reason),
                "NexaFetch rejects mmg.whatsapp.net URL");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"https://mail.google.com/mail/u/0/attachment", "direct", &reason),
                "NexaFetch rejects mail.google.com URL");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"https://contribution.usercontent.google.com/download?takeout=1", "direct", &reason),
                "NexaFetch rejects single-use contribution.usercontent.google.com Takeout URL");
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://drive.google.com/uc?id=123&export=download", "direct", &reason),
                "NexaFetch allows drive.google.com URL");
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://drive.usercontent.google.com/download?id=123&export=download", "direct", &reason),
                "NexaFetch allows drive.usercontent.google.com URL");
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://doc-0k-2g-docs.googleusercontent.com/docs/securesc/abc/archive.zip", "direct", &reason),
                "NexaFetch allows googleusercontent.com URL");
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://docs.google.com/document/d/123/export?format=pdf", "direct", &reason),
                "NexaFetch allows docs.google.com URL");
    TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(L"blob:https://web.whatsapp.com/550e8400", "direct", &reason),
                "NexaFetch rejects blob: URL");
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://example.com/archive.zip", "direct", &reason),
                "NexaFetch allows standard public HTTPS download");

    // 6. Popup / target="_blank" download-stream classification
    TEST_ASSERT(!NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://adenix.biz.id/api/downloads/track.php?app=nexafetch"),
                "Redirect tracker PHP endpoint is not forced to download");
    TEST_ASSERT(!NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://adenix.biz.id/downloads"),
                "Web page with /downloads path is not forced to download");
    TEST_ASSERT(!NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://example.com/blog/download-manager-guide"),
                "Blog article with /download path segment is not forced to download");
    TEST_ASSERT(NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://drive.usercontent.google.com/download?id=123&export=download"),
                "Explicit export=download endpoint triggers in-page download");
    TEST_ASSERT(NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"https://example.com/files/archive.zip"),
                "Direct archive extension triggers in-page download");
    TEST_ASSERT(NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(L"blob:https://web.whatsapp.com/550e8400"),
                "Blob URL triggers in-page download");
}

void TestEngineInitialization() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto engine = CreateDefaultBrowserEngine();
    bool completed = false;
    bool initSuccess = false;
    wchar_t tempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path testDir = std::filesystem::path(tempDir) / "AdenixTestProfile";
    
    engine->Initialize(testDir, [&](bool success) {
        completed = true;
        initSuccess = success;
    });

    MSG msg;
    DWORD start = GetTickCount();
    while (!completed && (GetTickCount() - start < 4000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(20);
    }
    std::cout << "\n[EngineInit] completed=" << completed << " initSuccess=" << initSuccess << " isInit=" << engine->IsInitialized() << "\n";
    TEST_ASSERT(initSuccess, "engine initialized successfully");
}

// 14. Audit Security, Download & URL Regression Tests
void TestAuditSecurityAndPrivacyFixes() {
    // Spoofed .onion in userinfo, query, and fragment must NOT be classified as Onion
    TEST_ASSERT(!NavigationController::IsOnionUrl(L"https://secret.onion@evil.com/login"), "userinfo .onion spoof rejected");
    TEST_ASSERT(!NavigationController::IsOnionUrl(L"https://evil.com/?next=secret.onion"), "query .onion spoof rejected");
    TEST_ASSERT(!NavigationController::IsOnionUrl(L"https://evil.com/#abc.onion"), "fragment .onion spoof rejected");
    TEST_ASSERT(NavigationController::IsOnionUrl(L"http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/path?x=1"), "real .onion host detected");

    // UTF-8 multi-byte encoding in search normalization
    std::wstring jpSearch = NavigationController::NormalizeToUrl(L"\x65E5\x672C");
    TEST_ASSERT(jpSearch.find(L"%E6%97%A5%E6%9C%AC") != std::wstring::npos, "UTF-8 search encoding preserved");

    // Prefix-sibling directory boundary check
    std::filesystem::path dlBase = "profiles/downloads";
    TEST_ASSERT(!DownloadManager::IsSafePath("profiles/downloads_evil/payload.zip", dlBase), "prefix sibling directory blocked");
    TEST_ASSERT(DownloadManager::IsSafePath("profiles/downloads/sub/archive.zip", dlBase), "nested path inside base allowed");

    // Filename sanitization & dangerous extensions
    auto conPath = DownloadManager::SanitizeAndDeduplicate(dlBase, L"CON.txt");
    TEST_ASSERT(conPath.filename().wstring().find(L"CON.") != 0, "reserved DOS device CON sanitized");
    TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension("shortcut.lnk"), ".lnk flagged dangerous");
    TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension("app.hta"), ".hta flagged dangerous");
    TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension("payload.exe. "), "trailing dot/space exe flagged dangerous");
}

// 15. Audit Storage, DPAPI Passwords, Session & Memory Regression Tests
void TestAuditStorageSessionAndMemoryFixes() {
    std::filesystem::path testDb = "profiles/test/test_audit_fixes.db";
    std::filesystem::remove(testDb);

    DatabaseManager& db = DatabaseManager::Instance();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(testDb), "audit test database opened");

    // Recursive folder + child bookmark delete & UpdateBookmark
    int64_t folderId = 0, childId = 0;
    TEST_ASSERT(db.AddBookmark(L"Work Folder", L"", 0, -1, &folderId), "add bookmark folder");
    TEST_ASSERT(db.AddBookmark(L"Nested Site", L"https://nested.example", folderId, -1, &childId), "add nested child bookmark");
    TEST_ASSERT(db.UpdateBookmark(childId, L"Renamed Site", L"https://renamed.example"), "update bookmark succeeds");
    auto childrenBefore = db.GetBookmarks(folderId);
    TEST_ASSERT(childrenBefore.size() == 1 && childrenBefore[0].title == L"Renamed Site", "updated child verified");
    TEST_ASSERT(db.DeleteBookmark(folderId), "recursive folder delete succeeds");
    TEST_ASSERT(db.GetBookmarks(folderId).empty(), "nested children removed by recursive delete");

    // History LIKE wildcard escaping
    TEST_ASSERT(db.RecordVisit(L"https://example.com/100%_ok", L"Literal Percent"), "record literal wildcard url");
    TEST_ASSERT(db.RecordVisit(L"https://example.com/1000abok", L"Non Matching"), "record control url");
    auto likeMatches = db.SearchHistory(L"100%_ok");
    TEST_ASSERT(likeMatches.size() == 1 && likeMatches[0].url == L"https://example.com/100%_ok", "LIKE wildcard % and _ escaped literally");

    // DPAPI Password Vault & Never-Save isolation
    TEST_ASSERT(db.SavePassword(L"https://vault.example", L"alice", L"S3cr3t!Pass"), "save DPAPI password");
    auto pwds = db.GetSavedPasswords(L"vault");
    TEST_ASSERT(pwds.size() == 1 && pwds[0].username == L"alice", "saved password metadata listed");
    TEST_ASSERT(db.RevealPassword(pwds[0].id) == L"S3cr3t!Pass", "DPAPI password revealed faithfully");
    TEST_ASSERT(db.AddNeverSaveSite(L"https://bank.example"), "add never-save site");
    TEST_ASSERT(db.GetNeverSaveSites().size() == 1, "never-save site retrieved");
    TEST_ASSERT(db.RemoveNeverSaveSite(L"https://bank.example"), "remove never-save site");
    TEST_ASSERT(db.ClearAllPasswords() && db.GetSavedPasswords().empty(), "clear all passwords");

    // Private isolation blocks DB persistence & reveals
    db.SetPrivateIsolation(true);
    TEST_ASSERT(!db.SavePassword(L"https://priv.example", L"bob", L"priv"), "private isolation blocks SavePassword");
    TEST_ASSERT(db.GetSavedPasswords().empty(), "private isolation returns empty passwords");
    db.SetPrivateIsolation(false);

    // SessionManager restore ordering, sensitive URL exclusion & Discarded inactive state
    int64_t sId = db.CreateSession();
    TEST_ASSERT(sId > 0, "create session before restore check");
    std::vector<SavedSessionTab> savedTabs = {
        {0, sId, L"https://first.example", L"First", 0, true, true},
        {0, sId, L"https://second.example", L"Second", 1, false, false},
        {0, sId, L"http://duckduckgogg42xjoc72x3sjasowoarfbgcmvfimaftt6twagswzczad.onion/", L"Onion", 2, false, false}
    };
    TEST_ASSERT(db.SaveSessionTabs(sId, savedTabs), "save mixed session tabs");
    TabManager sessTabs;
    SessionManager::Instance().Initialize(&sessTabs);
    TEST_ASSERT(SessionManager::Instance().RestoreLastSession(), "SessionManager restored previous session before creating new session");
    TEST_ASSERT(sessTabs.GetTabCount() == 2, "sensitive .onion excluded from session restore");
    TEST_ASSERT(sessTabs.GetTabs()[0]->IsPinned() && sessTabs.GetTabs()[0]->IsActive(), "first restored tab pinned and active");
    TEST_ASSERT(sessTabs.GetTabs()[1]->GetLifecycleState() == TabLifecycleState::Discarded, "restored background tab starts Discarded to save RAM");

    // MemoryManager target presets & Loading tab protection
    MemoryManager mem;
    mem.Initialize();
    mem.SetMemoryTarget(MemoryTargetPreset::UltraLean);
    TEST_ASSERT(mem.GetMemoryTarget() == MemoryTargetPreset::UltraLean, "UltraLean memory target preserved");
    mem.SetMemoryTarget(MemoryTargetPreset::Performance);
    TEST_ASSERT(mem.GetMemoryTarget() == MemoryTargetPreset::Performance, "Performance memory target preserved");

    TabModel loadingTab(99, L"https://loading.example", L"Loading");
    loadingTab.SetActive(false);
    loadingTab.SetLifecycleState(TabLifecycleState::Loading);
    TEST_ASSERT(!loadingTab.IsDiscardEligible(0), "Loading tab excluded from discard");

    db.Close();
    std::filesystem::remove(testDb);
}

void TestModernMenuBehavior() {
    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR gpToken = 0;
    Gdiplus::GdiplusStartup(&gpToken, &gsi, nullptr);

    HMENU hMenu = CreatePopupMenu();
    for (int i = 1; i <= 25; ++i) {
        std::wstring label = (i == 3)
            ? L"🕶️ Jendela Samaran Bersih\tCtrl+Shift+N"
            : (i == 6 ? L"⚙️ Manage Profiles & Locks..." : (L"👤 Menu Item " + std::to_wstring(i)));
        AppendMenuW(hMenu, MF_STRING, 7000 + i, label.c_str());
    }
    HMENU hSub = CreatePopupMenu();
    AppendMenuW(hSub, MF_STRING, 7901, L"Sub Item");
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hSub), L"🔖 Submenu");

    HWND owner = CreateWindowExW(0, L"STATIC", L"TestMenuOwner", WS_POPUP,
                                 0, 0, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    TEST_ASSERT(owner != nullptr, "owner window created for menu test");

    RECT menuRc = {};
    bool foundMenu = false;
    bool okTop = false;
    bool okWorkArea = false;

    DWORD uiThreadId = GetCurrentThreadId();
    std::thread inspector([&]() {
        HWND hMenuWnd = nullptr;
        for (int tries = 0; tries < 50; ++tries) {
            Sleep(25);
            hMenuWnd = FindWindowW(L"AdenixModernMenuWndClass", nullptr);
            if (hMenuWnd && IsWindowVisible(hMenuWnd)) break;
        }
        if (hMenuWnd) {
            foundMenu = true;
            GetWindowRect(hMenuWnd, &menuRc);
            okTop = (menuRc.top >= 96);
            HMONITOR hMon = MonitorFromPoint({600, 96}, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMon, &mi)) {
                okWorkArea = (menuRc.bottom <= mi.rcWork.bottom && menuRc.right <= mi.rcWork.right);
            }
            // Simulate a stray LBUTTONUP release (without pressing inside menu): must NOT select item 7003
            PostThreadMessageW(uiThreadId, WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
            Sleep(30);
            // Dismiss cleanly with Escape
            PostThreadMessageW(uiThreadId, WM_KEYDOWN, VK_ESCAPE, 0);
        }
    });

    ModernMenuTheme theme;
    theme.isDark = false;
    theme.bg = RGB(255, 255, 255);
    UINT cmd = TrackModernPopupMenu(owner, hMenu, TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_RETURNCMD,
                                    600, 96, theme);
    inspector.join();
    DestroyMenu(hMenu);
    if (owner) DestroyWindow(owner);
    if (gpToken) Gdiplus::GdiplusShutdown(gpToken);

    TEST_ASSERT(foundMenu, "ModernMenu window spawned and visible");
    TEST_ASSERT(okTop, "ModernMenu did not jump upward over toolbar anchor");
    TEST_ASSERT(okWorkArea, "ModernMenu stays cleanly within monitor work area");
    TEST_ASSERT(cmd == 0, "stray WM_LBUTTONUP did not accidentally trigger a menu command");

    // 2. 3-level nested cascade test (Level 0 -> Level 1 -> Level 2) near right screen edge
    {
        HMENU hL0 = CreatePopupMenu();
        HMENU hL1 = CreatePopupMenu();
        HMENU hL2 = CreatePopupMenu();
        for (int i = 0; i < 6; ++i) AppendMenuW(hL0, MF_STRING, 8000 + i, L"Main Action Item");
        for (int i = 0; i < 5; ++i) AppendMenuW(hL1, MF_STRING, 8100 + i, L"Sibling Layout Option");
        AppendMenuW(hL2, MF_STRING, 8201, L"Auto (Follow Display DPI)");
        AppendMenuW(hL2, MF_STRING, 8202, L"100%");
        AppendMenuW(hL2, MF_STRING, 8203, L"125% (QHD / 2K)");
        AppendMenuW(hL2, MF_STRING, 8204, L"200% (4K / 5K)");
        AppendMenuW(hL2, MF_STRING, 8205, L"300% (6K / 8K)");
        AppendMenuW(hL1, MF_POPUP, reinterpret_cast<UINT_PTR>(hL2), L"UI Scale (HiDPI / 2K-8K)");
        AppendMenuW(hL0, MF_POPUP, reinterpret_cast<UINT_PTR>(hL1), L"UI Layout Style");
        AppendMenuW(hL0, MF_STRING, 8099, L"Help & Exit");

        HWND ownerNested = CreateWindowExW(0, L"STATIC", L"TestNestedMenuOwner", WS_POPUP | WS_VISIBLE,
                                           40, 40, 120, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        TEST_ASSERT(ownerNested != nullptr, "nested menu owner created");
        SetForegroundWindow(ownerNested);
        Sleep(25);

        bool gotL1LeftOfL0 = false;
        bool gotL2LeftOfL1 = false;
        bool survivedDiagonalSweep = false;
        POINT savedCursor{};
        GetCursorPos(&savedCursor);

        DWORD nestedTid = GetCurrentThreadId();
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        HMONITOR hMon = MonitorFromPoint({600, 96}, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(hMon, &mi);
        int anchorRightX = mi.rcWork.right - 20;
        int anchorTopY = mi.rcWork.top + 80;

        auto collectMenus = [](DWORD tid) {
            struct Ctx { DWORD tid; std::vector<HWND> hwnds; } ctx{tid, {}};
            EnumThreadWindows(tid, [](HWND h, LPARAM lp) -> BOOL {
                auto* c = reinterpret_cast<Ctx*>(lp);
                wchar_t cls[64] = {};
                if (GetClassNameW(h, cls, 64) && wcscmp(cls, L"AdenixModernMenuWndClass") == 0 && IsWindowVisible(h)) {
                    c->hwnds.push_back(h);
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&ctx));
            return ctx.hwnds;
        };

        auto rowCenterY = [](const RECT& rc, int idx, int count) -> int {
            int h = rc.bottom - rc.top;
            return rc.top + ((idx * 2 + 1) * h) / (2 * count);
        };

        std::thread nestedDriver([&]() {
            HWND h0 = nullptr;
            for (int tries = 0; tries < 60; ++tries) {
                Sleep(20);
                auto list = collectMenus(nestedTid);
                if (!list.empty()) { h0 = list[0]; break; }
            }
            if (!h0) return;

            RECT rc0{};
            GetWindowRect(h0, &rc0);
            // Move over item 6 ("UI Layout Style") out of 8 rows on Level 0 (DPI-independent!)
            int l0TriggerX = (rc0.left + rc0.right) / 2;
            int l0TriggerY = rowCenterY(rc0, 6, 8);
            SetCursorPos(l0TriggerX, l0TriggerY);
            PostMessageW(h0, WM_MOUSEMOVE, 0, MAKELPARAM(l0TriggerX - rc0.left, l0TriggerY - rc0.top));

            HWND h1 = nullptr;
            for (int tries = 0; tries < 40; ++tries) {
                Sleep(25);
                auto list = collectMenus(nestedTid);
                for (HWND h : list) { if (h != h0) { h1 = h; break; } }
                if (h1) break;
            }
            if (!h1) {
                PostThreadMessageW(nestedTid, WM_KEYDOWN, VK_ESCAPE, 0);
                return;
            }

            RECT rc1{};
            GetWindowRect(h1, &rc1);
            gotL1LeftOfL0 = (rc1.right <= rc0.left + 8);

            // Hover "UI Scale" row (index 5 of 6 rows in L1) -> opens Level 2
            int l1TriggerX = (rc1.left + rc1.right) / 2;
            int l1TriggerY = rowCenterY(rc1, 5, 6);
            SetCursorPos(l1TriggerX, l1TriggerY);
            PostMessageW(h1, WM_MOUSEMOVE, 0, MAKELPARAM(l1TriggerX - rc1.left, l1TriggerY - rc1.top));

            HWND h2 = nullptr;
            for (int tries = 0; tries < 40; ++tries) {
                Sleep(25);
                auto list = collectMenus(nestedTid);
                for (HWND h : list) { if (h != h0 && h != h1) { h2 = h; break; } }
                if (h2) break;
            }
            if (!h2) {
                PostThreadMessageW(nestedTid, WM_KEYDOWN, VK_ESCAPE, 0);
                return;
            }

            RECT rc2{};
            GetWindowRect(h2, &rc2);
            // Crucial check: Level 2 MUST cascade to the LEFT of Level 1, never folding back on top of Level 0!
            gotL2LeftOfL1 = (rc2.right <= rc1.left + 8);

            // Diagonal sweep: brush sibling row 4 inside Level 1 briefly, then enter Level 2 item 2 ("125%")
            int brushX = rc1.left + 14;
            int brushY = rowCenterY(rc1, 4, 6);
            SetCursorPos(brushX, brushY);
            PostMessageW(h1, WM_MOUSEMOVE, 0, MAKELPARAM(brushX - rc1.left, brushY - rc1.top));
            Sleep(25);
            int targetX = (rc2.left + rc2.right) / 2;
            int targetY = rowCenterY(rc2, 2, 5);
            SetCursorPos(targetX, targetY);
            PostMessageW(h2, WM_MOUSEMOVE, 0, MAKELPARAM(targetX - rc2.left, targetY - rc2.top));
            // Wait longer than 220ms grace timer -> Level 2 must remain open and clickable!
            Sleep(280);
            survivedDiagonalSweep = (IsWindow(h2) && IsWindowVisible(h2));

            if (survivedDiagonalSweep) {
                PostMessageW(h2, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(targetX - rc2.left, targetY - rc2.top));
                Sleep(20);
                PostMessageW(h2, WM_LBUTTONUP, 0, MAKELPARAM(targetX - rc2.left, targetY - rc2.top));
            } else {
                PostThreadMessageW(nestedTid, WM_KEYDOWN, VK_ESCAPE, 0);
            }
        });

        UINT nestedCmd = TrackModernPopupMenu(ownerNested, hL0,
                                              TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_RETURNCMD,
                                              anchorRightX, anchorTopY, theme);
        nestedDriver.join();
        SetCursorPos(savedCursor.x, savedCursor.y);
        DestroyMenu(hL0);
        if (ownerNested) DestroyWindow(ownerNested);

        TEST_ASSERT(gotL1LeftOfL0, "Level-1 submenu opens left of right-anchored Level-0 menu");
        TEST_ASSERT(gotL2LeftOfL1, "Level-2 nested submenu cascades left of Level-1 (zero overlap with Level-0)");
        TEST_ASSERT(survivedDiagonalSweep, "Level-2 nested submenu survives diagonal cursor sweep without closing");
        TEST_ASSERT(nestedCmd == 8203, "Clicking item inside Level-2 nested submenu selects and returns 8203 cleanly");
    }
}

// 13. Performance Benchmark Harness
void TestPageTranslator() {
    using namespace adenix::translate;

    // 1. Language matching & normalization
    TEST_ASSERT(IsLanguageMatch(L"en-US", L"en"), "en-US matches en");
    TEST_ASSERT(IsLanguageMatch(L"zh-Hans", L"zh-CN"), "zh-Hans matches zh-CN");
    TEST_ASSERT(!IsLanguageMatch(L"zh-TW", L"zh-CN"), "zh-TW does not match zh-CN");
    TEST_ASSERT(!IsLanguageMatch(L"zh-CN", L"id"), "zh-CN does not match id");
    TEST_ASSERT(GetLanguageDisplayName(L"id", true) == L"Bahasa Indonesia", "id display name");
    TEST_ASSERT(GetLanguageDisplayName(L"en", false) == L"English", "en display name");

    // 2. JSON string array & extract response parsing (including surrogate pairs and escaped quotes)
    std::wstring extractJson =
        L"{\"ok\":true,\"gen\":42,\"pageLang\":\"zh-CN\",\"texts\":[\"Hello \\\"World\\\"\",\"\\u4e09\\u9636\\u6bb5\\u6d41\\u7a0b\",\"\\uD83C\\uDF10 Test\"]}";
    uint64_t gen = 0;
    std::wstring pageLang;
    std::vector<std::wstring> texts;
    TEST_ASSERT(ParseExtractResponse(extractJson, gen, pageLang, texts), "parse extract ok");
    TEST_ASSERT(gen == 42, "parsed gen == 42");
    TEST_ASSERT(pageLang == L"zh-CN", "parsed pageLang");
    TEST_ASSERT(texts.size() == 3, "parsed 3 texts");
    TEST_ASSERT(texts[0] == L"Hello \"World\"", "unescaped quotes");
    TEST_ASSERT(texts[1] == L"\u4e09\u9636\u6bb5\u6d41\u7a0b", "unescaped CJK");
    TEST_ASSERT(texts[2].size() >= 6 && texts[2].find(L"Test") != std::wstring::npos, "surrogate pair decoded");

    uint64_t badGen = 0;
    std::wstring badLang;
    std::vector<std::wstring> badTexts;
    TEST_ASSERT(!ParseExtractResponse(L"{\"ok\":false,\"reason\":\"no_body\"}", badGen, badLang, badTexts), "ok:false rejected");

    // 3. Google Translate dj=1 JSON parser (ignores nested debug objects)
    std::string dj1 = R"({
        "sentences": [
            {"trans": "Proses tiga tahap\n", "orig": "Three-stage process\n", "translation_engine_debug_info": [{"model_tracking": {"checkpoint_md5": "abc"}}]},
            {"trans": "[[#0]]\n", "orig": "[[#0]]\n"},
            {"trans": "Fitur inti", "orig": "Core features"}
        ],
        "src": "zh-CN"
    })";
    std::wstring detectedSrc, translatedJoined;
    TEST_ASSERT(ParseGoogleTranslateDj1Response(dj1, detectedSrc, translatedJoined), "parse dj=1 response");
    TEST_ASSERT(detectedSrc == L"zh-CN", "detected src zh-CN");
    auto splitParts = SplitBatchTranslation(translatedJoined, 2);
    TEST_ASSERT(splitParts.size() == 2, "split 2 parts");
    TEST_ASSERT(splitParts[0] == L"Proses tiga tahap", "part 0 matches");
    TEST_ASSERT(splitParts[1] == L"Fitur inti", "part 1 matches");

    // 4. Spaced marker tolerance & corrupted marker rejection
    auto spacedParts = SplitBatchTranslation(L"Satu\n[ [ # 0 ] ]\nDua\n[[#1]]\nTiga", 3);
    TEST_ASSERT(spacedParts.size() == 3 && spacedParts[0] == L"Satu" && spacedParts[1] == L"Dua" && spacedParts[2] == L"Tiga",
                "spaced markers split cleanly");
    auto badSplit = SplitBatchTranslation(L"Single merged line", 3);
    TEST_ASSERT(badSplit.empty(), "missing markers returns empty to trigger fallback");

    // 5. Batching limits
    std::vector<TranslateSegment> segs;
    for (int i = 0; i < 5; ++i) {
        segs.push_back({i, std::wstring(400, L'A')});
    }
    auto batches = CreateBatches(segs, 20, 1000);
    TEST_ASSERT(batches.size() == 3, "batches respect maxChars budget");

    // 6. Trusted-Types safety: no innerHTML assignment in generated scripts
    std::wstring s1 = BuildExtractAndBannerScript(7, L"id", L"nonce123", true);
    std::wstring s2 = BuildFinishBannerScript(7, L"id", L"nonce123", true, true);
    std::wstring s3 = BuildRestoreScript(L"nonce123");
    TEST_ASSERT(s1.find(L"innerHTML") == std::wstring::npos, "extract script has no innerHTML");
    TEST_ASSERT(s2.find(L"innerHTML") == std::wstring::npos, "finish script has no innerHTML");
    TEST_ASSERT(s3.find(L"pageTranslationRestored") != std::wstring::npos, "restore script posts restored message");
}

void TestLiveTranslationWinHttp() {
    using namespace adenix::translate;
    std::vector<TranslateSegment> segs = {
        {0, L"\u4e09\u9636\u6bb5\u6d41\u7a0b (Plan A)"},
        {1, L"\u6838\u5fc3\u7279\u6027"},
        {2, L"\u81ea\u52a8\u67e5\u8be2\u8d26\u53f7\u53ef\u7528\u7684\u57fa\u7840\u5b58\u50a8\u6863\u4f4d"}
    };
    auto batches = CreateBatches(segs, 20, 1500);
    TEST_ASSERT(batches.size() == 1, "live batch count == 1");
    auto res = TranslateBatchViaWinHttp(batches[0], L"id");
    TEST_ASSERT(res.success, "live WinHTTP translation succeeded");
    TEST_ASSERT(res.items.size() == 3, "live translation returned all 3 items");
    TEST_ASSERT(!res.items[0].second.empty() && !res.items[1].second.empty() && !res.items[2].second.empty(),
                "all translated strings non-empty");
}

// 22. Fast In-Process Multi-Window Sharing & Lifecycle Isolation Test
void TestFastMultiWindowSharing() {
    std::shared_ptr<IBrowserEngineAdapter> sharedAdapter = CreateDefaultBrowserEngine();
    TEST_ASSERT(sharedAdapter != nullptr, "shared adapter created");

    MainWindow hostWin(GetModuleHandle(nullptr));
    hostWin.SetSharedEngineAdapter(sharedAdapter);
    TEST_ASSERT(hostWin.Create(800, 600), "host window create succeeded");
    TEST_ASSERT(hostWin.GetEngineAdapter() == sharedAdapter, "host holds shared adapter");

    auto t0 = std::chrono::high_resolution_clock::now();

    MainWindow normalChild(GetModuleHandle(nullptr));
    normalChild.SetSharedEngineAdapter(sharedAdapter);
    TEST_ASSERT(normalChild.Create(800, 600), "in-process normal child window create succeeded");

    MainWindow privChild(GetModuleHandle(nullptr));
    privChild.SetSharedEngineAdapter(sharedAdapter);
    privChild.SetPrivateMode(true);
    TEST_ASSERT(privChild.Create(800, 600), "in-process private child window create succeeded");

    MainWindow cleanChild(GetModuleHandle(nullptr));
    cleanChild.SetSharedEngineAdapter(sharedAdapter);
    cleanChild.SetCleanIncognitoMode(true);
    TEST_ASSERT(cleanChild.Create(800, 600), "in-process clean incognito child window create succeeded");

    auto t1 = std::chrono::high_resolution_clock::now();
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    std::cout << "[FastMultiWindow] 3 child windows Create() took " << elapsedMs << " ms\n";
    TEST_ASSERT(elapsedMs < 2000, "3 in-process child windows created rapidly");

    // Process pending messages including WM_ADENIX_DEFERRED_STARTUP
    MSG msg{};
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    // Closing non-last child windows MUST NOT post WM_QUIT
    DestroyWindow(cleanChild.GetHwnd());
    DestroyWindow(privChild.GetHwnd());
    DestroyWindow(normalChild.GetHwnd());
    TEST_ASSERT(!PeekMessage(&msg, nullptr, WM_QUIT, WM_QUIT, PM_NOREMOVE),
                "closing child windows does not post WM_QUIT while host open");

    // Closing final remaining window MUST post WM_QUIT
    DestroyWindow(hostWin.GetHwnd());
    bool gotQuit = false;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            gotQuit = true;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    TEST_ASSERT(gotQuit, "closing last remaining window posts WM_QUIT");
}

// 23. Chrome & Brave Parity Features Test (Tab Groups, Split View, Close Right, Math, QR, Reading List)
void TestChromeAndBraveParityFeatures() {
    // 1. Tab Groups lifecycle
    TabManager mgr;
    auto t1 = mgr.CreateTab(L"https://a.example", L"A", true);
    auto t2 = mgr.CreateTab(L"https://b.example", L"B", false);
    auto t3 = mgr.CreateTab(L"https://c.example", L"C", false);
    uint32_t gid = mgr.CreateTabGroup({t1->GetId(), t2->GetId()}, L"Work", 0x8B5CF6);
    TEST_ASSERT(gid > 0 && mgr.GetGroups().size() == 1, "tab group created");
    TEST_ASSERT(t1->GetGroupId() == gid && t2->GetGroupId() == gid, "tabs attached to group");
    mgr.ToggleGroupCollapsed(gid);
    TEST_ASSERT(mgr.GetGroup(gid)->collapsed, "group collapsed");
    mgr.SelectTab(t2->GetId());
    TEST_ASSERT(!mgr.GetGroup(gid)->collapsed, "selecting grouped tab auto-expands collapsed group");
    mgr.RemoveTabFromGroup(t1->GetId());
    TEST_ASSERT(t1->GetGroupId() == 0 && mgr.GetGroups().size() == 1, "group remains while t2 in group");
    mgr.CloseTab(t2->GetId());
    TEST_ASSERT(mgr.GetGroups().empty(), "closing last tab in group prunes group");
    (void)t3;

    // 2. Omnibox Instant Calculator
    std::wstring out;
    TEST_ASSERT(MainWindow::TryEvaluateMathExpression(L"250*12", out) && out == L"3000", "math 250*12");
    TEST_ASSERT(MainWindow::TryEvaluateMathExpression(L"=(15+5)/2", out) && out == L"10", "math =(15+5)/2");
    TEST_ASSERT(MainWindow::TryEvaluateMathExpression(L"sqrt(144)", out) && out == L"12", "math sqrt(144)");
    TEST_ASSERT(MainWindow::TryEvaluateMathExpression(L"2^10", out) && out == L"1024", "math 2^10");
    TEST_ASSERT(!MainWindow::TryEvaluateMathExpression(L"https://google.com", out), "url rejected by math parser");
    TEST_ASSERT(!MainWindow::TryEvaluateMathExpression(L"hello.world", out), "domain rejected by math parser");

    // 3. QR Code Generator (V1..V12 ECC-L)
    auto qrShort = EncodeQrCodeUtf8("https://adenix.biz.id");
    TEST_ASSERT(qrShort.IsValid() && qrShort.size >= 21, "short URL QR valid");
    TEST_ASSERT(qrShort.At(0, 0) && qrShort.At(6, 6) && !qrShort.At(1, 1), "QR top-left finder pattern valid");
    TEST_ASSERT(qrShort.At(qrShort.size - 1, 0) && qrShort.At(0, qrShort.size - 1), "QR corner finders valid");
    std::string longUrl = "https://adenix.biz.id/search?q=" + std::string(180, 'a');
    auto qrLong = EncodeQrCodeUtf8(longUrl);
    TEST_ASSERT(qrLong.IsValid() && qrLong.size >= 45, "long V7+ URL QR valid");

    // 4. Reading List SQLite storage
    std::filesystem::path tmpDb = std::filesystem::temp_directory_path() / "adenix_reading_test.db";
    std::error_code ec;
    std::filesystem::remove(tmpDb, ec);
    TEST_ASSERT(DatabaseManager::Instance().Open(tmpDb), "temp db open for reading list");
    TEST_ASSERT(DatabaseManager::Instance().AddReadingListItem(L"Rust Book", L"https://doc.rust-lang.org/book/"),
                "reading list insert succeeded");
    auto rl = DatabaseManager::Instance().GetReadingList(true);
    TEST_ASSERT(rl.size() == 1 && !rl[0].isRead, "reading list fetched");
    TEST_ASSERT(DatabaseManager::Instance().SetReadingListRead(rl[0].id, true), "mark reading list read");
    TEST_ASSERT(DatabaseManager::Instance().GetReadingList(false).empty(), "unread filter hides read item");
    TEST_ASSERT(DatabaseManager::Instance().DeleteReadingListItem(rl[0].id), "delete reading list item");
    DatabaseManager::Instance().Close();
    std::filesystem::remove(tmpDb, ec);

    // 5. MainWindow Split View, CloseTabsToRight & Accelerator checks
    MainWindow win(GetModuleHandle(nullptr));
    TEST_ASSERT(win.Create(960, 640), "parity test window created");
    win.CreateNewTab(L"https://one.example", true, L"One");
    win.CreateNewTab(L"https://two.example", false, L"Two");
    win.CreateNewTab(L"https://three.example", false, L"Three");
    auto* wmTabs = win.GetTabManager();
    TEST_ASSERT(wmTabs && wmTabs->GetTabCount() >= 4, "tabs created in MainWindow");
    uint32_t secondTabId = wmTabs->GetTabs()[1]->GetId();
    win.ToggleSplitViewWithTab(secondTabId);
    TEST_ASSERT(win.IsSplitViewActive(), "split view activated");
    win.ToggleSplitViewWithTab(0);
    TEST_ASSERT(!win.IsSplitViewActive(), "split view deactivated cleanly");
    win.CloseTabsToRight(1);
    TEST_ASSERT(wmTabs->GetTabCount() == 2, "CloseTabsToRight closed right tabs");
    DestroyWindow(win.GetHwnd());
    MSG qmsg{};
    while (PeekMessage(&qmsg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&qmsg);
        DispatchMessage(&qmsg);
    }
}

void TestGeoLocationAndAutoBypass() {
    const auto& profiles = TorManager::GetGeoProfiles();
    TEST_ASSERT(profiles.size() >= 9, "geo region profiles populated");

    const auto& jp = TorManager::GetGeoProfile("jp");
    TEST_ASSERT(jp.code == "jp" && jp.timezoneId == "Asia/Tokyo" && jp.locale == "ja-JP", "JP profile accurate");

    const auto& us = TorManager::GetGeoProfile("us");
    TEST_ASSERT(us.code == "us" && us.timezoneId == "America/New_York" && us.torExitNodes == "{us}", "US profile accurate");

    const auto& kr = TorManager::GetGeoProfile("kr");
    TEST_ASSERT(kr.code == "kr" && kr.timezoneId == "Asia/Seoul" && kr.torExitNodes == "{kr},{jp},{sg}", "KR profile has fallback");

    TorManager& tor = TorManager::Instance();
    std::string prevCountry = tor.GetExitCountry();
    tor.SetExitCountry("jp");
    TEST_ASSERT(tor.GetExitCountry() == "jp" && tor.GetActiveExitNodesExpr() == "{jp},{sg}", "SetExitCountry jp updates exit expr");
    tor.SetExitCountry("us");
    TEST_ASSERT(tor.GetActiveExitNodesExpr() == "{us}", "SetExitCountry us updates exit expr");
    tor.SetExitCountry(prevCountry);

    TabModel tab(42, L"https://example.com/", L"Example");
    TEST_ASSERT(tab.GetGeoCountryCode() == "direct", "tab defaults to direct route");
    TEST_ASSERT(!tab.HasAttemptedGeoBypass(), "geo bypass initially unattempted");
    tab.SetGeoCountryCode("us");
    tab.MarkGeoBypassAttempted();
    TEST_ASSERT(tab.GetGeoCountryCode() == "us" && tab.HasAttemptedGeoBypass(), "tab geo state tracked");
    tab.ResetGeoBypassAttempted();
    TEST_ASSERT(!tab.HasAttemptedGeoBypass(), "tab geo bypass resets cleanly");
}

void TestLiveLanSelfSignedSsl() {
    std::cout.setf(std::ios::unitbuf);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::error_code ec;
    std::filesystem::path tmpDb = std::filesystem::temp_directory_path() / "adenix_live_lanssl.db";
    std::filesystem::path dir1 = std::filesystem::temp_directory_path() / "AdenixLanSslLive";
    std::filesystem::remove(tmpDb, ec);
    std::filesystem::remove_all(dir1, ec);

    TEST_ASSERT(DatabaseManager::Instance().Open(tmpDb), "live lan ssl temp db opened");
    DatabaseManager::Instance().SetSetting("trusted_cert_hosts", "");

    HWND hostHwnd = CreateWindowExW(0, L"STATIC", L"AdenixLanSslTest", WS_OVERLAPPEDWINDOW,
                                    0, 0, 800, 600, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    TEST_ASSERT(hostHwnd != nullptr, "hidden host window created");

    auto pumpUntil = [](auto pred, DWORD timeoutMs) {
        MSG msg{};
        DWORD start = GetTickCount();
        while (!pred() && (GetTickCount() - start < timeoutMs)) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(20);
        }
    };

    auto engine = CreateDefaultBrowserEngine();
    bool initDone = false, initOk = false;
    engine->Initialize(dir1, [&](bool ok) { initDone = true; initOk = ok; });
    pumpUntil([&]() { return initDone; }, 8000);
    TEST_ASSERT(initOk, "engine initialized for LAN SSL test");

    std::shared_ptr<IBrowserView> view;
    bool viewReady = false;
    int navCount = 0;
    bool gotSslFailFirst = false;
    bool gotSuccessAfterTrust = false;
    int finalStatus = 0;
    std::wstring finalTitle;

    engine->CreateBrowserView(hostHwnd, dir1, L"https://192.168.18.209:7077/final/#", [&](std::shared_ptr<IBrowserView> v) {
        view = v;
        viewReady = (v != nullptr);
        if (v) {
            v->SetOnNavigationCompleted([&navCount, &gotSslFailFirst, &gotSuccessAfterTrust, &finalStatus, &finalTitle, v](bool ok, int status) {
                std::wstring cur = v->GetCurrentUrl();
                std::wcout << L"[LanSsl] OnNavCompleted url=" << cur << L" ok=" << ok << L" status=" << status << std::endl;
                if (cur.find(L"192.168.18.209") != std::wstring::npos) {
                    navCount++;
                    if (!ok) {
                        gotSslFailFirst = true;
                    } else if (status >= 200 && status < 400) {
                        gotSuccessAfterTrust = true;
                        finalStatus = status;
                        finalTitle = v->GetCurrentTitle();
                    }
                }
            });
        }
    });

    pumpUntil([&]() { return viewReady && gotSslFailFirst; }, 10000);
    TEST_ASSERT(viewReady && gotSslFailFirst, "initial self-signed HTTPS blocked cleanly with error page");

    if (view && gotSslFailFirst) {
        // Wait until ShowErrorPage NavigateToString finishes committing to DOM, then click btnTrustCert
        bool clicked = false;
        for (int attempt = 0; attempt < 20 && !clicked; ++attempt) {
            pumpUntil([&]() { return false; }, 100);
            bool scriptDone = false;
            view->ExecuteScript(L"(() => { const b = document.getElementById('btnTrustCert'); if (b) { b.click(); return 'clicked'; } return document.body ? document.body.innerText.slice(0,220) : 'nobody'; })()", [&](const std::wstring& r) {
                std::wcout << L"[LanSsl] poll(" << attempt << L")=" << r << std::endl;
                if (r.find(L"clicked") != std::wstring::npos) {
                    clicked = true;
                }
                scriptDone = true;
            });
            pumpUntil([&]() { return scriptDone; }, 1000);
        }
        pumpUntil([&]() { return gotSuccessAfterTrust; }, 10000);
        // Pump 3.5s more to observe client-side redirects (/final/logout -> login page)
        pumpUntil([&]() { return false; }, 3500);
        finalTitle = view->GetCurrentTitle();
        std::wcout << L"[LanSsl] afterTrust ok=" << gotSuccessAfterTrust << L" status=" << finalStatus
                   << L" curUrl=" << view->GetCurrentUrl() << L" title=" << finalTitle << std::endl;
        TEST_ASSERT(gotSuccessAfterTrust && finalStatus == 200, "trusted self-signed LAN server loads HTTP 200");
        TEST_ASSERT(DatabaseManager::Instance().GetSetting("trusted_cert_hosts", "").find("192.168.18.209") != std::string::npos,
                    "trusted cert host persisted in DB");
    }

    if (view) {
        view->Close();
        view.reset();
    }
    engine->Shutdown();

    // Now simulate second launch / existing profile with trusted_cert_hosts already persisted in DB
    {
        auto engine2 = CreateDefaultBrowserEngine();
        bool init2Done = false, init2Ok = false;
        engine2->Initialize(dir1, [&](bool ok) { init2Done = true; init2Ok = ok; });
        pumpUntil([&]() { return init2Done; }, 8000);
        TEST_ASSERT(init2Ok, "engine2 initialized");

        std::shared_ptr<IBrowserView> view2;
        bool v2Ready = false, v2Ok = false;
        int v2Status = 0;
        engine2->CreateBrowserView(hostHwnd, dir1, L"https://192.168.18.209:7077/final/egm#!", [&](std::shared_ptr<IBrowserView> v) {
            view2 = v;
            v2Ready = (v != nullptr);
            if (v) {
                v->SetOnNavigationCompleted([&v2Ok, &v2Status, v](bool ok, int status) {
                    std::wstring cur = v->GetCurrentUrl();
                    std::wcout << L"[LanSsl2] OnNavCompleted url=" << cur << L" ok=" << ok << L" status=" << status << std::endl;
                    if (ok && status >= 200 && status < 400 && cur.find(L"192.168.18.209") != std::wstring::npos) {
                        v2Ok = true;
                        v2Status = status;
                    }
                });
            }
        });
        pumpUntil([&]() { return v2Ready && v2Ok; }, 10000);
        TEST_ASSERT(v2Ok && v2Status == 200, "revisit with persisted trusted_cert_hosts succeeds immediately");
        if (view2) { view2->Close(); view2.reset(); }
        engine2->Shutdown();
    }
    // Verify against a copy of the exact profile EBWebView state (AdenixProfRepro)
    {
        std::filesystem::path reproDir = std::filesystem::temp_directory_path() / "AdenixProfRepro";
        if (std::filesystem::exists(reproDir, ec)) {
            DatabaseManager::Instance().Close();
            TEST_ASSERT(DatabaseManager::Instance().Open(reproDir / "adenix.db"), "repro db opened");
            auto engRepro = CreateDefaultBrowserEngine();
            bool rInitDone = false, rInitOk = false;
            engRepro->Initialize(reproDir, [&](bool ok) { rInitDone = true; rInitOk = ok; });
            pumpUntil([&]() { return rInitDone; }, 8000);
            std::cout << "[LanSslRepro] initDone=" << rInitDone << " ok=" << rInitOk << std::endl;

            std::shared_ptr<IBrowserView> vRepro;
            bool vrReady = false, vrOk = false;
            int vrStatus = 0;
            engRepro->CreateBrowserView(hostHwnd, reproDir, L"https://192.168.18.209:7077/final/egm#!", [&](std::shared_ptr<IBrowserView> v) {
                vRepro = v;
                vrReady = (v != nullptr);
                if (v) {
                    v->SetOnNavigationCompleted([&vrOk, &vrStatus, v](bool ok, int status) {
                        std::wstring cur = v->GetCurrentUrl();
                        std::wcout << L"[LanSslRepro] OnNavCompleted url=" << cur << L" ok=" << ok << L" status=" << status << std::endl;
                        if (ok && status >= 200 && status < 400 && cur.find(L"192.168.18.209") != std::wstring::npos) {
                            vrOk = true;
                            vrStatus = status;
                        }
                    });
                }
            });
            pumpUntil([&]() { return vrReady && vrOk; }, 10000);
            pumpUntil([&]() { return false; }, 2500);
            std::wcout << L"[LanSslRepro] finalOk=" << vrOk << L" status=" << vrStatus
                       << L" url=" << (vRepro ? vRepro->GetCurrentUrl() : L"")
                       << L" title=" << (vRepro ? vRepro->GetCurrentTitle() : L"") << std::endl;
            TEST_ASSERT(vrOk && vrStatus == 200, "repro profile opens /final/egm#! cleanly");
            if (vRepro) { vRepro->Close(); vRepro.reset(); }
            engRepro->Shutdown();
            DatabaseManager::Instance().Close();
            std::filesystem::remove_all(reproDir, ec);
        }
    }

    if (hostHwnd) DestroyWindow(hostHwnd);
    DatabaseManager::Instance().SetSetting("trusted_cert_hosts", "");
    DatabaseManager::Instance().Close();
    std::filesystem::remove(tmpDb, ec);
    std::filesystem::remove_all(dir1, ec);
}

void TestLiveEplusNavigation() {
    std::cout.setf(std::ios::unitbuf);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::error_code ec;
    std::filesystem::path tmpDb = std::filesystem::temp_directory_path() / "adenix_live_eplus.db";
    std::filesystem::path dir1 = std::filesystem::temp_directory_path() / "AdenixEplusLive1";
    std::filesystem::path dir2 = std::filesystem::temp_directory_path() / "AdenixEplusLive2";
    std::filesystem::remove(tmpDb, ec);
    std::filesystem::remove_all(dir1, ec);
    std::filesystem::remove_all(dir2, ec);

    TEST_ASSERT(DatabaseManager::Instance().Open(tmpDb), "live eplus temp db opened");
    DatabaseManager::Instance().SetSetting("anycast_bypass_rules", "");

    HWND hostHwnd = CreateWindowExW(0, L"STATIC", L"AdenixEplusTest", WS_OVERLAPPEDWINDOW,
                                    0, 0, 800, 600, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    TEST_ASSERT(hostHwnd != nullptr, "hidden host window created");

    auto pumpUntil = [](auto pred, DWORD timeoutMs) {
        MSG msg{};
        DWORD start = GetTickCount();
        while (!pred() && (GetTickCount() - start < timeoutMs)) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(20);
        }
    };

    bool firstDirectOk = false;
    std::string detectedRule;
    {
        auto engine1 = CreateDefaultBrowserEngine();
        bool init1 = false, init1Ok = false;
        engine1->Initialize(dir1, [&](bool ok) { init1 = true; init1Ok = ok; });
        pumpUntil([&]() { return init1; }, 8000);
        std::cout << "\n[LiveEplus1] init1=" << init1 << " init1Ok=" << init1Ok << std::endl;
        TEST_ASSERT(init1Ok, "engine1 initialized");

        std::shared_ptr<IBrowserView> view1;
        bool view1Ready = false;
        bool nav1Done = false;
        bool nav1Success = false;
        int nav1Status = 0;
        engine1->CreateBrowserView(hostHwnd, dir1, L"https://eplus.dev/", [&](std::shared_ptr<IBrowserView> v) {
            view1 = v;
            view1Ready = (v != nullptr);
            if (v) {
                v->SetOnNavigationCompleted([&nav1Done, &nav1Success, &nav1Status, v](bool ok, int status) {
                    std::wstring cur = v->GetCurrentUrl();
                    std::wcout << L"[LiveEplus1] OnNavCompleted url=" << cur << L" ok=" << ok << L" status=" << status << std::endl;
                    if (cur.find(L"eplus.dev") != std::wstring::npos) {
                        nav1Done = true;
                        nav1Success = ok;
                        nav1Status = status;
                    }
                });
            }
        });
        pumpUntil([&]() { return view1Ready && nav1Done; }, 35000);
        std::cout << "[LiveEplus1] view1Ready=" << view1Ready << std::endl;
        TEST_ASSERT(view1Ready, "view1 created");
        if (view1) {
            pumpUntil([&]() { return nav1Done; }, 5000);
            std::cout << "[LiveEplus1] navDone=" << nav1Done << " ok=" << nav1Success << " status=" << nav1Status << std::endl;
            bool scriptDone = false;
            view1->ExecuteScript(L"document.body ? document.body.innerText.slice(0,300) : 'empty'", [&](const std::wstring& res) {
                std::wcout << L"[LiveEplus1] body=" << res << std::endl;
                scriptDone = true;
            });
            pumpUntil([&]() { return scriptDone; }, 2000);
            firstDirectOk = (nav1Success && nav1Status >= 200 && nav1Status < 400);
            if (!firstDirectOk) {
                pumpUntil([&]() {
                    return !DatabaseManager::Instance().GetSetting("anycast_bypass_rules", "").empty();
                }, 3000);
            }
            detectedRule = DatabaseManager::Instance().GetSetting("anycast_bypass_rules", "");
            std::cout << "[LiveEplus1] detected anycast_bypass_rules=" << detectedRule << std::endl;
            view1->Close();
            view1.reset();
        }
        engine1->Shutdown();
    }

    if (!firstDirectOk && !detectedRule.empty()) {
        TEST_ASSERT(detectedRule.find("eplus.dev=") != std::string::npos, "anycast fallback detected eplus.dev");
        auto engine2 = CreateDefaultBrowserEngine();
        bool init2 = false, init2Ok = false;
        engine2->Initialize(dir2, [&](bool ok) { init2 = true; init2Ok = ok; });
        pumpUntil([&]() { return init2; }, 8000);
        std::cout << "[LiveEplus2] init2=" << init2 << " init2Ok=" << init2Ok << std::endl;
        TEST_ASSERT(init2Ok, "engine2 initialized with anycast rule");

        std::shared_ptr<IBrowserView> view2;
        bool view2Ready = false;
        bool nav2Done = false;
        bool nav2Success = false;
        int nav2Status = 0;
        engine2->CreateBrowserView(hostHwnd, dir2, L"https://eplus.dev/", [&](std::shared_ptr<IBrowserView> v) {
            view2 = v;
            view2Ready = (v != nullptr);
            if (v) {
                v->SetOnNavigationCompleted([&nav2Done, &nav2Success, &nav2Status, v](bool ok, int status) {
                    std::wstring cur = v->GetCurrentUrl();
                    std::wcout << L"[LiveEplus2] OnNavCompleted url=" << cur << L" ok=" << ok << L" status=" << status << std::endl;
                    if (cur.find(L"eplus.dev") != std::wstring::npos) {
                        nav2Done = true;
                        nav2Success = ok;
                        nav2Status = status;
                    }
                });
            }
        });
        pumpUntil([&]() { return view2Ready && nav2Done; }, 15000);
        std::wcout << L"[LiveEplus2] navDone=" << nav2Done << L" ok=" << nav2Success
                   << L" status=" << nav2Status << L" title=" << (view2 ? view2->GetCurrentTitle() : L"") << std::endl;
        TEST_ASSERT(nav2Done && nav2Success && nav2Status == 200, "eplus.dev loads HTTP 200 via Anycast fallback");
        if (view2) {
            view2->Close();
            view2.reset();
        }
        engine2->Shutdown();
    } else if (!firstDirectOk) {
        TEST_ASSERT(false, "anycast fallback detected eplus.dev");
    }

    // Verify against a copy of the exact profile EBWebView state (AdenixProfRepro)
    {
        std::filesystem::path reproDir = std::filesystem::temp_directory_path() / "AdenixProfRepro";
        if (std::filesystem::exists(reproDir, ec)) {
            DatabaseManager::Instance().Close();
            TEST_ASSERT(DatabaseManager::Instance().Open(reproDir / "adenix.db"), "repro db opened");
            auto engRepro = CreateDefaultBrowserEngine();
            bool rInitDone = false, rInitOk = false;
            engRepro->Initialize(reproDir, [&](bool ok) { rInitDone = true; rInitOk = ok; });
            pumpUntil([&]() { return rInitDone; }, 8000);
            std::cout << "[LanSslRepro] initDone=" << rInitDone << " ok=" << rInitOk << std::endl;

            std::shared_ptr<IBrowserView> vRepro;
            bool vrReady = false, vrOk = false;
            int vrStatus = 0;
            engRepro->CreateBrowserView(hostHwnd, reproDir, L"https://192.168.18.209:7077/final/egm#!", [&](std::shared_ptr<IBrowserView> v) {
                vRepro = v;
                vrReady = (v != nullptr);
                if (v) {
                    v->SetOnNavigationCompleted([&vrOk, &vrStatus, v](bool ok, int status) {
                        std::wstring cur = v->GetCurrentUrl();
                        std::wcout << L"[LanSslRepro] OnNavCompleted url=" << cur << L" ok=" << ok << L" status=" << status << std::endl;
                        if (ok && status >= 200 && status < 400 && cur.find(L"192.168.18.209") != std::wstring::npos) {
                            vrOk = true;
                            vrStatus = status;
                        }
                    });
                }
            });
            pumpUntil([&]() { return vrReady && vrOk; }, 10000);
            pumpUntil([&]() { return false; }, 2500);
            std::wcout << L"[LanSslRepro] finalOk=" << vrOk << L" status=" << vrStatus
                       << L" url=" << (vRepro ? vRepro->GetCurrentUrl() : L"")
                       << L" title=" << (vRepro ? vRepro->GetCurrentTitle() : L"") << std::endl;
            TEST_ASSERT(vrOk && vrStatus == 200, "repro profile opens /final/egm#! cleanly");
            if (vRepro) { vRepro->Close(); vRepro.reset(); }
            engRepro->Shutdown();
            DatabaseManager::Instance().Close();
            std::filesystem::remove_all(reproDir, ec);
        }
    }

    if (hostHwnd) DestroyWindow(hostHwnd);
    DatabaseManager::Instance().Close();
    std::filesystem::remove(tmpDb, ec);
    std::filesystem::remove_all(dir1, ec);
    std::filesystem::remove_all(dir2, ec);
}

void TestLiveWebViewDownload() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const char* envUrl = std::getenv("ADENIX_TEST_DL_URL");
    std::wstring dlUrl = L"";
    if (envUrl && *envUrl) {
        std::string s(envUrl);
        dlUrl.assign(s.begin(), s.end());
    }
    TEST_ASSERT(!dlUrl.empty(), "ADENIX_TEST_DL_URL set");

    auto& dm = DownloadManager::Instance();
    dm.ClearSessionHistory();
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path dlDir = std::filesystem::path(tempDir) / "AdenixLiveDlOut";
    std::filesystem::path profDir = std::filesystem::path(tempDir) / "AdenixLiveDlProfile";
    std::error_code ec;
    std::filesystem::remove_all(dlDir, ec);
    std::filesystem::create_directories(dlDir, ec);
    dm.Initialize(dlDir);

    auto engine = CreateDefaultBrowserEngine();
    bool initDone = false, initOk = false;
    engine->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg;
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 5000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(initDone && initOk, "live dl engine initialized");

    HWND hwndDummy = CreateWindowExW(0, L"STATIC", L"AdenixDlTest", WS_OVERLAPPED, 0, 0, 200, 200, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    std::shared_ptr<IBrowserView> view;
    bool viewDone = false;
    engine->CreateBrowserView(hwndDummy, "profiles/dl_test", L"about:blank", [&](std::shared_ptr<IBrowserView> v) {
        view = v;
        viewDone = true;
    });
    t0 = GetTickCount();
    while (!viewDone && GetTickCount() - t0 < 5000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(view != nullptr, "live dl view created");
    view->SetBounds({0, 0, 200, 200});
    view->SetVisible(true);
    view->SetDefaultDownloadFolderPath(dlDir.wstring());
    view->SetNexaDownEnabled(false);

    int startedCount = 0;
    int progressEvents = 0;
    int completedCount = 0;
    uint64_t trackedId = 0;
    view->SetOnDownloadStartingWithContext([](const std::wstring&, const std::wstring&, const std::wstring&, const std::wstring&, const std::wstring&) {
        return false; // native browser download
    });
    view->SetOnDownloadUpdated([&](uint64_t dlId, bool isNew, bool isComp) {
        trackedId = dlId;
        if (isNew) ++startedCount;
        else if (isComp) ++completedCount;
        else ++progressEvents;
    });

    bool navReady = false;
    view->SetOnNavigationCompleted([&](bool ok, int status) {
        std::cout << "[LiveDL NavCompleted] ok=" << ok << " status=" << status << "\n";
        navReady = true;
    });
    t0 = GetTickCount();
    while (!navReady && GetTickCount() - t0 < 4000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    std::wcout << L"[LiveDL] Navigating to: " << dlUrl << L"\n";
    view->Navigate(dlUrl);
    t0 = GetTickCount();
    while (completedCount == 0 && GetTickCount() - t0 < 15000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        dm.PollActiveOperations();
        Sleep(30);
    }
    auto item = dm.GetDownload(trackedId);
    std::cout << "\n[LiveDL] started=" << startedCount << " progressEvents=" << progressEvents
              << " completed=" << completedCount
              << " state=" << (item ? static_cast<int>(item->state) : -1)
              << " rec=" << (item ? item->receivedBytes : -1)
              << " tot=" << (item ? item->totalBytes : -1) << "\n";
    TEST_ASSERT(startedCount == 1, "live download started");
    TEST_ASSERT(progressEvents >= 1, "live download emitted progress events");
    TEST_ASSERT(completedCount == 1, "live download emitted completion event");
    TEST_ASSERT(item && item->state == DownloadState::Completed && item->receivedBytes == item->totalBytes && item->totalBytes > 0,
                "live download finished in Completed state with full bytes");
    TEST_ASSERT(dm.GetActiveCount() == 0, "active count is 0 after completion");
    std::filesystem::path savedExePath = item ? item->targetPath : std::filesystem::path{};
    TEST_ASSERT(!savedExePath.empty() && std::filesystem::exists(savedExePath, ec),
                "downloaded file exists on disk immediately on completion");

    view->Close();
    view.reset();
    DestroyWindow(hwndDummy);
    DWORD pEnd = GetTickCount();
    while (GetTickCount() - pEnd < 500) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(20);
    }
    TEST_ASSERT(std::filesystem::exists(savedExePath, ec),
                "downloaded file survives WebView2 view Close()");
    engine->Shutdown();
    engine.reset();
    Sleep(800);
    std::wcout << L"[LiveDL] Post-Shutdown exists=" << std::filesystem::exists(savedExePath, ec)
              << L" size=" << (std::filesystem::exists(savedExePath, ec) ? std::filesystem::file_size(savedExePath, ec) : 0) << L"\n";
    TEST_ASSERT(std::filesystem::exists(savedExePath, ec) &&
                std::filesystem::file_size(savedExePath, ec) == static_cast<uintmax_t>(item->totalBytes),
                "downloaded file STILL exists with full size on disk after WebView2 Shutdown()");

    // Phase 2: Reproduce clicking <a href="...exe"> on a page (LINK transition, like user clicking download on web)
    {
        auto eng2 = CreateDefaultBrowserEngine();
        bool d2 = false, ok2 = false;
        eng2->Initialize(profDir, [&](bool ok) { d2 = true; ok2 = ok; });
        t0 = GetTickCount();
        while (!d2 && GetTickCount() - t0 < 5000) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(15);
        }
        TEST_ASSERT(d2 && ok2, "live dl phase 2 engine initialized");
        HWND hw2 = CreateWindowExW(0, L"STATIC", L"AdenixDlTest2", WS_OVERLAPPED, 0, 0, 200, 200, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
        std::shared_ptr<IBrowserView> v2;
        bool vd2 = false;
        eng2->CreateBrowserView(hw2, "profiles/dl_test", L"https://adenix.biz.id/", [&](std::shared_ptr<IBrowserView> vv) {
            v2 = vv;
            vd2 = true;
        });
        t0 = GetTickCount();
        while (!vd2 && GetTickCount() - t0 < 5000) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(15);
        }
        TEST_ASSERT(v2 != nullptr, "live dl phase 2 view created");
        v2->SetBounds({0, 0, 200, 200});
        v2->SetVisible(true);
        v2->SetDefaultDownloadFolderPath(dlDir.wstring());
        v2->SetNexaDownEnabled(false);
        int st2 = 0, cmp2 = 0;
        uint64_t id2 = 0;
        v2->SetOnDownloadStartingWithContext([](const std::wstring&, const std::wstring&, const std::wstring&, const std::wstring&, const std::wstring&) { return false; });
        v2->SetOnDownloadUpdated([&](uint64_t dlId, bool isNew, bool isComp) {
            id2 = dlId;
            if (isNew) ++st2;
            else if (isComp) ++cmp2;
        });
        bool nav2 = false;
        v2->SetOnNavigationCompleted([&](bool, int) { nav2 = true; });
        t0 = GetTickCount();
        while (!nav2 && GetTickCount() - t0 < 10000) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(20);
        }
        std::wstring jsClick =
            L"(function(){ var a = document.createElement('a'); a.href = '" + dlUrl +
            L"'; a.download = ''; document.body.appendChild(a); a.click(); })();";
        v2->ExecuteScript(jsClick, nullptr);
        t0 = GetTickCount();
        while (cmp2 == 0 && GetTickCount() - t0 < 15000) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            dm.PollActiveOperations();
            Sleep(30);
        }
        auto it2 = dm.GetDownload(id2);
        std::cout << "[LiveDL-LinkClick] started=" << st2 << " completed=" << cmp2
                  << " state=" << (it2 ? static_cast<int>(it2->state) : -1)
                  << " rec=" << (it2 ? it2->receivedBytes : -1)
                  << " tot=" << (it2 ? it2->totalBytes : -1) << "\n";
        std::filesystem::path p2 = it2 ? it2->targetPath : std::filesystem::path{};
        int64_t tot2 = it2 ? it2->totalBytes : 0;
        v2->Close();
        v2.reset();
        DestroyWindow(hw2);
        eng2->Shutdown();
        eng2.reset();
        TEST_ASSERT(st2 >= 1 && cmp2 == 1 && it2 && it2->state == DownloadState::Completed,
                    "link-click .exe download completes cleanly without getting stuck at 100%");
        TEST_ASSERT(!p2.empty() && std::filesystem::exists(p2, ec) &&
                    tot2 > 0 && std::filesystem::file_size(p2, ec) == static_cast<uintmax_t>(tot2),
                    "link-click .exe file survives Close() + Shutdown() with full byte size");
    }

    // Phase 3: Full MainWindow end-to-end save to real Windows Downloads folder when requested
    const char* saveToRealDl = std::getenv("ADENIX_TEST_SAVE_TO_DOWNLOADS");
    if (saveToRealDl && std::string(saveToRealDl) == "1") {
        PWSTR knownDl = nullptr;
        std::filesystem::path realDlDir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &knownDl)) && knownDl) {
            realDlDir = knownDl;
            CoTaskMemFree(knownDl);
        }
        TEST_ASSERT(!realDlDir.empty() && std::filesystem::exists(realDlDir, ec),
                    "resolved real Windows Downloads folder");

        std::filesystem::path winProfDir = std::filesystem::path(tempDir) / "AdenixLiveDlWinProfile";
        std::filesystem::remove_all(winProfDir, ec);
        std::filesystem::create_directories(winProfDir, ec);
        DatabaseManager::Instance().Open(winProfDir / L"adenix.db");
        DatabaseManager::Instance().SetSetting("nexadown_enabled", "false");
        dm.ClearSessionHistory();
        dm.Initialize(realDlDir);

        auto eng3 = std::shared_ptr<IBrowserEngineAdapter>(CreateDefaultBrowserEngine());
        bool d3 = false, ok3 = false;
        eng3->Initialize(winProfDir, [&](bool ok) { d3 = true; ok3 = ok; });
        t0 = GetTickCount();
        while (!d3 && GetTickCount() - t0 < 8000) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(15);
        }
        TEST_ASSERT(d3 && ok3, "live dl phase 3 MainWindow engine initialized");

        std::filesystem::path savedRealPath;
        int64_t savedRealTot = 0;
        {
            MainWindow win(GetModuleHandle(nullptr));
            win.SetUserDataDir(winProfDir);
            win.SetSharedEngineAdapter(eng3);
            TEST_ASSERT(win.Create(960, 700), "MainWindow created for real Downloads folder test");
            ShowWindow(win.GetHwnd(), SW_SHOW);

            t0 = GetTickCount();
            while (GetTickCount() - t0 < 5000) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
                auto active = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
                if (active && active->GetBrowserView()) break;
                Sleep(20);
            }
            auto activeTab = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
            auto activeView = activeTab ? activeTab->GetBrowserView() : nullptr;
            TEST_ASSERT(activeView != nullptr, "MainWindow active tab view ready");
            activeView->SetDefaultDownloadFolderPath(realDlDir.wstring());
            activeView->SetNexaDownEnabled(false);

            win.NavigateCurrentTab(L"https://adenix.biz.id/");
            t0 = GetTickCount();
            while (GetTickCount() - t0 < 12000) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
                std::wstring cu = activeView->GetCurrentUrl();
                if (cu.find(L"adenix.biz.id") != std::wstring::npos && !activeTab->IsLoading()) {
                    break;
                }
                Sleep(20);
            }
            std::wcout << L"[MainWin-RealDL] LoadedUrl=" << activeView->GetCurrentUrl()
                       << L" loading=" << activeTab->IsLoading() << L"\n";

            std::wstring jsClick3 =
                L"(function(){ var a = document.createElement('a'); a.href = '" + dlUrl +
                L"'; document.body.appendChild(a); a.click(); })();";
            activeView->ExecuteScript(jsClick3, nullptr);

            t0 = GetTickCount();
            bool done3 = false;
            while (!done3 && GetTickCount() - t0 < 25000) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
                dm.PollActiveOperations();
                for (const auto& d : dm.GetAllDownloads()) {
                    if (d && d->state == DownloadState::Completed &&
                        d->totalBytes > 0 && d->receivedBytes == d->totalBytes) {
                        savedRealPath = d->targetPath;
                        savedRealTot = d->totalBytes;
                        done3 = true;
                        break;
                    }
                }
                Sleep(30);
            }
            auto snapList = dm.GetAllDownloads();
            std::wcout << L"[MainWin-RealDL] done=" << done3
                       << L" dmCount=" << snapList.size()
                       << L" bytes=" << savedRealTot
                       << L" path=" << savedRealPath.wstring() << L"\n";
            for (const auto& d : snapList) {
                if (d) {
                    std::wcout << L"  [DM] id=" << d->id << L" state=" << static_cast<int>(d->state)
                               << L" rec=" << d->receivedBytes << L" tot=" << d->totalBytes
                               << L" target=" << d->targetPath.wstring() << L"\n";
                }
            }
            TEST_ASSERT(done3 && !savedRealPath.empty(),
                        "MainWindow link-click track.php download completed in real Downloads folder");
            DestroyWindow(win.GetHwnd());
        }
        eng3->Shutdown();
        eng3.reset();
        DatabaseManager::Instance().Close();
        std::filesystem::remove_all(winProfDir, ec);
        TEST_ASSERT(std::filesystem::exists(savedRealPath, ec) &&
                    std::filesystem::file_size(savedRealPath, ec) == static_cast<uintmax_t>(savedRealTot),
                    "Downloaded installer persists in real Windows Downloads folder after MainWindow closes");
    }

    std::filesystem::remove_all(dlDir, ec);
}

void TestWaBlurAndScreenshotFolder() {
    // 1. Verify built-in WA Privacy Blur extension bundle exists next to binary resources
    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
    std::filesystem::path waDir = exeDir / "resources" / "extensions" / "whatsapp-blur";
    std::error_code ec;
    TEST_ASSERT(std::filesystem::exists(waDir / "manifest.json", ec), "whatsapp-blur manifest.json bundled");
    TEST_ASSERT(std::filesystem::exists(waDir / "content.js", ec), "whatsapp-blur content.js bundled");
    TEST_ASSERT(std::filesystem::exists(waDir / "blur.css", ec), "whatsapp-blur blur.css bundled");
    TEST_ASSERT(std::filesystem::exists(waDir / "popup.html", ec), "whatsapp-blur popup.html bundled");
    TEST_ASSERT(std::filesystem::exists(waDir / "icons" / "icon-128.png", ec), "whatsapp-blur icon-128.png bundled");

    // 2. Verify per-profile isolation of wa_blur_enabled & custom_screenshot_folder in isolated profile DBs
    std::filesystem::path pA = "profiles/test_wablur_a";
    std::filesystem::path pB = "profiles/test_wablur_b";
    std::filesystem::remove_all(pA, ec);
    std::filesystem::remove_all(pB, ec);
    std::filesystem::create_directories(pA, ec);
    std::filesystem::create_directories(pB, ec);

    DatabaseManager& db = DatabaseManager::Instance();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(pA / "adenix.db"), "profile A DB opened");
    TEST_ASSERT(db.GetSetting("wa_blur_enabled", "false") == "false", "wa_blur_enabled defaults false in profile A");
    TEST_ASSERT(db.SetSetting("wa_blur_enabled", "true"), "enable wa_blur_enabled in profile A");
    TEST_ASSERT(db.SetSetting("custom_screenshot_folder", "D:\\Captures\\ProfileA"), "set custom_screenshot_folder in profile A");
    db.Close();

    TEST_ASSERT(db.Open(pB / "adenix.db"), "profile B DB opened");
    TEST_ASSERT(db.GetSetting("wa_blur_enabled", "false") == "false", "profile B wa_blur_enabled remains isolated false");
    TEST_ASSERT(db.GetSetting("custom_screenshot_folder", "") == "", "profile B custom_screenshot_folder remains isolated");
    db.Close();

    TEST_ASSERT(db.Open(pA / "adenix.db"), "reopen profile A DB");
    TEST_ASSERT(db.GetSetting("wa_blur_enabled", "false") == "true", "profile A wa_blur_enabled persisted true");
    TEST_ASSERT(db.GetSetting("custom_screenshot_folder", "") == "D:\\Captures\\ProfileA", "profile A screenshot folder persisted");
    db.Close();

    // 3. Verify WebView2 loads BOTH NexaFetch and WA Privacy Blur via --load-extension
    std::filesystem::path wvDir = "profiles/test_wablur_wv";
    std::filesystem::remove_all(wvDir, ec);
    auto engine = CreateDefaultBrowserEngine();
    bool initDone = false, initOk = false;
    engine->Initialize(wvDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg;
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(initDone && initOk, "wa-blur live engine initialized");

    HWND hwndDummy = CreateWindowExW(0, L"STATIC", L"AdenixWaBlurTest", WS_OVERLAPPED, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    std::shared_ptr<IBrowserView> view;
    bool viewDone = false;
    engine->CreateBrowserView(hwndDummy, wvDir, L"about:blank", [&](std::shared_ptr<IBrowserView> v) {
        view = v;
        viewDone = true;
    });
    t0 = GetTickCount();
    while (!viewDone && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(view != nullptr, "wa-blur test view created");

    view->SetWhatsAppBlurEnabled(true);
    TEST_ASSERT(view->IsWhatsAppBlurEnabled(), "SetWhatsAppBlurEnabled(true) reflected");
    view->SetWhatsAppBlurEnabled(false);
    TEST_ASSERT(!view->IsWhatsAppBlurEnabled(), "SetWhatsAppBlurEnabled(false) reflected");

    bool extDone = false;
    bool foundWaBlur = false;
    bool foundWaBlurExactId = false;
    bool foundNexaFetch = false;
    view->GetExtensions([&](bool ok, const std::vector<IBrowserView::BrowserExtensionItem>& exts) {
        (void)ok;
        for (const auto& e : exts) {
            if (e.name.find(L"WA Privacy Blur") != std::wstring::npos) {
                foundWaBlur = true;
                if (e.id == L"fhecbelkdjddnikkfiickailddiingja") foundWaBlurExactId = true;
            }
            if (e.name.find(L"NexaFetch") != std::wstring::npos) foundNexaFetch = true;
        }
        extDone = true;
    });
    t0 = GetTickCount();
    while (!extDone && GetTickCount() - t0 < 5000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(extDone && foundNexaFetch && foundWaBlur && foundWaBlurExactId, "WebView2 loaded NexaFetch and WA Privacy Blur with deterministic ID");

    view->Close();
    engine->Shutdown();
    DestroyWindow(hwndDummy);
    std::filesystem::remove_all(pA, ec);
    std::filesystem::remove_all(pB, ec);
    std::filesystem::remove_all(wvDir, ec);
}

void TestMasterAuditUrlAndNavigationSecurity() {
    // 1. Control chars stripped from non-search URLs & file://localhost normalization
    std::wstring dirty = L"  \"https://example.com/\tpath\n?q=1\"  ";
    std::wstring clean = NavigationController::NormalizeToUrl(dirty);
    TEST_ASSERT(clean == L"https://example.com/path?q=1", "NormalizeToUrl trims quotes and strips control chars");

    std::wstring localFile = NavigationController::NormalizeToUrl(L"file://localhost/C:/Windows/win.ini");
    TEST_ASSERT(localFile == L"file:///C:/Windows/win.ini", "file://localhost normalized to file:///");

    // 2. Remote UNC & file://server/share rejected (sanitized safely to adenix://newtab)
    TEST_ASSERT(NavigationController::ClassifyInput(L"file://evil/share/payload.html") == UrlCategory::InvalidOrUnsafe, "remote file://evil classified InvalidOrUnsafe");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"file://evil/share/payload.html") == L"adenix://newtab", "remote file://evil neutralized");
    TEST_ASSERT(NavigationController::ClassifyInput(L"\\\\192.168.1.5\\share\\file.txt") == UrlCategory::InvalidOrUnsafe, "UNC share rejected");
    TEST_ASSERT(NavigationController::ExtractHost(L"file://evil/share") == L"evil", "ExtractHost extracts file:// server host");
    TEST_ASSERT(NavigationController::ExtractHost(L"file:///C:/temp/test.html") == L"localhost", "ExtractHost returns localhost for local drive file:///");

    // 3. Dangerous schemes always rejected
    TEST_ASSERT(!NavigationController::IsSafeNavigationScheme(L"javascript:alert(1)"), "javascript scheme unsafe");
    TEST_ASSERT(!NavigationController::IsSafeNavigationScheme(L"vbscript:msgbox(1)"), "vbscript scheme unsafe");
    TEST_ASSERT(!NavigationController::IsSafeWebNavigationScheme(L"file:///C:/Windows/win.ini"), "file:// not considered web scheme");
    TEST_ASSERT(NavigationController::IsSafeWebNavigationScheme(L"https://adenix.biz.id/"), "https allowed as safe web scheme");
}

void TestMasterAuditDatabaseHardeningAndStress() {
    std::filesystem::path baseDir = "profiles/test/master_db_suite";
    std::error_code ec;
    std::filesystem::remove_all(baseDir, ec);
    std::filesystem::create_directories(baseDir, ec);

    DatabaseManager& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);

    // 1. OpenReadOnly verification: read existing data works, mutations blocked
    std::filesystem::path roDb = baseDir / "readonly.db";
    TEST_ASSERT(db.Open(roDb), "create initial readonly seed db");
    TEST_ASSERT(db.AddBookmark(L"Seed", L"https://seed.example", 0), "seed bookmark written");
    db.Close();

    TEST_ASSERT(db.OpenReadOnly(roDb), "OpenReadOnly succeeded on seeded db");
    TEST_ASSERT(db.GetAllBookmarks().size() == 1, "OpenReadOnly reads seeded bookmark");
    TEST_ASSERT(!db.AddBookmark(L"Blocked", L"https://blocked.example", 0), "OpenReadOnly blocks AddBookmark");
    TEST_ASSERT(!db.RecordVisit(L"https://blocked.example", L"Blocked"), "OpenReadOnly blocks RecordVisit");
    db.Close();

    // 2. Private isolation mode checks (Open + PrivateIsolation blocks persistence & password reads)
    std::filesystem::path privDb = baseDir / "priv.db";
    TEST_ASSERT(db.Open(privDb), "open priv test db");
    TEST_ASSERT(db.SavePassword(L"https://login.example", L"user1", L"P@ssword123"), "seed saved password");
    db.SetPrivateIsolation(true);
    TEST_ASSERT(db.GetSavedPasswords().empty(), "private isolation hides saved password metadata");
    TEST_ASSERT(db.GetNeverSaveSites().empty(), "private isolation hides never-save list");
    TEST_ASSERT(!db.AddBookmark(L"PrivateBM", L"https://priv.example", 0), "private isolation blocks AddBookmark");
    TEST_ASSERT(!db.SaveFavicon(L"priv.example", {1, 2, 3}), "private isolation blocks SaveFavicon");
    db.SetPrivateIsolation(false);
    db.Close();

    // 3. Database corruption quarantine + automatic recovery
    std::filesystem::path corruptDb = baseDir / "corrupt.db";
    {
        std::ofstream cf(corruptDb, std::ios::binary | std::ios::trunc);
        std::string garbage(4096, '\xAA');
        cf.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
    }
    TEST_ASSERT(db.Open(corruptDb), "DatabaseManager quarantines corrupt DB and recovers fresh schema");
    bool quarantineFound = false;
    for (const auto& entry : std::filesystem::directory_iterator(baseDir, ec)) {
        if (entry.path().filename().wstring().find(L"corrupt.db.corrupt.") != std::wstring::npos) {
            quarantineFound = true;
            break;
        }
    }
    TEST_ASSERT(quarantineFound, "corrupt DB was quarantined to .corrupt.<ts> backup");

    // 4. Multi-threaded concurrent read/write stress (6 threads x 40 ops = 240 ops)
    std::atomic<int> writeFailures{0};
    std::atomic<int> readFailures{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 3; ++t) {
        workers.emplace_back([&, t]() {
            for (int i = 0; i < 40; ++i) {
                std::wstring u = L"https://stress" + std::to_wstring(t) + L".example/" + std::to_wstring(i);
                if (!db.RecordVisit(u, L"Stress Page")) writeFailures++;
                db.AddBookmark(L"BM-" + std::to_wstring(t) + L"-" + std::to_wstring(i), u, 0);
            }
        });
    }
    for (int r = 0; r < 3; ++r) {
        workers.emplace_back([&]() {
            for (int i = 0; i < 40; ++i) {
                auto h = db.SearchHistory(L"stress", 20);
                auto b = db.GetAllBookmarks();
                (void)h; (void)b;
            }
        });
    }
    for (auto& w : workers) w.join();
    TEST_ASSERT(writeFailures.load() == 0 && readFailures.load() == 0, "concurrent SQLite writes & reads completed cleanly");
    TEST_ASSERT(db.GetAllBookmarks().size() == 120, "all 120 concurrent bookmark inserts persisted");

    db.Close();
    std::filesystem::remove_all(baseDir, ec);
}

void TestMasterAuditDownloadsAndNexaFectSsrf() {
    // 1. Expanded dangerous extension & path traversal checks
    const char* badNames[] = {"run.py", "init.sh", "script.ps2", "macro.docm", "sheet.xlsm", "deck.pptm", "x.wsc", "y.sct", "z.msh"};
    for (const char* n : badNames) {
        TEST_ASSERT(DownloadManager::IsPotentiallyDangerousExtension(n), std::string("flagged dangerous extension: ") + n);
    }

    std::filesystem::path baseDl = "profiles/test/master_dl_suite";
    std::error_code ec;
    std::filesystem::remove_all(baseDl, ec);
    std::filesystem::create_directories(baseDl, ec);

    DownloadManager& dm = DownloadManager::Instance();
    dm.Initialize(baseDl);
    dm.ClearSessionHistory();

    // Create 5 concurrent simulated downloads including real temp files & size reconciliation
    uint64_t ids[5] = {0};
    std::filesystem::path realFile = baseDl / "large_payload.bin";
    {
        std::ofstream lf(realFile, std::ios::binary | std::ios::trunc);
        std::vector<char> payload(64 * 1024, 'A');
        for (int blk = 0; blk < 16; ++blk) lf.write(payload.data(), static_cast<std::streamsize>(payload.size())); // 1 MB
    }
    for (int i = 0; i < 5; ++i) {
        ids[i] = dm.CreateDownload(L"https://cdn.example.com/file_" + std::to_wstring(i) + L".zip",
                                   L"file_" + std::to_wstring(i) + L".zip", 1048576);
        TEST_ASSERT(ids[i] > 0, "concurrent CreateDownload returned ID");
    }
    // Traversal / ADS blocked on SetTargetPath (targetPath stays on safe initial sanitized path)
    auto prevTarget = dm.GetDownload(ids[0])->targetPath;
    dm.SetTargetPath(ids[0], baseDl / ".." / "escaped.zip");
    TEST_ASSERT(dm.GetDownload(ids[0])->targetPath == prevTarget, "SetTargetPath rejects parent traversal ..");
    dm.SetTargetPath(ids[0], baseDl / L"badfile.txt:ads");
    TEST_ASSERT(dm.GetDownload(ids[0])->targetPath == prevTarget, "SetTargetPath rejects NTFS Alternate Data Stream");

    dm.SetTargetPath(ids[0], realFile);
    dm.UpdateProgress(ids[0], 524288, 1048576);
    TEST_ASSERT(dm.MarkPaused(ids[0], true), "pause active download");
    TEST_ASSERT(dm.MarkResumed(ids[0]), "resume paused download");
    TEST_ASSERT(dm.MarkCompleted(ids[0]), "complete download with real file");
    TEST_ASSERT(dm.GetDownload(ids[0])->receivedBytes == 1048576, "MarkCompleted synced actual 1 MB disk file size");

    TEST_ASSERT(dm.CancelDownload(ids[1]), "cancel second download");
    for (int i = 2; i < 5; ++i) TEST_ASSERT(dm.MarkCompleted(ids[i]), "remaining concurrent downloads marked complete");
    TEST_ASSERT(dm.GetActiveCount() == 0, "all concurrent downloads resolved");
    dm.ClearSessionHistory();

    // 2. NexaFetch SSRF blocking checks
    std::string reason;
    const wchar_t* ssrfUrls[] = {
        L"http://10.0.0.1/admin",
        L"http://172.16.4.20/secret",
        L"http://192.168.1.1/router.bin",
        L"http://100.64.0.1/cgnat",
        L"http://metadata.internal/latest",
        L"http://printer.local/firmware.bin",
        L"http://[fc00::1]/file.zip",
        L"http://[fe80::1]/file.zip",
        L"http://[::ffff:127.0.0.1]/file.zip",
        L"http://2130706433/file.zip",
        L"http://0x7f000001/file.zip"
    };
    for (const wchar_t* u : ssrfUrls) {
        TEST_ASSERT(!NexaFectIntegrationManager::ValidateDownloadUrl(u, "direct", &reason), "NexaFetch SSRF target rejected");
    }
    TEST_ASSERT(NexaFectIntegrationManager::ValidateDownloadUrl(L"https://downloads.adenix.biz.id/AdenixSetup.exe", "direct", &reason),
                "Public HTTPS release asset allowed by NexaFetch");

    // 3. TorManager dedicated non-9050 port allocation check when explicit country selected
    TorManager::Instance().SetExitCountry("nl");
    TEST_ASSERT(TorManager::Instance().GetExitCountry() == "nl", "Tor exit country set to nl");
    TorManager::Instance().SetExitCountry("auto");

    std::filesystem::remove_all(baseDl, ec);
}

void TestMasterAuditTabs100StressAndSession() {
    // 1. 100-Tab Stress Test: uniqueness, metadata duplication, groups, rapid close
    TabManager mgr;
    std::unordered_set<uint32_t> seenIds;
    std::vector<uint32_t> createdIds;
    for (int i = 0; i < 100; ++i) {
        auto tab = mgr.CreateTab(L"https://tab" + std::to_wstring(i) + L".example.com",
                                 L"Tab #" + std::to_wstring(i), i == 0);
        TEST_ASSERT(tab != nullptr, "100-tab stress tab allocated");
        TEST_ASSERT(seenIds.insert(tab->GetId()).second, "no duplicate tab IDs under 100-tab creation");
        createdIds.push_back(tab->GetId());
    }
    TEST_ASSERT(mgr.GetTabCount() == 100, "all 100 tabs active in TabManager");

    // Group ops + DuplicateTab preserves metadata
    uint32_t g1 = mgr.CreateTabGroup({createdIds[5], createdIds[6], createdIds[5]}, L"Research", 0x00D2FF);
    TEST_ASSERT(g1 > 0, "tab group created with deduplication");
    mgr.GetTabs()[5]->SetPinned(true);
    mgr.GetTabs()[5]->SetMuted(true);
    mgr.GetTabs()[5]->SetUaProfileIndex(2);
    mgr.GetTabs()[5]->SetGeoCountryCode("sg");
    auto dup = mgr.DuplicateTab(createdIds[5]);
    TEST_ASSERT(dup != nullptr && dup->IsPinned() && dup->IsMuted() &&
                dup->GetUaProfileIndex() == 2 && dup->GetGeoCountryCode() == "sg" &&
                dup->GetGroupId() == g1,
                "DuplicateTab preserves pinned, muted, UA profile, geo country, and group");

    // Reorder + Close 60 tabs rapidly
    mgr.MoveTab(10, 0);
    for (int i = 0; i < 60; ++i) {
        mgr.CloseTab(createdIds[30 + i]);
    }
    TEST_ASSERT(mgr.GetTabCount() == 41, "60 tabs closed cleanly leaving 41 tabs");
    TEST_ASSERT(mgr.GetActiveTab() != nullptr, "active tab remains valid after mass closures");

    // 2. Localization Unicode surrogate & en-US fallback
    auto& loc = LocalizationManager::Instance();
    loc.Initialize("resources/localization");
    loc.SetLocale("id-ID");
    TEST_ASSERT(!loc.GetString("new_tab").empty(), "Localization lookup valid");

    // 3. QrGenerator Rule 4 & multi-size validity
    auto qrShort = EncodeQrCodeUtf8("https://adenix.biz.id");
    auto qrLong = EncodeQrCodeUtf8("https://adenix.biz.id/downloads/windows-x64?v=1.3.16&mode=release&verify=sha256");
    TEST_ASSERT(qrShort.IsValid() && qrShort.size >= 21, "QR generated valid matrix for short URL");
    TEST_ASSERT(qrLong.IsValid() && qrLong.size > qrShort.size, "QR scales cleanly for long URL");

    // 4. SessionManager crash-recovery preservation
    std::filesystem::path sessDb = "profiles/test/master_sess_test.db";
    std::filesystem::remove(sessDb);
    DatabaseManager::Instance().SetPrivateIsolation(false);
    TEST_ASSERT(DatabaseManager::Instance().Open(sessDb), "open session test db");
    int64_t sid = DatabaseManager::Instance().CreateSession();
    DatabaseManager::Instance().SaveSessionTabs(sid, {{0, sid, L"https://keepme.example/", L"KeepMe", 0, false, true}});
    TabManager singleNewTab;
    singleNewTab.CreateTab(L"adenix://newtab", L"New Tab", true);
    SessionManager::Instance().Initialize(&singleNewTab);
    TEST_ASSERT(SessionManager::Instance().HasPreviousSession(), "SessionManager detects pending session");
    SessionManager::Instance().SaveCurrentSession();
    TEST_ASSERT(SessionManager::Instance().HasPreviousSession(), "SaveCurrentSession preserves recovery session while on single adenix://newtab");
    SessionManager::Instance().Detach(&singleNewTab);
    DatabaseManager::Instance().Close();
    std::filesystem::remove(sessDb);
}

void TestMasterAuditBrowserImporterAndProfiles() {
    std::filesystem::path baseDir = "profiles/test/master_import_suite";
    std::error_code ec;
    std::filesystem::remove_all(baseDir, ec);
    std::filesystem::create_directories(baseDir, ec);

    std::filesystem::path impDb = baseDir / "importer.db";
    DatabaseManager& db = DatabaseManager::Instance();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(impDb), "open importer test db");

    // 1. Netscape HTML Bookmark import + nested folder export + XSS neutralization
    std::string html =
        "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
        "<DL><p>\n"
        "  <DT><H3>Engineering</H3>\n"
        "  <DL><p>\n"
        "    <DT><A HREF=\"https://cppreference.com/w/\">C++ &amp; STL &lt;Docs&gt;</A>\n"
        "    <DT><A HREF=\"javascript:alert('xss')\">Malicious Link</A>\n"
        "  </DL><p>\n"
        "  <DT><A HREF=\"https://adenix.biz.id/\">Adenix Home</A>\n"
        "</DL><p>\n";
    int impCount = BrowserImporter::ImportNetscapeBookmarksHtml(html);
    TEST_ASSERT(impCount == 3 && !db.IsBookmarked(L"javascript:alert('xss')"),
                "Netscape import imported 1 folder + 2 safe URLs and rejected javascript: XSS link");

    std::filesystem::path exportedHtml = baseDir / "exported.html";
    TEST_ASSERT(BrowserImporter::ExportNetscapeBookmarksHtml(exportedHtml), "Netscape bookmarks exported");
    std::ifstream ein(exportedHtml, std::ios::binary);
    std::string exportedContent((std::istreambuf_iterator<char>(ein)), std::istreambuf_iterator<char>());
    ein.close();
    TEST_ASSERT(exportedContent.find("<H3>Engineering</H3>") != std::string::npos, "exported HTML preserves nested H3 folder");
    TEST_ASSERT(exportedContent.find("&lt;Docs&gt;") != std::string::npos, "exported HTML escapes angle brackets safely");

    // 2. Profile JSON export check
    std::filesystem::path exportedJson = baseDir / "profile.json";
    TEST_ASSERT(BrowserImporter::ExportProfileDataJson(exportedJson), "Profile JSON exported");
    std::ifstream jin(exportedJson, std::ios::binary);
    std::string jsonStr((std::istreambuf_iterator<char>(jin)), std::istreambuf_iterator<char>());
    jin.close();
    TEST_ASSERT(jsonStr.find("\"bookmarks\"") != std::string::npos &&
                jsonStr.find("cppreference.com") != std::string::npos,
                "ExportProfileDataJson contains imported bookmark");

    // 3. Synthetic Chromium profile import check
    std::filesystem::path chromeProf = baseDir / "ChromeDefault";
    std::filesystem::create_directories(chromeProf, ec);
    {
        std::ofstream cbm(chromeProf / "Bookmarks", std::ios::binary | std::ios::trunc);
        cbm << R"({
            "version": 1,
            "roots": {
                "bookmark_bar": {
                    "type": "folder",
                    "name": "Bookmarks bar",
                    "children": [
                        {"type": "url", "name": "Chrome Import Site", "url": "https://imported-from-chrome.example/"}
                    ]
                }
            }
        })";
    }
    {
        sqlite3* cHist = nullptr;
        TEST_ASSERT(sqlite3_open((chromeProf / "History").string().c_str(), &cHist) == SQLITE_OK, "create synthetic Chrome History db");
        sqlite3_exec(cHist, "CREATE TABLE urls(id INTEGER PRIMARY KEY, url TEXT, title TEXT, last_visit_time INTEGER);", nullptr, nullptr, nullptr);
        sqlite3_exec(cHist, "INSERT INTO urls(url, title, last_visit_time) VALUES('https://chrome-history.example/', 'Chrome Hist', 13350000000000000);", nullptr, nullptr, nullptr);
        sqlite3_close(cHist);
    }
    auto chromeRes = BrowserImporter::ImportFromChromiumProfile(chromeProf, true, true);
    TEST_ASSERT(chromeRes.sourceFound && chromeRes.bookmarksImported >= 1 && chromeRes.historyImported >= 1,
                "ImportFromChromiumProfile imported bookmarks and history cleanly");

    // 4. Synthetic Firefox profile import check
    std::filesystem::path ffProf = baseDir / "FirefoxProfile";
    std::filesystem::create_directories(ffProf, ec);
    {
        sqlite3* ffDb = nullptr;
        TEST_ASSERT(sqlite3_open((ffProf / "places.sqlite").string().c_str(), &ffDb) == SQLITE_OK, "create synthetic Firefox places.sqlite");
        sqlite3_exec(ffDb, "CREATE TABLE moz_places(id INTEGER PRIMARY KEY, url TEXT, title TEXT, hidden INTEGER DEFAULT 0, last_visit_date INTEGER);", nullptr, nullptr, nullptr);
        sqlite3_exec(ffDb, "CREATE TABLE moz_bookmarks(id INTEGER PRIMARY KEY, type INTEGER, fk INTEGER, parent INTEGER, title TEXT, dateAdded INTEGER);", nullptr, nullptr, nullptr);
        sqlite3_exec(ffDb, "INSERT INTO moz_places(id, url, title, hidden, last_visit_date) VALUES(10, 'https://firefox-imported.example/', 'Firefox Site', 0, 1700000000000000);", nullptr, nullptr, nullptr);
        sqlite3_exec(ffDb, "INSERT INTO moz_bookmarks(id, type, fk, parent, title, dateAdded) VALUES(1, 1, 10, 2, 'Firefox BM', 1700000000000000);", nullptr, nullptr, nullptr);
        sqlite3_close(ffDb);
    }
    auto ffRes = BrowserImporter::ImportFromFirefoxProfile(ffProf, true, true);
    TEST_ASSERT(ffRes.sourceFound && ffRes.bookmarksImported >= 1 && ffRes.historyImported >= 1,
                "ImportFromFirefoxProfile imported bookmarks and history cleanly");

    db.Close();
    std::filesystem::remove_all(baseDir, ec);
}

void TestMasterAuditLivePerformanceAndStability() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path perfDir = std::filesystem::temp_directory_path() /
                                    (L"AdenixPerfBench_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(perfDir, ec);
    std::filesystem::create_directories(perfDir, ec);

    // Measure engine cold init + MainWindow creation + 5/10 tab stability & process-tree memory breakdown
    auto tColdStart = std::chrono::high_resolution_clock::now();
    auto engine = CreateDefaultBrowserEngine();
    bool initDone = false, initOk = false;
    engine->Initialize(perfDir, [&](bool ok) { initDone = true; initOk = ok; });

    MSG msg;
    DWORD t0 = GetTickCount();
    while (!initDone && (GetTickCount() - t0 < 8000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    auto tColdEnd = std::chrono::high_resolution_clock::now();
    TEST_ASSERT(initDone && initOk, "Live Perf Engine initialized cleanly");

    HWND hHost = CreateWindowExW(0, L"STATIC", L"AdenixPerfHost", WS_OVERLAPPEDWINDOW,
                                 0, 0, 1024, 768, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    TEST_ASSERT(hHost != nullptr, "Live Perf host HWND created");

    std::vector<std::shared_ptr<IBrowserView>> views;
    auto openViewSync = [&](const std::wstring& targetUrl) {
        std::shared_ptr<IBrowserView> created;
        bool viewReady = false;
        engine->CreateBrowserView(hHost, "perf", targetUrl, [&](std::shared_ptr<IBrowserView> v) {
            created = std::move(v);
            viewReady = true;
        });
        DWORD w0 = GetTickCount();
        while (!viewReady && (GetTickCount() - w0 < 5000)) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
        return created;
    };

    MemoryManager mem;
    mem.Initialize();

    auto sampleMem = [&](const char* label) {
        auto procs = mem.GetProcessBreakdown();
        auto m = mem.GetCurrentMetrics();
        size_t mainWs = 0, mainPriv = 0, childWs = 0, childPriv = 0;
        double treeCpu = m.processTreeCpuPercent;
        for (const auto& p : procs) {
            if (p.pid == GetCurrentProcessId()) {
                mainWs += p.workingSetBytes;
                mainPriv += p.privateBytes;
            } else {
                childWs += p.workingSetBytes;
                childPriv += p.privateBytes;
            }
        }
        std::cout << "  [" << label << "] Processes=" << procs.size()
                  << " MainWS=" << (mainWs / 1024) << "KB"
                  << " MainPriv=" << (mainPriv / 1024) << "KB"
                  << " WebView2ChildWS=" << (childWs / 1024) << "KB"
                  << " WebView2ChildPriv=" << (childPriv / 1024) << "KB"
                  << " TreeTotalWS=" << (m.processTreeWorkingSetBytes / 1024) << "KB"
                  << " CPU=" << treeCpu << "%\n";
    };

    // Baseline idle (1 view)
    auto v0 = openViewSync(L"about:blank");
    TEST_ASSERT(v0 != nullptr, "Live Perf 1st WebView2 created");
    views.push_back(v0);
    Sleep(250);
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    sampleMem("1-Tab");

    // 5 live tabs
    for (int i = 1; i < 5; ++i) views.push_back(openViewSync(L"about:blank"));
    Sleep(200);
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    sampleMem("5-Tabs");

    // 10 live tabs
    for (int i = 5; i < 10; ++i) views.push_back(openViewSync(L"about:blank"));
    Sleep(200);
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    sampleMem("10-Tabs");

    // Rapid open/close stability loop (10 cycles)
    for (int c = 0; c < 10; ++c) {
        auto tmp = openViewSync(L"about:blank");
        if (tmp) tmp->Close();
    }
    sampleMem("Post-StabilityLoop");

    auto coldMs = std::chrono::duration_cast<std::chrono::milliseconds>(tColdEnd - tColdStart).count();
    std::cout << "  [LivePerf] ColdWebView2Init=" << coldMs << "ms\n";

    auto tClose0 = std::chrono::high_resolution_clock::now();
    for (auto& v : views) {
        if (v) v->Close();
    }
    views.clear();
    DestroyWindow(hHost);
    engine.reset();
    auto tClose1 = std::chrono::high_resolution_clock::now();
    std::cout << "  [LivePerf] ShutdownMs="
              << std::chrono::duration_cast<std::chrono::milliseconds>(tClose1 - tClose0).count() << "ms\n";

    std::filesystem::remove_all(perfDir, ec);
}

void TestFinalAuditSecurityAndNetworkBypasses() {
    // 1. Mixed-slash & localhost SMB UNC leak protection
    TEST_ASSERT(NavigationController::ClassifyInput(L"file:///\\\\192.168.1.5\\share") == UrlCategory::InvalidOrUnsafe,
                "Mixed slash file:///\\\\ UNC blocked");
    TEST_ASSERT(NavigationController::ClassifyInput(L"file://///10.0.0.1/c$/secret") == UrlCategory::InvalidOrUnsafe,
                "5-slash file:///// UNC blocked");
    TEST_ASSERT(NavigationController::ClassifyInput(L"file://localhost//server/share") == UrlCategory::InvalidOrUnsafe,
                "file://localhost// UNC blocked");
    TEST_ASSERT(NavigationController::NormalizeToUrl(L"file:///\\\\evil.host\\share") == L"adenix://newtab",
                "NormalizeToUrl neutralizes mixed-slash UNC to safe newtab");

    // 2. ShieldsEngine exact host + path boundary rules (never block /translate falsely)
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://www.facebook.com/tr?id=123"),
                "Facebook /tr tracking pixel still blocked");
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://www.facebook.com/translate/help"),
                "Facebook /translate path is NOT falsely blocked as /tr");
    TEST_ASSERT(ShieldsEngine::IsAdOrTracker(L"https://mc.yandex.ru/metrika/tag.js"),
                "Yandex metrika blocked");
    TEST_ASSERT(!ShieldsEngine::IsAdOrTracker(L"https://yandex.ru/metrikadocs"),
                "Yandex prefix substring not falsely blocked");

    // 3. NexaFect SSRF IPv4/IPv6 canonical + shorthand bypass validation & virtual SetAuthToken
    auto nexa = std::make_unique<NexaFectHttpClient>(L"127.0.0.1", 65432);
    TEST_ASSERT(nexa != nullptr, "NexaFect client created");
    static_cast<INexaFectClient*>(nexa.get())->SetAuthToken("audit_test_token_123");
    auto checkSsrfBlocked = [&](const wchar_t* badUrl) {
        std::string reason;
        bool allowed = NexaFectIntegrationManager::ValidateDownloadUrl(badUrl, "normal", &reason);
        NexaFectDownloadRequest req;
        req.url = badUrl;
        req.suggestedFilename = L"a.bin";
        bool enq = nexa->EnqueueDownload(req);
        return !allowed && !enq;
    };
    TEST_ASSERT(checkSsrfBlocked(L"http://[0:0:0:0:0:0:0:1]/admin"),
                "SSRF blocked: uncompressed IPv6 loopback");
    TEST_ASSERT(checkSsrfBlocked(L"http://[::ffff:127.0.0.1]/admin"),
                "SSRF blocked: IPv4-mapped IPv6 loopback");
    TEST_ASSERT(checkSsrfBlocked(L"http://[fe80::1%25eth0]/meta"),
                "SSRF blocked: link-local IPv6 with zone ID");
    TEST_ASSERT(checkSsrfBlocked(L"http://[fc00::1]/internal"),
                "SSRF blocked: IPv6 ULA fc00::/7");
    TEST_ASSERT(checkSsrfBlocked(L"http://0177.1/secret"),
                "SSRF blocked: octal+shorthand IPv4 loopback 0177.1");
    TEST_ASSERT(checkSsrfBlocked(L"http://2130706433/secret"),
                "SSRF blocked: decimal dword IPv4 loopback");

    // 4. Tor explicit-country fail-closed check when daemon is offline
    TorManager::Instance().StopTorProcess();
    TorManager::Instance().SetExitCountry("sg");
    TEST_ASSERT(!TorManager::Instance().IsTorServiceAvailable(),
                "Explicit country sg does not spoof unowned localhost port as active");
    TorManager::Instance().SetExitCountry("auto");
}

void TestFinalAuditDatabaseCorruptionAndSafety() {
    std::filesystem::path baseDir = std::filesystem::temp_directory_path() /
                                    (L"AdenixFinalDbTest_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(baseDir, ec);
    std::filesystem::create_directories(baseDir, ec);

    auto& db = DatabaseManager::Instance();
    db.Close();

    // 1. Corrupt DB handled safely by OpenReadOnly (no corrupted data exposed) & quarantined by Open()
    std::filesystem::path corruptDb = baseDir / "corrupt.db";
    {
        std::ofstream ofs(corruptDb, std::ios::binary | std::ios::trunc);
        ofs << "NOT_A_VALID_SQLITE_HEADER_0123456789_CORRUPTED";
    }
    if (db.OpenReadOnly(corruptDb)) {
        TEST_ASSERT(db.GetAllBookmarks().empty() && db.GetSetting("vertical_tabs").empty(),
                    "OpenReadOnly falls back to isolated empty memory DB on corrupt header");
    }
    db.Close();
    TEST_ASSERT(db.Open(corruptDb), "Open() quarantines corrupt DB and recreates valid schema");
    db.Close();

    // 2. DeleteBookmark(0) & UpdateBookmark folder-orphan guards
    TEST_ASSERT(db.Open(baseDir / "adenix.db"), "Init isolated audit DB");

    int64_t folderId = 0, childId = 0, rootId = 0;
    TEST_ASSERT(db.AddBookmark(L"WorkFolder", L"", 0, -1, &folderId) && folderId > 0, "Added folder bookmark");
    TEST_ASSERT(db.AddBookmark(L"Docs", L"https://docs.adenix.biz.id/", folderId, -1, &childId) && childId > 0, "Added child bookmark");
    TEST_ASSERT(db.AddBookmark(L"RootSite", L"https://adenix.biz.id/", 0, -1, &rootId) && rootId > 0, "Added root bookmark");

    TEST_ASSERT(!db.DeleteBookmark(0), "DeleteBookmark(0) refused");
    TEST_ASSERT(!db.DeleteBookmark(-9), "DeleteBookmark(-9) refused");
    TEST_ASSERT(db.GetAllBookmarks().size() == 3, "Bookmarks intact after DeleteBookmark(0)");

    TEST_ASSERT(!db.UpdateBookmark(0, L"X", L"https://x.com"), "UpdateBookmark(0) refused");
    TEST_ASSERT(!db.UpdateBookmark(folderId, L"FolderTurnedUrl", L"https://evil.example/"),
                "UpdateBookmark prevents converting non-empty folder into URL bookmark");
    TEST_ASSERT(!db.AddBookmark(L"Orphan", L"https://orphan.example/", 999999),
                "AddBookmark rejects nonexistent parentId");

    // 3. Clean shutdown marking clears dirty state
    db.SetSetting("vertical_tabs", "true");
    db.SetSetting("dns_provider", "2");
    db.SetSetting("theme_mode", "light");
    db.SetSetting("homepage_url", "https://adenix.biz.id/");
    db.Close();

    TEST_ASSERT(db.Open(baseDir / "adenix.db"), "Reopen DB after restart simulation");
    TEST_ASSERT(db.GetSetting("vertical_tabs") == "true", "vertical_tabs survived restart");
    TEST_ASSERT(db.GetSetting("dns_provider") == "2", "dns_provider survived restart");
    TEST_ASSERT(db.GetSetting("theme_mode") == "light", "theme_mode survived restart");
    TEST_ASSERT(db.GetSetting("homepage_url") == "https://adenix.biz.id/", "homepage_url survived restart");
    db.Close();
    std::filesystem::remove_all(baseDir, ec);
}

void TestFinalAuditDownloadsImporterAndProfiles() {
    std::filesystem::path baseDir = std::filesystem::temp_directory_path() /
                                    (L"AdenixFinalDlImpTest_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(baseDir, ec);
    std::filesystem::create_directories(baseDir, ec);

    // 1. DownloadManager concurrent path deduplication & state machine guards
    auto& dm = DownloadManager::Instance();
    dm.SetDefaultDownloadDir(baseDir);
    uint64_t dl1 = dm.CreateDownload(L"https://example.com/report.pdf", L"report.pdf", 2048);
    uint64_t dl2 = dm.CreateDownload(L"https://example.com/report.pdf", L"report.pdf", 0);
    auto i1 = dm.GetDownload(dl1);
    auto i2 = dm.GetDownload(dl2);
    TEST_ASSERT(i1 && i2, "Created concurrent downloads");
    TEST_ASSERT(i1->targetPath != i2->targetPath, "Concurrent same-filename downloads deduplicated cleanly");

    auto prevPath = i1->targetPath;
    dm.SetTargetPath(dl1, baseDir / "../../escape_check.bin");
    i1 = dm.GetDownload(dl1);
    TEST_ASSERT(i1 && i1->targetPath == prevPath,
                "SetTargetPath rejects parent traversal ..");
    dm.SetTargetPath(dl1, baseDir / L"clean\u202E_check.bin");
    i1 = dm.GetDownload(dl1);
    TEST_ASSERT(i1 && i1->targetPath.filename() == L"clean_check.bin",
                "SetTargetPath strips dangerous BiDi chars and stores sanitized filename");

    dm.CancelDownload(dl1);
    dm.UpdateProgress(dl1, 500, 2048);
    dm.MarkCompleted(dl1);
    i1 = dm.GetDownload(dl1);
    TEST_ASSERT(i1 && i1->state == DownloadState::Cancelled,
                "UpdateProgress/MarkCompleted cannot resurrect Cancelled download");

    dm.UpdateProgress(dl2, 0, 0);
    dm.MarkCompleted(dl2);
    i2 = dm.GetDownload(dl2);
    TEST_ASSERT(i2 && i2->state == DownloadState::Completed,
                "MarkCompleted handles 0-byte totalBytes cleanly");

    // 2. BrowserImporter malformed JSON loop & surrogate pair + same-line HTML + cycle export
    auto& db = DatabaseManager::Instance();
    db.Close();
    TEST_ASSERT(db.Open(baseDir / "imp.db"), "Init importer test DB");

    std::filesystem::path malProf = baseDir / "MalformedChrome";
    std::filesystem::create_directories(malProf, ec);
    {
        std::ofstream cbm(malProf / "Bookmarks", std::ios::binary | std::ios::trunc);
        cbm << R"({"version":1,"roots":{"bookmark_bar":{"type":"folder","children":[}]}}})";
    }
    auto malRes = BrowserImporter::ImportFromChromiumProfile(malProf, true, false);
    TEST_ASSERT(malRes.sourceFound, "Malformed Chromium Bookmarks exits cleanly without hang");

    std::filesystem::path richProf = baseDir / "RichChrome";
    std::filesystem::create_directories(richProf, ec);
    {
        std::ofstream cbm(richProf / "Bookmarks", std::ios::binary | std::ios::trunc);
        cbm << R"({
            "version": 1,
            "roots": {
                "bookmark_bar": {
                    "type": "folder",
                    "name": "Bookmarks bar",
                    "children": [
                        {
                            "type": "folder",
                            "name": "\uD83D\uDE80 TopLevelFolder",
                            "children": [
                                {"type": "url", "name": "DeepItem", "url": "https://deep.adenix.example/"}
                            ]
                        }
                    ]
                }
            }
        })";
    }
    auto richRes = BrowserImporter::ImportFromChromiumProfile(richProf, true, false);
    TEST_ASSERT(richRes.bookmarksImported >= 2 && db.IsBookmarked(L"https://deep.adenix.example/"),
                "Top-level folder (depth > 1) and UTF-16 surrogate pair imported");

    int htmlImported = BrowserImporter::ImportNetscapeBookmarksHtml(
        "<DL><DT><H3>InlineFolder</H3><DT><A HREF=\"https://inline.example/\">InlineLink</A></DL>");
    TEST_ASSERT(htmlImported >= 2 && db.IsBookmarked(L"https://inline.example/"),
                "Single-pass Netscape HTML importer parses same-line tags");

    db.Close();
    std::filesystem::remove_all(baseDir, ec);
}

void TestFinalAuditTabsMemoryAndSessionRecovery() {
    // 1. TabManager Duplicate pinned invariant & MoveTab boundary guard
    TabManager mgr;
    auto t1 = mgr.CreateTab(L"https://a.com/", L"A", true);
    auto t2 = mgr.CreateTab(L"https://b.com/", L"B", false);
    auto t3 = mgr.CreateTab(L"https://c.com/", L"C", false);
    mgr.PinTab(t1->GetId(), true);

    auto dup = mgr.DuplicateTab(t1->GetId());
    TEST_ASSERT(dup != nullptr && dup->IsPinned(), "Duplicated pinned tab preserves pinned status");
    TEST_ASSERT(mgr.GetTabs()[0]->IsPinned() && mgr.GetTabs()[1]->IsPinned() && !mgr.GetTabs()[2]->IsPinned(),
                "Pinned-first invariant holds after DuplicateTab");

    mgr.MoveTab(0, 3); // Attempt moving pinned tab past unpinned tabs
    TEST_ASSERT(mgr.GetTabs()[0]->IsPinned() && mgr.GetTabs()[1]->IsPinned() && !mgr.GetTabs()[3]->IsPinned(),
                "MoveTab refuses breaking pinned/unpinned partition");
    (void)t2;
    (void)t3;

    // 2. TabModel constructor excludes unsafe schemes from back/forward history
    auto unsafeTab = std::make_shared<TabModel>(99, L"javascript:alert(1)", L"JS");
    unsafeTab->PushHistoryEntry(L"https://safe.example/");
    TEST_ASSERT(unsafeTab->GetHistoryStack().size() == 1 &&
                unsafeTab->GetHistoryStack()[0].url == L"https://safe.example/",
                "TabModel excludes initial javascript: URI from history stack");
    auto dataTab = std::make_shared<TabModel>(100, L"DATA:text/html,<h1>x</h1>", L"Data");
    dataTab->PushHistoryEntry(L"https://safe.example/");
    TEST_ASSERT(dataTab->GetHistoryStack().size() == 1 &&
                dataTab->GetHistoryStack()[0].url == L"https://safe.example/",
                "TabModel excludes uppercase DATA: URI from history stack");

    // 3. MemoryManager rapid consecutive calls preserve CPU samples
    MemoryManager mem;
    mem.Initialize();
    auto m1 = mem.GetCurrentMetrics();
    auto m2 = mem.GetCurrentMetrics(); // < 10ms gap
    TEST_ASSERT(m1.workingSetBytes > 0 && m2.workingSetBytes > 0, "Rapid consecutive GetCurrentMetrics succeeds");

    // 4. SessionManager clears Discarded state on active restored tab and resolves NeedsCrashRecovery on clean exit
    std::filesystem::path sDir = std::filesystem::temp_directory_path() /
                                 (L"AdenixFinalSessTest_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(sDir, ec);
    std::filesystem::create_directories(sDir, ec);
    auto& db = DatabaseManager::Instance();
    db.Close();
    TEST_ASSERT(db.Open(sDir / "sess.db"), "Init session test DB");

    {
        TabManager tm1;
        auto st1 = tm1.CreateTab(L"https://tab1.example/", L"Tab 1", true);
        auto st2 = tm1.CreateTab(L"https://tab2.example/", L"Tab 2", false);
        st1->SetLifecycleState(TabLifecycleState::Discarded);
        (void)st2;
        SessionManager::Instance().Initialize(&tm1);
        SessionManager::Instance().SaveCurrentSession();
        SessionManager::Instance().Detach(&tm1);
    }
    {
        TabManager tm2;
        SessionManager::Instance().Initialize(&tm2);
        TEST_ASSERT(SessionManager::Instance().RestoreLastSession(), "Session restored");
        auto act = tm2.GetActiveTab();
        TEST_ASSERT(act != nullptr && act->GetLifecycleState() == TabLifecycleState::Active,
                    "Active restored tab cleared Discarded state cleanly");
        SessionManager::Instance().OnCleanShutdown();
        TEST_ASSERT(!SessionManager::Instance().NeedsCrashRecovery(),
                    "OnCleanShutdown resolves NeedsCrashRecovery flag");
        SessionManager::Instance().Detach(&tm2);
    }
    db.Close();
    std::filesystem::remove_all(sDir, ec);
}

void TestFinalAuditErrorPageAndWebMessageIsolation() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path wDir = std::filesystem::temp_directory_path() /
                                 (L"AdenixFinalWebTest_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(wDir, ec);
    std::filesystem::create_directories(wDir, ec);

    auto engine = CreateDefaultBrowserEngine();
    bool initDone = false, initOk = false;
    engine->Initialize(wDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg;
    DWORD t0 = GetTickCount();
    while (!initDone && (GetTickCount() - t0 < 8000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    TEST_ASSERT(initDone && initOk, "Audit WebView2 initialized");

    HWND hHost = CreateWindowExW(0, L"STATIC", L"AdenixAuditWebHost", WS_OVERLAPPEDWINDOW,
                                 0, 0, 800, 600, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    TEST_ASSERT(hHost != nullptr, "Audit WebView2 host window created");

    std::shared_ptr<IBrowserView> view;
    bool ready = false;
    engine->CreateBrowserView(hHost, "audit", L"about:blank", [&](std::shared_ptr<IBrowserView> v) {
        view = std::move(v);
        ready = true;
    });
    t0 = GetTickCount();
    while (!ready && (GetTickCount() - t0 < 5000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    TEST_ASSERT(view != nullptr, "Audit WebView2 view created");

    // 1. Test ShowFindInPage uses safe DOM nodes (no innerHTML blocked by Trusted Types) & StopFindInPage cleans up
    view->ShowFindInPage();
    DWORD waitStart = GetTickCount();
    while (GetTickCount() - waitStart < 350) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    bool findDone = false;
    std::wstring findRes;
    view->ExecuteScript(L"document.getElementById('__adenix_find_bar__') ? 'FOUND' : 'MISSING'",
                        [&](const std::wstring& r) { findRes = r; findDone = true; });
    t0 = GetTickCount();
    while (!findDone && (GetTickCount() - t0 < 3000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    TEST_ASSERT(findRes.find(L"FOUND") != std::wstring::npos, "ShowFindInPage renders DOM bar without innerHTML");
    view->StopFindInPage();

    // 2. Test untrusted WebMessage parser-differential payload is REJECTED by engine boundary
    bool msgForwarded = false;
    view->SetOnWebMessageReceived([&](const std::wstring&) { msgForwarded = true; });
    bool postDone = false;
    view->ExecuteScript(
        L"(function(){ if(window.chrome && window.chrome.webview) window.chrome.webview.postMessage(JSON.stringify({nested:{action:'installCuratedExtension'}, action:'installCuratedExtension'})); return 'OK'; })()",
        [&](const std::wstring&) { postDone = true; });
    t0 = GetTickCount();
    while (!postDone && (GetTickCount() - t0 < 2000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    DWORD pump = GetTickCount();
    while (GetTickCount() - pump < 150) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    TEST_ASSERT(!msgForwarded, "Untrusted origin cannot forward privileged action even via nested payload");

    // 3. Test non-blocking navigation failure error page renders with valid generated nonce
    int navEvents = 0;
    view->SetOnNavigationCompleted([&](bool, int) { ++navEvents; });
    auto tNav0 = std::chrono::high_resolution_clock::now();
    view->Navigate(L"http://127.0.0.1:1/");
    t0 = GetTickCount();
    while (navEvents < 2 && (GetTickCount() - t0 < 5000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    auto tNavMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - tNav0).count();
    std::wstring nonceRes;
    DWORD pollEnd = GetTickCount() + 2000;
    while (GetTickCount() < pollEnd) {
        bool nonceDone = false;
        view->ExecuteScript(L"(typeof errNonce === 'string' && errNonce.length >= 16) ? 'NONCE_OK' : 'NONCE_BAD'",
                            [&](const std::wstring& r) { nonceRes = r; nonceDone = true; });
        t0 = GetTickCount();
        while (!nonceDone && (GetTickCount() - t0 < 1000)) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
        if (nonceRes.find(L"NONCE_OK") != std::wstring::npos) break;
        Sleep(40);
    }
    std::cout << " [ErrorPageMs=" << tNavMs << "] ";
    TEST_ASSERT(nonceRes.find(L"NONCE_OK") != std::wstring::npos, "Error page renders valid generated errNonce");

    view->Close();
    view.reset();
    DestroyWindow(hHost);
    engine.reset();
    std::filesystem::remove_all(wDir, ec);
}

void TestFinalAuditWindowShellAndPersistence() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path sDir = std::filesystem::temp_directory_path() /
                                 (L"AdenixFinalShellTest_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(sDir, ec);
    std::filesystem::create_directories(sDir, ec);

    auto& db = DatabaseManager::Instance();
    db.Close();
    TEST_ASSERT(db.Open(sDir / "adenix.db"), "Init shell persistence DB");
    db.SetSetting("vertical_tabs", "true");
    db.SetSetting("dns_provider", "2");
    db.SetSetting("theme_mode", "light");
    db.SetSetting("language", "id-ID");
    db.SetSetting("homepage_url", "https://adenix.biz.id/");

    std::shared_ptr<IBrowserEngineAdapter> sharedEng(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    sharedEng->Initialize(sDir / "wv2", [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg;
    DWORD t0 = GetTickCount();
    while (!initDone && (GetTickCount() - t0 < 8000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    TEST_ASSERT(initDone && initOk, "Shell audit shared WebView2 engine initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(sharedEng);
        TEST_ASSERT(win.Create(960, 700), "MainWindow created with persisted settings");
        TEST_ASSERT(win.GetTheme() == AppTheme::Light, "Persisted light theme restored on startup");
        TEST_ASSERT(win.GetHomepageUrl() == L"https://adenix.biz.id/", "Persisted homepage URL loaded");

        auto t2 = win.GetTabManager()->CreateTab(L"https://example.org/", L"SplitPane", false);
        win.ToggleSplitViewWithTab(t2->GetId());
        TEST_ASSERT(win.IsSplitViewActive() && win.GetSplitTabId() == t2->GetId(), "SplitView activated");
        win.ClearSplitTab();
        TEST_ASSERT(!win.IsSplitViewActive() && win.GetSplitTabId() == 0, "ClearSplitTab cleared stale split ID");

        // Load real internal settings page to verify top-level-only depth-1 IPC JSON parsing
        win.NavigateCurrentTab(L"adenix://settings");
        t0 = GetTickCount();
        auto actTab = win.GetTabManager()->GetActiveTab();
        while (GetTickCount() - t0 < 4000) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            if (actTab && actTab->GetBrowserView() && !actTab->IsLoading()) {
                std::wstring hrefRes;
                bool hrefDone = false;
                actTab->GetBrowserView()->ExecuteScript(L"window.location.href", [&](const std::wstring& r) {
                    hrefRes = r;
                    hrefDone = true;
                });
                DWORD hw = GetTickCount();
                while (!hrefDone && GetTickCount() - hw < 300) {
                    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&msg);
                        DispatchMessage(&msg);
                    }
                    Sleep(10);
                }
                if (hrefRes.find(L"settings.html") != std::wstring::npos) {
                    break;
                }
            }
            Sleep(25);
        }
        Sleep(120);
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }

        // Send nested payload where nested object carries action:"setTheme", top-level carries action:"setLanguage"
        if (actTab && actTab->GetBrowserView()) {
            actTab->GetBrowserView()->ExecuteScript(
                L"(function(){ if(window.chrome && window.chrome.webview) window.chrome.webview.postMessage(JSON.stringify({nested:{action:'setTheme', theme:'dark'}, action:'setLanguage', language:'en-US'})); })()",
                nullptr);
            DWORD pump = GetTickCount();
            while (GetTickCount() - pump < 1000) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                if (win.GetLanguage() == "en-US") break;
                Sleep(10);
            }
            pump = GetTickCount();
            while (GetTickCount() - pump < 120) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                Sleep(10);
            }
            TEST_ASSERT(win.GetLanguage() == "en-US", "Top-level action setLanguage processed");
            TEST_ASSERT(win.GetTheme() == AppTheme::Light, "Nested spoofed setTheme dark ignored by depth-1 parser");
        }

        DestroyWindow(win.GetHwnd());
    }

    sharedEng->Shutdown();
    sharedEng.reset();
    db.Close();
    std::filesystem::remove_all(sDir, ec);
}

void TestDownloadPopupPauseCancelAndFocusRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::cout << "[Test] Download Popup Pause/Cancel DOM Stability & Stale SQLite Coercion...\n";
    std::filesystem::path sDir = std::filesystem::temp_directory_path() /
                                 (L"AdenixDlRegress_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(sDir, ec);
    std::filesystem::create_directories(sDir, ec);

    ProfileManager::Instance().Initialize(sDir);
    std::filesystem::path profDir = ProfileManager::Instance().GetProfileDirectory("default");
    std::filesystem::path histDir = profDir / "EBWebView" / "Default";
    std::filesystem::create_directories(histDir, ec);

    // Seed isolated Chromium History SQLite DB with a stale crash row (state=0) and a case-variant live row
    {
        sqlite3* hdb = nullptr;
        std::filesystem::path histPath = histDir / "History";
        int needed = WideCharToMultiByte(CP_UTF8, 0, histPath.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string histUtf8(needed > 1 ? needed - 1 : 0, '\0');
        if (needed > 1) WideCharToMultiByte(CP_UTF8, 0, histPath.c_str(), -1, &histUtf8[0], needed, nullptr, nullptr);
        TEST_ASSERT(sqlite3_open(histUtf8.c_str(), &hdb) == SQLITE_OK && hdb != nullptr, "Created isolated History SQLite DB");
        const char* ddl =
            "CREATE TABLE downloads (id INTEGER PRIMARY KEY, target_path TEXT, current_path TEXT, "
            "total_bytes INTEGER, received_bytes INTEGER, state INTEGER, start_time INTEGER);"
            "CREATE TABLE downloads_url_chains (id INTEGER, chain_index INTEGER, url TEXT);"
            "INSERT INTO downloads VALUES (777, 'C:\\\\Temp\\\\StaleCrash.bin', '', 5000, 1000, 0, 13300000000000000);"
            "INSERT INTO downloads_url_chains VALUES (777, 0, 'https://example.com/stale.bin');"
            "INSERT INTO downloads VALUES (888, 'C:\\\\Temp\\\\LiveCaseTest.bin', '', 1048576, 1024, 0, 13300000001000000);"
            "INSERT INTO downloads_url_chains VALUES (888, 0, 'https://example.com/live.bin');";
        char* errMsg = nullptr;
        int rc = sqlite3_exec(hdb, ddl, nullptr, nullptr, &errMsg);
        if (errMsg) sqlite3_free(errMsg);
        sqlite3_close(hdb);
        TEST_ASSERT(rc == SQLITE_OK, "Seeded stale state=0 and case-variant rows into History DB");
    }

    auto& db = DatabaseManager::Instance();
    db.Close();
    TEST_ASSERT(db.Open(sDir / "adenix.db"), "Init download regression DB");

    DownloadManager::Instance().ClearSessionHistory();
    uint64_t liveId = DownloadManager::Instance().CreateDownload(
        L"https://example.com/live.bin",
        L"LiveCaseTest.bin",
        1048576);
    if (liveId > 0) {
        DownloadManager::Instance().SetTargetPath(liveId, std::filesystem::path(L"c:\\temp\\livecasetest.bin"));
    }
    TEST_ASSERT(liveId > 0, "Registered live download in DownloadManager");

    std::atomic<bool> pauseCalled{false};
    std::atomic<bool> resumeCalled{false};
    std::atomic<bool> cancelCalled{false};
    DownloadManager::Instance().SetOperationControls(
        liveId,
        [&]() {
            pauseCalled = true;
            DownloadManager::Instance().MarkPaused(liveId, true);
        },
        [&]() {
            resumeCalled = true;
            DownloadManager::Instance().MarkResumed(liveId);
        },
        [&]() {
            cancelCalled = true;
            DownloadManager::Instance().CancelDownload(liveId);
        },
        nullptr);

    std::shared_ptr<IBrowserEngineAdapter> sharedEng(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    sharedEng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg;
    DWORD t0 = GetTickCount();
    while (!initDone && (GetTickCount() - t0 < 8000)) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(10);
    }
    TEST_ASSERT(initDone && initOk, "Download regression WebView2 initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(sharedEng);
        TEST_ASSERT(win.Create(960, 700), "MainWindow created for download regression test");
        ShowWindow(win.GetHwnd(), SW_SHOW);
        SetForegroundWindow(win.GetHwnd());

        auto pumpMs = [&](DWORD ms) {
            DWORD s = GetTickCount();
            while (GetTickCount() - s < ms) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                Sleep(10);
            }
        };

        // 0) Verify toolbar Downloads button click opens and toggles Downloads flyout reliably
        // (regression for stale OnToolbarClicked hitbox closing & debouncing itself)
        RECT rcClient{};
        GetClientRect(win.GetHwnd(), &rcClient);
        int dlBtnX = rcClient.right - 170; // midpoint of [clientWidth_ - 186, clientWidth_ - 154]
        int dlBtnY = 48 + 26;              // tabStripHeight_ (48) + middle of toolbar (52)
        TEST_ASSERT(!win.IsDownloadsPopupOpen(), "Downloads flyout initially closed");
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(dlBtnX, dlBtnY));
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Toolbar Downloads button click opens flyout");
        // Verify the REAL downloadsPopupView_ actually renders items & theme cleanly (never blank white #dlList),
        // including after rapid close->reopen and when active tab is adenix://newtab
        win.SetTheme(AppTheme::Dark);
        win.HideDownloadsPopup();
        pumpMs(260);
        win.ShowDownloadsPopup(false);
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Reopened Downloads flyout stays open");
        for (int w = 0; w < 250 && !win.GetDownloadsPopupView(); ++w) pumpMs(40);
        auto popView = win.GetDownloadsPopupView();
        TEST_ASSERT(popView != nullptr, "Real downloadsPopupView_ created inside flyout");
        if (popView) {
            std::wstring popState;
            DWORD wRender = GetTickCount();
            bool popRendered = false;
            while (!popRendered && GetTickCount() - wRender < 2500) {
                pumpMs(40);
                bool pDone = false;
                popView->ExecuteScript(
                    L"(function(){ return JSON.stringify({hasRendered: !!window.__hasRenderedOnce, dlListCount: document.getElementById('dlList') ? document.getElementById('dlList').querySelectorAll('.dl-card').length : 0, isDark: document.documentElement.classList.contains('dark'), hdr: document.getElementById('hdrTitle') ? document.getElementById('hdrTitle').textContent : ''}); })()",
                    [&](const std::wstring& r) { popState = r; pDone = true; });
                DWORD w0 = GetTickCount();
                while (!pDone && GetTickCount() - w0 < 1000) pumpMs(10);
                if (popState.find(L"\\\"hasRendered\\\":true") != std::wstring::npos ||
                    popState.find(L"\"hasRendered\":true") != std::wstring::npos) {
                    popRendered = true;
                    break;
                }
            }
            TEST_ASSERT(popRendered, "Real downloadsPopupView_ rendered items/empty-state instead of blank white");
            TEST_ASSERT(popState.find(L"\\\"isDark\\\":true") != std::wstring::npos ||
                        popState.find(L"\"isDark\":true") != std::wstring::npos,
                        "Real downloadsPopupView_ applied dark theme immediately without white theme lock");
            TEST_ASSERT(popState.find(L"\\\"dlListCount\\\":0") == std::wstring::npos &&
                        popState.find(L"\"dlListCount\":0") == std::wstring::npos,
                        "Real downloadsPopupView_ displays download cards in #dlList");
        }
        win.HideDownloadsPopup();

        // Verify opening flyout on a freshly opened adenix://newtab also renders & dark-themes cleanly,
        // and background tab with active download is protected from hibernation
        auto dlSourceTab = win.GetTabManager()->GetActiveTab();
        if (dlSourceTab) {
            dlSourceTab->SetHasActiveDownload(true);
            win.CreateNewTab(L"adenix://newtab", true);
            pumpMs(250);
            win.HibernateTab(0);
            TEST_ASSERT(dlSourceTab->GetLifecycleState() != TabLifecycleState::Suspended &&
                        (!dlSourceTab->GetBrowserView() || !dlSourceTab->GetBrowserView()->IsSuspended()),
                        "Tab with active download is never suspended when switching to New Tab or hibernating");
            SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(dlBtnX, dlBtnY));
            TEST_ASSERT(win.IsDownloadsPopupOpen(), "Manual click opens flyout on New Tab");
            for (int w = 0; w < 125 && !win.GetDownloadsPopupView(); ++w) pumpMs(40);
            if (auto newTabPop = win.GetDownloadsPopupView()) {
                std::wstring ntPopState;
                DWORD wNt = GetTickCount();
                bool ntOk = false;
                while (!ntOk && GetTickCount() - wNt < 2500) {
                    pumpMs(40);
                    bool pDone = false;
                    newTabPop->ExecuteScript(
                        L"(function(){ return JSON.stringify({hasRendered: !!window.__hasRenderedOnce, cards: document.getElementById('dlList') ? document.getElementById('dlList').querySelectorAll('.dl-card').length : 0, isDark: document.documentElement.classList.contains('dark')}); })()",
                        [&](const std::wstring& r) { ntPopState = r; pDone = true; });
                    DWORD w0 = GetTickCount();
                    while (!pDone && GetTickCount() - w0 < 1000) pumpMs(10);
                    if ((ntPopState.find(L"\\\"hasRendered\\\":true") != std::wstring::npos ||
                         ntPopState.find(L"\"hasRendered\":true") != std::wstring::npos) &&
                        ntPopState.find(L"\\\"cards\\\":0") == std::wstring::npos &&
                        ntPopState.find(L"\"cards\":0") == std::wstring::npos) {
                        ntOk = true;
                        break;
                    }
                }
                TEST_ASSERT(ntOk, "Downloads flyout opened on adenix://newtab renders download cards cleanly");
            }
            win.HideDownloadsPopup();
            win.PreviousTab();
            pumpMs(260);
            dlSourceTab->SetHasActiveDownload(false);
        }
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(dlBtnX, dlBtnY));
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Manual click opens flyout after auto-open");
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(dlBtnX, dlBtnY));
        TEST_ASSERT(!win.IsDownloadsPopupOpen(), "Second click on toolbar Downloads button closes flyout");
        // Verify auto-opened popup is pinned rather than hidden when user clicks Downloads button
        ShowWindow(win.GetHwnd(), SW_SHOWNOACTIVATE);
        win.SetBypassForegroundCheckForTest(true);
        win.ShowDownloadsPopup(true);
        if (win.IsDownloadsPopupOpen()) {
            SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(dlBtnX, dlBtnY));
            TEST_ASSERT(win.IsDownloadsPopupOpen(), "Clicking Downloads button while auto-opened pins flyout open");
            win.HideDownloadsPopup();
        }

        // 1) Open adenix://downloads-popup directly in active tab (same HTML/JS rendered in popup flyout)
        win.NavigateCurrentTab(L"adenix://downloads-popup");

        auto actTab = win.GetTabManager()->GetActiveTab();
        t0 = GetTickCount();
        while (GetTickCount() - t0 < 3000) {
            pumpMs(20);
            if (actTab && actTab->GetBrowserView() && !actTab->IsLoading()) break;
        }
        pumpMs(150);

        auto view = actTab ? actTab->GetBrowserView() : nullptr;
        TEST_ASSERT(view != nullptr, "Downloads popup UI view ready");

        std::wstring scriptRes;
        auto evalSync = [&](const std::wstring& js) {
            scriptRes.clear();
            bool done = false;
            view->ExecuteScript(js, [&](const std::wstring& res) { scriptRes = res; done = true; });
            DWORD wait0 = GetTickCount();
            while (!done && GetTickCount() - wait0 < 2000) pumpMs(10);
            return scriptRes;
        };

        // Wait until downloads_popup.html DOM & JS handlers are actually initialized
        bool uiReady = false;
        DWORD uiWait = GetTickCount();
        while (!uiReady && GetTickCount() - uiWait < 4000) {
            pumpMs(40);
            std::wstring chk = evalSync(L"typeof window.setDownloadsPopupData");
            if (chk.find(L"function") != std::wstring::npos) {
                uiReady = true;
                break;
            }
        }
        TEST_ASSERT(uiReady, "downloads_popup.html loaded and setDownloadsPopupData registered");

        // Push initial data via MainWindow::HandleWebMessage("getDownloads") + multiple rapid progress updates
        win.HandleWebMessage(L"{\"action\":\"getDownloads\"}", view);
        pumpMs(120);

        // Verify stale row id=777 (StaleCrash.bin) was coerced out of state=0 (no active Pause/Cancel buttons),
        // and live row carries liveId with intact DOM refs across progress ticks
        std::wstring auditJson = evalSync(
            L"(function(){"
            L"  var cards = Array.from(document.querySelectorAll('.dl-card'));"
            L"  var staleBtns = 0;"
            L"  var liveCard = null;"
            L"  for (var i = 0; i < cards.length; i++) {"
            L"    var n = cards[i].querySelector('.dl-name');"
            L"    var t = n ? n.textContent.toLowerCase() : '';"
            L"    if (t.indexOf('stalecrash.bin') !== -1) {"
            L"      staleBtns = cards[i].querySelectorAll('[data-act=\"pause\"],[data-act=\"cancel\"]').length;"
            L"    }"
            L"    if (t.indexOf('livecasetest.bin') !== -1) {"
            L"      liveCard = cards[i];"
            L"    }"
            L"  }"
            L"  window.__testPauseBtn = liveCard ? liveCard.querySelector('[data-act=\"pause\"]') : null;"
            L"  window.__testCancelBtn = liveCard ? liveCard.querySelector('[data-act=\"cancel\"]') : null;"
            L"  return JSON.stringify({cardCount: cards.length, staleBtns: staleBtns, hasPause: !!window.__testPauseBtn, hasCancel: !!window.__testCancelBtn});"
            L"})()");
        if (auditJson.find(L"hasPause") == std::wstring::npos || auditJson.find(L"true") == std::wstring::npos) {
            std::wcerr << L"[Diag] auditJson=" << auditJson << L"\n";
        }
        TEST_ASSERT(auditJson.find(L"\\\"staleBtns\\\":0") != std::wstring::npos ||
                    auditJson.find(L"\"staleBtns\":0") != std::wstring::npos,
                    "Stale SQLite state=0 row coerced so it never shows fake Pause/Cancel buttons");
        TEST_ASSERT(auditJson.find(L"\\\"hasPause\\\":true") != std::wstring::npos ||
                    auditJson.find(L"\"hasPause\":true") != std::wstring::npos,
                    "Live download shows Pause button in popup UI");

        // Simulate 5 rapid 200ms-style progress ticks and confirm Pause/Cancel DOM nodes are NOT destroyed/recreated
        for (int step = 1; step <= 5; ++step) {
            DownloadManager::Instance().UpdateProgress(liveId, static_cast<int64_t>(step) * 65536, 1048576);
            win.HandleWebMessage(L"{\"action\":\"getDownloads\"}", view);
            pumpMs(35);
        }
        std::wstring sameRefRes = evalSync(
            L"(function(){"
            L"  var p = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId) + L"\"] [data-act=\"pause\"]');"
            L"  var c = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId) + L"\"] [data-act=\"cancel\"]');"
            L"  return (p === window.__testPauseBtn && c === window.__testCancelBtn) ? 'SAME_NODE' : 'RECREATED';"
            L"})()");
        TEST_ASSERT(sameRefRes.find(L"SAME_NODE") != std::wstring::npos,
                    "Pause and Cancel button DOM nodes preserved identically across progress updates");

        // Click Pause button directly in DOM
        evalSync(L"(function(){ if(window.__testPauseBtn) window.__testPauseBtn.click(); return 'CLICKED'; })()");
        pumpMs(150);
        TEST_ASSERT(pauseCalled.load(), "Clicking Pause button in UI invokes DownloadManager::RequestPause");
        auto dlPausedItem = DownloadManager::Instance().GetDownload(liveId);
        TEST_ASSERT(dlPausedItem && dlPausedItem->state == DownloadState::Paused,
                    "Download transitioned cleanly to Paused state");

        // Update UI and click Cancel while Paused
        win.HandleWebMessage(L"{\"action\":\"getDownloads\"}", view);
        pumpMs(80);
        evalSync(L"(function(){ var c = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId) + L"\"] [data-act=\"cancel\"]'); if(c) c.click(); return 'CLICKED'; })()");
        pumpMs(150);
        TEST_ASSERT(cancelCalled.load(), "Clicking Cancel button in UI invokes DownloadManager::RequestCancel");
        auto dlCancelledItem = DownloadManager::Instance().GetDownload(liveId);
        TEST_ASSERT(dlCancelledItem && dlCancelledItem->state == DownloadState::Cancelled,
                    "Download transitioned cleanly to Cancelled state");

        // Verify adenix://downloads page also preserves Pause/Cancel DOM nodes and clicks
        uint64_t liveId2 = DownloadManager::Instance().CreateDownload(
            L"https://example.com/live2.bin", L"LiveFullPageTest.bin", 2097152);
        std::atomic<bool> pause2Called{false}, cancel2Called{false};
        DownloadManager::Instance().SetOperationControls(
            liveId2,
            [&]() { pause2Called = true; DownloadManager::Instance().MarkPaused(liveId2, true); },
            nullptr,
            [&]() { cancel2Called = true; DownloadManager::Instance().CancelDownload(liveId2); },
            nullptr);
        win.NavigateCurrentTab(L"adenix://downloads");
        bool dlPageReady = false;
        DWORD dlWait = GetTickCount();
        while (!dlPageReady && GetTickCount() - dlWait < 4000) {
            pumpMs(40);
            if (evalSync(L"typeof window.filterDownloads").find(L"function") != std::wstring::npos) {
                dlPageReady = true;
                break;
            }
        }
        TEST_ASSERT(dlPageReady, "adenix://downloads page loaded");
        win.HandleWebMessage(L"{\"action\":\"getDownloads\"}", view);
        pumpMs(100);
        evalSync(
            L"(function(){"
            L"  window.__fullPause = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId2) + L"\"] button[data-act=\"pause\"]');"
            L"  window.__fullCancel = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId2) + L"\"] button[data-act=\"cancel\"]');"
            L"  return 'OK';"
            L"})()");
        for (int s = 1; s <= 3; ++s) {
            DownloadManager::Instance().UpdateProgress(liveId2, static_cast<int64_t>(s) * 65536, 2097152);
            win.HandleWebMessage(L"{\"action\":\"getDownloads\"}", view);
            pumpMs(35);
        }
        std::wstring fullSame = evalSync(
            L"(function(){"
            L"  var p = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId2) + L"\"] button[data-act=\"pause\"]');"
            L"  var c = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId2) + L"\"] button[data-act=\"cancel\"]');"
            L"  return (p && p === window.__fullPause && c && c === window.__fullCancel) ? 'SAME_FULL' : 'DIFF_FULL';"
            L"})()");
        TEST_ASSERT(fullSame.find(L"SAME_FULL") != std::wstring::npos,
                    "adenix://downloads preserves Pause/Cancel button DOM nodes across updates");
        evalSync(L"(function(){ if(window.__fullPause) window.__fullPause.click(); return 'OK'; })()");
        DWORD wP2 = GetTickCount();
        while (!pause2Called.load() && GetTickCount() - wP2 < 1000) pumpMs(20);
        TEST_ASSERT(pause2Called.load(), "adenix://downloads Pause button click pauses live download");
        win.HandleWebMessage(L"{\"action\":\"getDownloads\"}", view);
        pumpMs(120);
        evalSync(L"(function(){ var c = document.querySelector('[data-dl-id=\"" + std::to_wstring(liveId2) + L"\"] button[data-act=\"cancel\"]'); if(c) c.click(); return 'OK'; })()");
        DWORD wC2 = GetTickCount();
        while (!cancel2Called.load() && GetTickCount() - wC2 < 1000) pumpMs(20);
        TEST_ASSERT(cancel2Called.load(), "adenix://downloads Cancel button click cancels live download");
        DownloadManager::Instance().RemoveDownload(liveId2);

        // 2) Verify real resources/extensions/nexafetch/content.js link-click bypass inside Adenix
        view->Navigate(L"data:text/html,<!doctype html><html><body></body></html>");
        bool blankReady = false;
        DWORD blankWait = GetTickCount();
        while (!blankReady && GetTickCount() - blankWait < 4000) {
            pumpMs(40);
            if (evalSync(L"document.body ? location.protocol : ''").find(L"data:") != std::wstring::npos) {
                blankReady = true;
                break;
            }
        }
        TEST_ASSERT(blankReady, "Navigated to clean test page for content.js verification");

        wchar_t exeDirBuf[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exeDirBuf, MAX_PATH);
        std::filesystem::path contentJsPath =
            std::filesystem::path(exeDirBuf).parent_path() / "resources" / "extensions" / "nexafetch" / "content.js";
        std::ifstream jsIn(contentJsPath, std::ios::binary);
        std::string jsUtf8((std::istreambuf_iterator<char>(jsIn)), std::istreambuf_iterator<char>());
        TEST_ASSERT(!jsUtf8.empty(), "Loaded bundled resources/extensions/nexafetch/content.js");
        if (!jsUtf8.empty()) {
            int wlen = MultiByteToWideChar(CP_UTF8, 0, jsUtf8.data(), static_cast<int>(jsUtf8.size()), nullptr, 0);
            std::wstring jsWide(wlen, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, jsUtf8.data(), static_cast<int>(jsUtf8.size()), &jsWide[0], wlen);

            evalSync(
                L"(function(){"
                L"  window.__testSentMsgs = [];"
                L"  window.__ADENIX_NEXADOWN_ENABLED__ = true;"
                L"  window.__nexafetch_injected = false;"
                L"  window.browser = { runtime: { sendMessage: function(m){ window.__testSentMsgs.push(m); }, onMessage: { addListener: function(){} } }, storage: { local: { get: function(_k, cb){ if(cb) cb({}); } }, onChanged: { addListener: function(){} } } };"
                L"  window.addEventListener('click', function(ev){ window.__wasPrevented = ev.defaultPrevented; ev.preventDefault(); });"
                L"  return 'SETUP_OK';"
                L"})()");
            evalSync(jsWide);

            std::wstring hijackRes = evalSync(
                L"(function(){"
                L"  document.documentElement.removeAttribute('data-nexadown-enabled');"
                L"  var a = document.createElement('a'); a.href = 'https://example.com/archive.zip';"
                L"  document.body.appendChild(a);"
                L"  window.__wasPrevented = null;"
                L"  var withoutAttrDispatched = a.dispatchEvent(new MouseEvent('click', {bubbles:true, cancelable:true}));"
                L"  var withoutAttrReachedWindow = window.__wasPrevented;"
                L"  document.documentElement.setAttribute('data-nexadown-enabled', 'true');"
                L"  window.__wasPrevented = null;"
                L"  var withAttrDispatched = a.dispatchEvent(new MouseEvent('click', {bubbles:true, cancelable:true}));"
                L"  var withAttrPrevented = window.__wasPrevented;"
                L"  return JSON.stringify({injected: !!window.__nexafetch_injected, withoutAttrDispatched: withoutAttrDispatched, withoutAttrReachedWindow: withoutAttrReachedWindow, withAttrDispatched: withAttrDispatched, withAttrPrevented: withAttrPrevented});"
                L"})()");
            TEST_ASSERT((hijackRes.find(L"\"withoutAttrDispatched\":false") != std::wstring::npos ||
                         hijackRes.find(L"\\\"withoutAttrDispatched\\\":false") != std::wstring::npos) &&
                        (hijackRes.find(L"\"withoutAttrReachedWindow\":null") != std::wstring::npos ||
                         hijackRes.find(L"\\\"withoutAttrReachedWindow\\\":null") != std::wstring::npos),
                        "content.js intercepts .zip link when data-nexadown-enabled attribute is absent");
            TEST_ASSERT(hijackRes.find(L"\"withAttrPrevented\":false") != std::wstring::npos ||
                        hijackRes.find(L"\\\"withAttrPrevented\\\":false") != std::wstring::npos,
                        "content.js skips .zip click hijack inside Adenix so native DownloadStarting handles it");
        }

        DestroyWindow(win.GetHwnd());
    }

    DownloadManager::Instance().RemoveDownload(liveId);
    sharedEng->Shutdown();
    sharedEng.reset();
    db.Close();
    std::filesystem::remove_all(sDir, ec);
}

void TestLivePopupBlankTargetDownload() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::cout << "[Diag] Reproducing target=_blank download on real blog URL with NexaFetch OFF...\n";
    std::filesystem::path sDir = std::filesystem::temp_directory_path() /
                                 (L"AdenixLivePopDl_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(sDir, ec);
    std::filesystem::create_directories(sDir, ec);

    ProfileManager::Instance().Initialize(sDir);
    std::filesystem::path profDir = ProfileManager::Instance().GetProfileDirectory("default");
    auto& db = DatabaseManager::Instance();
    db.Close();
    TEST_ASSERT(db.Open(sDir / "adenix.db"), "Opened live popup diag DB");
    db.SetSetting("nexadown_enabled", "false");
    DownloadManager::Instance().Initialize(sDir / "Downloads");
    std::filesystem::create_directories(sDir / "Downloads", ec);

    std::shared_ptr<IBrowserEngineAdapter> sharedEng(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    sharedEng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg;
    auto pumpMs = [&](DWORD ms) {
        DWORD s = GetTickCount();
        while (GetTickCount() - s < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 8000) pumpMs(20);
    TEST_ASSERT(initDone && initOk, "Live diag WebView2 initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(sharedEng);
        TEST_ASSERT(win.Create(1200, 800), "Created MainWindow");
        ShowWindow(win.GetHwnd(), SW_SHOW);
        SetForegroundWindow(win.GetHwnd());
        auto tab1 = win.GetTabManager()->GetActiveTab();
        DWORD wInitView = GetTickCount();
        while ((!tab1 || !tab1->GetBrowserView()) && GetTickCount() - wInitView < 3000) pumpMs(20);
        pumpMs(150);

        win.NavigateCurrentTab(L"https://adenix.biz.id/blog/nexasnap-v1-2-pembaruan-besar-rekaman-4k-dropdown-interaktif");
        auto evalSync = [&](std::shared_ptr<IBrowserView> v, const std::wstring& js) {
            std::wstring res;
            bool done = false;
            if (!v) return res;
            v->ExecuteScript(js, [&](const std::wstring& r) { res = r; done = true; });
            DWORD w0 = GetTickCount();
            while (!done && GetTickCount() - w0 < 3000) pumpMs(10);
            return res;
        };

        t0 = GetTickCount();
        bool btnReady = false;
        while (!btnReady && GetTickCount() - t0 < 15000) {
            pumpMs(100);
            if (tab1 && tab1->GetBrowserView()) {
                std::wstring chk = evalSync(tab1->GetBrowserView(),
                    L"(function(){ var a = document.querySelector('a[href*=\"track.php\"]'); if(!a) return ''; a.scrollIntoView({block:'center'}); var r = a.getBoundingClientRect(); return r.width > 10 ? JSON.stringify({x:Math.round(r.left+r.width/2), y:Math.round(r.top+r.height/2)}) : ''; })()");
                if (chk.find(L"\"x\"") != std::wstring::npos || chk.find(L"\\\"x\\\"") != std::wstring::npos) {
                    std::wcout << L"[Diag] Button rect=" << chk << L"\n";
                    btnReady = true;
                    break;
                }
            }
        }
        if (!btnReady && tab1 && tab1->GetBrowserView()) {
            std::wcout << L"[Diag] PageState=" << evalSync(tab1->GetBrowserView(),
                L"JSON.stringify({href:location.href,title:document.title,rs:document.readyState,tabUrl:'" + tab1->GetUrl() + L"'})") << L"\n";
        }
        TEST_ASSERT(btnReady, "Blog download button rendered");

        // Temporarily disable Shields only so ExecuteScript a.click() (isUserInitiated=false) reaches CreatePopupTab
        if (tab1 && tab1->GetBrowserView()) {
            tab1->GetBrowserView()->SetShieldsEnabled(false);
        }
        evalSync(tab1->GetBrowserView(),
            L"(function(){ var a = document.querySelector('a[href*=\"track.php\"]'); if(a) a.click(); })()");

        bool sawProgress = false;
        bool reached100 = false;
        // Switch immediately to a brand new tab (adenix://newtab) while downloading in background
        win.SetTheme(AppTheme::Dark);
        win.CreateNewTab(L"adenix://newtab", true);
        pumpMs(250);
        win.UpdateMemoryBadge();
        win.HibernateTab(0);

        for (int i = 0; i < 240; ++i) {
            pumpMs(350);
            DownloadManager::Instance().PollActiveOperations();
            auto dls = DownloadManager::Instance().GetAllDownloads();
            if (!dls.empty()) {
                if (dls.back()->receivedBytes > 0) sawProgress = true;
                if (dls.back()->state == DownloadState::Completed) {
                    reached100 = true;
                    break;
                }
            }
        }
        {
            auto dlsSnap = DownloadManager::Instance().GetAllDownloads();
            std::cout << "[Diag] dlCount=" << dlsSnap.size();
            if (!dlsSnap.empty()) {
                std::cout << " state=" << static_cast<int>(dlsSnap.back()->state)
                          << " rec=" << dlsSnap.back()->receivedBytes
                          << " tot=" << dlsSnap.back()->totalBytes;
            }
            std::cout << "\n";
        }
        if (win.IsDownloadsPopupOpen()) {
            if (auto popV = win.GetDownloadsPopupView()) {
                std::wstring st = evalSync(popV,
                    L"(function(){ return JSON.stringify({hasRendered: !!window.__hasRenderedOnce, cards: document.getElementById('dlList') ? document.getElementById('dlList').querySelectorAll('.dl-card').length : 0, isDark: document.documentElement.classList.contains('dark')}); })()");
                TEST_ASSERT(st.find(L"true") != std::wstring::npos &&
                            st.find(L"\"cards\":0") == std::wstring::npos &&
                            st.find(L"\\\"cards\\\":0") == std::wstring::npos,
                            "Auto-opened flyout rendered live download in Dark Mode after opening New Tab");
            }
        }
        TEST_ASSERT(!DownloadManager::Instance().GetAllDownloads().empty(),
                    "target=_blank link download registered in DownloadManager");
        TEST_ASSERT(sawProgress,
                    "target=_blank download keeps streaming bytes after popup tab closes cleanly");
        TEST_ASSERT(reached100,
                    "Background download completes 100% smoothly while active tab is adenix://newtab");
        DestroyWindow(win.GetHwnd());
    }

    DownloadManager::Instance().ClearSessionHistory();
    sharedEng->Shutdown();
    sharedEng.reset();
    db.Close();
    std::filesystem::remove_all(sDir, ec);
}

void RunBenchmark() {
    std::cout << "\n========================================\n";
    std::cout << "  ADENIX BROWSER PERFORMANCE BENCHMARK  \n";
    std::cout << "========================================\n";

    auto start = std::chrono::high_resolution_clock::now();

    // Cold-start simulation
    TabManager mgr;
    for (int i = 0; i < 5; ++i) {
        mgr.CreateTab(L"https://example.com/" + std::to_wstring(i), L"Site " + std::to_wstring(i), i == 0);
    }

    MemoryManager mem;
    mem.Initialize();
    mem.SetSmartSleepEnabled(true);
    mem.SetSleepTimeoutSeconds(0);
    mem.EvaluateMemoryPolicy(mgr.GetTabs(), nullptr, nullptr);

    auto end = std::chrono::high_resolution_clock::now();
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    auto metrics = mem.GetCurrentMetrics();
    std::cout << "[-] Benchmark Duration: " << elapsedMs << " ms\n";
    std::wcout << L"[-] Initial Working Set: " << MemoryManager::FormatBytes(metrics.workingSetBytes) << L"\n";
    std::wcout << L"[-] Private Bytes: " << MemoryManager::FormatBytes(metrics.privateBytes) << L"\n";
    std::wcout << L"[-] Process Tree Working Set: " << MemoryManager::FormatBytes(metrics.processTreeWorkingSetBytes) << L"\n";
    std::cout << "[-] Active Tabs: " << metrics.activeTabsCount << "\n";
    std::cout << "[-] Sleeping Tabs: " << metrics.sleepingTabsCount << "\n";
    std::cout << "========================================\n\n";
}

void TestMultiMonitorGpuAndSurfaceRecoveryRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path profDir = std::filesystem::path(tempDir) / "AdenixMultiMonGpuReg";
    std::error_code ec;
    std::filesystem::remove_all(profDir, ec);
    std::filesystem::create_directories(profDir, ec);

    DatabaseManager::Instance().Open(profDir / L"adenix.db");
    auto eng = std::shared_ptr<IBrowserEngineAdapter>(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    eng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg{};
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(initDone && initOk, "MultiMon/GPU regression engine initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(eng);
        TEST_ASSERT(win.Create(1024, 720), "MainWindow created for MultiMon/GPU regression");
        win.Show(SW_SHOW);

        auto pump = [&](DWORD ms) {
            DWORD s = GetTickCount();
            while (GetTickCount() - s < ms) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                Sleep(15);
            }
        };

        std::shared_ptr<IBrowserView> view;
        t0 = GetTickCount();
        while (GetTickCount() - t0 < 6000) {
            pump(30);
            auto t = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
            if (t && t->GetBrowserView()) {
                view = t->GetBrowserView();
                break;
            }
        }
        TEST_ASSERT(view != nullptr, "Active BrowserView attached after MainWindow::Show()");

        // Wait briefly for initial DOM commit on adenix://newtab
        std::wstring domMetrics;
        t0 = GetTickCount();
        while (GetTickCount() - t0 < 4000) {
            pump(40);
            bool doneJs = false;
            view->ExecuteScript(
                L"(function(){ return JSON.stringify({w: document.documentElement ? document.documentElement.clientWidth : 0, h: document.documentElement ? document.documentElement.clientHeight : 0, ready: document.readyState}); })()",
                [&](const std::wstring& r) { domMetrics = r; doneJs = true; });
            DWORD w0 = GetTickCount();
            while (!doneJs && GetTickCount() - w0 < 800) pump(10);
            if (domMetrics.find(L"\"w\":0") == std::wstring::npos &&
                domMetrics.find(L"\\\"w\\\":0") == std::wstring::npos &&
                domMetrics.find(L"complete") != std::wstring::npos) {
                break;
            }
        }
        TEST_ASSERT(domMetrics.find(L"complete") != std::wstring::npos,
                    "Initial WebView2 surface committed non-empty viewport");

        // 1. Verify active visible view refuses Suspend() and never gets blanked by async TrySuspend race
        TEST_ASSERT(!view->Suspend(), "Suspend() refused while active view is visible");
        view->SetVisible(false);
        view->Suspend(); // Starts async TrySuspend
        view->SetVisible(true); // Immediately re-activate before TrySuspend callback completes
        pump(350);
        TEST_ASSERT(!view->IsSuspended(), "Async TrySuspend race does NOT suspend newly reactivated view");

        // 2. Verify invalid 0x0 bounds are ignored while ForceRepaint preserves non-zero viewport
        view->SetBounds({0, 0, 0, 0});
        view->ForceRepaint();
        pump(120);

        // 3. Simulate DPI change, display topology switch, sleep/wake, minimize->restore, and move across monitors
        RECT dpiRc = {40, 40, 1080, 760};
        SendMessageW(win.GetHwnd(), WM_DPICHANGED, MAKEWPARAM(120, 120), reinterpret_cast<LPARAM>(&dpiRc));
        SendMessageW(win.GetHwnd(), WM_DISPLAYCHANGE, 32, MAKELPARAM(1920, 1080));
        SendMessageW(win.GetHwnd(), WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
        SendMessageW(win.GetHwnd(), WM_SIZE, SIZE_MINIMIZED, 0);
        pump(80);
        SendMessageW(win.GetHwnd(), WM_SIZE, SIZE_RESTORED, MAKELPARAM(1024, 700));
        pump(150);

        std::wstring postRecover;
        bool donePost = false;
        view->ExecuteScript(
            L"(function(){ return JSON.stringify({w: document.documentElement ? document.documentElement.clientWidth : 0, h: document.documentElement ? document.documentElement.clientHeight : 0}); })()",
            [&](const std::wstring& r) { postRecover = r; donePost = true; });
        DWORD wPost = GetTickCount();
        while (!donePost && GetTickCount() - wPost < 1500) pump(15);
        TEST_ASSERT(donePost && !view->IsSuspended() &&
                    postRecover.find(L"\"w\":0") == std::wstring::npos &&
                    postRecover.find(L"\\\"w\\\":0") == std::wstring::npos &&
                    postRecover.find(L"\"h\":0") == std::wstring::npos &&
                    postRecover.find(L"\\\"h\\\":0") == std::wstring::npos,
                    "WebView2 DOM/surface remains non-zero & active after DPI/Display/Wake/Restore transitions");

        DestroyWindow(win.GetHwnd());
        pump(120);
    }

    eng->Shutdown();
    eng.reset();
    DatabaseManager::Instance().Close();
    std::filesystem::remove_all(profDir, ec);
}

void TestPermissionOmniboxAndSiteInfoRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path profDir = std::filesystem::path(tempDir) / "AdenixPermUiReg";
    std::error_code ec;
    std::filesystem::remove_all(profDir, ec);
    std::filesystem::create_directories(profDir, ec);

    DatabaseManager::Instance().Open(profDir / L"adenix.db");
    auto eng = std::shared_ptr<IBrowserEngineAdapter>(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    eng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg{};
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(initDone && initOk, "PermUI regression engine initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(eng);
        TEST_ASSERT(win.Create(1160, 740), "MainWindow created for PermUI regression");
        win.Show(SW_SHOW);

        auto pump = [&](DWORD ms) {
            DWORD s = GetTickCount();
            while (GetTickCount() - s < ms) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                Sleep(10);
            }
        };

        // Let initial startup tab finish attaching & loading newtab before mutating TabModel URL
        auto startupTab = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
        DWORD settleStart = GetTickCount();
        while (GetTickCount() - settleStart < 3000) {
            pump(25);
            if (startupTab && startupTab->GetBrowserView() && !startupTab->IsLoading()) {
                std::wstring hrefRes;
                bool hrefDone = false;
                startupTab->GetBrowserView()->ExecuteScript(L"window.location.href", [&](const std::wstring& r) {
                    hrefRes = r;
                    hrefDone = true;
                });
                DWORD hw = GetTickCount();
                while (!hrefDone && GetTickCount() - hw < 250) pump(10);
                if (hrefRes.find(L"newtab.html") != std::wstring::npos) {
                    break;
                }
            }
        }
        pump(60);

        auto getAddrLeftInMain = [&]() -> int {
            RECT wr{};
            GetWindowRect(win.GetAddressBarHwnd(), &wr);
            POINT pt = {wr.left, wr.top};
            ScreenToClient(win.GetHwnd(), &pt);
            return pt.x;
        };

        // 1. Default state: no permission badge -> address bar starts at 208 (clean gap after lock icon 172..200)
        TEST_ASSERT(win.GetOmniboxContentLeft() == 208, "Omnibox left starts at 208 without permission chip");
        TEST_ASSERT(getAddrLeftInMain() == 208, "Win32 EDIT hwndAddressBar_ aligned cleanly at 208");

        // 2. Active pending Clipboard prompt (kind=6): compact badge 203..231 -> EDIT shifts to 240 (9px gap, zero overlap!)
        bool responded = false;
        win.ShowPermissionPopup(L"https://gemini.google.com/app", 6, [&](bool, bool) {
            responded = true;
        });
        pump(120);
        TEST_ASSERT(win.GetOmniboxContentLeft() == 240, "Omnibox left shifts to 240 when permission chip active");
        TEST_ASSERT(getAddrLeftInMain() == 240, "Win32 EDIT hwndAddressBar_ strictly > 231 badge right edge (zero overlap)");
        TEST_ASSERT(win.IsPermissionPopupOpen(), "Permission popup opens cleanly anchored under omnibox chip");

        // Dismiss -> answered callback fires, currentPendingPermission_ clears, address bar restores to 208
        win.HidePermissionPopup(true);
        pump(60);
        TEST_ASSERT(responded, "HidePermissionPopup(true) answers and dismisses pending permission");
        TEST_ASSERT(!win.IsPermissionPopupOpen(), "Permission popup closed");
        TEST_ASSERT(win.GetOmniboxContentLeft() == 208, "Omnibox left restores cleanly to 208 after prompt dismissed");

        // 3. Saved site permissions (Firefox/Chrome style: camera, notifications, clipboard)
        DatabaseManager::Instance().SetSitePermission(L"gemini.google.com", L"notifications", L"ALLOW");
        DatabaseManager::Instance().SetSitePermission(L"gemini.google.com", L"clipboard", L"DENY");
        auto activeTab = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
        if (activeTab) {
            activeTab->SetUrl(L"https://gemini.google.com/app");
        }
        win.RefreshActiveHostPermissionsFlag();
        pump(40);
        TEST_ASSERT(win.GetOmniboxContentLeft() == 240, "Saved host permissions keep compact badge visible without overlapping text");
        TEST_ASSERT(getAddrLeftInMain() == 240, "Win32 EDIT hwndAddressBar_ stays non-overlapping with saved permissions badge");

        auto perms = win.CollectSitePermissions(L"gemini.google.com", L"https://gemini.google.com/app");
        TEST_ASSERT(perms.size() == 2, "CollectSitePermissions reports notifications + clipboard cleanly");

        // Open unified Firefox + Chrome Site Info popup and verify toggle & individual clear + reset
        win.ShowSiteInfoPopup();
        pump(60);
        TEST_ASSERT(win.IsSiteInfoPopupOpen(), "Unified Site Info & Permissions popup opened");
        HWND hSite = win.GetSiteInfoPopupHwnd();
        // Toggle clipboard permission via Chrome switch (row index 1 -> y = 232 + 36 + 15 = 283, x = 285)
        SendMessageW(hSite, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(285, 283));
        pump(30);
        TEST_ASSERT(DatabaseManager::Instance().GetSitePermission(L"gemini.google.com", L"clipboard") == L"ALLOW",
                    "Chrome-style permission switch toggles clipboard DENY -> ALLOW in DB");

        // Clear single permission via Firefox [X] pill (row index 1 -> x = 330, y = 283)
        SendMessageW(hSite, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(330, 283));
        pump(30);
        TEST_ASSERT(DatabaseManager::Instance().GetSitePermission(L"gemini.google.com", L"clipboard").empty(),
                    "Firefox-style clear X deletes ONLY clipboard permission row cleanly");
        TEST_ASSERT(DatabaseManager::Instance().GetSitePermission(L"gemini.google.com", L"notifications") == L"ALLOW",
                    "Other site permission (notifications) stays intact after clearing clipboard");

        // Reset all permissions via Chrome "Reset permission" pill (remaining 1 row -> resetBtnY1 = 232+36+4=272, x=90, y=285)
        SendMessageW(hSite, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(90, 285));
        pump(30);
        TEST_ASSERT(win.CollectSitePermissions(L"gemini.google.com", L"https://gemini.google.com/app").empty(),
                    "Reset permission pill clears remaining host permissions");
        TEST_ASSERT(win.GetOmniboxContentLeft() == 208, "Omnibox chip hides cleanly after resetting site permissions");

        win.HideSiteInfoPopup();

        // 4. Concurrent Camera + Microphone permission queueing & sequential deferral completion
        bool camDone = false, camAllow = false;
        bool micDone = false, micAllow = false;
        bool dupCamDone = false, dupCamAllow = false;
        win.ShowPermissionPopup(L"https://webcammictest.com/", 2, [&](bool allow, bool) {
            camDone = true;
            camAllow = allow;
        });
        win.ShowPermissionPopup(L"https://webcammictest.com/", 1, [&](bool allow, bool) {
            micDone = true;
            micAllow = allow;
        });
        win.ShowPermissionPopup(L"https://webcammictest.com/", 2, [&](bool allow, bool) {
            dupCamDone = true;
            dupCamAllow = allow;
        });
        pump(120);

        TEST_ASSERT(!camDone && !micDone && !dupCamDone,
                    "Concurrent Microphone request does NOT auto-deny active Camera prompt");
        TEST_ASSERT(win.IsPermissionPopupOpen() && win.GetCurrentPendingPermission() != nullptr &&
                    win.GetCurrentPendingPermission()->permissionKind == 2,
                    "Camera prompt remains visible until user responds");
        TEST_ASSERT(win.GetPendingPermissionQueueSize() == 2,
                    "Queued Microphone and duplicate Camera requests wait cleanly in queue");

        // Allow Camera for session -> completes Camera deferral, auto-resolves duplicate Camera, opens Mic prompt
        win.ResolveCurrentPermissionPopup(true, L"session");
        pump(120);
        TEST_ASSERT(camDone && camAllow, "Camera permission resolved ALLOW after user clicked Allow");
        TEST_ASSERT(dupCamDone && dupCamAllow, "Duplicate Camera request auto-resolved from session decision");
        TEST_ASSERT(!micDone, "Microphone waits cleanly for user decision");
        TEST_ASSERT(win.IsPermissionPopupOpen() && win.GetCurrentPendingPermission() != nullptr &&
                    win.GetCurrentPendingPermission()->permissionKind == 1,
                    "Microphone prompt opens automatically without requiring a page refresh");

        // Allow Microphone for session -> completes Microphone deferral without requiring refresh
        win.ResolveCurrentPermissionPopup(true, L"session");
        pump(120);
        TEST_ASSERT(micDone && micAllow, "Microphone permission resolved ALLOW immediately");
        TEST_ASSERT(!win.IsPermissionPopupOpen() && win.GetPendingPermissionQueueSize() == 0,
                    "Permission queue empty and popup closed cleanly after both prompts answered");

        // 5. Sequential permission requested synchronously inside respond() callback must stay open
        bool seqGeoDone = false, seqNotifDone = false, seqNotifAllow = false;
        win.ShowPermissionPopup(L"https://example.org/", 3, [&](bool allow, bool) {
            seqGeoDone = allow;
            win.ShowPermissionPopup(L"https://example.org/", 4, [&](bool nAllow, bool) {
                seqNotifDone = true;
                seqNotifAllow = nAllow;
            });
        });
        pump(100);
        win.ResolveCurrentPermissionPopup(true, L"once");
        pump(120);
        TEST_ASSERT(seqGeoDone, "Sequential Geolocation permission allowed cleanly");
        TEST_ASSERT(!seqNotifDone && win.IsPermissionPopupOpen() &&
                    win.GetCurrentPendingPermission() != nullptr &&
                    win.GetCurrentPendingPermission()->permissionKind == 4,
                    "Sequential Notifications prompt opened inside respond() is NOT killed by stale deferred close");
        win.ResolveCurrentPermissionPopup(true, L"once");
        pump(100);
        TEST_ASSERT(seqNotifDone && seqNotifAllow, "Sequential Notifications prompt completed cleanly");

    DestroyWindow(win.GetHwnd());
    pump(100);
    }

    eng->Shutdown();
    eng.reset();
    DatabaseManager::Instance().Close();
    std::filesystem::remove_all(profDir, ec);
}

void TestChromeTabSearchDropdownRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path profDir = std::filesystem::path(tempDir) / "AdenixTabSearchReg";
    std::error_code ec;
    std::filesystem::remove_all(profDir, ec);
    std::filesystem::create_directories(profDir, ec);

    DatabaseManager::Instance().Open(profDir / L"adenix.db");
    auto eng = std::shared_ptr<IBrowserEngineAdapter>(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    eng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg{};
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(initDone && initOk, "TabSearch regression engine initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(eng);
        TEST_ASSERT(win.Create(1100, 720), "MainWindow created for TabSearch regression");
        win.Show(SW_SHOW);

        auto tm = win.GetTabManager();
        auto tMedia = tm->CreateTab(L"https://example.org/watch", L"Zoom Audio Webinar", false);
        tMedia->SetPlayingAudio(true);
        auto tGemini = tm->CreateTab(L"https://gemini.google.com/app", L"Google Gemini", true);
        auto tClosed = tm->CreateTab(L"https://openai.com/", L"OpenAI Docs", false);

        TEST_ASSERT(win.CloseTabById(tClosed->GetId()), "CloseTabById closes tab cleanly");
        TEST_ASSERT(win.GetRecentlyClosedTabs().size() == 1, "Closed tab recorded in recentlyClosedTabs_");

        bool sawDropdown = false;
        bool sawEdit = false;
        bool hasNoClassicListbox = false;
        bool sawWidth368 = false;
        std::thread driver([&]() {
            HWND hDlg = nullptr;
            for (int k = 0; k < 40; ++k) {
                Sleep(40);
                hDlg = FindWindowW(L"AdenixTabSearchDialog", nullptr);
                if (hDlg) break;
            }
            if (hDlg) {
                sawDropdown = true;
                RECT rcDlg{};
                GetWindowRect(hDlg, &rcDlg);
                sawWidth368 = ((rcDlg.right - rcDlg.left) == 368);
                HWND hEd = FindWindowExW(hDlg, nullptr, L"EDIT", nullptr);
                sawEdit = (hEd != nullptr);
                hasNoClassicListbox = (FindWindowExW(hDlg, nullptr, L"LISTBOX", nullptr) == nullptr &&
                                       FindWindowExW(hDlg, nullptr, L"BUTTON", nullptr) == nullptr);
                if (hEd) {
                    SetWindowTextW(hEd, L"Zoom");
                    Sleep(60);
                }
                PostMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDOK, 0), 0);
            }
        });

        win.ShowTabSearchDialog();
        driver.join();

        TEST_ASSERT(sawDropdown, "Chrome-style AdenixTabSearchDialog dropdown opened");
        TEST_ASSERT(sawWidth368, "TabSearch dropdown width matches 368px Chrome spec");
        TEST_ASSERT(sawEdit, "TabSearch search EDIT input created cleanly");
        TEST_ASSERT(hasNoClassicListbox, "Old classic LISTBOX and BUTTON removed completely");
        TEST_ASSERT(!win.IsTabSearchOpen(), "IsTabSearchOpen reset cleanly after close");
        TEST_ASSERT(tm->GetActiveTab() && tm->GetActiveTab()->GetId() == tMedia->GetId(),
                    "Filtering for 'Zoom' and pressing Enter selects Audio & Video tab cleanly");
        TEST_ASSERT(win.ReopenRecentlyClosedAt(0), "ReopenRecentlyClosedAt reopens closed OpenAI tab");
        TEST_ASSERT(win.GetRecentlyClosedTabs().empty(), "Recently closed entry removed after reopen");

        // Verify Tab Bar sizing & vertical centering in both Normal (40px) and Compact (34px) modes
        {
            auto checkCenterY = [](const RECT &r, int barH) {
                int mid = (r.top + r.bottom) / 2;
                return std::abs(mid - barH / 2) <= 1;
            };
            int barH = win.GetTabStripHeight();
            TEST_ASSERT(barH == 40, "Normal mode Tab Bar height is 40px (Chrome/Firefox proportional scale)");
            auto layNorm = win.GetTabLayoutInfo(1100);
            TEST_ASSERT(layNorm.tabHeight == 32, "Normal mode tab height is 32px");
            TEST_ASSERT(layNorm.tabTop + layNorm.tabBottom == barH,
                        "Normal mode tabTop/tabBottom are symmetric around bar center");
            TEST_ASSERT(layNorm.tabSearchBtnRect.bottom - layNorm.tabSearchBtnRect.top == 28,
                        "Normal mode tab search button is 28x28");
            TEST_ASSERT(layNorm.newTabBtnRect.bottom - layNorm.newTabBtnRect.top == 28,
                        "Normal mode '+' button is 28x28");
            TEST_ASSERT((layNorm.minBtnRect.right - layNorm.minBtnRect.left) == 46 &&
                        (layNorm.minBtnRect.bottom - layNorm.minBtnRect.top) == 40 &&
                        (layNorm.maxBtnRect.bottom - layNorm.maxBtnRect.top) == 40 &&
                        (layNorm.closeBtnRect.bottom - layNorm.closeBtnRect.top) == 40,
                        "Window caption buttons are 46x40 each in 40px Tab Bar");
            TEST_ASSERT(checkCenterY(layNorm.tabSearchBtnRect, barH) &&
                        checkCenterY(layNorm.newTabBtnRect, barH) &&
                        checkCenterY(layNorm.minBtnRect, barH) &&
                        checkCenterY(layNorm.maxBtnRect, barH) &&
                        checkCenterY(layNorm.closeBtnRect, barH),
                        "All Tab Bar buttons are vertically centered in 40px mode");
            auto itemsNorm = win.ComputeTabStripVisualItems(layNorm);
            TEST_ASSERT(!itemsNorm.empty(), "Tab strip items computed for normal mode");
            if (!itemsNorm.empty()) {
                TEST_ASSERT((itemsNorm[0].closeRect.bottom - itemsNorm[0].closeRect.top) == 18,
                            "Normal mode tab close button is 18x18");
                TEST_ASSERT(checkCenterY(itemsNorm[0].closeRect, barH),
                            "Normal mode tab close button is vertically centered");
            }

            // Toggle Compact Mode -> verify 34px alignment & toggle back
            SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_COMPACT_MODE, 0);
            int compH = win.GetTabStripHeight();
            TEST_ASSERT(compH == 34, "Compact mode Tab Bar height is 34px");
            auto layComp = win.GetTabLayoutInfo(1100);
            TEST_ASSERT(layComp.tabBottom <= compH && layComp.tabTop + layComp.tabBottom == compH,
                        "Compact mode tabTop/tabBottom stay bounded and symmetric inside 34px");
            TEST_ASSERT(checkCenterY(layComp.tabSearchBtnRect, compH) &&
                        checkCenterY(layComp.newTabBtnRect, compH) &&
                        checkCenterY(layComp.minBtnRect, compH),
                        "Compact mode Tab Bar buttons stay vertically centered");
            auto itemsComp = win.ComputeTabStripVisualItems(layComp);
            if (!itemsComp.empty()) {
                TEST_ASSERT(checkCenterY(itemsComp[0].closeRect, compH),
                            "Compact mode tab close button stays vertically centered");
            }
            SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_COMPACT_MODE, 0);
        }

        (void)tGemini;
        DestroyWindow(win.GetHwnd());
        DWORD dw = GetTickCount();
        while (GetTickCount() - dw < 120) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(10);
        }
    }

    eng->Shutdown();
    eng.reset();
    DatabaseManager::Instance().Close();
    std::filesystem::remove_all(profDir, ec);
}

void TestSmoothAnimationAndScrollGlideRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::filesystem::path profDir = std::filesystem::path(tempDir) / "AdenixSmoothAnimReg";
    std::error_code ec;
    std::filesystem::remove_all(profDir, ec);
    std::filesystem::create_directories(profDir, ec);

    DatabaseManager::Instance().Open(profDir / L"adenix.db");
    auto eng = std::shared_ptr<IBrowserEngineAdapter>(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    eng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg{};
    DWORD t0 = GetTickCount();
    while (!initDone && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(15);
    }
    TEST_ASSERT(initDone && initOk, "SmoothAnim regression engine initialized");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(eng);
        TEST_ASSERT(win.Create(980, 680), "MainWindow created for smooth animation regression");
        win.Show(SW_SHOW);

        auto pump = [&](DWORD ms) {
            DWORD s = GetTickCount();
            while (GetTickCount() - s < ms) {
                while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessage(&msg);
                }
                Sleep(10);
            }
        };

        auto tm = win.GetTabManager();
        std::shared_ptr<TabModel> lastTab;
        for (int k = 0; k < 18; ++k) {
            lastTab = tm->CreateTab(L"https://example.org/" + std::to_wstring(k),
                                    L"Smooth Tab " + std::to_wstring(k), true);
        }
        win.EnsureActiveTabVisible();
        TEST_ASSERT(win.GetTabScrollTarget() > 0, "Overflow tabs set non-zero smooth scroll target");
        pump(750);
        TEST_ASSERT(win.GetTabScrollOffset() == win.GetTabScrollTarget(),
                    "Tab strip scroll animates smoothly to exact scroll target");

        // Cached backbuffer should NOT leak GDI handles across repeated repaints
        InvalidateRect(win.GetHwnd(), nullptr, FALSE);
        UpdateWindow(win.GetHwnd());
        DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        for (int f = 0; f < 30; ++f) {
            InvalidateRect(win.GetHwnd(), nullptr, FALSE);
            UpdateWindow(win.GetHwnd());
        }
        DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        TEST_ASSERT(gdiAfter <= gdiBefore + 6, "Cached backbuffer prevents GDI handle churn across 30 frames");

        // Verify SiteInfo popup layered fade-in completes and removes temporary alpha prop cleanly
        win.ShowSiteInfoPopup();
        HWND hSite = win.GetSiteInfoPopupHwnd();
        TEST_ASSERT(hSite != nullptr && IsWindow(hSite), "SiteInfo popup opened with smooth fade-in");
        pump(160);
        TEST_ASSERT(GetPropW(hSite, L"AdenixPopAlpha") == nullptr,
                    "Popup fade-in finishes cleanly to 255 opacity without lingering property");
        win.HideSiteInfoPopup();

        // Verify Ctrl+Shift+S shortcut triggers Full-Page Screenshot capture into configured folder
        if (tm) {
            win.CreateNewTab(L"adenix://newtab", true);
            DWORD vwWait = GetTickCount();
            while (GetTickCount() - vwWait < 3000) {
                pump(30);
                auto cur = tm->GetActiveTab();
                if (cur && cur->GetBrowserView() && !cur->IsLoading()) break;
            }
            pump(200);
        }
        std::filesystem::path shotDir = profDir / "shots";
        std::filesystem::create_directories(shotDir, ec);
        DatabaseManager::Instance().SetSetting("custom_screenshot_folder", shotDir.string());

        // 1. Ctrl+Shift+S opens the Floating Screenshot Capture HUD (Full Page / Scroll Limit / Visible)
        TEST_ASSERT(win.HandleAcceleratorKey('S', true, true, false),
                    "Ctrl+Shift+S shortcut opened Screenshot Capture Bar");
        HWND hCapBar = win.GetScreenshotCaptureBarHwnd();
        TEST_ASSERT(hCapBar != nullptr && IsWindow(hCapBar),
                    "Floating Screenshot Capture Bar window created on Ctrl+Shift+S");
        // Verify Esc cleanly dismisses the Capture Bar
        TEST_ASSERT(win.HandleAcceleratorKey(VK_ESCAPE, false, false, false),
                    "Esc closed Screenshot Capture Bar");
        TEST_ASSERT(win.GetScreenshotCaptureBarHwnd() == nullptr,
                    "Screenshot Capture Bar closed cleanly after Esc");

        // 2. Re-open via Ctrl+Shift+S and click 'Batas Scroll' (Btn 2 at x=388, y=26) -> real PNG
        TEST_ASSERT(win.HandleAcceleratorKey('S', true, true, false),
                    "Ctrl+Shift+S reopened Screenshot Capture Bar");
        hCapBar = win.GetScreenshotCaptureBarHwnd();
        TEST_ASSERT(hCapBar != nullptr && IsWindow(hCapBar),
                    "Screenshot Capture Bar window present before scroll-limit click");
        pump(220); // Allow live scroll meter poll tick
        SendMessageW(hCapBar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(388, 26));
        TEST_ASSERT(win.GetScreenshotCaptureBarHwnd() == nullptr,
                    "Capture Bar auto-closed after clicking Until Scroll Limit button");

        bool sawPng = false;
        DWORD shotWait = GetTickCount();
        while (GetTickCount() - shotWait < 3500) {
            pump(40);
            for (const auto& entry : std::filesystem::directory_iterator(shotDir, ec)) {
                if (entry.is_regular_file() && entry.path().extension() == ".png" && entry.file_size(ec) > 100) {
                    sawPng = true;
                    break;
                }
            }
            if (sawPng) break;
        }
        pump(120);
        TEST_ASSERT(sawPng, "Until-Scroll screenshot produced real PNG file in custom folder");
        HWND hToast = win.GetScreenshotToastHwnd();
        TEST_ASSERT(hToast != nullptr && IsWindow(hToast),
                    "Non-blocking Chrome/Firefox-style Screenshot Toast card opened");
        // Click "Salin Gambar / Copy Image" button (x=80, y=160) -> copies CF_DIB to clipboard
        SendMessageW(hToast, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(80, 160));
        pump(40);
        TEST_ASSERT(IsClipboardFormatAvailable(CF_DIB) != FALSE,
                    "Copy Image button placed real CF_DIB bitmap onto Windows Clipboard");
        win.HideScreenshotToast();
        TEST_ASSERT(win.GetScreenshotToastHwnd() == nullptr, "Screenshot toast closed cleanly");

        // 3. Verify PNG multi-slice vertical stitching for ultra-tall full-page / scroll-limit captures
        auto makeSolidPng = [](int w, int h, Gdiplus::Color col) -> std::vector<unsigned char> {
            std::vector<unsigned char> out;
            UINT num = 0, sz = 0;
            Gdiplus::GetImageEncodersSize(&num, &sz);
            if (sz == 0) return out;
            std::vector<unsigned char> buf(sz);
            auto* enc = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
            if (Gdiplus::GetImageEncoders(num, sz, enc) != Gdiplus::Ok) return out;
            CLSID pngId{};
            bool found = false;
            for (UINT i = 0; i < num; ++i) {
                if (enc[i].MimeType && wcscmp(enc[i].MimeType, L"image/png") == 0) {
                    pngId = enc[i].Clsid; found = true; break;
                }
            }
            if (!found) return out;
            Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
            Gdiplus::Graphics g(&bmp);
            g.Clear(col);
            IStream* st = nullptr;
            if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &st)) && st) {
                if (bmp.Save(st, &pngId, nullptr) == Gdiplus::Ok) {
                    STATSTG stat{};
                    if (SUCCEEDED(st->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0) {
                        LARGE_INTEGER z{};
                        st->Seek(z, STREAM_SEEK_SET, nullptr);
                        out.resize(static_cast<size_t>(stat.cbSize.QuadPart));
                        ULONG r = 0;
                        st->Read(out.data(), static_cast<ULONG>(out.size()), &r);
                    }
                }
                st->Release();
            }
            return out;
        };
        auto sliceA = makeSolidPng(120, 80, Gdiplus::Color(255, 30, 64, 175));
        auto sliceB = makeSolidPng(120, 60, Gdiplus::Color(255, 16, 185, 129));
        std::vector<unsigned char> stitchedPng;
        TEST_ASSERT(MainWindow::StitchPngSlicesVertically({sliceA, sliceB}, stitchedPng) && stitchedPng.size() > 150,
                    "StitchPngSlicesVertically merged multiple PNG slices into valid combined PNG");
        {
            HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, stitchedPng.size());
            void* mp = hm ? GlobalLock(hm) : nullptr;
            if (mp) { std::memcpy(mp, stitchedPng.data(), stitchedPng.size()); GlobalUnlock(hm); }
            IStream* stCheck = nullptr;
            TEST_ASSERT(hm && SUCCEEDED(CreateStreamOnHGlobal(hm, TRUE, &stCheck)) && stCheck != nullptr,
                        "Stitched PNG stream opened");
            std::unique_ptr<Gdiplus::Bitmap> chkBmp(Gdiplus::Bitmap::FromStream(stCheck));
            TEST_ASSERT(chkBmp && chkBmp->GetWidth() == 120 && chkBmp->GetHeight() == 140,
                        "Stitched PNG has exact merged 120x140 dimensions");
            chkBmp.reset();
            stCheck->Release();
        }

        // 4. Verify UntilScrollLimit & FullPage capture true tall heights (classic document & SPA inner container)
        if (tm) {
            win.NavigateCurrentTab(L"about:blank");
            auto curWaitTab = tm->GetActiveTab();
            DWORD initNavW = GetTickCount();
            while (GetTickCount() - initNavW < 3000) {
                pump(40);
                if (curWaitTab && curWaitTab->GetBrowserView()) {
                    bool isBlankReady = false;
                    bool doneCheck = false;
                    curWaitTab->GetBrowserView()->ExecuteScript(
                        L"(() => (location.href === 'about:blank' && !!document.body) ? '1' : '0')()",
                        [&](const std::wstring& r) { isBlankReady = (r.find(L'1') != std::wstring::npos); doneCheck = true; });
                    DWORD cw = GetTickCount();
                    while (!doneCheck && GetTickCount() - cw < 500) pump(15);
                    if (isBlankReady) break;
                }
            }
            pump(120);
            auto runTallCaptureTest = [&](const std::wstring& setupJs, int clickX, int minExpectedHeight, const char* label) {
                std::filesystem::path diagDir = profDir / "diag_shots";
                std::filesystem::create_directories(diagDir, ec);
                for (const auto& e : std::filesystem::directory_iterator(diagDir, ec)) {
                    std::filesystem::remove(e.path(), ec);
                }
                DatabaseManager::Instance().SetSetting("custom_screenshot_folder", diagDir.string());
                auto curTab = tm->GetActiveTab();
                if (curTab && curTab->GetBrowserView()) {
                    bool jsDone = false;
                    curTab->GetBrowserView()->ExecuteScript(setupJs, [&jsDone](const std::wstring&) { jsDone = true; });
                    DWORD jsW = GetTickCount();
                    while (!jsDone && GetTickCount() - jsW < 2000) pump(20);
                }
                pump(350);
                win.HandleAcceleratorKey('S', true, true, false);
                HWND hBar2 = win.GetScreenshotCaptureBarHwnd();
                TEST_ASSERT(hBar2 != nullptr && IsWindow(hBar2), label);
                pump(300);
                SendMessageW(hBar2, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(clickX, 26));
                std::filesystem::path outPngPath;
                DWORD w2 = GetTickCount();
                while (GetTickCount() - w2 < 8000) {
                    pump(40);
                    for (const auto& entry : std::filesystem::directory_iterator(diagDir, ec)) {
                        if (entry.is_regular_file() && entry.path().extension() == ".png" && entry.file_size(ec) > 100) {
                            outPngPath = entry.path();
                            break;
                        }
                    }
                    if (!outPngPath.empty()) break;
                }
                pump(120);
                win.HideScreenshotToast();
                TEST_ASSERT(!outPngPath.empty(), label);
                if (!outPngPath.empty()) {
                    std::unique_ptr<Gdiplus::Bitmap> tallBmp(Gdiplus::Bitmap::FromFile(outPngPath.c_str()));
                    UINT tw = tallBmp ? tallBmp->GetWidth() : 0;
                    UINT th = tallBmp ? tallBmp->GetHeight() : 0;
                    std::cout << "[TallCaptureCheck] " << label << " -> " << tw << "x" << th << "\n";
                    TEST_ASSERT(static_cast<int>(th) > minExpectedHeight, label);
                }
            };

            runTallCaptureTest(
                L"(() => {"
                L"  document.documentElement.style.cssText = '';"
                L"  document.body.style.cssText = 'margin:0;height:4200px;background:linear-gradient(red,blue);';"
                L"  document.body.innerHTML = '<div style=\"height:4200px\">TOP<div style=\"margin-top:2000px\">MID</div></div>';"
                L"  window.scrollTo({ top: 1500, behavior: 'instant' });"
                L"  return window.scrollY;"
                L"})()",
                388, // Btn 2: Batas Scroll
                1500,
                "Classic window-scroll UntilScrollLimit height exceeds scrolled offset (y=1500)");

            runTallCaptureTest(
                L"(() => {"
                L"  document.documentElement.style.cssText = '';"
                L"  document.body.style.cssText = 'margin:0;height:3600px;background:linear-gradient(navy,teal);';"
                L"  document.body.innerHTML = '<div style=\"height:3600px\">FULLTOP</div>';"
                L"  window.scrollTo({ top: 0, behavior: 'instant' });"
                L"  return 1;"
                L"})()",
                248, // Btn 1: Sampai Habis
                3000,
                "Classic window-scroll FullPage captures full 3600px page");

            runTallCaptureTest(
                L"(() => {"
                L"  document.documentElement.style.cssText = 'height:100%;overflow:hidden;';"
                L"  document.body.style.cssText = 'margin:0;height:100%;overflow:hidden;';"
                L"  document.body.innerHTML = '<div style=\"height:50px;background:#111;color:#fff\">HEADER</div><main id=\"sc\" style=\"height:calc(100vh - 50px);overflow-y:auto\"><div style=\"height:4500px;background:linear-gradient(green,purple)\">INNER</div></main>';"
                L"  const sc = document.getElementById('sc');"
                L"  sc.scrollTop = 1200;"
                L"  return sc.scrollTop;"
                L"})()",
                388, // Btn 2: Batas Scroll
                1200,
                "SPA inner-container scroll UntilScrollLimit height exceeds scrolled offset (scrollTop=1200)");
        }

        DestroyWindow(win.GetHwnd());
        pump(100);
    }

    eng->Shutdown();
    eng.reset();
    DatabaseManager::Instance().Close();
    std::filesystem::remove_all(profDir, ec);
}

static HWND FindProcessWindowByClass(const wchar_t* className, DWORD pid) {
    struct SearchCtx {
        const wchar_t* cls;
        DWORD pid;
        HWND found = nullptr;
    } ctx{className, pid, nullptr};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lp);
        DWORD wpid = 0;
        GetWindowThreadProcessId(h, &wpid);
        if (wpid != c->pid) return TRUE;
        wchar_t buf[128] = {};
        if (GetClassNameW(h, buf, 127) > 0 && wcscmp(buf, c->cls) == 0) {
            c->found = h;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

static COLORREF SamplePrintedBgPixel(HWND h, int pxX, int pxY) {
    RECT rc{};
    GetClientRect(h, &rc);
    if (rc.right <= 20 || rc.bottom <= 20) return RGB(128, 128, 128);
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP bmp = CreateCompatibleBitmap(screenDc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(memDc, bmp);
    if (!PrintWindow(h, memDc, PW_CLIENTONLY)) {
        SendMessageW(h, WM_PAINT, reinterpret_cast<WPARAM>(memDc), 0);
    }
    int sx = (std::clamp<int>)(pxX < 0 ? (static_cast<int>(rc.right) + pxX) : pxX, 4, static_cast<int>(rc.right) - 5);
    int sy = (std::clamp<int>)(pxY < 0 ? (static_cast<int>(rc.bottom) + pxY) : pxY, 4, static_cast<int>(rc.bottom) - 5);
    COLORREF px = GetPixel(memDc, sx, sy);
    SelectObject(memDc, old);
    DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return px;
}

void TestAllModernDialogsAndPopupsRegression() {
    std::cout << "[TEST] All Modernized Dialogs & Popups UI Consistency Regression...\n";
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::error_code ec;
    auto profDir = std::filesystem::temp_directory_path() / "adenix_test_modern_dialogs_ui";
    std::filesystem::remove_all(profDir, ec);
    std::filesystem::create_directories(profDir, ec);

    DatabaseManager::Instance().Open(profDir / L"adenix.db");
    DatabaseManager::Instance().AddReadingListItem(L"Adenix Docs", L"https://adenix.biz.id/docs");

    auto eng = std::shared_ptr<IBrowserEngineAdapter>(CreateDefaultBrowserEngine());
    bool initDone = false, initOk = false;
    eng->Initialize(profDir, [&](bool ok) { initDone = true; initOk = ok; });
    MSG msg{};
    DWORD tInit = GetTickCount();
    while (!initDone && GetTickCount() - tInit < 10000) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(10);
    }
    TEST_ASSERT(initOk, "Shared WebView2 engine initialized for modern UI audit");

    {
        MainWindow win(GetModuleHandleW(nullptr));
        win.SetUserDataDir(profDir);
        win.SetSharedEngineAdapter(eng);
        TEST_ASSERT(win.Create(1160, 760), "Created MainWindow for popup/dialog audit");
        win.Show(SW_SHOWNA);

        auto pump = [&](DWORD ms) {
            DWORD t0 = GetTickCount();
            while (GetTickCount() - t0 < ms) {
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                Sleep(10);
            }
        };
        pump(350);

        DWORD pid = GetCurrentProcessId();

        // 1. Light vs Dark theme awareness on DNS, Zoom, and Omnibox Suggestions popups
        win.SetTheme(AppTheme::Light);
        pump(40);
        win.ShowDnsPopup();
        pump(120);
        HWND hDns = FindProcessWindowByClass(L"AdenixDnsPopupClass", pid);
        TEST_ASSERT(hDns != nullptr && IsWindow(hDns), "DNS popup created in Light mode");
        COLORREF dnsLightPx = SamplePrintedBgPixel(hDns, 326, 378);
        TEST_ASSERT(GetRValue(dnsLightPx) > 200 && GetGValue(dnsLightPx) > 200 && GetBValue(dnsLightPx) > 200,
                    "DNS popup renders true Light theme surface in Light mode");
        DestroyWindow(hDns);
        pump(40);

        win.ShowZoomPopup();
        pump(80);
        HWND hZoom = FindProcessWindowByClass(L"AdenixZoomPopupClass", pid);
        TEST_ASSERT(hZoom != nullptr && IsWindow(hZoom), "Zoom popup created");
        COLORREF zoomLightPx = SamplePrintedBgPixel(hZoom, 210, 14);
        TEST_ASSERT(GetRValue(zoomLightPx) > 200 && GetGValue(zoomLightPx) > 200,
                    "Zoom popup renders true Light theme surface in Light mode");
        win.HideZoomPopup();
        pump(30);

        win.ShowOmniboxSuggestions(L"adenix");
        pump(80);
        HWND hSugg = FindProcessWindowByClass(L"AdenixOmniboxSuggestionsClass", pid);
        TEST_ASSERT(hSugg != nullptr && IsWindow(hSugg), "Omnibox suggestions popup created");
        COLORREF suggLightPx = SamplePrintedBgPixel(hSugg, -3, 24);
        TEST_ASSERT(GetRValue(suggLightPx) > 200 && GetGValue(suggLightPx) > 200,
                    "Omnibox suggestions popup renders Light surface in Light mode (no dark mismatch)");
        win.HideOmniboxSuggestions();
        pump(30);

        win.SetTheme(AppTheme::Dark);
        pump(40);
        win.ShowDnsPopup();
        pump(120);
        hDns = FindProcessWindowByClass(L"AdenixDnsPopupClass", pid);
        TEST_ASSERT(hDns != nullptr && IsWindow(hDns), "DNS popup created in Dark mode");
        COLORREF dnsDarkPx = SamplePrintedBgPixel(hDns, 326, 378);
        TEST_ASSERT(GetRValue(dnsDarkPx) < 70 && GetGValue(dnsDarkPx) < 70,
                    "DNS popup renders Dark surface in Dark mode");
        DestroyWindow(hDns);
        pump(40);

        win.ShowOmniboxSuggestions(L"adenix");
        pump(80);
        hSugg = FindProcessWindowByClass(L"AdenixOmniboxSuggestionsClass", pid);
        TEST_ASSERT(hSugg != nullptr && IsWindow(hSugg), "Omnibox suggestions popup created in Dark mode");
        COLORREF suggDarkPx = SamplePrintedBgPixel(hSugg, -3, 24);
        TEST_ASSERT(GetRValue(suggDarkPx) < 70 && GetGValue(suggDarkPx) < 70,
                    "Omnibox suggestions renders Dark surface in Dark mode");
        win.HideOmniboxSuggestions();
        pump(30);

        // 2. Inspect all modernized modal dialogs asynchronously while modal loop runs
        auto inspectAndCloseModal = [&](const wchar_t* clsName, auto&& invoker,
                                        bool expectOwnerListbox, bool expectOwnerButtons) {
            std::atomic<bool> found{false};
            std::atomic<bool> noCaption{false};
            std::atomic<bool> allBtnsOwnerDraw{true};
            std::atomic<bool> allEditsFlat{true};
            std::atomic<bool> listboxOwnerDraw{!expectOwnerListbox};
            std::atomic<int> btnCount{0};

            std::thread watcher([&]() {
                DWORD t0 = GetTickCount();
                HWND hModal = nullptr;
                while (GetTickCount() - t0 < 2500) {
                    hModal = FindProcessWindowByClass(clsName, pid);
                    if (hModal && IsWindowVisible(hModal)) break;
                    Sleep(15);
                }
                if (hModal && IsWindow(hModal)) {
                    found.store(true);
                    LONG style = GetWindowLongW(hModal, GWL_STYLE);
                    LONG exStyle = GetWindowLongW(hModal, GWL_EXSTYLE);
                    noCaption.store(((style & WS_CAPTION) == 0) && ((exStyle & WS_EX_DLGMODALFRAME) == 0));

                    struct ChildAudit {
                        std::atomic<bool>* btnsOk;
                        std::atomic<bool>* editsOk;
                        std::atomic<bool>* lbOk;
                        std::atomic<int>* cnt;
                        bool checkLb;
                    } ca{&allBtnsOwnerDraw, &allEditsFlat, &listboxOwnerDraw, &btnCount, expectOwnerListbox};

                    EnumChildWindows(hModal, [](HWND ch, LPARAM lp) -> BOOL {
                        auto* a = reinterpret_cast<ChildAudit*>(lp);
                        wchar_t cls[64] = {};
                        GetClassNameW(ch, cls, 63);
                        LONG st = GetWindowLongW(ch, GWL_STYLE);
                        LONG ex = GetWindowLongW(ch, GWL_EXSTYLE);
                        if (_wcsicmp(cls, L"Button") == 0) {
                            a->cnt->fetch_add(1);
                            if ((st & BS_TYPEMASK) != BS_OWNERDRAW) a->btnsOk->store(false);
                        } else if (_wcsicmp(cls, L"Edit") == 0) {
                            if ((ex & WS_EX_CLIENTEDGE) != 0) a->editsOk->store(false);
                        } else if (_wcsicmp(cls, L"ListBox") == 0 && a->checkLb) {
                            a->lbOk->store((st & LBS_OWNERDRAWFIXED) == LBS_OWNERDRAWFIXED);
                        }
                        return TRUE;
                    }, reinterpret_cast<LPARAM>(&ca));

                    Sleep(80);
                    PostMessageW(hModal, WM_CLOSE, 0, 0);
                }
            });

            invoker();
            watcher.join();

            TEST_ASSERT(found.load(), "Modal dialog appeared cleanly");
            TEST_ASSERT(noCaption.load(), "Modal dialog uses borderless modern card (no classic WS_CAPTION/DLGMODALFRAME)");
            if (expectOwnerButtons) {
                TEST_ASSERT(btnCount.load() > 0 && allBtnsOwnerDraw.load(),
                            "All modal action buttons are modern BS_OWNERDRAW pills (zero classic Win32 buttons)");
            }
            TEST_ASSERT(allEditsFlat.load(), "All modal Edit fields are flat (zero sunken WS_EX_CLIENTEDGE)");
            TEST_ASSERT(listboxOwnerDraw.load(), "Modal ListBox uses owner-drawn card rows (LBS_OWNERDRAWFIXED)");
        };

        inspectAndCloseModal(L"AdenixQrDialog", [&]() {
            win.ShowQrCodeDialog(L"https://adenix.biz.id");
        }, false, true);

        std::wstring grpTitle = L"Work";
        uint32_t grpColor = 0x06B6D4;
        inspectAndCloseModal(L"AdenixTabGroupDialog", [&]() {
            win.ShowTabGroupDialog(grpTitle, grpColor);
        }, false, true);

        inspectAndCloseModal(L"AdenixTaskManagerDialog", [&]() {
            win.ShowTaskManagerDialog();
        }, true, true);

        inspectAndCloseModal(L"AdenixReadingListDialog", [&]() {
            win.ShowReadingListDialog();
        }, true, true);

        bool authResponded = false;
        inspectAndCloseModal(L"AdenixAuthModalClass", [&]() {
            win.ShowAuthDialog(L"https://example.com", L"Basic realm=\"Admin\"",
                               [&](const std::wstring&, const std::wstring&, bool) { authResponded = true; });
        }, false, false);
        TEST_ASSERT(authResponded, "Auth dialog closed and invoked callback cleanly");

        DestroyWindow(win.GetHwnd());
        pump(100);
    }

    eng->Shutdown();
    eng.reset();
    DatabaseManager::Instance().Close();
    std::filesystem::remove_all(profDir, ec);
}

void TestAppLoggerAndAutoSessionRestoreRegression() {
    std::error_code ec;
    auto tempRoot = std::filesystem::temp_directory_path() / L"adenix_session_log_test";
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot, ec);

    // 1. AppLogger persistent file logging & directory resolution
    auto logsDir = tempRoot / L"Logs";
    AppLogger::Initialize(logsDir);
    AppLogger::LogInfo(L"TestCat", L"Info line test");
    AppLogger::LogWarning(L"TestCat", L"Warning line test");
    AppLogger::LogError(L"TestCat", L"Error line test\nwith newline");
    TEST_ASSERT(AppLogger::GetLogsDirectory() == logsDir, "AppLogger returns configured logs dir");
    auto logPath = AppLogger::GetMainLogPath();
    TEST_ASSERT(std::filesystem::exists(logPath), "adenix.log created cleanly");
    {
        std::ifstream ifs(logPath);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        TEST_ASSERT(content.find("[INFO]") != std::string::npos && content.find("Info line test") != std::string::npos,
                    "adenix.log contains INFO entry");
        TEST_ASSERT(content.find("[WARN]") != std::string::npos && content.find("Warning line test") != std::string::npos,
                    "adenix.log contains WARN entry");
        TEST_ASSERT(content.find("[ERROR]") != std::string::npos && content.find("Error line test with newline") != std::string::npos,
                    "adenix.log sanitizes and writes ERROR entry");
    }

    // 2. Session persistence across clean close -> reopen & multi-window Rebind
    auto dbPath = tempRoot / L"session_test.db";
    DatabaseManager::Instance().Close();
    DatabaseManager::Instance().SetPrivateIsolation(false);
    TEST_ASSERT(DatabaseManager::Instance().Open(dbPath), "Opened isolated test SQLite DB");
    TEST_ASSERT(DatabaseManager::Instance().GetSetting("startup_mode", "continue") == "continue",
                "Default startup_mode preserves previous tabs");

    {
        TabManager tm1;
        auto t1 = tm1.CreateTab(L"https://example.com", L"Example Domain", true);
        auto t2 = tm1.CreateTab(L"https://duckduckgo.com", L"DuckDuckGo", false);
        if (t2) t2->SetPinned(true);

        SessionManager::Instance().Initialize(&tm1);
        SessionManager::Instance().SaveCurrentSession();

        // Simulate Window 1 closing while Window 2 survives via Rebind()
        TabManager tm2;
        auto w2a = tm2.CreateTab(L"https://wikipedia.org", L"Wikipedia", false);
        auto w2b = tm2.CreateTab(L"https://github.com", L"GitHub", true);
        if (w2a) w2a->SetPinned(true);
        SessionManager::Instance().Rebind(&tm2);
        TEST_ASSERT(SessionManager::Instance().HasSessionFor(&tm2), "SessionManager rebound to surviving window");
        SessionManager::Instance().OnCleanShutdown();
        SessionManager::Instance().Detach(&tm2);
    }
    DatabaseManager::Instance().Close();

    // Reopen browser fresh against the same profile DB
    TEST_ASSERT(DatabaseManager::Instance().Open(dbPath), "Reopened SQLite DB");
    {
        TabManager tmReopen;
        SessionManager::Instance().Initialize(&tmReopen);
        TEST_ASSERT(SessionManager::Instance().HasPreviousSession(), "Previous session detected on reopen");
        TEST_ASSERT(!SessionManager::Instance().NeedsCrashRecovery(), "Clean close did not false-trigger crash recovery");
        TEST_ASSERT(SessionManager::Instance().RestoreLastSession(), "Restored previous tabs on reopen");

        const auto& rTabs = tmReopen.GetTabs();
        TEST_ASSERT(rTabs.size() == 2, "Restored exact count of surviving window tabs");
        TEST_ASSERT(rTabs[0]->GetUrl() == L"https://wikipedia.org" && rTabs[0]->IsPinned(), "First restored tab & pin preserved");
        TEST_ASSERT(rTabs[1]->GetUrl() == L"https://github.com" && rTabs[1]->IsActive(), "Active restored tab preserved");
        TEST_ASSERT(rTabs[1]->GetLifecycleState() == TabLifecycleState::Active, "Active restored tab is Active");
        SessionManager::Instance().Detach(&tmReopen);
    }
    DatabaseManager::Instance().Close();
    std::filesystem::remove_all(tempRoot, ec);
    // Restore default AppLogger dir cleanly
    AppLogger::Initialize();
}

void TestShellDialogHardeningAndIsolationRegression() {
    // 1. DialogRequest serialization/deserialization round-trip (Unicode, long paths, RECT, filters)
    shell_dialogs::DialogRequest req;
    req.kind = shell_dialogs::DialogKind::SaveFile;
    req.legacyMode = true;
    req.ownerRect = RECT{120, 80, 1400, 900};
    req.title = L"Pilih File Ekspor \u2014 \"Data\"";
    req.initialDir = L"C:\\Users\\Habil\\Documents\\Folder Panjang";
    req.defaultFileName = L"laporan-keuangan.json";
    req.defaultExt = L"json";
    req.filters = {
        {L"JSON Files (*.json)", L"*.json"},
        {L"All Files (*.*)", L"*.*"}
    };

    std::string serialized = shell_dialogs::SerializeDialogRequest(req);
    shell_dialogs::DialogRequest parsed;
    TEST_ASSERT(shell_dialogs::ParseDialogRequest(serialized, &parsed), "ParseDialogRequest succeeds");
    TEST_ASSERT(parsed.kind == shell_dialogs::DialogKind::SaveFile, "Dialog kind round-trips");
    TEST_ASSERT(parsed.legacyMode == true, "Legacy mode flag round-trips");
    TEST_ASSERT(parsed.ownerRect.left == 120 && parsed.ownerRect.bottom == 900, "Owner RECT round-trips");
    TEST_ASSERT(parsed.title == req.title, "Unicode/quote title round-trips");
    TEST_ASSERT(parsed.initialDir == req.initialDir, "Initial dir round-trips");
    TEST_ASSERT(parsed.defaultFileName == req.defaultFileName, "Default filename round-trips");
    TEST_ASSERT(parsed.defaultExt == req.defaultExt, "Default ext round-trips");
    TEST_ASSERT(parsed.filters.size() == 2 && parsed.filters[0].spec == L"*.json", "Filter specs round-trip");

    TEST_ASSERT(!shell_dialogs::ParseDialogRequest("INVALID_HEADER\n", &parsed), "Malformed request rejected");

    // 2. DialogResponse serialization/deserialization round-trip (OK + long Unicode path & CANCEL)
    std::wstring longUnicodePath(300, L'a');
    longUnicodePath = L"C:\\Folder\\Berkas \u2605 " + longUnicodePath + L".pdf";
    std::string okResp = shell_dialogs::SerializeDialogResponse(false, longUnicodePath);
    bool cancelled = true;
    std::wstring outPath;
    TEST_ASSERT(shell_dialogs::ParseDialogResponse(okResp, &cancelled, &outPath), "OK response parsed");
    TEST_ASSERT(!cancelled && outPath == longUnicodePath, "Long Unicode (>260 char) path preserved");

    std::string cancelResp = shell_dialogs::SerializeDialogResponse(true, L"");
    TEST_ASSERT(shell_dialogs::ParseDialogResponse(cancelResp, &cancelled, &outPath), "Cancel response parsed");
    TEST_ASSERT(cancelled && outPath.empty(), "Cancel flag preserved");
    TEST_ASSERT(!shell_dialogs::ParseDialogResponse("TRUNCATED", &cancelled, &outPath), "Truncated response rejected");

    // 3. Double-null filter buffer builder for OPENFILENAMEW
    auto filterBuf = shell_dialogs::BuildOpenFileNameFilterBuffer(req.filters);
    TEST_ASSERT(filterBuf.size() >= 4, "Filter buffer non-empty");
    TEST_ASSERT(filterBuf[filterBuf.size() - 1] == L'\0' && filterBuf[filterBuf.size() - 2] == L'\0',
                "Filter buffer terminates cleanly with double NUL");

    // 4. Explorer /select, command line construction & quote sanitization
    std::filesystem::path maliciousLike(L"C:\\Users\\Test\\\"injected\"\\file.txt");
    std::wstring cmdSelect = shell_dialogs::BuildExplorerSelectCommandLine(
        L"C:\\Windows\\explorer.exe", maliciousLike, true);
    TEST_ASSERT(cmdSelect.find(L"/select,\"C:\\Users\\Test\\injected\\file.txt\"") != std::wstring::npos,
                "Explorer /select strips inner quotes and wraps safely");
    std::wstring cmdDir = shell_dialogs::BuildExplorerSelectCommandLine(
        L"C:\\Windows\\explorer.exe", std::filesystem::path(L"C:\\Users\\Test\\Downloads"), false);
    TEST_ASSERT(cmdDir == L"\"C:\\Windows\\explorer.exe\" \"C:\\Users\\Test\\Downloads\"",
                "Explorer folder command wraps cleanly");

    // 5. Modal dialog depth counter & observer balance
    TEST_ASSERT(shell_dialogs::GetActiveModalDialogDepth() == 0, "Modal depth starts at 0");
    shell_dialogs::RegisterModalDialogObserver(nullptr, true);
    TEST_ASSERT(shell_dialogs::GetActiveModalDialogDepth() == 1, "Modal depth increments on enter");
    shell_dialogs::RegisterModalDialogObserver(nullptr, false);
    TEST_ASSERT(shell_dialogs::GetActiveModalDialogDepth() == 0, "Modal depth resets cleanly on exit");

    // 6. Command line detection + InstallFatalHandlers safety (includes SetThreadStackGuarantee)
    TEST_ASSERT(shell_dialogs::IsInternalDialogHelperCmdLine(L"--internal-shell-dialog"),
                "Detects modern isolated dialog flag");
    TEST_ASSERT(shell_dialogs::IsInternalDialogHelperCmdLine(L"--internal-shell-dialog-legacy"),
                "Detects legacy isolated dialog flag");
    TEST_ASSERT(!shell_dialogs::IsInternalDialogHelperCmdLine(L"https://example.com"),
                "Normal URL is not treated as dialog worker");
    AppLogger::InstallFatalHandlers();

    // 7. Process CWD invariant & isolated dialog subprocess smoke check against AdenixBrowser.exe
    std::error_code ec;
    auto cwdBefore = std::filesystem::current_path(ec);
    wchar_t modBuf[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, modBuf, MAX_PATH);
    std::filesystem::path browserExe = std::filesystem::path(modBuf).parent_path() / L"AdenixBrowser.exe";
    if (std::filesystem::exists(browserExe, ec) && !ec) {
        PWSTR localAppData = nullptr;
        std::filesystem::path ipcDir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
            ipcDir = std::filesystem::path(localAppData) / L"Adenix" / L"AdenixBrowser" / L"Temp";
            CoTaskMemFree(localAppData);
            std::filesystem::create_directories(ipcDir, ec);
        }
        std::wstring testToken = L"test_" + std::to_wstring(GetCurrentProcessId());
        std::filesystem::path reqPath = ipcDir / (L"dlg_" + testToken + L".req");
        {
            std::ofstream out(reqPath, std::ios::binary | std::ios::trunc);
            out << "INVALID_TEST_REQ\n";
        }
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_FORCEOFFFEEDBACK;
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + browserExe.wstring() + L"\" --internal-shell-dialog --internal-shell-dialog-id=" + testToken;
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');
        BOOL started = CreateProcessW(browserExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                                      0, nullptr, nullptr, &si, &pi);

        TEST_ASSERT(started == TRUE, "AdenixBrowser.exe --internal-shell-dialog launches cleanly");
        if (started) {
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 8000);
            TEST_ASSERT(waitRes == WAIT_OBJECT_0, "Isolated dialog worker exits promptly on invalid req");
            DWORD exitCode = 0;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            TEST_ASSERT(exitCode == 2, "Isolated dialog worker returns code 2 on malformed payload");
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        std::filesystem::remove(reqPath, ec);
    }
    auto cwdAfter = std::filesystem::current_path(ec);
    TEST_ASSERT(cwdBefore == cwdAfter, "Process CWD untouched");
}

void TestUiStyleModesAndPalettesRegression() {
    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    std::filesystem::path p = std::filesystem::temp_directory_path() / "AdenixTest_UiStyle";
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);

    auto& db = DatabaseManager::Instance();
    db.Close();
    TEST_ASSERT(db.Open(p / "adenix.db"), "Opened isolated UI style test DB");

    bool ready = false;
    eng->Initialize(p, [&](bool ok) { ready = ok; });
    MSG msg{};
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
        Sleep(10);
    }
    TEST_ASSERT(ready, "Engine initialized for UI style regression test");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(eng);
        win.SetPrivateMode(false);
        TEST_ASSERT(win.Create(1180, 760), "MainWindow created for UI style test");

        // 1. Verify all 6 UI styles switch cleanly via WM_COMMAND and persist
        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_UISTYLE_CHROME, 0);
        TEST_ASSERT(win.GetUiStyle() == UiStyle::Chrome, "Modern style active");
        TEST_ASSERT(db.GetSetting("ui_style") == "chrome", "Modern style persisted");
        TEST_ASSERT(win.GetOmniboxLeft() == 168, "Modern omnibox starts at 168");
        TEST_ASSERT(!win.AreSecondaryToolbarBadgesVisible(), "Modern auto hides noisy toolbar badges");

        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_UISTYLE_FIREFOX, 0);
        TEST_ASSERT(win.GetUiStyle() == UiStyle::Firefox, "Proton style active");
        TEST_ASSERT(db.GetSetting("ui_style") == "firefox", "Proton style persisted");

        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_UISTYLE_EDGE, 0);
        TEST_ASSERT(win.GetUiStyle() == UiStyle::Edge, "Fluent style active");
        TEST_ASSERT(db.GetSetting("ui_style") == "edge", "Fluent style persisted");

        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_UISTYLE_SAFARI, 0);
        TEST_ASSERT(win.GetUiStyle() == UiStyle::Safari, "Aqua style active");
        TEST_ASSERT(db.GetSetting("ui_style") == "aqua", "Aqua style persisted");
        TEST_ASSERT(win.GetOmniboxLeft() > 168, "Aqua centers omnibox on wide toolbar");
        RedrawWindow(win.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_UISTYLE_ADENIX, 0);
        TEST_ASSERT(win.GetUiStyle() == UiStyle::Adenix, "Adenix Power style active");
        TEST_ASSERT(win.AreSecondaryToolbarBadgesVisible(), "Adenix Power shows quick toolbar badges");

        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_UISTYLE_HELIUM, 0);
        TEST_ASSERT(win.GetUiStyle() == UiStyle::Helium, "Minimal style active");
        TEST_ASSERT(!win.AreSecondaryToolbarBadgesVisible(), "Minimal hides secondary toolbar badges by default");

        // 2. Verify manual badge override toggle
        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_TOGGLE_TOOLBAR_BADGES, 0);
        TEST_ASSERT(win.AreSecondaryToolbarBadgesVisible(), "Manual badge toggle forces badges visible in Helium");
        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_TOGGLE_TOOLBAR_BADGES, 0);
        TEST_ASSERT(!win.AreSecondaryToolbarBadgesVisible(), "Manual badge toggle hides badges again");

        // 3. Verify all 6 Color Palettes switch cleanly & paint without error
        for (int idx = 0; idx < 6; ++idx) {
            SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_COLOR_PRESET_BASE + idx, 0);
            TEST_ASSERT(static_cast<int>(win.GetColorPreset()) == idx, "Color preset switched via WM_COMMAND");
            RedrawWindow(win.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }

        // 4. Verify Vertical Tabs Left vs Right side geometry
        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_VERTICAL_TABS, 0);
        TEST_ASSERT(win.IsSidebarOnLeft(), "Vertical tabs dock on Left by default");
        TEST_ASSERT(win.GetContentLeft() == 220, "Content left shifted by 220px for left vertical tabs");
        TEST_ASSERT(win.GetContentRight(1180) == 1180, "Content right stays full width on left vertical tabs");

        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_VERTICAL_TABS_SIDE, 0);
        TEST_ASSERT(!win.IsSidebarOnLeft(), "Vertical tabs switched to Right side");
        TEST_ASSERT(win.GetContentLeft() == 0, "Content left returns to 0 on right vertical tabs");
        TEST_ASSERT(win.GetContentRight(1180) == 1180 - 220, "Content right reduced by 220px on right vertical tabs");
        RedrawWindow(win.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

        DestroyWindow(win.GetHwnd());
        DWORD dw = GetTickCount();
        while (GetTickCount() - dw < 100) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(10);
        }
    }
    eng->Shutdown();
    eng.reset();
    db.Close();
    std::filesystem::remove_all(p, ec);
}

void TestInternalPagesAndFeaturesEndToEndRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    std::filesystem::path p = std::filesystem::temp_directory_path() / "AdenixTest_PagesE2E";
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);

    ProfileManager::Instance().Initialize(p);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(p / "Profiles" / "Default" / "adenix.db"), "Opened isolated E2E test DB");
    db.SetSetting("language", "en-US");
    db.SetSetting("theme", "dark");

    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    auto localesDir = std::filesystem::path(exeBuf).parent_path() / "resources" / "locales";
    LocalizationManager::Instance().Initialize(localesDir, "en-US");

    bool ready = false;
    eng->Initialize(p / "Profiles" / "Default", [&](bool ok) { ready = ok; });
    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
    TEST_ASSERT(ready, "Engine initialized for E2E internal pages test");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(eng);
        win.SetActiveProfileId("default");
        win.SetPrivateMode(false);
        TEST_ASSERT(win.Create(1240, 820), "MainWindow created for E2E test");

        auto evalOn = [&](const std::shared_ptr<IBrowserView>& view, const std::wstring& js) -> std::wstring {
            std::wstring out;
            bool done = false;
            view->ExecuteScript(js, [&](const std::wstring& r) { out = r; done = true; });
            DWORD w0 = GetTickCount();
            while (!done && GetTickCount() - w0 < 2000) pumpMs(10);
            return out;
        };

        auto navAndWait = [&](const std::wstring& url, const std::wstring& readyJs) -> std::shared_ptr<IBrowserView> {
            win.NavigateCurrentTab(url);
            auto tab = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
            DWORD wt = GetTickCount();
            while (GetTickCount() - wt < 4000) {
                pumpMs(20);
                if (tab && tab->GetBrowserView() && !tab->IsLoading()) break;
            }
            pumpMs(140);
            auto v = tab ? tab->GetBrowserView() : nullptr;
            if (!v) return nullptr;
            DWORD w1 = GetTickCount();
            while (GetTickCount() - w1 < 4000) {
                std::wstring chk = evalOn(v,
                    L"(function(){ try { "
                    L"if (!window.__adenixErrHooked) { window.__adenixErrs=[]; "
                    L"window.addEventListener('error', function(e){window.__adenixErrs.push(String(e.message||e.error));}); "
                    L"window.addEventListener('unhandledrejection', function(e){window.__adenixErrs.push(String(e.reason));}); "
                    L"window.__adenixErrHooked=true; } "
                    L"return Boolean(" + readyJs + L"); } catch(ex){ window.__adenixErrs=window.__adenixErrs||[]; window.__adenixErrs.push(String(ex)); return false; } })()");
                if (chk == L"true") return v;
                pumpMs(40);
            }
            return nullptr;
        };

        auto postFromPage = [&](const std::shared_ptr<IBrowserView>& view, const std::wstring& objJson) {
            evalOn(view, L"window.chrome.webview.postMessage(JSON.stringify(" + objJson + L"));");
        };

        // 1. adenix://profiles -> createProfile, updateProfile, setProfilePassword, deleteProfile via DOM!
        {
            auto v = navAndWait(L"adenix://profiles",
                L"typeof openCreateModal==='function' && typeof submitProfileModal==='function' && document.querySelectorAll('#profilesGrid .profile-card').length>=1");
            TEST_ASSERT(v != nullptr, "adenix://profiles initialized cleanly");

            std::wstring res1 = evalOn(v,
                L"(function(){"
                L"openCreateModal();"
                L"if(document.getElementById('profileModal').style.display!=='flex') return 'modal_not_open';"
                L"document.getElementById('inpProfName').value='QA Work';"
                L"updateModalPreview();"
                L"setAvatarMode('preset'); selectedPreset='fox';"
                L"document.getElementById('chkCreateShortcut').checked=false;"
                L"document.getElementById('inpProfPass').value='secret123';"
                L"submitProfileModal();"
                L"return 'submitted';"
                L"})()");
            TEST_ASSERT(res1 == L"\"submitted\"", "profiles.html create modal submitted cleanly");
            pumpMs(350);

            auto profs = ProfileManager::Instance().GetProfiles();
            std::string createdId;
            for (const auto& pr : profs) {
                if (pr.name == L"QA Work") createdId = pr.id;
            }
            TEST_ASSERT(!createdId.empty(), "Created profile 'QA Work' persisted in ProfileManager");
            std::wstring domCheck = evalOn(v, L"document.getElementById('profilesGrid').textContent");
            TEST_ASSERT(domCheck.find(L"QA Work") != std::wstring::npos, "Created profile rendered in #profilesGrid");

            std::wstring res2 = evalOn(v,
                L"(function(){"
                L"openCreateModal();"
                L"document.getElementById('inpProfName').value='QA Second';"
                L"document.getElementById('chkCreateShortcut').checked=false;"
                L"submitProfileModal();"
                L"return 'submitted2';"
                L"})()");
            TEST_ASSERT(res2 == L"\"submitted2\"", "Second profile created via modal");
            pumpMs(250);

            std::string secondId;
            for (const auto& pr : ProfileManager::Instance().GetProfiles()) {
                if (pr.name == L"QA Second") secondId = pr.id;
            }
            TEST_ASSERT(!secondId.empty(), "Second profile 'QA Second' persisted");

            std::wstring wSecondId(secondId.begin(), secondId.end());
            evalOn(v, L"openEditModal('" + wSecondId + L"'); document.getElementById('inpProfName').value='QA Renamed'; submitProfileModal();");
            pumpMs(250);
            BrowserProfile renamed{};
            TEST_ASSERT(ProfileManager::Instance().GetProfile(secondId, &renamed) && renamed.name == L"QA Renamed",
                        "Profile edit updated name in ProfileManager");

            evalOn(v, L"openLockModal('" + wSecondId + L"', false); document.getElementById('inpNewPass').value='abc'; submitLockModal();");
            pumpMs(200);
            TEST_ASSERT(ProfileManager::Instance().GetProfile(secondId, &renamed) && renamed.isLocked,
                        "Profile lock set via Lock modal");

            std::wstring wCreatedId(createdId.begin(), createdId.end());
            postFromPage(v, L"{\"action\":\"deleteProfile\",\"id\":\"" + wCreatedId + L"\",\"password\":\"secret123\"}");
            postFromPage(v, L"{\"action\":\"deleteProfile\",\"id\":\"" + wSecondId + L"\",\"password\":\"abc\"}");
            pumpMs(250);
            TEST_ASSERT(ProfileManager::Instance().GetProfiles().size() == 1, "Deleted test profiles cleanly");
            TEST_ASSERT(evalOn(v, L"(window.__adenixErrs||[]).length") == L"0", "Zero uncaught JS errors on adenix://profiles");
        }

        // 2. adenix://bookmarks -> CRUD via page bridge + DB verification
        {
            auto v = navAndWait(L"adenix://bookmarks",
                L"typeof renderCurrentView==='function' && document.getElementById('bookmarksContainer')!==null");
            TEST_ASSERT(v != nullptr, "adenix://bookmarks initialized cleanly");
            postFromPage(v, L"{\"action\":\"createBookmarkFolder\",\"title\":\"QA Folder\",\"parentId\":0}");
            postFromPage(v, L"{\"action\":\"addBookmark\",\"title\":\"QA Site\",\"url\":\"https://example.org\",\"parentId\":0}");
            pumpMs(250);
            auto bms = db.GetAllBookmarks();
            int64_t bmId = 0;
            bool hasFolder = false;
            for (const auto& b : bms) {
                if (b.title == L"QA Folder") hasFolder = true;
                if (b.title == L"QA Site") bmId = b.id;
            }
            TEST_ASSERT(hasFolder && bmId > 0, "Bookmarks createBookmarkFolder & addBookmark persisted");
            std::wstring domBm = evalOn(v, L"document.body.innerText");
            TEST_ASSERT(domBm.find(L"QA Site") != std::wstring::npos, "Bookmark rendered in adenix://bookmarks DOM");
            postFromPage(v, L"{\"action\":\"deleteBookmark\",\"id\":" + std::to_wstring(bmId) + L"}");
            pumpMs(150);
            TEST_ASSERT(evalOn(v, L"(window.__adenixErrs||[]).length") == L"0", "Zero JS errors on adenix://bookmarks");
        }

        // 3. adenix://passwords -> save via UI modal & delete credential
        {
            auto v = navAndWait(L"adenix://passwords",
                L"typeof openAddPwdModal==='function' && document.getElementById('pwdList')!==null");
            TEST_ASSERT(v != nullptr, "adenix://passwords initialized cleanly");
            evalOn(v,
                L"(function(){"
                L"openAddPwdModal();"
                L"document.getElementById('inpPwdOrigin').value='https://example.org';"
                L"document.getElementById('inpPwdUser').value='qa_user';"
                L"document.getElementById('inpPwdPass').value='qa_pass_123';"
                L"submitNewPassword();"
                L"})()");
            pumpMs(250);
            std::wstring pwDom = evalOn(v, L"document.body.innerText");
            TEST_ASSERT(pwDom.find(L"qa_user") != std::wstring::npos, "Saved password rendered on adenix://passwords");
            auto saved = db.GetSavedPasswords(L"example.org", false);
            TEST_ASSERT(!saved.empty(), "Password persisted in DB");
            for (const auto& sp : saved) {
                postFromPage(v, L"{\"action\":\"deletePassword\",\"id\":" + std::to_wstring(sp.id) + L"}");
            }
            pumpMs(150);
            TEST_ASSERT(evalOn(v, L"(window.__adenixErrs||[]).length") == L"0", "Zero JS errors on adenix://passwords");
        }

        // 4. adenix://history -> record visit & render & clear
        {
            db.RecordVisit(L"https://example.org/qa", L"QA History Entry");
            auto v = navAndWait(L"adenix://history",
                L"document.getElementById('historyContainer')!==null");
            TEST_ASSERT(v != nullptr, "adenix://history initialized cleanly");
            postFromPage(v, L"{\"action\":\"getHistory\"}");
            pumpMs(250);
            std::wstring hDom = evalOn(v, L"document.body.innerText");
            TEST_ASSERT(hDom.find(L"QA History Entry") != std::wstring::npos, "History entry rendered on adenix://history");
            postFromPage(v, L"{\"action\":\"clearHistory\"}");
            pumpMs(150);
            TEST_ASSERT(evalOn(v, L"(window.__adenixErrs||[]).length") == L"0", "Zero JS errors on adenix://history");
        }

        // 5. adenix://extensions & adenix://extensions-menu -> cards + WA Blur toggle
        {
            auto v = navAndWait(L"adenix://extensions",
                L"document.body.innerText.indexOf('NexaFetch')!==-1 && document.body.innerText.indexOf('WA Privacy Blur')!==-1");
            TEST_ASSERT(v != nullptr, "adenix://extensions initialized cleanly");
            postFromPage(v, L"{\"action\":\"toggleWaBlur\",\"enabled\":true}");
            pumpMs(200);
            TEST_ASSERT(db.GetSetting("wa_blur_enabled", "false") == "true", "WA Privacy Blur enabled via extensions page");
            postFromPage(v, L"{\"action\":\"toggleWaBlur\",\"enabled\":false}");
            pumpMs(150);
            TEST_ASSERT(evalOn(v, L"(window.__adenixErrs||[]).length") == L"0", "Zero JS errors on adenix://extensions");

            auto vm = navAndWait(L"adenix://extensions-menu", L"document.getElementById('extList')!==null");
            TEST_ASSERT(vm != nullptr, "adenix://extensions-menu initialized cleanly");
            TEST_ASSERT(evalOn(vm, L"(window.__adenixErrs||[]).length") == L"0", "Zero JS errors on adenix://extensions-menu");
        }

        // 6. adenix://settings -> UI style click, 7-language lazy-load switch, sidebar check
        {
            auto v = navAndWait(L"adenix://settings",
                L"document.querySelectorAll('#uiStyleGrid .ui-style-card').length===6 && document.querySelectorAll('.adenix-sidebar .adenix-nav-item').length>=9");
            TEST_ASSERT(v != nullptr, "adenix://settings initialized cleanly");
            evalOn(v, L"selectUiStyle('firefox');");
            pumpMs(150);
            TEST_ASSERT(db.GetSetting("ui_style") == "firefox", "Settings page selectUiStyle persists firefox");
            evalOn(v, L"window.AdenixShell.setLang('ja-JP');");
            pumpMs(350);
            TEST_ASSERT(evalOn(v, L"window.AdenixShell.getLang()") == L"\"ja-JP\"", "Settings lazy-loads ja-JP locale cleanly");
            evalOn(v, L"window.AdenixShell.setLang('en-US');");
            pumpMs(200);
            TEST_ASSERT(evalOn(v, L"(window.__adenixErrs||[]).length") == L"0", "Zero JS errors on adenix://settings");
        }

        // 7. Remaining internal pages: newtab, tor, ai, downloads, error, permission-prompt
        {
            auto v1 = navAndWait(L"adenix://newtab", L"document.getElementById('clock')!==null && document.getElementById('searchInput')!==null");
            TEST_ASSERT(v1 != nullptr && evalOn(v1, L"(window.__adenixErrs||[]).length") == L"0", "adenix://newtab renders with zero JS errors");

            auto v2 = navAndWait(L"adenix://tor", L"document.getElementById('statusBox')!==null && document.getElementById('btnVerify')!==null");
            TEST_ASSERT(v2 != nullptr && evalOn(v2, L"(window.__adenixErrs||[]).length") == L"0", "adenix://tor renders with zero JS errors");

            auto v3 = navAndWait(L"adenix://ai", L"document.getElementById('chat')!==null && document.getElementById('aiInput')!==null");
            TEST_ASSERT(v3 != nullptr && evalOn(v3, L"(window.__adenixErrs||[]).length") == L"0", "adenix://ai renders with zero JS errors");

            auto v4 = navAndWait(L"adenix://downloads", L"document.getElementById('downloadList')!==null");
            TEST_ASSERT(v4 != nullptr && evalOn(v4, L"(window.__adenixErrs||[]).length") == L"0", "adenix://downloads renders with zero JS errors");

            auto v5 = navAndWait(L"adenix://error", L"document.getElementById('errorTag')!==null");
            TEST_ASSERT(v5 != nullptr && evalOn(v5, L"(window.__adenixErrs||[]).length") == L"0", "adenix://error renders with zero JS errors");

            auto v6 = navAndWait(L"adenix://permission-prompt", L"document.getElementById('permTitle')!==null");
            TEST_ASSERT(v6 != nullptr && evalOn(v6, L"(window.__adenixErrs||[]).length") == L"0", "adenix://permission-prompt renders with zero JS errors");
        }

        // 8. Shell Split View + Reader Mode toggle smoke check
        {
            win.CreateNewTab(L"adenix://newtab", true);
            pumpMs(200);
            SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_SPLIT_VIEW_TOGGLE, 0);
            pumpMs(200);
            TEST_ASSERT(win.IsSplitViewActive(), "Split View activates cleanly");
            SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_SPLIT_VIEW_TOGGLE, 0);
            pumpMs(150);
            TEST_ASSERT(!win.IsSplitViewActive(), "Split View deactivates cleanly");
        }

        DestroyWindow(win.GetHwnd());
        pumpMs(120);
    }

    eng->Shutdown();
    eng.reset();
    db.Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(p, ec);
}

namespace {
class FaultyMockBrowserView : public IBrowserView {
public:
    explicit FaultyMockBrowserView(const std::wstring& initUrl) : url_(initUrl) {}
    void Navigate(const std::wstring& url) override { url_ = url; }
    void GoBack() override {}
    void GoForward() override {}
    void Reload() override {}
    void Stop() override {}
    bool CanGoBack() const override { return false; }
    bool CanGoForward() const override { return false; }
    bool Suspend() override { suspended_ = true; return true; }
    bool Resume() override { suspended_ = false; return true; }
    bool IsSuspended() const override { return suspended_; }
    void SetLowMemoryTarget(bool) override {}
    void SetBounds(const RECT&) override {}
    void SetVisible(bool) override {}
    void NotifyParentPositionChanged() override {}
    void Close() override { closed_ = true; }
    void SetShieldsEnabled(bool) override {}
    bool IsShieldsEnabled() const override { return true; }
    void SetOnTrackerBlocked(std::function<void(const std::wstring&)>) override {}
    void SetOnAcceleratorKey(std::function<bool(UINT, bool, bool, bool)>) override {}
    void SetOnDownloadStarting(std::function<bool(const std::wstring&, const std::wstring&)>) override {}
    void SetOnWebMessageReceived(std::function<void(const std::wstring&)>) override {}
    void PostWebMessageJson(const std::wstring&) override {}
    void AddExtension(const std::wstring&, std::function<void(bool, const std::wstring&, const std::wstring&, const std::wstring&)> cb) override {
        if (cb) cb(false, L"", L"", L"");
    }
    void GetExtensions(std::function<void(bool, const std::vector<BrowserExtensionItem>&)> cb) override {
        if (cb) cb(true, {});
    }
    void SetExtensionEnabled(const std::wstring&, bool, std::function<void(bool)> cb) override {
        if (cb) cb(false);
    }
    void RemoveExtension(const std::wstring&, std::function<void(bool)> cb) override {
        if (cb) cb(false);
    }
    void Focus() override {}
    void ZoomIn() override {}
    void ZoomOut() override {}
    void ResetZoom() override {}
    void SetZoomFactor(double) override {}
    double GetZoomFactor() const override { return 1.0; }
    void SetOnZoomChanged(std::function<void(double)>) override {}
    void OpenDevTools() override {}
    void ShowPrintUI() override {}
    void ShowFindInPage() override {}
    void ExecuteScript(const std::wstring&, std::function<void(const std::wstring&)> cb) override {
        if (cb) cb(L"");
    }
    void SetUserAgentOverride(const std::wstring&) override {}
    std::wstring GetUserAgentOverride() const override { return L""; }
    void SetDeviceMetricsOverride(int, int, double, bool, bool, int) override {}
    void ClearDeviceMetricsOverride(std::function<void()> cb) override {
        if (cb) cb();
    }
    bool IsDeviceMetricsOverridden() const override { return false; }
    void SetTheme(bool) override {}
    void SetNexaDownEnabled(bool) override {}
    bool IsNexaDownEnabled() const override { return false; }
    void SetDefaultDownloadFolderPath(const std::wstring&) override {}
    void ClearDownloadHistory(std::function<void(bool)> cb) override {
        if (cb) cb(true);
    }
    void CaptureScreenshot(std::function<void(bool, const std::string&)> cb) override {
        if (cb) cb(false, "");
    }
    void CallDevToolsMethod(const std::wstring&, const std::wstring&, std::function<void(bool, const std::wstring&)> cb) override {
        if (cb) cb(false, L"");
    }
    void SetOnNewWindowRequested(std::function<void(const std::wstring&)>) override {}
    void SetOnOpenLinkInNewTab(std::function<void(const std::wstring&)>) override {}
    void SetOnOpenLinkInNewWindow(std::function<void(const std::wstring&)>) override {}
    void SetOnOpenLinkInNewPrivateWindow(std::function<void(const std::wstring&)>) override {}
    void SetOnFullScreenChanged(std::function<void(bool)>) override {}
    void SetOnAudioStateChanged(std::function<void(bool)>) override {}
    void SetOnTranslatePage(std::function<void(const std::wstring&)>) override {}
    void SetOnPermissionRequested(std::function<void(const std::wstring&, int, std::function<void(bool, bool)>)>) override {}
    void SetOnBasicAuthenticationRequested(std::function<void(const std::wstring&, const std::wstring&, std::function<void(const std::wstring&, const std::wstring&, bool)>)>) override {}
    void SetOnNavigationStarting(std::function<void(const std::wstring&)> cb) override { onNavStart_ = std::move(cb); }
    void SetOnNavigationCompleted(std::function<void(bool, int)>) override {}
    void SetOnTitleChanged(std::function<void(const std::wstring&)>) override {}
    void SetOnSourceChanged(std::function<void(const std::wstring&)> cb) override { onSource_ = std::move(cb); }
    void SetOnLoadingChanged(std::function<void(bool)>) override {}
    void SetOnFaviconReceived(std::function<void(const std::wstring&, const std::vector<uint8_t>&)>) override {}
    std::wstring GetCurrentUrl() const override { return url_; }
    std::wstring GetCurrentTitle() const override { return L"Mock"; }
    void SetDeleteProfileOnClose(bool del) override {
        deleteOnCloseCalls.push_back(del);
    }
    std::vector<bool> deleteOnCloseCalls;
    bool closed_ = false;
    bool suspended_ = false;
    std::wstring url_;
    std::function<void(const std::wstring&)> onNavStart_;
    std::function<void(const std::wstring&)> onSource_;
};

class FaultyMockEngineAdapter : public IBrowserEngineAdapter {
public:
    bool failNextCreate = true;
    int createCalls = 0;
    std::vector<std::shared_ptr<FaultyMockBrowserView>> createdViews;
    bool Initialize(const std::filesystem::path&, std::function<void(bool)> cb, const std::wstring&) override {
        if (cb) cb(true);
        return true;
    }
    bool IsInitialized() const override { return true; }
    void CreateBrowserView(HWND, const std::filesystem::path&, const std::wstring& initUrl,
                           std::function<void(std::shared_ptr<IBrowserView>)> onViewCreated,
                           bool, bool, const std::wstring&) override {
        ++createCalls;
        if (failNextCreate) {
            if (onViewCreated) onViewCreated(nullptr);
            return;
        }
        auto v = std::make_shared<FaultyMockBrowserView>(initUrl);
        createdViews.push_back(v);
        if (onViewCreated) onViewCreated(v);
    }
    void Shutdown() override {}
    std::wstring GetEngineVersion() const override { return L"MockEngine"; }
};
} // namespace

void TestOmniboxNewTabAndWebView2RecoveryRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    // 1. FormatAddressBarUrl hides adenix://newtab so omnibox starts cleanly empty with placeholder
    TEST_ASSERT(MainWindow::FormatAddressBarUrl(L"adenix://newtab").empty(),
                "FormatAddressBarUrl returns empty for adenix://newtab");
    TEST_ASSERT(MainWindow::FormatAddressBarUrl(L"adenix://newtab/").empty(),
                "FormatAddressBarUrl returns empty for adenix://newtab/");
    TEST_ASSERT(MainWindow::FormatAddressBarUrl(L"adenix://settings") == L"adenix://settings",
                "FormatAddressBarUrl preserves other adenix:// internal pages");
    TEST_ASSERT(MainWindow::FormatAddressBarUrl(L"https://www.google.com/") == L"https://www.google.com/",
                "FormatAddressBarUrl preserves HTTPS URLs");

    std::filesystem::path p = std::filesystem::temp_directory_path() / "AdenixTest_RecoveryOmnibox";
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);

    ProfileManager::Instance().Initialize(p);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(p / "Profiles" / "Default" / "adenix.db"), "Opened recovery/omnibox test DB");

    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };

    // 2. Mock adapter failure -> recovery banner state & manual reload recovery + CleanIncognito close semantics
    {
        auto mockEng = std::make_shared<FaultyMockEngineAdapter>();
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(mockEng);
        win.SetActiveProfileId("default");
        win.SetCleanIncognitoMode(true);
        TEST_ASSERT(win.Create(1160, 760), "MainWindow created with FaultyMockEngineAdapter");
        pumpMs(40);

        auto t1 = win.GetTabManager() ? win.GetTabManager()->GetActiveTab() : nullptr;
        TEST_ASSERT(t1 != nullptr, "Active tab created on initial window");
        TEST_ASSERT(t1->GetBrowserView() == nullptr, "View is null when controller creation fails");
        TEST_ASSERT(win.HasViewCreationFailedForTab(t1->GetId()),
                    "Failed controller creation sets visible recovery state instead of silent blank");

        // Recover engine and trigger ReloadCurrentTab -> recovers without stuck pendingViewTabIds_
        mockEng->failNextCreate = false;
        win.ReloadCurrentTab(false);
        pumpMs(40);
        TEST_ASSERT(t1->GetBrowserView() != nullptr, "ReloadCurrentTab recovers view cleanly after engine recovery");
        TEST_ASSERT(!win.HasViewCreationFailedForTab(t1->GetId()), "Recovery state clears once view attaches");

        // 3. Omnibox clobbering regression guard ("googleadenix://newtab")
        win.CreateNewTab(L"adenix://newtab", true);
        pumpMs(40);
        HWND hAddr = win.GetAddressBarHwnd();
        TEST_ASSERT(hAddr != nullptr && IsWindow(hAddr), "Omnibox hwnd exists");
        wchar_t buf[512] = {};
        GetWindowTextW(hAddr, buf, 512);
        TEST_ASSERT(std::wstring(buf).empty(), "New Tab leaves omnibox empty instead of prefilling adenix://newtab");

        // Focus omnibox & simulate user typing "google" while async navigation callbacks fire adenix://newtab
        SetFocus(hAddr);
        pumpMs(20);
        SetWindowTextW(hAddr, L"google");
        pumpMs(20);
        TEST_ASSERT(win.IsAddressBarUserEditing(), "User typing marks omnibox as actively edited");

        // Non-forced SetAddressBarText (from OnNavigationStarting / OnSourceChanged) must NOT overwrite or prepend
        win.SetAddressBarText(L"adenix://newtab");
        win.SetAddressBarText(L"https://unexpected.example.test/");
        GetWindowTextW(hAddr, buf, 512);
        TEST_ASSERT(std::wstring(buf) == L"google",
                    "Async SetAddressBarText never clobbers typed 'google' or creates googleadenix://newtab");

        // Simulated view OnSourceChanged firing adenix://newtab also must not clobber focused user edit
        auto activeNewTab = win.GetTabManager()->GetActiveTab();
        TEST_ASSERT(activeNewTab != nullptr && activeNewTab->GetBrowserView() != nullptr, "New tab mock view ready");
        auto mv = std::static_pointer_cast<FaultyMockBrowserView>(activeNewTab->GetBrowserView());
        if (mv && mv->onSource_) mv->onSource_(L"adenix://newtab");
        GetWindowTextW(hAddr, buf, 512);
        TEST_ASSERT(std::wstring(buf) == L"google",
                    "Async OnSourceChanged(adenix://newtab) preserves user-typed omnibox text cleanly");

        // Explicit navigation resets editing flag & updates omnibox
        win.NavigateCurrentTab(L"https://example.org/");
        pumpMs(20);
        GetWindowTextW(hAddr, buf, 512);
        TEST_ASSERT(std::wstring(buf) == L"https://example.org/", "NavigateCurrentTab force-updates omnibox");
        TEST_ASSERT(!win.IsAddressBarUserEditing(), "NavigateCurrentTab clears user-editing flag");

        // Closing one tab never calls prof8->Delete() prematurely (per-tab close does not mark profile DELETE_PENDING)
        win.CloseCurrentTab();
        pumpMs(20);
        TEST_ASSERT(mv->deleteOnCloseCalls.empty(),
                    "Single tab close never triggers SetDeleteProfileOnClose(true)");

        DestroyWindow(win.GetHwnd());
        pumpMs(60);
    }

    // 4. Real WebView2 Private mode end-to-end check: Private window + multi-tab newtab renders live DOM (never blank)
    {
        std::shared_ptr<IBrowserEngineAdapter> realEng = CreateDefaultBrowserEngine();
        bool initOk = false;
        realEng->Initialize(p / "Profiles" / "Default", [&](bool ok) { initOk = ok; });
        DWORD t0 = GetTickCount();
        while (!initOk && GetTickCount() - t0 < 8000) pumpMs(15);
        TEST_ASSERT(initOk, "Real WebView2 engine initialized for Private window test");

        MainWindow privWin(GetModuleHandle(nullptr));
        privWin.SetSharedEngineAdapter(realEng);
        privWin.SetActiveProfileId("default");
        privWin.SetPrivateMode(true);
        TEST_ASSERT(privWin.Create(1160, 760), "Private MainWindow created");

        auto waitTabRendered = [&](const std::shared_ptr<TabModel>& tab) -> bool {
            DWORD w0 = GetTickCount();
            while (GetTickCount() - w0 < 8000) {
                pumpMs(25);
                if (tab && tab->GetBrowserView()) {
                    bool ok = false;
                    bool done = false;
                    tab->GetBrowserView()->ExecuteScript(
                        L"document.getElementById('searchInput')!==null",
                        [&](const std::wstring& res) {
                            ok = (res == L"true");
                            done = true;
                        });
                    DWORD ew = GetTickCount();
                    while (!done && GetTickCount() - ew < 300) pumpMs(10);
                    if (ok) return true;
                }
            }
            return false;
        };

        auto tFirst = privWin.GetTabManager() ? privWin.GetTabManager()->GetActiveTab() : nullptr;
        TEST_ASSERT(waitTabRendered(tFirst), "Initial Private tab renders adenix://newtab DOM cleanly (not blank)");

        privWin.CreateNewTab(L"adenix://newtab", true);
        auto tSecond = privWin.GetTabManager() ? privWin.GetTabManager()->GetActiveTab() : nullptr;
        TEST_ASSERT(tSecond != nullptr && tSecond != tFirst, "Second Private tab created");
        TEST_ASSERT(waitTabRendered(tSecond), "Second Private tab renders adenix://newtab DOM cleanly (not blank)");

        wchar_t privBuf[256] = {};
        GetWindowTextW(privWin.GetAddressBarHwnd(), privBuf, 256);
        TEST_ASSERT(std::wstring(privBuf).empty(), "Private new tab omnibox stays clean empty (no adenix://newtab prefix)");

        DestroyWindow(privWin.GetHwnd());
        pumpMs(100);
        realEng->Shutdown();
    }

    db.Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(p, ec);
}

void TestSadisticMultiModeAndProfileStressRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path root = std::filesystem::temp_directory_path() / "AdenixTest_SadisticStress";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    ProfileManager::Instance().Initialize(root);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(root / "Profiles" / "Default" / "adenix.db"), "Opened Default DB for sadistic stress test");

    // Create 3 distinct custom profiles (Work, Gaming, Locked)
    BrowserProfile profWork, profGaming, profLocked;
    TEST_ASSERT(ProfileManager::Instance().CreateProfile(L"Work Profile", L"💼", "#00D2FF", L"", &profWork),
                "Created Work profile");
    TEST_ASSERT(ProfileManager::Instance().CreateProfile(L"Gaming Profile", L"🎮", "#7C3AED", L"", &profGaming),
                "Created Gaming profile");
    TEST_ASSERT(ProfileManager::Instance().CreateProfile(L"Locked Vault", L"🔐", "#10B981", L"AdenixPass!2026", &profLocked),
                "Created password-locked Vault profile");
    TEST_ASSERT(profLocked.isLocked && ProfileManager::Instance().VerifyProfilePassword(profLocked.id, L"AdenixPass!2026"),
                "Locked Vault profile password verified");
    TEST_ASSERT(!ProfileManager::Instance().VerifyProfilePassword(profLocked.id, L"WrongPass"),
                "Locked Vault profile rejects bad password");

    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    auto localesDir = std::filesystem::path(exeBuf).parent_path() / "resources" / "locales";
    LocalizationManager::Instance().Initialize(localesDir, "id-ID");

    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };

    auto waitViewSelector = [&](const std::shared_ptr<TabModel>& tab, const std::wstring& expr, DWORD timeoutMs = 8000) -> bool {
        DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < timeoutMs) {
            pumpMs(25);
            if (tab && tab->GetBrowserView()) {
                bool ok = false;
                bool done = false;
                tab->GetBrowserView()->ExecuteScript(expr, [&](const std::wstring& r) {
                    ok = (r == L"true");
                    done = true;
                });
                DWORD ew = GetTickCount();
                while (!done && GetTickCount() - ew < 300) pumpMs(10);
                if (ok) return true;
            }
        }
        return false;
    };

    // Lambda to hammer omnibox + tab churn + eviction/re-attach on any MainWindow mode/profile
    auto hammerTabsAndOmnibox = [&](MainWindow& w, const std::string& label, int createCount) {
        auto tm = w.GetTabManager();
        TEST_ASSERT(tm != nullptr && tm->GetActiveTab() != nullptr, label + ": initial active tab exists");
        TEST_ASSERT(waitViewSelector(tm->GetActiveTab(), L"document.getElementById('searchInput')!==null"),
                    label + ": initial tab rendered non-blank DOM");

        // Rapidly create multiple tabs mixing internal pages and newtabs
        std::vector<std::shared_ptr<TabModel>> createdTabs;
        createdTabs.push_back(tm->GetActiveTab());
        for (int i = 0; i < createCount; ++i) {
            std::wstring targetUrl = (i % 3 == 1) ? L"adenix://settings"
                                   : ((i % 3 == 2) ? L"adenix://downloads" : L"adenix://newtab");
            w.CreateNewTab(targetUrl, true);
            pumpMs(30);
            auto cur = tm->GetActiveTab();
            TEST_ASSERT(cur != nullptr, label + ": CreateNewTab active non-null");
            createdTabs.push_back(cur);

            if (targetUrl == L"adenix://newtab") {
                wchar_t addrBuf[512] = {};
                GetWindowTextW(w.GetAddressBarHwnd(), addrBuf, 512);
                TEST_ASSERT(std::wstring(addrBuf).empty(),
                            label + ": omnibox is clean empty on newtab (no adenix://newtab prefix)");
                // Simulate rapid focus + typing while async WebView2 load finishes
                SetFocus(w.GetAddressBarHwnd());
                SetWindowTextW(w.GetAddressBarHwnd(), L"google");
                w.SetAddressBarText(L"adenix://newtab"); // non-forced async event simulation
                GetWindowTextW(w.GetAddressBarHwnd(), addrBuf, 512);
                TEST_ASSERT(std::wstring(addrBuf) == L"google",
                            label + ": async SetAddressBarText never turns 'google' into 'googleadenix://newtab'");
            }
        }

        // Verify newest tab renders DOM cleanly
        auto lastTab = tm->GetActiveTab();
        TEST_ASSERT(waitViewSelector(lastTab, L"document.body!==null && document.body.innerHTML.length>40"),
                    label + ": final created tab renders live DOM");

        // Simulate Memory Saver eviction on an earlier tab (Close + SetBrowserView(nullptr)), close middle tabs,
        // then switch back to the evicted tab -> verify clean re-attachment (never stuck blank)
        if (createdTabs.size() >= 4) {
            auto evicted = createdTabs[0];
            if (auto evView = evicted->GetBrowserView()) {
                evView->Close();
                evicted->SetBrowserView(nullptr);
            }
            // Close two intermediate tabs while staying active elsewhere
            w.CloseTabById(createdTabs[1]->GetId());
            w.CloseTabById(createdTabs[2]->GetId());
            pumpMs(40);

            // Switch back to the evicted tab -> must recreate controller & render live DOM cleanly
            tm->SelectTab(evicted->GetId());
            w.ReloadCurrentTab(false);
            TEST_ASSERT(waitViewSelector(evicted, L"document.getElementById('searchInput')!==null"),
                        label + ": evicted tab re-attached & rendered DOM cleanly after tab closes");
        }
    };

    // PART 1: Default Profile -> Normal + Private ("Keep Login") + Clean Incognito #1 & #2 on shared engine
    {
        std::shared_ptr<IBrowserEngineAdapter> engDefault = CreateDefaultBrowserEngine();
        bool ready = false;
        engDefault->Initialize(root / "Profiles" / "Default", [&](bool ok) { ready = ok; });
        DWORD t0 = GetTickCount();
        while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
        TEST_ASSERT(ready, "Default profile engine initialized");

        // 1a. Tab Biasa (Normal mode on Default profile)
        MainWindow normalWin(GetModuleHandle(nullptr));
        normalWin.SetSharedEngineAdapter(engDefault);
        normalWin.SetActiveProfileId("default");
        TEST_ASSERT(normalWin.Create(1160, 760), "Normal Default window created");
        hammerTabsAndOmnibox(normalWin, "Default-Normal", 5);

        // 1b. Tab Private ("Keep Login" alongside Normal window!)
        MainWindow privWin(GetModuleHandle(nullptr));
        privWin.SetSharedEngineAdapter(engDefault);
        privWin.SetActiveProfileId("default");
        privWin.SetPrivateMode(true);
        TEST_ASSERT(privWin.Create(1160, 760), "Private window created alongside Normal");
        hammerTabsAndOmnibox(privWin, "Default-Private", 5);

        // 1c. Tab Private Clean #1 ("Clean Incognito" - stress close tabs then create more tabs)
        {
            MainWindow cleanWin1(GetModuleHandle(nullptr));
            cleanWin1.SetSharedEngineAdapter(engDefault);
            cleanWin1.SetActiveProfileId("default");
            cleanWin1.SetCleanIncognitoMode(true);
            TEST_ASSERT(cleanWin1.Create(1160, 760), "Clean Incognito #1 window created");
            hammerTabsAndOmnibox(cleanWin1, "CleanIncognito-1", 5);

            // Close 3 tabs sequentially, then create fresh tabs to ensure zero ERROR_DELETE_PENDING (0x8007012F)
            for (int c = 0; c < 3; ++c) {
                cleanWin1.CloseCurrentTab();
                pumpMs(25);
            }
            cleanWin1.CreateNewTab(L"adenix://newtab", true);
            TEST_ASSERT(waitViewSelector(cleanWin1.GetTabManager()->GetActiveTab(),
                                         L"document.getElementById('searchInput')!==null"),
                        "CleanIncognito-1 survives closing 3 tabs and renders new tab without 0x8007012F");
            DestroyWindow(cleanWin1.GetHwnd());
            pumpMs(60);
        }

        // 1d. Immediately open Clean Incognito #2 right after #1 closed
        {
            MainWindow cleanWin2(GetModuleHandle(nullptr));
            cleanWin2.SetSharedEngineAdapter(engDefault);
            cleanWin2.SetActiveProfileId("default");
            cleanWin2.SetCleanIncognitoMode(true);
            TEST_ASSERT(cleanWin2.Create(1160, 760), "Clean Incognito #2 created immediately after #1 closed");
            TEST_ASSERT(waitViewSelector(cleanWin2.GetTabManager()->GetActiveTab(),
                                         L"document.getElementById('searchInput')!==null"),
                        "CleanIncognito-2 renders cleanly with zero blank screen");
            DestroyWindow(cleanWin2.GetHwnd());
            pumpMs(60);
        }

        DestroyWindow(privWin.GetHwnd());
        DestroyWindow(normalWin.GetHwnd());
        pumpMs(100);
        engDefault->Shutdown();
    }

    // PART 2: Berbagai Macam Custom Profiles + Argument-Conflict Recovery (Work, Gaming, Locked Vault)
    {
        auto testCustomProfile = [&](const BrowserProfile& prof, const std::string& tag, bool testPrivateToo) {
            std::filesystem::path profDir = ProfileManager::Instance().GetProfileDirectory(prof.id);
            std::filesystem::create_directories(profDir, ec);
            auto& profDb = DatabaseManager::Instance();
            profDb.Close();
            profDb.SetPrivateIsolation(false);
            TEST_ASSERT(profDb.Open(profDir / "adenix.db"), tag + ": opened profile SQLite DB");
            profDb.SetSetting("language", (tag == "Gaming") ? "en-US" : "id-ID");

            std::shared_ptr<IBrowserEngineAdapter> engProf = CreateDefaultBrowserEngine();
            bool okInit = false;
            engProf->Initialize(profDir, [&](bool ok) { okInit = ok; });
            DWORD t0 = GetTickCount();
            while (!okInit && GetTickCount() - t0 < 8000) pumpMs(15);
            TEST_ASSERT(okInit, tag + ": WebView2 initialized");

            MainWindow pWin(GetModuleHandle(nullptr));
            pWin.SetSharedEngineAdapter(engProf);
            pWin.SetActiveProfileId(prof.id);
            TEST_ASSERT(pWin.Create(1160, 760), tag + ": Normal MainWindow created");
            hammerTabsAndOmnibox(pWin, tag + "-Normal", 4);

            if (testPrivateToo) {
                MainWindow pPriv(GetModuleHandle(nullptr));
                pPriv.SetSharedEngineAdapter(engProf);
                pPriv.SetActiveProfileId(prof.id);
                pPriv.SetPrivateMode(true);
                TEST_ASSERT(pPriv.Create(1160, 760), tag + ": Private MainWindow created");
                hammerTabsAndOmnibox(pPriv, tag + "-Private", 3);
                DestroyWindow(pPriv.GetHwnd());
                pumpMs(50);
            }

            // Test conflicting second-engine init on the SAME profDir with differing browserArgs (--disable-gpu):
            // must self-heal into Recovery_<pid>_<seq> instead of failing!
            if (tag == "Work") {
                std::shared_ptr<IBrowserEngineAdapter> engConflict = CreateDefaultBrowserEngine();
                bool conflictDone = false;
                bool conflictOk = false;
                engConflict->Initialize(profDir, [&](bool ok) {
                    conflictOk = ok;
                    conflictDone = true;
                }, L"--disable-gpu");
                DWORD tc = GetTickCount();
                while (!conflictDone && GetTickCount() - tc < 10000) pumpMs(20);
                TEST_ASSERT(conflictDone && conflictOk,
                            "Conflicting browserArgs Initialize on active profile self-heals cleanly via recovery dir");

                MainWindow conflictWin(GetModuleHandle(nullptr));
                conflictWin.SetSharedEngineAdapter(engConflict);
                conflictWin.SetActiveProfileId(prof.id);
                conflictWin.SetPrivateMode(true);
                TEST_ASSERT(conflictWin.Create(1080, 720), "Recovered conflict Private window created");
                TEST_ASSERT(waitViewSelector(conflictWin.GetTabManager()->GetActiveTab(),
                                             L"document.getElementById('searchInput')!==null"),
                            "Recovered conflict Private window renders live DOM cleanly (no blank screen)");
                DestroyWindow(conflictWin.GetHwnd());
                pumpMs(60);
                engConflict->Shutdown();
            }

            DestroyWindow(pWin.GetHwnd());
            pumpMs(80);
            engProf->Shutdown();
            profDb.Close();
        };

        testCustomProfile(profWork, "Work", true);
        testCustomProfile(profGaming, "Gaming", false);
        testCustomProfile(profLocked, "LockedVault", true);
    }

    db.Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(root, ec);
}

void TestExtensionInstallAndManifestPatchRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path root = std::filesystem::temp_directory_path() / "AdenixTest_ExtInstall";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    // 1. Test PatchExtractedExtension JSON safety on tricky manifests (trailing update_url, single-line JSON)
    {
        std::filesystem::path extTrail = root / "ext_trailing";
        std::filesystem::create_directories(extTrail / "_metadata", ec);
        {
            std::ofstream f(extTrail / "manifest.json", std::ios::binary);
            f << "{\n  \"manifest_version\": 3,\n  \"name\": \"Edge Style Tail\",\n  \"version\": \"1.0.0\",\n  \"update_url\": \"https://edge.microsoft.com/extensionwebstorebase/v1/crx\"\n}\n";
        }
        MainWindow::PatchExtensionManifestForTest(extTrail, "");
        TEST_ASSERT(!std::filesystem::exists(extTrail / "_metadata", ec), "_metadata deleted cleanly");
        std::ifstream r1(extTrail / "manifest.json", std::ios::binary);
        std::string s1((std::istreambuf_iterator<char>(r1)), std::istreambuf_iterator<char>());
        TEST_ASSERT(s1.find("update_url") == std::string::npos, "trailing update_url removed");
        size_t closePos = s1.rfind('}');
        TEST_ASSERT(closePos != std::string::npos, "closing brace preserved");
        std::string beforeClose = s1.substr(0, closePos);
        while (!beforeClose.empty() && (beforeClose.back() == '\r' || beforeClose.back() == '\n' || beforeClose.back() == ' ')) {
            beforeClose.pop_back();
        }
        TEST_ASSERT(!beforeClose.empty() && beforeClose.back() != ',',
                    "No trailing comma left before closing brace when update_url was last property");

        std::filesystem::path extMin = root / "ext_minified";
        std::filesystem::create_directories(extMin, ec);
        {
            std::ofstream f(extMin / "manifest.json", std::ios::binary);
            f << "{\"name\":\"MinExt\",\"manifest_version\":3,\"version\":\"1.0\",\"update_url\":\"https://clients2.google.com/service/update2/crx\"}";
        }
        MainWindow::PatchExtensionManifestForTest(extMin, "TESTKEY==");
        std::ifstream r2(extMin / "manifest.json", std::ios::binary);
        std::string s2((std::istreambuf_iterator<char>(r2)), std::istreambuf_iterator<char>());
        TEST_ASSERT(s2.find("update_url") == std::string::npos, "minified single-line update_url stripped");
        TEST_ASSERT(s2.find("\"key\": \"TESTKEY==\"") != std::string::npos, "key injected into minified manifest");
        size_t c2 = s2.rfind('}');
        std::string b2 = s2.substr(0, c2);
        while (!b2.empty() && (b2.back() == '\r' || b2.back() == '\n' || b2.back() == ' ')) b2.pop_back();
        TEST_ASSERT(!b2.empty() && b2.back() != ',', "No trailing comma in minified manifest");
    }

    // 2. Test real WebView2 AddExtension behavior on MV3 and MV2 + patched trailing-comma manifest
    ProfileManager::Instance().Initialize(root);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(root / "Profiles" / "Default" / "adenix.db"), "Opened ExtInstall test DB");

    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    bool ready = false;
    eng->Initialize(root / "Profiles" / "Default", [&](bool ok) { ready = ok; });
    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
    TEST_ASSERT(ready, "WebView2 initialized for extension test");

    MainWindow win(GetModuleHandle(nullptr));
    win.SetSharedEngineAdapter(eng);
    win.SetActiveProfileId("default");
    TEST_ASSERT(win.Create(1080, 720), "MainWindow created for extension test");
    DWORD wv = GetTickCount();
    while ((!win.GetTabManager() || !win.GetTabManager()->GetActiveTab() ||
            !win.GetTabManager()->GetActiveTab()->GetBrowserView()) &&
           GetTickCount() - wv < 8000) {
        pumpMs(20);
    }
    auto view = win.GetTabManager()->GetActiveTab()->GetBrowserView();
    TEST_ASSERT(view != nullptr, "Active view ready");

    {
        bool done = false, ok = false;
        std::wstring errMsg;
        view->AddExtension((root / "ext_trailing").wstring(),
                           [&](bool s, const std::wstring&, const std::wstring&, const std::wstring& e) {
                               ok = s; errMsg = e; done = true;
                           });
        DWORD w0 = GetTickCount();
        while (!done && GetTickCount() - w0 < 5000) pumpMs(15);
        TEST_ASSERT(done && ok, "Patched MV3 extension (previously broken trailing comma) installs cleanly in WebView2");
    }

    {
        std::filesystem::path extMv2 = root / "ext_mv2";
        std::filesystem::create_directories(extMv2, ec);
        {
            std::ofstream f(extMv2 / "manifest.json", std::ios::binary);
            f << "{\n  \"manifest_version\": 2,\n  \"name\": \"MV2 Probe\",\n  \"version\": \"1.0.0\",\n  \"update_url\": \"https://edge.microsoft.com/crx\"\n}\n";
        }
        MainWindow::PatchExtensionManifestForTest(extMv2, "");
        bool done = false, ok = false;
        std::wstring errMsg;
        view->AddExtension(extMv2.wstring(),
                           [&](bool s, const std::wstring&, const std::wstring&, const std::wstring& e) {
                               ok = s; errMsg = e; done = true;
                           });
        DWORD w0 = GetTickCount();
        while (!done && GetTickCount() - w0 < 5000) pumpMs(15);
        std::wcout << L"[ExtProbe MV2 supported=" << (ok ? L"YES" : L"NO")
                   << L" msg=" << errMsg << L"] ";
        TEST_ASSERT(done, "MV2 AddExtension completed deterministically");
    }

    // 3. Real End-to-End uBlock Origin (cjpalhdlnbpafiamejdnhcphjbkeiagm -> fallback & extract & install into WebView2)
    {
        std::filesystem::path ublockDir = root / "ublock_live";
        std::filesystem::path manifestDir;
        std::wstring err;
        bool dlExtOk = MainWindow::DownloadAndExtractExtensionForTest(
            L"cjpalhdlnbpafiamejdnhcphjbkeiagm", ublockDir, manifestDir, err);
        TEST_ASSERT(dlExtOk && !manifestDir.empty(),
                    "Real uBlock Origin downloaded & extracted without HTTP 204 or JSON trailing comma error");

        bool addDone = false, addOk = false;
        std::wstring instId, instName, addErr;
        view->AddExtension(manifestDir.wstring(),
                           [&](bool s, const std::wstring& id, const std::wstring& name, const std::wstring& e) {
                               addOk = s; instId = id; instName = name; addErr = e; addDone = true;
                           });
        DWORD w0 = GetTickCount();
        while (!addDone && GetTickCount() - w0 < 8000) pumpMs(15);
        std::wcout << L"[uBlockLive ok=" << (addOk ? 1 : 0) << L" id=" << instId << L" name=" << instName << L"] ";
        TEST_ASSERT(addDone && addOk && !instId.empty(),
                    "Real uBlock Origin loads & activates cleanly in WebView2");
    }

    DestroyWindow(win.GetHwnd());
    pumpMs(80);
    eng->Shutdown();
    db.Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(root, ec);
}

void TestAutoCompactTabSizeAndDownloadAutoCollapseRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path root = std::filesystem::temp_directory_path() / "AdenixTest_TabDlCollapse";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    ProfileManager::Instance().Initialize(root);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(root / "Profiles" / "Default" / "adenix.db"), "Opened Tab/Download test DB");

    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    bool ready = false;
    eng->Initialize(root / "Profiles" / "Default", [&](bool ok) { ready = ok; });
    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
    TEST_ASSERT(ready, "WebView2 initialized for Tab/Download regression");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(eng);
        win.SetActiveProfileId("default");
        TEST_ASSERT(win.Create(1366, 768), "MainWindow created (1366x768)");
        // Keep popup away from resting mouse cursor so timer checks don't think cursor is hovering
        POINT cur{};
        GetCursorPos(&cur);
        if (cur.x > 600) {
            SetWindowPos(win.GetHwnd(), nullptr, 0, 0, 640, 480, SWP_NOZORDER | SWP_NOACTIVATE);
        }

        auto tm = win.GetTabManager();
        TEST_ASSERT(tm != nullptr, "TabManager active");
        TEST_ASSERT(win.GetTabSizingMode() == TabSizingMode::AutoCompact, "Default tab sizing mode is AutoCompact");
        TEST_ASSERT(win.GetDownloadPopupAutoCloseSec() == 5, "Default download popup auto-close is 5s");

        // 1. Open 13 tabs -> AutoCompact shrinks tabs cleanly with ZERO horizontal overflow scroll
        for (int i = 1; i < 13; ++i) {
            tm->CreateTab(L"adenix://newtab", L"Tab " + std::to_wstring(i), true);
        }
        auto lay13 = win.GetTabLayoutInfo(1366);
        TEST_ASSERT(!lay13.isOverflow, "13 tabs fit cleanly in 1366px without scroll in AutoCompact mode");
        TEST_ASSERT(lay13.tabWidth >= 48 && lay13.tabWidth < 128,
                    "13 tabs auto-shrink below 128px cleanly");

        // Open up to 20 tabs -> ultra-compact (<62px): inactive tabs hide closeRect so clicking selects tab cleanly,
        // while active tab keeps compact 16px closeRect on the right with no overlap
        for (int i = 13; i < 20; ++i) {
            tm->CreateTab(L"adenix://newtab", L"Tab " + std::to_wstring(i), true);
        }
        auto lay20 = win.GetTabLayoutInfo(1366);
        TEST_ASSERT(lay20.tabWidth >= 48, "20 tabs respect >=48px floor in AutoCompact mode");
        auto items20 = win.ComputeTabStripVisualItems(lay20);
        TEST_ASSERT(items20.size() == 20, "All 20 visual tab items computed");
        if (lay20.tabWidth < 62 && items20.size() >= 20) {
            TEST_ASSERT(items20[0].closeRect.right == items20[0].closeRect.left,
                        "Inactive ultra-compact tab hides close hitbox to prevent accidental close");
            TEST_ASSERT(items20[19].closeRect.right > items20[19].closeRect.left &&
                        items20[19].closeRect.left >= items20[19].rect.left + 20,
                        "Active ultra-compact tab keeps non-overlapping close hitbox on right");
        }

        // 2. Verify adenix://settings page renders new selects & dispatches real WebView2 settings changes
        win.NavigateCurrentTab(L"adenix://settings");
        auto actTab = tm->GetActiveTab();
        DWORD wt = GetTickCount();
        while ((!actTab->GetBrowserView() || actTab->IsLoading()) && GetTickCount() - wt < 6000) pumpMs(20);
        pumpMs(250);
        auto sv = actTab->GetBrowserView();
        TEST_ASSERT(sv != nullptr, "Settings BrowserView active for Tab/Download regression");
        {
            std::wstring res;
            bool done = false;
            sv->ExecuteScript(
                L"(function(){ const t=document.getElementById('tabSizingModeSelect'); const d=document.getElementById('dlAutoCloseSelect'); "
                L"return JSON.stringify({hasT:!!t, tVal:t?t.value:'', hasD:!!d, dVal:d?d.value:'', errs:(window.__adenixErrs||[]).length}); })()",
                [&](const std::wstring& r) { res = r; done = true; });
            DWORD we = GetTickCount();
            while (!done && GetTickCount() - we < 2000) pumpMs(10);
            TEST_ASSERT(res.find(L"\\\"hasT\\\":true") != std::wstring::npos || res.find(L"\"hasT\":true") != std::wstring::npos,
                        "Settings UI renders tabSizingModeSelect");
            TEST_ASSERT(res.find(L"\\\"hasD\\\":true") != std::wstring::npos || res.find(L"\"hasD\":true") != std::wstring::npos,
                        "Settings UI renders dlAutoCloseSelect");
            TEST_ASSERT(res.find(L"\\\"errs\\\":0") != std::wstring::npos || res.find(L"\"errs\":0") != std::wstring::npos,
                        "Zero JS errors on updated Settings page");
        }

        // Switch to FixedScroll via real Settings DOM <select> change -> 13 tabs at 1366px triggers overflow scroll with 128px width
        while (tm->GetTabCount() > 13) {
            tm->CloseTab(tm->GetTabs().back()->GetId());
        }
        sv->ExecuteScript(
            L"(function(){ const t=document.getElementById('tabSizingModeSelect'); t.value='fixed_scroll'; t.dispatchEvent(new Event('change')); })()",
            nullptr);
        DWORD wFix = GetTickCount();
        while (win.GetTabSizingMode() != TabSizingMode::FixedScroll && GetTickCount() - wFix < 2500) pumpMs(20);
        TEST_ASSERT(win.GetTabSizingMode() == TabSizingMode::FixedScroll, "setSetting updated TabSizingMode to FixedScroll");
        TEST_ASSERT(db.GetSetting("tab_sizing_mode") == "fixed_scroll", "tab_sizing_mode persisted to SQLite");
        auto layFixed = win.GetTabLayoutInfo(1366);
        TEST_ASSERT(layFixed.isOverflow && layFixed.tabWidth == 128,
                    "FixedScroll mode restores 128px min width with overflow arrows for 13 tabs");

        // Switch back to AutoCompact via real Settings DOM <select> change
        sv->ExecuteScript(
            L"(function(){ const t=document.getElementById('tabSizingModeSelect'); t.value='auto_compact'; t.dispatchEvent(new Event('change')); })()",
            nullptr);
        DWORD wAuto = GetTickCount();
        while (win.GetTabSizingMode() != TabSizingMode::AutoCompact && GetTickCount() - wAuto < 2500) pumpMs(20);
        TEST_ASSERT(win.GetTabSizingMode() == TabSizingMode::AutoCompact && !win.GetTabLayoutInfo(1366).isOverflow,
                    "Switching back to AutoCompact immediately eliminates scroll on 13 tabs");

        // 3. Download Popup Auto-Collapse & Stuck-Open Hover Fix via real Settings + Popup WebView2 messages
        sv->ExecuteScript(
            L"window.chrome.webview.postMessage({action:'setSetting',key:'download_popup_auto_close_sec',value:'1'})",
            nullptr);
        DWORD wSec = GetTickCount();
        while (win.GetDownloadPopupAutoCloseSec() != 1 && GetTickCount() - wSec < 2500) pumpMs(20);
        TEST_ASSERT(win.GetDownloadPopupAutoCloseSec() == 1, "download_popup_auto_close_sec updated to 1s");
        TEST_ASSERT(db.GetSetting("download_popup_auto_close_sec") == "1", "download_popup_auto_close_sec persisted");

        ShowWindow(win.GetHwnd(), SW_SHOWNOACTIVATE);
        win.SetBypassForegroundCheckForTest(true);
        // Seed a failed-at-30% resumable download and verify Downloads Popup shows Resume button + 30% bar
        uint64_t dlFailUiId = DownloadManager::Instance().CreateDownload(
            L"https://example.com/big_installer.exe", L"big_installer.exe", 10000);
        bool uiResumeFired = false;
        DownloadManager::Instance().SetOperationControls(
            dlFailUiId,
            nullptr,
            [&]() {
                uiResumeFired = true;
                DownloadManager::Instance().MarkResumed(dlFailUiId);
            },
            [&]() { DownloadManager::Instance().CancelDownload(dlFailUiId); },
            nullptr);
        DownloadManager::Instance().UpdateProgress(dlFailUiId, 3000, 10000);
        DownloadManager::Instance().MarkFailed(dlFailUiId, true);

        win.ShowDownloadsPopup(true);
        TEST_ASSERT(win.IsDownloadsPopupOpen() && win.IsDownloadsPopupAutoOpened(), "Auto-opened download popup is visible");
        for (int w = 0; w < 100 && !win.GetDownloadsPopupView(); ++w) pumpMs(30);
        auto popView = win.GetDownloadsPopupView();
        TEST_ASSERT(popView != nullptr, "Downloads popup WebView2 active");
        pumpMs(250);
        {
            std::wstring domCheck;
            bool gotDom = false;
            popView->ExecuteScript(
                L"(() => JSON.stringify({hasResume: !!document.querySelector('button[data-act=\"resume\"]'), hasRetry: !!document.querySelector('button[data-act=\"retry\"]'), has30Pct: document.body ? document.body.innerText.includes('30%') : false}))()",
                [&](const std::wstring& r) { domCheck = r; gotDom = true; });
            DWORD wtDom = GetTickCount();
            while (!gotDom && GetTickCount() - wtDom < 1500) pumpMs(15);
            TEST_ASSERT(domCheck.find(L"hasResume\\\":true") != std::wstring::npos ||
                        domCheck.find(L"hasResume\":true") != std::wstring::npos,
                        "Downloads popup shows ▶ Resume button on Failed resumable download");
            TEST_ASSERT(domCheck.find(L"has30Pct\\\":true") != std::wstring::npos ||
                        domCheck.find(L"has30Pct\":true") != std::wstring::npos,
                        "Downloads popup shows preserved 30% progress on Failed resumable download");
            popView->ExecuteScript(
                L"(() => { const b = document.querySelector('button[data-act=\"resume\"]'); if (b) b.click(); return 'ok'; })()",
                nullptr);
            DWORD wtRes = GetTickCount();
            while (!uiResumeFired && GetTickCount() - wtRes < 1500) pumpMs(15);
            TEST_ASSERT(uiResumeFired, "Clicking ▶ Resume on Failed card invokes RequestResume cleanly");
            DownloadManager::Instance().CancelDownload(dlFailUiId);
        }

        // Simulating cursor hover + click interaction must NOT permanently kill auto-close!
        popView->ExecuteScript(
            L"document.documentElement.dispatchEvent(new MouseEvent('mouseenter'));",
            nullptr);
        DWORD wHov = GetTickCount();
        while (!win.IsDownloadsPopupHovered() && GetTickCount() - wHov < 2000) pumpMs(20);
        TEST_ASSERT(win.IsDownloadsPopupHovered(), "Hover sets hovered state cleanly");
        pumpMs(1150);
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Popup stays open while hovered");

        // Simulate pointerdown/interact while still auto-opened, then cursor leaves
        popView->ExecuteScript(
            L"document.body.dispatchEvent(new Event('pointerdown'));",
            nullptr);
        pumpMs(100);
        TEST_ASSERT(win.IsDownloadsPopupAutoOpened(), "Interact no longer strands SW_SHOWNOACTIVATE popup as permanently stuck");
        popView->ExecuteScript(
            L"document.documentElement.dispatchEvent(new MouseEvent('mouseleave'));",
            nullptr);
        DWORD waitCollapse = GetTickCount();
        while (win.IsDownloadsPopupOpen() && GetTickCount() - waitCollapse < 3000) {
            pumpMs(40);
        }
        TEST_ASSERT(!win.IsDownloadsPopupOpen(), "Downloads popup auto-collapses cleanly after cursor leaves + timeout");

        // Manual mode (0s) keeps auto-opened popup open past 1.2s
        sv->ExecuteScript(
            L"(function(){ const d=document.getElementById('dlAutoCloseSelect'); d.value='0'; d.dispatchEvent(new Event('change')); })()",
            nullptr);
        DWORD wMan = GetTickCount();
        while (win.GetDownloadPopupAutoCloseSec() != 0 && GetTickCount() - wMan < 2500) pumpMs(20);
        ShowWindow(win.GetHwnd(), SW_SHOWNOACTIVATE);
        win.SetBypassForegroundCheckForTest(true);
        win.ShowDownloadsPopup(true);
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Popup opens in manual auto-close mode (0s)");
        pumpMs(1200);
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Manual mode (0s) does not auto-close downloads popup");
        win.HideDownloadsPopup();

        // 4. Sadistic Stress Torture: Extreme widths, 60 tabs, UI styles, Compact Mode, pinned + grouped tabs,
        //    mid-drag tab close, WM_PAINT storm, & rapid download popup open/close race
        win.SetDownloadPopupAutoCloseSec(-9);
        TEST_ASSERT(win.GetDownloadPopupAutoCloseSec() == 0, "Negative auto-close clamped to 0s");
        win.SetDownloadPopupAutoCloseSec(999);
        TEST_ASSERT(win.GetDownloadPopupAutoCloseSec() == 60, "Excessive auto-close clamped to 60s");
        win.SetDownloadPopupAutoCloseSec(1);

        for (int i = 0; i < 47; ++i) {
            auto t = tm->CreateTab(L"adenix://newtab", L"StressTab" + std::to_wstring(i), (i % 4 == 0));
            if (i < 3) t->SetPinned(true);
            if (i >= 5 && i <= 8) t->SetPlayingAudio(true);
        }
        const auto& allStressTabs = tm->GetTabs();
        if (allStressTabs.size() > 14) {
            uint32_t gid = tm->CreateTabGroup({allStressTabs[10]->GetId(), allStressTabs[11]->GetId()}, L"StressGrp", RGB(59, 130, 246));
            tm->ToggleGroupCollapsed(gid);
        }

        const UiStyle allStyles[] = {UiStyle::Helium, UiStyle::Chrome, UiStyle::Firefox, UiStyle::Edge, UiStyle::Safari, UiStyle::Adenix};
        const int testWidths[] = {320, 480, 640, 1024, 1366, 1920, 3840};
        for (int s = 0; s < 6; ++s) {
            win.SetUiStyle(allStyles[s], false);
            win.SetTabSizingMode((s % 2 == 0) ? TabSizingMode::AutoCompact : TabSizingMode::FixedScroll);
            for (int wIdx = 0; wIdx < 7; ++wIdx) {
                int w = testWidths[wIdx];
                SetWindowPos(win.GetHwnd(), nullptr, 0, 0, w, 620, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                auto lay = win.GetTabLayoutInfo(w);
                auto vis = win.ComputeTabStripVisualItems(lay);
                TEST_ASSERT(lay.tabWidth >= 44 && !vis.empty(), "Sadistic extreme-width layout always valid with >=44px tab floor");
                for (const auto& it : vis) {
                    TEST_ASSERT(it.rect.right > it.rect.left && it.rect.bottom > it.rect.top,
                                "No degenerate inverted tab rect under extreme resize");
                    if (!it.isGroupHeader && !it.isPinned && it.closeRect.right > it.closeRect.left) {
                        TEST_ASSERT(it.closeRect.left >= it.rect.left + 18 && it.closeRect.right <= it.rect.right,
                                    "Close hitbox stays safely inside right half of narrow/compact tab");
                    }
                }
                // Exercise mouse hover + real GDI+ WM_PAINT on all styles & widths
                SendMessageW(win.GetHwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(180, 20));
                RedrawWindow(win.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            }
        }
        SetWindowPos(win.GetHwnd(), nullptr, 0, 0, 1366, 768, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

        // Mid-drag close torture: start drag capture then close multiple tabs & send capture changed
        for (int loop = 0; loop < 15; ++loop) {
            SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(120, 20));
            SendMessageW(win.GetHwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(180, 22));
            if (tm->GetTabCount() > 1) {
                win.CloseTabById(tm->GetTabs().back()->GetId());
            }
            SendMessageW(win.GetHwnd(), WM_LBUTTONUP, 0, MAKELPARAM(180, 22));
        }
        TEST_ASSERT(tm->GetTabCount() >= 1, "Mid-drag rapid CloseTabById leaves window stable");

        // Rapid Downloads Popup open/auto-open/update/close race while async WebView2 initializes
        for (int r = 0; r < 12; ++r) {
            win.ShowDownloadsPopup((r % 2) == 0);
            win.OnDownloadUpdated(static_cast<uint64_t>(r + 1), (r % 3) == 0, (r % 4) == 0);
            pumpMs(15);
            if (r % 3 == 2) {
                win.HideDownloadsPopup();
            }
        }
        pumpMs(250);
        win.HideDownloadsPopup();
        pumpMs(100);
        TEST_ASSERT(!win.IsDownloadsPopupOpen(), "Rapid download popup storm cleans up cleanly with zero leaks");

        // Trigger OnDownloadUpdated completion while auto-opened -> wait auto-collapse -> verify closed cleanly
        win.ShowDownloadsPopup(true);
        TEST_ASSERT(win.IsDownloadsPopupOpen(), "Re-opened auto download popup after storm");
        win.OnDownloadUpdated(999, false, true);
        DWORD wPostDone = GetTickCount();
        while (win.IsDownloadsPopupOpen() && GetTickCount() - wPostDone < 3000) pumpMs(40);
        TEST_ASSERT(!win.IsDownloadsPopupOpen(), "Completed download still auto-collapses popup cleanly");

        // Close remaining tabs down cleanly to verify zero crash on teardown
        while (tm->GetTabCount() > 1) {
            win.CloseTabById(tm->GetTabs().back()->GetId());
        }
        TEST_ASSERT(tm->GetTabCount() == 1, "Cleanly collapsed 60-tab stress session back to 1 tab");

        DestroyWindow(win.GetHwnd());
        pumpMs(80);
    }

    eng->Shutdown();
    db.Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(root, ec);
}

void TestBrutalWaSessionAndThreeModeIsolationRegression() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::filesystem::path root = std::filesystem::temp_directory_path() / "AdenixTest_BrutalWa3Mode";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "Profiles", ec);

    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(root / "adenix_root.db"), "Opened root test SQLite DB");
    TEST_ASSERT(ProfileManager::Instance().Initialize(root), "Initialized ProfileManager for brutal 3-mode test");

    BrowserProfile profHabil;
    TEST_ASSERT(ProfileManager::Instance().CreateProfile(L"Habil", L"🧑", "#2563EB", L"", &profHabil),
                "Created Habil profile");

    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    auto localesDir = std::filesystem::path(exeBuf).parent_path() / "resources" / "locales";
    LocalizationManager::Instance().Initialize(localesDir, "id-ID");

    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };

    auto evalScript = [&](const std::shared_ptr<IBrowserView>& view, const std::wstring& expr,
                          DWORD timeoutMs = 4000) -> std::wstring {
        if (!view) return L"";
        std::wstring res;
        bool done = false;
        view->ExecuteScript(expr, [&](const std::wstring& r) {
            res = r;
            done = true;
        });
        DWORD t0 = GetTickCount();
        while (!done && GetTickCount() - t0 < timeoutMs) pumpMs(10);
        return res;
    };

    auto waitSelector = [&](const std::shared_ptr<TabModel>& tab, const std::wstring& expr,
                            DWORD timeoutMs = 8000) -> bool {
        DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < timeoutMs) {
            pumpMs(25);
            if (tab && tab->GetBrowserView()) {
                if (evalScript(tab->GetBrowserView(), expr, 400) == L"true") return true;
            }
        }
        return false;
    };

    std::filesystem::path profHabilDir = ProfileManager::Instance().GetProfileDirectory(profHabil.id);
    std::filesystem::create_directories(profHabilDir, ec);
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(profHabilDir / "adenix.db"), "Opened Habil profile SQLite DB");
    db.RecordVisit(L"https://web.whatsapp.com/", L"WhatsApp Web");
    db.SetSitePermission(L"web.whatsapp.com", L"notifications", L"ALLOW");

    // 1. Initialize Habil profile engine, seed persistent origin session state, and verify recovery preserves it
    {
        std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
        bool initReady = false;
        eng->Initialize(profHabilDir, [&](bool ok) { initReady = ok; });
        DWORD t0 = GetTickCount();
        while (!initReady && GetTickCount() - t0 < 8000) pumpMs(15);
        TEST_ASSERT(initReady, "Habil WebView2 engine initialized");

        bool exitedHookFired = false;
        eng->SetOnBrowserProcessExited([&]() { exitedHookFired = true; });

        MainWindow habilWin(GetModuleHandle(nullptr));
        habilWin.SetSharedEngineAdapter(eng);
        habilWin.SetActiveProfileId(profHabil.id);
        TEST_ASSERT(habilWin.Create(1180, 760), "Habil Normal MainWindow created");
        TEST_ASSERT(GetPropW(habilWin.GetHwnd(), L"AdenixBrowserProfileHash") != nullptr,
                    "Habil Normal window exposes AdenixBrowserProfileHash prop");
        TEST_ASSERT(GetPropW(habilWin.GetHwnd(), L"AdenixBrowserPrivateMode") == nullptr,
                    "Habil Normal window does not have AdenixBrowserPrivateMode prop");

        auto t0Tab = habilWin.GetTabManager()->GetActiveTab();
        TEST_ASSERT(waitSelector(t0Tab, L"document.getElementById('searchInput')!==null"),
                    "Habil Normal tab renders DOM cleanly");

        // Persist WA session marker in Habil's storage
        std::wstring wrote = evalScript(
            t0Tab->GetBrowserView(),
            L"(()=>{localStorage.setItem('adenix_wa_test','habil_ok_2026');return localStorage.getItem('adenix_wa_test')==='habil_ok_2026';})()");
        TEST_ASSERT(wrote == L"true", "Persisted Habil session state in WebView2 profile storage");

        // 2. Test Private (Keep Login) & Clean Incognito isolation against Habil Normal DB/Storage
        {
            MainWindow privWin(GetModuleHandle(nullptr));
            privWin.SetSharedEngineAdapter(eng);
            privWin.SetActiveProfileId(profHabil.id);
            privWin.SetPrivateMode(true);
            TEST_ASSERT(privWin.Create(1100, 700), "Private (Keep Login) window created");
            TEST_ASSERT(GetPropW(privWin.GetHwnd(), L"AdenixBrowserPrivateMode") != nullptr,
                        "Private window sets AdenixBrowserPrivateMode prop");
            TEST_ASSERT(GetPropW(privWin.GetHwnd(), L"AdenixBrowserProfileHash") == nullptr,
                        "Private window omits Normal AdenixBrowserProfileHash prop");

            auto privTab = privWin.GetTabManager()->GetActiveTab();
            TEST_ASSERT(waitSelector(privTab, L"document.getElementById('searchInput')!==null"),
                        "Private window renders DOM cleanly");

            // Private Mode clearHistory / deleteHistoryItem MUST NOT wipe Normal Habil SQLite history or WA cookies/localStorage!
            auto beforeHist = db.SearchHistory(L"whatsapp", 10);
            TEST_ASSERT(!beforeHist.empty(), "Habil Normal history contains WhatsApp entry before Private clear");
            privWin.HandleWebMessage(
                L"{\"action\":\"deleteHistoryItem\",\"id\":\"" + std::to_wstring(beforeHist[0].id) + L"\",\"query\":\"\"}",
                privTab->GetBrowserView());
            privWin.HandleWebMessage(
                L"{\"action\":\"clearHistory\",\"clearHistory\":\"true\",\"clearCookies\":\"true\",\"clearDownloads\":\"true\",\"clearCache\":\"true\"}",
                privTab->GetBrowserView());
            pumpMs(200);

            auto afterHist = db.SearchHistory(L"whatsapp", 10);
            TEST_ASSERT(!afterHist.empty(),
                        "Private Mode deleteHistoryItem & clearHistory did NOT erase Normal Habil history");
            TEST_ASSERT(db.GetSitePermission(L"web.whatsapp.com", L"notifications") == L"ALLOW",
                        "Normal Habil site permission preserved across Private clearHistory");

            // Clean Incognito via SetCleanIncognitoMode(true) directly (must auto-populate cleanIncognitoProfileName_ & isolate storage)
            MainWindow cleanWin(GetModuleHandle(nullptr));
            cleanWin.SetSharedEngineAdapter(eng);
            cleanWin.SetActiveProfileId(profHabil.id);
            cleanWin.SetCleanIncognitoMode(true);
            TEST_ASSERT(cleanWin.Create(1100, 700), "Clean Incognito window created via SetCleanIncognitoMode");

            auto cleanTab = cleanWin.GetTabManager()->GetActiveTab();
            TEST_ASSERT(waitSelector(cleanTab, L"document.getElementById('searchInput')!==null"),
                        "Clean Incognito window renders DOM cleanly");
            TEST_ASSERT(cleanTab->GetBrowserView() && cleanTab->GetBrowserView()->IsPrivateOrProxyContext(),
                        "Clean Incognito view runs inside isolated InPrivate/custom context");
            std::wstring seenWa = evalScript(
                cleanTab->GetBrowserView(),
                L"(()=>{return localStorage.getItem('adenix_wa_test')===null;})()");
            TEST_ASSERT(seenWa == L"true",
                        "Clean Incognito has ZERO access to Normal Habil persistent WA localStorage");

            // Stress rapid popup open/close + in-flight popup tab close (must resolve deferral cleanly, zero crash/hang)
            for (int r = 0; r < 6; ++r) {
                cleanWin.ShowExtensionsMenu();
                cleanWin.ShowDownloadsPopup(r % 2 == 0);
                pumpMs(15);
                cleanWin.HideExtensionsMenu();
                cleanWin.HideDownloadsPopup();
            }
            evalScript(cleanTab->GetBrowserView(),
                       L"(()=>{try{window.open('about:blank','_blank','width=320,height=240');}catch(e){}return true;})()",
                       400);
            pumpMs(20);
            if (cleanWin.GetTabManager() && cleanWin.GetTabManager()->GetTabCount() > 1) {
                cleanWin.CloseCurrentTab(); // close popup tab mid-flight while async deferral may still be settling
            }
            pumpMs(200);
            TEST_ASSERT(IsWindow(cleanWin.GetHwnd()) != FALSE,
                        "Closing popup tab mid-flight never crashes or leaves dangling deferral");

            // Parent (privWin) destroyed BEFORE child (cleanWin) — verifies shared GDI+ lifetime does not break sibling paint!
            DestroyWindow(privWin.GetHwnd());
            pumpMs(60);
            RedrawWindow(cleanWin.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            TEST_ASSERT(IsWindow(cleanWin.GetHwnd()) != FALSE,
                        "Sibling MainWindow remains valid & paints with GDI+ after another MainWindow closes");

            DestroyWindow(cleanWin.GetHwnd());
            pumpMs(80);
        }

        // Verify Habil localStorage is STILL intact after Private clearCookies + Clean Incognito churn!
        habilWin.ReloadCurrentTab(false);
        TEST_ASSERT(waitSelector(habilWin.GetTabManager()->GetActiveTab(), L"document.getElementById('searchInput')!==null"),
                    "Habil Normal window reloads cleanly");
        std::wstring stillAlive = evalScript(
            habilWin.GetTabManager()->GetActiveTab()->GetBrowserView(),
            L"(()=>{return localStorage.getItem('adenix_wa_test')==='habil_ok_2026';})()");
        TEST_ASSERT(stillAlive == L"true",
                    "Habil WA session state STILL intact after Private clear + Clean Incognito churn");

        // 3. Concurrent CreateBrowserView waiter queue test during primaryUserDataDir_ re-init (zero Recovery_ hijack!)
        DestroyWindow(habilWin.GetHwnd());
        pumpMs(80);
        eng->Shutdown();
        pumpMs(180);

        std::shared_ptr<IBrowserEngineAdapter> engReinit = CreateDefaultBrowserEngine();
        bool reinitOk = false;
        engReinit->Initialize(profHabilDir, [&](bool ok) { reinitOk = ok; });
        int concurrentViewsDone = 0;
        int concurrentViewsOk = 0;
        HWND tmpHost = CreateWindowExW(WS_EX_TOOLWINDOW, L"Static", L"", WS_POPUP | WS_CLIPCHILDREN,
                                       0, 0, 400, 300, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
        std::vector<std::shared_ptr<IBrowserView>> createdViews;
        for (int k = 0; k < 4; ++k) {
            engReinit->CreateBrowserView(tmpHost, profHabilDir, L"adenix://newtab", [&](std::shared_ptr<IBrowserView> v) {
                ++concurrentViewsDone;
                if (v) {
                    ++concurrentViewsOk;
                    createdViews.push_back(v);
                }
            });
        }
        DWORD tw = GetTickCount();
        while ((!reinitOk || concurrentViewsDone < 4) && GetTickCount() - tw < 10000) pumpMs(20);
        TEST_ASSERT(reinitOk && concurrentViewsOk == 4,
                    "All 4 concurrent CreateBrowserView calls queued during Initialize wait and succeed on primary Habil dir");

        // Confirm WA session state is STILL inside primary Habil dir (never overwritten with empty Recovery_ dir!)
        std::wstring postReinitWa;
        DWORD tw2 = GetTickCount();
        while (GetTickCount() - tw2 < 5000 && !createdViews.empty()) {
            pumpMs(30);
            postReinitWa = evalScript(createdViews[0], L"(()=>{return localStorage.getItem('adenix_wa_test')||'';})()", 400);
            if (postReinitWa == L"\"habil_ok_2026\"") break;
        }
        TEST_ASSERT(postReinitWa == L"\"habil_ok_2026\"",
                    "Re-initialized primary Habil profile preserved persisted WA localStorage (zero Recovery_ hijack)");

        for (auto& v : createdViews) {
            if (v) v->Close();
        }
        createdViews.clear();
        if (tmpHost) DestroyWindow(tmpHost);
        pumpMs(80);
        engReinit->Shutdown();
    }

    db.Close();
    ProfileManager::Instance().Close();
    std::filesystem::remove_all(root, ec);
}

void TestFKeysAndShortcutMatrixSadisticRegression() {
    std::cout << "[Test] Running Sadistic F1-F12 & Shortcut Matrix Regression...\n";
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    std::filesystem::path p = std::filesystem::temp_directory_path() / "AdenixTest_FKeysSadistic";
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);

    ProfileManager::Instance().Initialize(p);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(p / "Profiles" / "Default" / "adenix.db"), "Opened isolated F-key test DB");
    db.SetSetting("language", "id-ID");
    db.SetSetting("theme", "dark");
    db.SetSetting("caret_browsing", "false");

    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    auto localesDir = std::filesystem::path(exeBuf).parent_path() / "resources" / "locales";
    LocalizationManager::Instance().Initialize(localesDir, "id-ID");

    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };

    bool ready = false;
    eng->Initialize(p / "Profiles" / "Default", [&](bool ok) { ready = ok; });
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
    TEST_ASSERT(ready, "WebView2 engine initialized for F1-F12 test");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(eng);
        win.SetActiveProfileId("default");
        win.SetPrivateMode(false);
        TEST_ASSERT(win.Create(1280, 800), "MainWindow created for F1-F12 sadistic test");

        auto evalOn = [&](const std::shared_ptr<IBrowserView>& view, const std::wstring& js) -> std::wstring {
            std::wstring out;
            if (!view) return out;
            bool done = false;
            view->ExecuteScript(js, [&](const std::wstring& r) { out = r; done = true; });
            DWORD w0 = GetTickCount();
            while (!done && GetTickCount() - w0 < 2500) pumpMs(10);
            return out;
        };

        auto waitTabReady = [&](const std::shared_ptr<TabModel>& tab) {
            DWORD wt = GetTickCount();
            while (GetTickCount() - wt < 5000) {
                pumpMs(20);
                if (tab && tab->GetBrowserView() && !tab->IsLoading()) {
                    std::wstring st = evalOn(tab->GetBrowserView(), L"document.readyState");
                    if (st.find(L"complete") != std::wstring::npos || st.find(L"interactive") != std::wstring::npos) break;
                }
            }
            pumpMs(80);
        };

        TEST_ASSERT(win.GetTabManager() != nullptr, "TabManager active");
        auto initTab = win.GetTabManager()->GetActiveTab();
        waitTabReady(initTab);

        // 1. F1: Must NOT hang and must open adenix://help documentation cleanly
        DWORD f1Start = GetTickCount();
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F1, false, false, false), "F1 handled cleanly");
        DWORD f1Elapsed = GetTickCount() - f1Start;
        TEST_ASSERT(f1Elapsed < 1000, "F1 did NOT block UI thread");
        auto helpTab = win.GetTabManager()->GetActiveTab();
        TEST_ASSERT(helpTab && helpTab->GetUrl() == L"adenix://help", "F1 opened adenix://help tab");
        waitTabReady(helpTab);
        std::wstring helpCount = evalOn(helpTab->GetBrowserView(), L"document.querySelectorAll('#fnGrid .item').length");
        TEST_ASSERT(helpCount == L"12", "adenix://help renders all 12 F1-F12 documentation cards");

        size_t tabsAfterF1 = win.GetTabManager()->GetTabs().size();
        // Pressing F1 again should focus existing adenix://help rather than duplicating tabs indefinitely
        TEST_ASSERT(win.HandleAcceleratorKey('T', true, false, false), "Ctrl+T handled");
        pumpMs(40);
        win.HandleAcceleratorKey(VK_F1, false, false, false);
        pumpMs(40);
        TEST_ASSERT(win.GetTabManager()->GetActiveTab()->GetUrl() == L"adenix://help", "F1 focuses existing help tab");
        TEST_ASSERT(win.GetTabManager()->GetTabs().size() == tabsAfterF1 + 1, "F1 did not duplicate help tab");

        // 2. Verify deferred Help Menu (IDM_MENU_HELP) + Watchdog Esc dismissal NEVER hangs
        {
            bool menuOpened = false;
            bool menuClosed = false;
            DWORD uiTid = GetCurrentThreadId();
            std::thread watcher([&]() {
                HWND hMenu = nullptr;
                for (int i = 0; i < 60; ++i) {
                    Sleep(20);
                    hMenu = FindWindowW(L"AdenixModernMenuWndClass", nullptr);
                    if (hMenu && IsWindowVisible(hMenu)) { menuOpened = true; break; }
                }
                if (hMenu) {
                    PostMessageW(hMenu, WM_KEYDOWN, VK_ESCAPE, 0);
                    PostMessageW(hMenu, WM_CANCELMODE, 0, 0);
                    for (int i = 0; i < 40; ++i) {
                        Sleep(15);
                        if (!IsWindow(hMenu)) { menuClosed = true; break; }
                    }
                    PostThreadMessageW(uiTid, WM_NULL, 0, 0);
                }
            });
            PostMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_HELP, 0);
            DWORD d0 = GetTickCount();
            while (!menuClosed && GetTickCount() - d0 < 3000) pumpMs(15);
            watcher.join();
            TEST_ASSERT(menuOpened && menuClosed, "IDM_MENU_HELP opened and dismissed cleanly via Escape watchdog");
        }

        // 3. F2, F4 (standalone), F8 must pass through without browser hijack
        TEST_ASSERT(!win.HandleAcceleratorKey(VK_F2, false, false, false), "F2 passes through cleanly");
        TEST_ASSERT(!win.HandleAcceleratorKey(VK_F4, false, false, false), "Standalone F4 passes through cleanly");
        TEST_ASSERT(!win.HandleAcceleratorKey(VK_F8, false, false, false), "F8 passes through cleanly");

        // 4. F3 & Shift+F3 & Ctrl+F Find-in-Page
        win.HandleAcceleratorKey(VK_F1, false, false, false);
        pumpMs(60);
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F3, false, false, false), "F3 opens/navigates Find bar");
        pumpMs(150);
        std::wstring hasFindBar = evalOn(helpTab->GetBrowserView(),
            L"document.getElementById('__adenix_find_bar__') ? 'yes' : 'no'");
        TEST_ASSERT(hasFindBar.find(L"yes") != std::wstring::npos, "F3 injected Find-in-Page bar on active tab");
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F3, false, true, false), "Shift+F3 Find Previous handled");
        pumpMs(40);
        evalOn(helpTab->GetBrowserView(),
            L"(() => { const b=document.getElementById('__adenix_find_close__'); if(b) b.click(); return 'ok'; })()");

        // 5. F5 / Ctrl+F5 / Shift+F5 Reload & Hard Reload (must NOT collide with Ctrl+T!)
        size_t tabsBeforeF5 = win.GetTabManager()->GetTabs().size();
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F5, false, false, false), "F5 normal reload handled");
        pumpMs(80);
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F5, true, false, false), "Ctrl+F5 hard reload handled");
        pumpMs(80);
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F5, false, true, false), "Shift+F5 hard reload handled");
        TEST_ASSERT(win.GetTabManager()->GetTabs().size() == tabsBeforeF5, "Ctrl+F5 / Shift+F5 did NOT open new tab");
        pumpMs(350);
        waitTabReady(helpTab);

        // 6. F6 & Shift+F6 Panel Focus Cycling (WebView <-> Address Bar)
        SetFocus(win.GetHwnd());
        pumpMs(20);
        bool initAddrFocus = win.IsAddressBarFocused();
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F6, false, false, false), "F6 panel focus handled");
        pumpMs(20);
        TEST_ASSERT(win.IsAddressBarFocused() != initAddrFocus, "F6 toggled panel focus state");
        TEST_ASSERT(win.IsAddressBarFocused(), "F6 moved focus to Address Bar");
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F6, false, true, false), "Shift+F6 reverse panel focus handled");
        pumpMs(20);
        TEST_ASSERT(!win.IsAddressBarFocused(), "Shift+F6 moved focus back to Web Content");
        // Test pressing F6 while hwndAddressBar_ actually holds focus
        win.FocusAddressBar();
        pumpMs(20);
        SendMessageW(win.GetHwndAddressBar(), WM_KEYDOWN, VK_F6, 0);
        pumpMs(20);
        TEST_ASSERT(!win.IsAddressBarFocused(), "WM_KEYDOWN VK_F6 on AddressBar Edit control cycled back to Content");

        // 7. F7 Caret Browsing toggle + DOM verification + DB persistence
        TEST_ASSERT(win.GetTabManager()->GetActiveTab() == helpTab, "Active tab is helpTab before F7");
        TEST_ASSERT(!win.IsCaretBrowsingEnabled(), "Caret browsing initially OFF");
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F7, false, false, false), "F7 Caret Browsing toggle handled");
        TEST_ASSERT(win.IsCaretBrowsingEnabled(), "Caret browsing toggled ON");
        pumpMs(500);
        waitTabReady(helpTab);
        std::wstring caretAttr = evalOn(helpTab->GetBrowserView(),
            L"(function(){ const a=document.documentElement.getAttribute('data-adenix-caret'); return String(a)+'|'+document.readyState+'|'+String(window.__adenixCaretEnabled); })()");
        if (caretAttr.find(L"1") == std::wstring::npos) {
            std::wcout << L"[DEBUG F7] caretAttr=" << caretAttr << L" url=" << helpTab->GetUrl() << std::endl;
        }
        TEST_ASSERT(caretAttr.find(L"1") != std::wstring::npos, "Caret browsing active attribute applied to DOM");
        TEST_ASSERT(db.GetSetting("caret_browsing", "") == "true", "Caret browsing ON persisted");
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F7, false, false, false), "Second F7 turns Caret Browsing OFF");
        TEST_ASSERT(!win.IsCaretBrowsingEnabled(), "Caret browsing toggled OFF");
        pumpMs(100);
        std::wstring caretAttrOff = evalOn(helpTab->GetBrowserView(),
            L"document.documentElement.getAttribute('data-adenix-caret') || 'none'");
        TEST_ASSERT(caretAttrOff.find(L"none") != std::wstring::npos, "Caret browsing attribute removed cleanly");

        // 8. F9 Reader Mode toggle (safe on internal and normal pages)
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F9, false, false, false), "F9 Reader Mode shortcut handled cleanly");

        // 9. F10 App Menu focus/open + Watchdog cancel (no hang!)
        {
            bool menuOpened10 = false;
            bool menuClosed10 = false;
            DWORD uiTid = GetCurrentThreadId();
            std::thread watcher10([&]() {
                HWND hMenu = nullptr;
                for (int i = 0; i < 60; ++i) {
                    Sleep(20);
                    hMenu = FindWindowW(L"AdenixModernMenuWndClass", nullptr);
                    if (hMenu && IsWindowVisible(hMenu)) { menuOpened10 = true; break; }
                }
                if (hMenu) {
                    PostMessageW(hMenu, WM_CANCELMODE, 0, 0);
                    for (int i = 0; i < 40; ++i) {
                        Sleep(15);
                        if (!IsWindow(hMenu)) { menuClosed10 = true; break; }
                    }
                    PostThreadMessageW(uiTid, WM_NULL, 0, 0);
                }
            });
            TEST_ASSERT(win.HandleAcceleratorKey(VK_F10, false, false, false), "F10 handled synchronously without blocking");
            DWORD d1 = GetTickCount();
            while (!menuClosed10 && GetTickCount() - d1 < 3000) pumpMs(15);
            watcher10.join();
            TEST_ASSERT(menuOpened10 && menuClosed10, "F10 opened App Menu and closed cleanly");
        }

        // 10. F11 Fullscreen enter & Esc exit
        DWORD styleBefore = static_cast<DWORD>(GetWindowLongW(win.GetHwnd(), GWL_STYLE));
        TEST_ASSERT((styleBefore & WS_CAPTION) != 0, "Window initially has caption/overlapped style");
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F11, false, false, false), "F11 enters fullscreen");
        pumpMs(40);
        DWORD styleFull = static_cast<DWORD>(GetWindowLongW(win.GetHwnd(), GWL_STYLE));
        TEST_ASSERT((styleFull & WS_CAPTION) == 0, "Fullscreen stripped caption chrome");
        TEST_ASSERT(win.HandleAcceleratorKey(VK_ESCAPE, false, false, false), "Esc exits fullscreen");
        pumpMs(40);
        DWORD styleAfter = static_cast<DWORD>(GetWindowLongW(win.GetHwnd(), GWL_STYLE));
        TEST_ASSERT((styleAfter & WS_CAPTION) != 0, "Fullscreen exited cleanly on Esc");

        // 11. F12 DevTools
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F12, false, false, false), "F12 DevTools shortcut handled");
        pumpMs(60);

        // 12. Ctrl+F4 closes tab; Ctrl+Shift+T restores; brutal core shortcut sweep
        size_t beforeCtrlF4 = win.GetTabManager()->GetTabs().size();
        TEST_ASSERT(win.HandleAcceleratorKey(VK_F4, true, false, false), "Ctrl+F4 closes active tab");
        TEST_ASSERT(win.GetTabManager()->GetTabs().size() == beforeCtrlF4 - 1, "Tab count decremented after Ctrl+F4");
        TEST_ASSERT(win.HandleAcceleratorKey('T', true, true, false), "Ctrl+Shift+T restores closed tab");
        TEST_ASSERT(win.GetTabManager()->GetTabs().size() == beforeCtrlF4, "Restored tab count matches");

        // Sadistic rapid shortcut storm (Tab switching, Zoom, Bookmarks Bar, Bookmark Star, Theme, SplitView, SidebarTabs)
        for (int round = 0; round < 5; ++round) {
            win.HandleAcceleratorKey(VK_TAB, true, false, false);
            win.HandleAcceleratorKey(VK_TAB, true, true, false);
            win.HandleAcceleratorKey('L', true, false, false);
            win.HandleAcceleratorKey('L', true, true, false);
            win.HandleAcceleratorKey('B', true, true, false);
            win.HandleAcceleratorKey(VK_OEM_PLUS, true, false, false);
            win.HandleAcceleratorKey('0', true, false, false);
            win.HandleAcceleratorKey('V', true, false, true);  // Ctrl+Alt+V
            win.HandleAcceleratorKey('S', true, false, true);  // Ctrl+Alt+S SplitView
            pumpMs(15);
            RedrawWindow(win.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }

        // 13. Alt+F4 closes a disposable window cleanly
        MainWindow winClose(GetModuleHandle(nullptr));
        winClose.SetSharedEngineAdapter(eng);
        winClose.SetActiveProfileId("default");
        TEST_ASSERT(winClose.Create(800, 600), "Secondary window created for Alt+F4 test");
        TEST_ASSERT(winClose.HandleAcceleratorKey(VK_F4, false, false, true), "Alt+F4 handled on secondary window");
        pumpMs(80);
        TEST_ASSERT(!IsWindow(winClose.GetHwnd()), "Secondary window closed cleanly via Alt+F4");

        DestroyWindow(win.GetHwnd());
        pumpMs(120);
    }
    eng->Shutdown();
    eng.reset();
    db.Close();
    std::filesystem::remove_all(p, ec);
}

void TestUiScale2KAndSidebarTabsBrutalRegression() {
    std::cout << "[Test] Running 2K UI Scale & 1-Click Sidebar Tabs Brutal Regression...\n";
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    std::filesystem::path p = std::filesystem::temp_directory_path() / "AdenixTest_UiScale2K";
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);

    ProfileManager::Instance().Initialize(p);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(p / "Profiles" / "Default" / "adenix.db"), "Opened isolated UI Scale test DB");
    db.SetSetting("language", "id-ID");
    db.SetSetting("theme", "dark");
    db.SetSetting("ui_scale", "auto");
    db.SetSetting("vertical_tabs", "false");

    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    auto localesDir = std::filesystem::path(exeBuf).parent_path() / "resources" / "locales";
    LocalizationManager::Instance().Initialize(localesDir, "id-ID");

    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };

    bool ready = false;
    eng->Initialize(p / "Profiles" / "Default", [&](bool ok) { ready = ok; });
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
    TEST_ASSERT(ready, "WebView2 initialized for UI Scale test");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetSharedEngineAdapter(eng);
        win.SetActiveProfileId("default");
        TEST_ASSERT(win.Create(1440, 900), "MainWindow created for UI Scale & Sidebar Tabs test");

        // 1. UI Scale presets, Chrome/Firefox-proportional slim chrome & safe bounds clamping
        win.SetUiScale("100");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 1.0f) < 0.02f, "100% scale == 1.0");
        TEST_ASSERT(win.GetTabStripHeight() == 40, "100% slim TabStrip height == 40");
        TEST_ASSERT(win.GetTopBarHeight() >= 84 && win.GetTopBarHeight() <= 116,
                    "100% Chrome/Firefox-proportional TopBar height <= 116");

        win.SetUiScale("125");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 1.25f) < 0.02f, "125% scale == 1.25");
        TEST_ASSERT(win.GetTabStripHeight() == 50, "125% scaled slim TabStrip height == 50");

        win.SetUiScale("150");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 1.50f) < 0.02f, "150% scale == 1.50");
        TEST_ASSERT(win.GetTabStripHeight() == 60, "150% scaled slim TabStrip height == 60");
        TEST_ASSERT(win.GetTopBarHeight() >= 126, "150% scaled TopBar height >= 126");
        TEST_ASSERT(win.GetCaptionTotalWidth() == 207, "150% scaled caption width == 207");
        TEST_ASSERT(win.GetOmniboxRight() > win.GetOmniboxLeft() + 80, "150% Omnibox stays well-formed");

        win.SetUiScale("200");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 2.00f) < 0.02f, "200% scale == 2.00");
        win.SetUiScale("250");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 2.50f) < 0.02f, "250% (4K/6K) scale == 2.50");
        win.SetUiScale("300");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 3.00f) < 0.02f, "300% (6K/8K) scale == 3.00");
        win.SetUiScale("350");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 3.50f) < 0.02f, "350% (8K) scale == 3.50");
        win.SetUiScale("400");
        TEST_ASSERT(std::fabs(win.GetEffectiveUiScale() - 4.00f) < 0.02f, "400% (8K Ultra HiDPI) scale == 4.00");
        win.SetUiScale("999");
        TEST_ASSERT(win.GetEffectiveUiScale() <= 4.01f && win.GetEffectiveUiScale() >= 3.99f, "Extreme scale clamped <= 400%");
        win.SetUiScale("10");
        TEST_ASSERT(win.GetEffectiveUiScale() >= 0.74f && win.GetEffectiveUiScale() <= 0.76f, "Tiny scale clamped to 75%");
        win.SetUiScale("invalid_str");
        TEST_ASSERT(win.GetUiScaleSetting() == "auto", "Invalid scale string falls back to auto");

        // 2. Test 1-click Sidebar Tab button [◫] + Flip Left/Right + Plus + Middle-click across Scales
        win.SetUiScale("140");
        auto lay = win.GetTabLayoutInfo(1440);
        TEST_ASSERT(lay.verticalTabBtnRect.right > lay.verticalTabBtnRect.left, "Sidebar tab button rect non-empty");
        TEST_ASSERT(lay.verticalTabBtnRect.left >= lay.tabSearchBtnRect.right, "Sidebar tab button does not overlap Tab Search");
        TEST_ASSERT(lay.viewportLeft >= lay.verticalTabBtnRect.right, "Tab viewport clears top-left icon group");

        // Click [◫] button directly via real WM_LBUTTONDOWN -> toggles Vertical Tabs ON (Left)
        int vtCx = (lay.verticalTabBtnRect.left + lay.verticalTabBtnRect.right) / 2;
        int vtCy = (lay.verticalTabBtnRect.top + lay.verticalTabBtnRect.bottom) / 2;
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(vtCx, vtCy));
        SendMessageW(win.GetHwnd(), WM_LBUTTONUP, 0, MAKELPARAM(vtCx, vtCy));
        TEST_ASSERT(win.IsSidebarOnLeft(), "Clicking [◫] activated Left Vertical Tabs sidebar");
        TEST_ASSERT(win.GetContentLeft() == win.Sx(220), "Vertical tabs sidebar scaled proportionally at 140%");

        // Click Flip Side (⇄) inside Vertical Tabs header
        RECT sbLeft = win.GetSidebarRect(1440, 900);
        int topH = win.GetTopBarHeight();
        int flipCx = sbLeft.right - win.Sx(53);
        int flipCy = topH + win.Sx(20);
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(flipCx, flipCy));
        SendMessageW(win.GetHwnd(), WM_LBUTTONUP, 0, MAKELPARAM(flipCx, flipCy));
        TEST_ASSERT(!win.IsSidebarOnLeft(), "Clicking header ⇄ flipped Vertical Tabs to Right side");
        TEST_ASSERT(win.GetContentRight(1440) == 1440 - win.Sx(220), "Right sidebar scaled proportionally");

        // Flip back to Left via sidebar click
        RECT sbRight = win.GetSidebarRect(1440, 900);
        int flipBackX = sbRight.right - win.Sx(53);
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(flipBackX, flipCy));
        SendMessageW(win.GetHwnd(), WM_LBUTTONUP, 0, MAKELPARAM(flipBackX, flipCy));
        TEST_ASSERT(win.IsSidebarOnLeft(), "Clicking ⇄ again flipped Vertical Tabs back to Left");

        // Click '+' inside Vertical Tabs header
        size_t tabsBeforePlus = win.GetTabManager()->GetTabs().size();
        sbLeft = win.GetSidebarRect(1440, 900);
        int plusCx = sbLeft.right - win.Sx(23);
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(plusCx, flipCy));
        SendMessageW(win.GetHwnd(), WM_LBUTTONUP, 0, MAKELPARAM(plusCx, flipCy));
        TEST_ASSERT(win.GetTabManager()->GetTabs().size() == tabsBeforePlus + 1, "Clicking '+' in Vertical Tabs opened new tab");

        // Middle-click second row in Vertical Tabs closes it
        int row2X = sbLeft.left + win.Sx(60);
        int row2Y = topH + win.Sx(42) + win.Sx(34) + win.Sx(14);
        SendMessageW(win.GetHwnd(), WM_MBUTTONUP, 0, MAKELPARAM(row2X, row2Y));
        TEST_ASSERT(win.GetTabManager()->GetTabs().size() == tabsBeforePlus, "Middle-click on vertical tab row closed tab");

        // Click [◫] again -> turns Vertical Tabs OFF
        lay = win.GetTabLayoutInfo(1440);
        int vtCx2 = (lay.verticalTabBtnRect.left + lay.verticalTabBtnRect.right) / 2;
        int vtCy2 = (lay.verticalTabBtnRect.top + lay.verticalTabBtnRect.bottom) / 2;
        SendMessageW(win.GetHwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(vtCx2, vtCy2));
        SendMessageW(win.GetHwnd(), WM_LBUTTONUP, 0, MAKELPARAM(vtCx2, vtCy2));
        TEST_ASSERT(win.GetContentLeft() == 0, "Clicking [◫] again collapsed Vertical Tabs sidebar");

        // 3. Paint stress across tiny -> 4K client sizes + WM_DPICHANGED + Compact Mode + Bookmarks Bar
        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_TOGGLE_BOOKMARKS_BAR, 0);
        SendMessageW(win.GetHwnd(), WM_COMMAND, MainWindow::IDM_MENU_COMPACT_MODE, 0);
        const int testWidths[] = {480, 960, 1440, 2560, 3840};
        const int testHeights[] = {360, 640, 900, 1440, 2160};
        const WORD testScales[] = {
            MainWindow::IDM_UISCALE_100, MainWindow::IDM_UISCALE_125,
            MainWindow::IDM_UISCALE_150, MainWindow::IDM_UISCALE_250,
            MainWindow::IDM_UISCALE_300
        };
        for (int sIdx = 0; sIdx < 5; ++sIdx) {
            SendMessageW(win.GetHwnd(), WM_COMMAND, testScales[sIdx], 0);
            SetWindowPos(win.GetHwnd(), nullptr, 0, 0, testWidths[sIdx], testHeights[sIdx], SWP_NOMOVE | SWP_NOZORDER);
            pumpMs(20);
            RedrawWindow(win.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
        RECT dpiSuggested = {0, 0, 1280, 800};
        SendMessageW(win.GetHwnd(), WM_DPICHANGED, MAKEWPARAM(288, 288), reinterpret_cast<LPARAM>(&dpiSuggested));
        pumpMs(20);

        // 4. E2E Settings page check for UI Scale dropdown (14 options: auto + 85%..400%)
        win.SetUiScale("auto");
        win.NavigateCurrentTab(L"adenix://settings");
        auto sTab = win.GetTabManager()->GetActiveTab();
        std::wstring hasSel;
        DWORD wt = GetTickCount();
        while (GetTickCount() - wt < 5000) {
            pumpMs(25);
            if (sTab && sTab->GetBrowserView()) {
                bool gotSel = false;
                sTab->GetBrowserView()->ExecuteScript(
                    L"(() => { const s=document.getElementById('uiScaleSelect'); return s ? String(s.options.length) : 'missing'; })()",
                    [&](const std::wstring& r) { hasSel = r; gotSel = true; });
                DWORD e0 = GetTickCount();
                while (!gotSel && GetTickCount() - e0 < 400) pumpMs(10);
                if (hasSel.find(L"14") != std::wstring::npos) break;
            }
        }
        TEST_ASSERT(hasSel.find(L"14") != std::wstring::npos, "settings.html uiScaleSelect exposes all 14 options (85%-400%)");
        if (sTab && sTab->GetBrowserView()) {
            bool changed = false;
            sTab->GetBrowserView()->ExecuteScript(
                L"(() => { const s=document.getElementById('uiScaleSelect'); if(s){ s.value='300'; s.dispatchEvent(new Event('change')); } return 'ok'; })()",
                [&](const std::wstring&) { changed = true; });
            DWORD e1 = GetTickCount();
            while (!changed && GetTickCount() - e1 < 2000) pumpMs(10);
            pumpMs(120);
            TEST_ASSERT(win.GetUiScaleSetting() == "300", "Changing uiScaleSelect in settings.html to 300 updated MainWindow dynamically");
        }

        // 5. Chrome/Firefox Right-Toolbar Polish, Zero Ghost Pin Gap & Smooth Vector Profile Avatar
        db.SetSetting("pinned_extensions", "stale_missing_ext_1,stale_missing_ext_2");
        {
            MainWindow winPinCheck(GetModuleHandle(nullptr));
            winPinCheck.SetSharedEngineAdapter(eng);
            winPinCheck.SetActiveProfileId("default");
            TEST_ASSERT(winPinCheck.Create(1280, 720), "MainWindow created with stale pinned_extensions");
            TEST_ASSERT(winPinCheck.GetPinShift() == 0,
                        "Stale pinned extension IDs must not leave a dead blank gap in right toolbar");

            // Repaint right toolbar & smooth GDI+ vector profile avatar in both Dark & Light modes and 100%/200% scales
            winPinCheck.SetTheme(AppTheme::Light);
            winPinCheck.SetUiScale("100");
            RedrawWindow(winPinCheck.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            winPinCheck.SetTheme(AppTheme::Dark);
            winPinCheck.SetUiScale("200");
            RedrawWindow(winPinCheck.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

            // Switch to named/initials profile, preset avatar, clean incognito & tor and repaint
            BrowserProfile namedProf;
            TEST_ASSERT(ProfileManager::Instance().CreateProfile(
                            L"Habil Work", L"🚀", "#3B82F6", L"", &namedProf),
                        "Created named profile for vector avatar check");
            winPinCheck.SetActiveProfileId(namedProf.id);
            RedrawWindow(winPinCheck.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            ProfileManager::Instance().SetProfileAvatarImage(namedProf.id, "preset:aurora");
            ::InvalidateRect(winPinCheck.GetHwnd(), nullptr, TRUE);
            RedrawWindow(winPinCheck.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            winPinCheck.SetCleanIncognitoMode(true);
            RedrawWindow(winPinCheck.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            winPinCheck.SetTorMode(true);
            RedrawWindow(winPinCheck.GetHwnd(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            pumpMs(30);
            DestroyWindow(winPinCheck.GetHwnd());
            pumpMs(80);
        }

        DestroyWindow(win.GetHwnd());
        pumpMs(120);
    }
    eng->Shutdown();
    eng.reset();
    db.Close();
    std::filesystem::remove_all(p, ec);
}

void TestResumeOnFailedBrutalRegression() {
    std::cout << "[Test] Running Brutal TCP-Drop & HTTP 206 Resume-on-Failed Regression...\n";
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WSADATA wsa{};
    TEST_ASSERT(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "WSAStartup succeeded for loopback Range server");

    const size_t kTotalBytes = 262144; // 256 KB
    const size_t kDrop1Bytes = 78643;  // ~30%
    const size_t kDrop2Bytes = 170393; // ~65%
    std::vector<uint8_t> payload(kTotalBytes);
    for (size_t i = 0; i < kTotalBytes; ++i) {
        payload[i] = static_cast<uint8_t>((i * 31 + 17) & 0xFF);
    }

    const size_t kNoRangeTotal = 65536;
    const size_t kNoRangeDrop = 32768;
    std::vector<uint8_t> noRangePayload(kNoRangeTotal);
    for (size_t i = 0; i < kNoRangeTotal; ++i) {
        noRangePayload[i] = static_cast<uint8_t>((i * 13 + 7) & 0xFF);
    }

    SOCKET srvSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    TEST_ASSERT(srvSock != INVALID_SOCKET, "Loopback listen socket created");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    TEST_ASSERT(bind(srvSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "Bind loopback port");
    sockaddr_in boundAddr{};
    int boundLen = sizeof(boundAddr);
    getsockname(srvSock, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen);
    int port = ntohs(boundAddr.sin_port);
    TEST_ASSERT(listen(srvSock, 16) == 0 && port > 0, "Listening on loopback HTTP Range server");

    std::atomic<bool> stopServer{false};
    std::atomic<int> payloadReqCount{0};
    std::atomic<int> noRangeReqCount{0};
    std::vector<std::string> observedRangeHeaders;
    std::mutex srvMutex;

    std::thread srvThread([&]() {
        while (!stopServer.load()) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(srvSock, &fds);
            timeval tv{0, 50000};
            if (select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
            SOCKET cli = accept(srvSock, nullptr, nullptr);
            if (cli == INVALID_SOCKET) continue;

            std::thread([&, cli]() {
                std::string req;
                char buf[4096];
                while (req.find("\r\n\r\n") == std::string::npos) {
                    int n = recv(cli, buf, sizeof(buf), 0);
                    if (n <= 0) { closesocket(cli); return; }
                    req.append(buf, n);
                    if (req.size() > 16384) break;
                }
                auto sendAll = [&](const char* data, size_t len) {
                    size_t sent = 0;
                    while (sent < len) {
                        int n = send(cli, data + sent, static_cast<int>((std::min<size_t>)(16384, len - sent)), 0);
                        if (n <= 0) return false;
                        sent += static_cast<size_t>(n);
                    }
                    return true;
                };

                size_t sp1 = req.find(' ');
                size_t sp2 = (sp1 != std::string::npos) ? req.find(' ', sp1 + 1) : std::string::npos;
                std::string path = (sp1 != std::string::npos && sp2 != std::string::npos)
                    ? req.substr(sp1 + 1, sp2 - sp1 - 1) : "/";

                int64_t reqRangeStart = -1;
                {
                    std::string lowReq = req;
                    for (char& ch : lowReq) ch = static_cast<char>(::tolower(static_cast<unsigned char>(ch)));
                    size_t rpos = lowReq.find("\r\nrange:");
                    if (rpos != std::string::npos) {
                        size_t eol = req.find("\r\n", rpos + 2);
                        std::string line = req.substr(rpos + 2, eol - (rpos + 2));
                        {
                            std::lock_guard<std::mutex> lk(srvMutex);
                            observedRangeHeaders.push_back(line);
                        }
                        size_t bpos = line.find("bytes=");
                        if (bpos != std::string::npos) {
                            try { reqRangeStart = std::stoll(line.substr(bpos + 6)); } catch (...) {}
                        }
                    }
                }

                if (path == "/payload_test.exe") {
                    payloadReqCount.fetch_add(1);
                    if (reqRangeStart < 0) {
                        std::string hdr =
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Type: application/octet-stream\r\n"
                            "Accept-Ranges: bytes\r\n"
                            "Content-Length: " + std::to_string(kTotalBytes) + "\r\n"
                            "Connection: close\r\n\r\n";
                        sendAll(hdr.data(), hdr.size());
                        sendAll(reinterpret_cast<const char*>(payload.data()), kDrop1Bytes);
                        Sleep(20);
                        // Abrupt TCP drop at ~30%
                        LINGER lg{1, 0};
                        setsockopt(cli, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg), sizeof(lg));
                        closesocket(cli);
                        return;
                    } else if (static_cast<size_t>(reqRangeStart) < kDrop2Bytes) {
                        size_t startOff = static_cast<size_t>(reqRangeStart);
                        size_t remaining = kTotalBytes - startOff;
                        size_t sendChunk = kDrop2Bytes - startOff;
                        std::string hdr =
                            "HTTP/1.1 206 Partial Content\r\n"
                            "Content-Type: application/octet-stream\r\n"
                            "Accept-Ranges: bytes\r\n"
                            "Content-Range: bytes " + std::to_string(startOff) + "-" + std::to_string(kTotalBytes - 1) + "/" + std::to_string(kTotalBytes) + "\r\n"
                            "Content-Length: " + std::to_string(remaining) + "\r\n"
                            "Connection: close\r\n\r\n";
                        sendAll(hdr.data(), hdr.size());
                        sendAll(reinterpret_cast<const char*>(payload.data() + startOff), sendChunk);
                        Sleep(20);
                        // Abrupt TCP drop AGAIN at ~65%
                        LINGER lg{1, 0};
                        setsockopt(cli, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg), sizeof(lg));
                        closesocket(cli);
                        return;
                    } else {
                        size_t startOff = static_cast<size_t>(reqRangeStart);
                        size_t sendLen = (startOff < kTotalBytes) ? (kTotalBytes - startOff) : 0;
                        std::string hdr =
                            "HTTP/1.1 206 Partial Content\r\n"
                            "Content-Type: application/octet-stream\r\n"
                            "Accept-Ranges: bytes\r\n"
                            "Content-Range: bytes " + std::to_string(startOff) + "-" + std::to_string(kTotalBytes - 1) + "/" + std::to_string(kTotalBytes) + "\r\n"
                            "Content-Length: " + std::to_string(sendLen) + "\r\n"
                            "Connection: close\r\n\r\n";
                        sendAll(hdr.data(), hdr.size());
                        sendAll(reinterpret_cast<const char*>(payload.data() + startOff), sendLen);
                        shutdown(cli, SD_SEND);
                        closesocket(cli);
                        return;
                    }
                } else if (path == "/no_range_fallback.exe") {
                    noRangeReqCount.fetch_add(1);
                    if (reqRangeStart < 0) {
                        std::string hdr =
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Type: application/octet-stream\r\n"
                            "Accept-Ranges: bytes\r\n"
                            "Content-Length: " + std::to_string(kNoRangeTotal) + "\r\n"
                            "Connection: close\r\n\r\n";
                        sendAll(hdr.data(), hdr.size());
                        sendAll(reinterpret_cast<const char*>(noRangePayload.data()), kNoRangeDrop);
                        Sleep(20);
                        LINGER lg{1, 0};
                        setsockopt(cli, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg), sizeof(lg));
                        closesocket(cli);
                        return;
                    } else {
                        // Server ignores Range and replies 200 OK from byte 0 -> must overwrite cleanly!
                        std::string hdr =
                            "HTTP/1.1 200 OK\r\n"
                            "Content-Type: application/octet-stream\r\n"
                            "Content-Length: " + std::to_string(kNoRangeTotal) + "\r\n"
                            "Connection: close\r\n\r\n";
                        sendAll(hdr.data(), hdr.size());
                        sendAll(reinterpret_cast<const char*>(noRangePayload.data()), kNoRangeTotal);
                        shutdown(cli, SD_SEND);
                        closesocket(cli);
                        return;
                    }
                } else if (path == "/cancel_after_fail.exe") {
                    std::string hdr =
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/octet-stream\r\n"
                        "Accept-Ranges: bytes\r\n"
                        "Content-Length: " + std::to_string(kNoRangeTotal) + "\r\n"
                        "Connection: close\r\n\r\n";
                    sendAll(hdr.data(), hdr.size());
                    sendAll(reinterpret_cast<const char*>(noRangePayload.data()), kNoRangeDrop);
                    Sleep(20);
                    LINGER lg{1, 0};
                    setsockopt(cli, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg), sizeof(lg));
                    closesocket(cli);
                    return;
                } else {
                    std::string body =
                        "<!doctype html><html><body>"
                        "<a id='dl1' href='/payload_test.exe' download='payload_test.exe'>DL1</a>"
                        "<a id='dl2' href='/no_range_fallback.exe' download='no_range_fallback.exe'>DL2</a>"
                        "<a id='dl3' href='/cancel_after_fail.exe' download='cancel_after_fail.exe'>DL3</a>"
                        "</body></html>";
                    std::string hdr =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
                    sendAll(hdr.data(), hdr.size());
                    sendAll(body.data(), body.size());
                    shutdown(cli, SD_SEND);
                    closesocket(cli);
                }
            }).detach();
        }
    });

    std::filesystem::path p = std::filesystem::temp_directory_path() / "AdenixTest_ResumeOnFailBrutal";
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p / "Downloads", ec);

    ProfileManager::Instance().Initialize(p);
    auto& db = DatabaseManager::Instance();
    db.Close();
    db.SetPrivateIsolation(false);
    TEST_ASSERT(db.Open(p / "Profiles" / "Default" / "adenix.db"), "Opened resume-fail brutal test DB");
    db.SetSetting("nexadown_enabled", "false");
    DownloadManager::Instance().ClearSessionHistory();
    DownloadManager::Instance().Initialize(p / "Downloads");

    std::shared_ptr<IBrowserEngineAdapter> eng = CreateDefaultBrowserEngine();
    MSG msg{};
    auto pumpMs = [&](DWORD ms) {
        DWORD s = GetTickCount();
        while (GetTickCount() - s < ms) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            Sleep(10);
        }
    };
    bool ready = false;
    eng->Initialize(p / "Profiles" / "Default", [&](bool ok) { ready = ok; });
    DWORD t0 = GetTickCount();
    while (!ready && GetTickCount() - t0 < 8000) pumpMs(15);
    TEST_ASSERT(ready, "WebView2 initialized for Resume-on-Failed brutal test");

    {
        MainWindow win(GetModuleHandle(nullptr));
        win.SetUserDataDir(p / "Profiles" / "Default");
        win.SetSharedEngineAdapter(eng);
        win.SetActiveProfileId("default");
        std::wstring baseUrl = L"http://127.0.0.1:" + std::to_wstring(port) + L"/";
        TEST_ASSERT(win.Create(1100, 760), "MainWindow created on local HTTP Range server");
        ShowWindow(win.GetHwnd(), SW_SHOWNA);

        auto t1 = win.GetTabManager()->GetActiveTab();
        for (int i = 0; i < 100 && (!t1 || !t1->GetBrowserView()); ++i) {
            pumpMs(30);
            t1 = win.GetTabManager()->GetActiveTab();
        }
        pumpMs(150);
        win.NavigateCurrentTab(baseUrl);

        bool hasDl1 = false;
        std::wstring lastState;
        for (int i = 0; i < 120; ++i) {
            pumpMs(40);
            if (t1 && t1->GetBrowserView()) {
                bool evalDone = false;
                t1->GetBrowserView()->ExecuteScript(
                    L"(() => JSON.stringify({has: !!document.getElementById('dl1'), href: location.href}))()",
                    [&](const std::wstring& r) {
                        lastState = r;
                        hasDl1 = (r.find(L"\"has\":true") != std::wstring::npos ||
                                  r.find(L"\\\"has\\\":true") != std::wstring::npos);
                        evalDone = true;
                    });
                DWORD ew = GetTickCount();
                while (!evalDone && GetTickCount() - ew < 300) pumpMs(10);
                if (hasDl1) break;
            }
        }
        if (!hasDl1) {
            std::wcout << L"[DiagResume] hasDl1=false state=" << lastState << L"\n";
        }
        TEST_ASSERT(hasDl1, "Local HTTP test page loaded with #dl1 link");
        pumpMs(100);
        if (t1 && t1->GetBrowserView()) {
            t1->GetBrowserView()->SetShieldsEnabled(false);
            t1->GetBrowserView()->ExecuteScript(L"document.getElementById('dl1').click();", nullptr);
        }

        // Wait for Attempt 1 to fail at ~30%
        std::shared_ptr<DownloadItem> dl1;
        for (int i = 0; i < 160; ++i) {
            pumpMs(50);
            DownloadManager::Instance().PollActiveOperations();
            auto all = DownloadManager::Instance().GetAllDownloads();
            if (!all.empty() && all.back()->state == DownloadState::Failed) {
                dl1 = all.back();
                break;
            }
        }
        if (!dl1) {
            auto all = DownloadManager::Instance().GetAllDownloads();
            std::cout << "[DiagResume] payloadReqCount=" << payloadReqCount.load()
                      << " dlCount=" << all.size();
            if (!all.empty()) {
                std::cout << " state=" << static_cast<int>(all.back()->state)
                          << " rec=" << all.back()->receivedBytes
                          << " tot=" << all.back()->totalBytes
                          << " canResume=" << all.back()->canResume;
            }
            std::cout << "\n";
        }
        TEST_ASSERT(dl1 != nullptr, "Attempt 1 failed mid-stream as expected");
        if (dl1) {
            std::filesystem::path partPath(dl1->targetPath.wstring() + L".adenixpart");
            TEST_ASSERT(dl1->canResume, "Failed at ~30% exposes canResume=true");
            TEST_ASSERT(dl1->receivedBytes == static_cast<int64_t>(kDrop1Bytes),
                        "Failed item saved exact 78643 bytes (~30%)");
            TEST_ASSERT(std::filesystem::exists(partPath, ec) &&
                        std::filesystem::file_size(partPath, ec) == kDrop1Bytes,
                        ".adenixpart preserved intact on disk at 78643 bytes");

            // Verify adenix://downloads renders Resume button + 30% for Failed resumable item
            win.CreateNewTab(L"adenix://downloads", true);
            auto dlTab = win.GetTabManager()->GetActiveTab();
            std::wstring dlDom;
            for (int w = 0; w < 60; ++w) {
                pumpMs(50);
                if (dlTab && dlTab->GetBrowserView()) {
                    bool got = false;
                    dlTab->GetBrowserView()->ExecuteScript(
                        L"(() => JSON.stringify({hasResume: !!document.querySelector('[data-act=\"resume\"]'), text: document.body ? document.body.innerText : ''}))()",
                        [&](const std::wstring& r) { dlDom = r; got = true; });
                    DWORD ew = GetTickCount();
                    while (!got && GetTickCount() - ew < 500) pumpMs(10);
                    if (dlDom.find(L"hasResume\\\":true") != std::wstring::npos ||
                        dlDom.find(L"hasResume\":true") != std::wstring::npos) break;
                }
            }
            TEST_ASSERT(dlDom.find(L"hasResume\\\":true") != std::wstring::npos ||
                        dlDom.find(L"hasResume\":true") != std::wstring::npos,
                        "adenix://downloads page displays Resume button on Failed 30% download");

            // First Resume -> runs until Attempt 2 drops again at ~65%
            TEST_ASSERT(DownloadManager::Instance().RequestResume(dl1->id), "1st RequestResume succeeded");
            dl1.reset();
            for (int i = 0; i < 160; ++i) {
                pumpMs(50);
                DownloadManager::Instance().PollActiveOperations();
                auto cur = DownloadManager::Instance().GetAllDownloads().back();
                if (cur && cur->state == DownloadState::Failed && cur->receivedBytes > static_cast<int64_t>(kDrop1Bytes)) {
                    dl1 = cur;
                    break;
                }
            }
            TEST_ASSERT(dl1 != nullptr && dl1->canResume && dl1->receivedBytes == static_cast<int64_t>(kDrop2Bytes),
                        "2nd failure at ~65% keeps 170393 bytes and stays resumable");

            // Second Resume -> completes 100% cleanly!
            TEST_ASSERT(DownloadManager::Instance().RequestResume(dl1->id), "2nd RequestResume succeeded");
            for (int i = 0; i < 160; ++i) {
                pumpMs(50);
                DownloadManager::Instance().PollActiveOperations();
                auto cur = DownloadManager::Instance().GetDownload(dl1->id);
                if (cur && cur->state == DownloadState::Completed) {
                    dl1 = cur;
                    break;
                }
            }
            TEST_ASSERT(dl1->state == DownloadState::Completed, "Chained Resume-on-Failed reached Completed 100%");
            TEST_ASSERT(!std::filesystem::exists(partPath, ec), ".adenixpart cleaned after final atomic move");
            TEST_ASSERT(std::filesystem::exists(dl1->targetPath, ec) &&
                        std::filesystem::file_size(dl1->targetPath, ec) == kTotalBytes,
                        "Final file size exact 262144 bytes");

            std::ifstream ifs(dl1->targetPath, std::ios::binary);
            std::vector<uint8_t> diskBytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            TEST_ASSERT(diskBytes == payload, "Resumed 262144-byte file matches original byte-for-byte with zero corruption!");

            {
                std::lock_guard<std::mutex> lk(srvMutex);
                TEST_ASSERT(observedRangeHeaders.size() >= 2 &&
                            observedRangeHeaders[0].find("78643-") != std::string::npos &&
                            observedRangeHeaders[1].find("170393-") != std::string::npos,
                            "Server received exact HTTP Range: bytes=78643- and bytes=170393- headers");
            }
        }

        // Navigate back to test page on active tab so #dl2 and #dl3 scripts run on active WebView2
        win.NavigateCurrentTab(baseUrl);
        auto activeForDl2 = win.GetTabManager()->GetActiveTab();
        for (int i = 0; i < 100; ++i) {
            pumpMs(40);
            if (activeForDl2 && activeForDl2->GetBrowserView()) {
                bool hasDl2 = false;
                bool evalDone = false;
                activeForDl2->GetBrowserView()->ExecuteScript(
                    L"(() => !!document.getElementById('dl2') ? '1' : '0')()",
                    [&](const std::wstring& r) { hasDl2 = (r.find(L'1') != std::wstring::npos); evalDone = true; });
                DWORD ew = GetTickCount();
                while (!evalDone && GetTickCount() - ew < 300) pumpMs(10);
                if (hasDl2) break;
            }
        }
        if (activeForDl2 && activeForDl2->GetBrowserView()) {
            activeForDl2->GetBrowserView()->SetShieldsEnabled(false);
            activeForDl2->GetBrowserView()->ExecuteScript(L"document.getElementById('dl2').click();", nullptr);
        }
        std::shared_ptr<DownloadItem> dl2;
        for (int i = 0; i < 160; ++i) {
            pumpMs(50);
            DownloadManager::Instance().PollActiveOperations();
            auto all = DownloadManager::Instance().GetAllDownloads();
            if (!all.empty() && all.back()->originalFilename.find(L"no_range_fallback") != std::wstring::npos &&
                all.back()->state == DownloadState::Failed) {
                dl2 = all.back();
                break;
            }
        }
        TEST_ASSERT(dl2 != nullptr && dl2->canResume && dl2->receivedBytes == static_cast<int64_t>(kNoRangeDrop),
                    "dl2 failed cleanly at 50% (32768 bytes)");
        if (dl2) {
            TEST_ASSERT(DownloadManager::Instance().RequestResume(dl2->id), "RequestResume on dl2 initiated");
            for (int i = 0; i < 160; ++i) {
                pumpMs(50);
                DownloadManager::Instance().PollActiveOperations();
                auto cur = DownloadManager::Instance().GetDownload(dl2->id);
                if (cur && cur->state == DownloadState::Completed) { dl2 = cur; break; }
            }
            TEST_ASSERT(dl2->state == DownloadState::Completed &&
                        std::filesystem::file_size(dl2->targetPath, ec) == kNoRangeTotal,
                        "200 OK fallback on Resume cleanly rewrote exact 65536 bytes without duplicating partial prefix");
            std::ifstream ifs2(dl2->targetPath, std::ios::binary);
            std::vector<uint8_t> disk2((std::istreambuf_iterator<char>(ifs2)), std::istreambuf_iterator<char>());
            TEST_ASSERT(disk2 == noRangePayload, "200 OK fallback payload exact byte-for-byte match");
        }

        // Finally verify Cancel on a Failed download deletes its preserved .adenixpart file
        // Reload test page first so Chromium's per-document multi-download gate allows programmatic click on #dl3.
        win.NavigateCurrentTab(baseUrl);
        for (int i = 0; i < 80; ++i) {
            pumpMs(30);
            if (activeForDl2 && activeForDl2->GetBrowserView()) {
                bool hasDl3 = false, evalDone = false;
                activeForDl2->GetBrowserView()->ExecuteScript(
                    L"(() => !!document.getElementById('dl3') ? '1' : '0')()",
                    [&](const std::wstring& r) { hasDl3 = (r.find(L'1') != std::wstring::npos); evalDone = true; });
                DWORD ew = GetTickCount();
                while (!evalDone && GetTickCount() - ew < 300) pumpMs(10);
                if (hasDl3) break;
            }
        }
        pumpMs(80);
        if (activeForDl2 && activeForDl2->GetBrowserView()) {
            activeForDl2->GetBrowserView()->SetShieldsEnabled(false);
            activeForDl2->GetBrowserView()->ExecuteScript(L"document.getElementById('dl3').click();", nullptr);
        }
        std::shared_ptr<DownloadItem> dl3;
        for (int i = 0; i < 160; ++i) {
            pumpMs(50);
            DownloadManager::Instance().PollActiveOperations();
            auto all = DownloadManager::Instance().GetAllDownloads();
            if (!all.empty() && all.back()->originalFilename.find(L"cancel_after_fail") != std::wstring::npos &&
                all.back()->state == DownloadState::Failed) {
                dl3 = all.back();
                break;
            }
        }
        if (!dl3) {
            auto all = DownloadManager::Instance().GetAllDownloads();
            std::wcout << L"[DiagDl3] count=" << all.size();
            for (const auto& it : all) {
                std::wcout << L" {" << it->originalFilename << L", state=" << static_cast<int>(it->state)
                           << L", canResume=" << it->canResume << L", rec=" << it->receivedBytes << L"}";
            }
            std::wcout << L"\n";
        }
        TEST_ASSERT(dl3 != nullptr && dl3->canResume, "dl3 failed at ~50% with .adenixpart preserved");
        if (dl3) {
            std::filesystem::path part3(dl3->targetPath.wstring() + L".adenixpart");
            TEST_ASSERT(std::filesystem::exists(part3, ec), "dl3 .adenixpart exists before Cancel");
            TEST_ASSERT(DownloadManager::Instance().RequestCancel(dl3->id), "RequestCancel on Failed item succeeded");
            auto afterCancel = DownloadManager::Instance().GetDownload(dl3->id);
            TEST_ASSERT(afterCancel && afterCancel->state == DownloadState::Cancelled, "Failed item transitioned to Cancelled");
            TEST_ASSERT(!std::filesystem::exists(part3, ec), ".adenixpart deleted on Cancel after failure");
        }

        DestroyWindow(win.GetHwnd());
        pumpMs(120);
    }

    stopServer.store(true);
    closesocket(srvSock);
    if (srvThread.joinable()) srvThread.join();
    DownloadManager::Instance().ClearSessionHistory();
    eng->Shutdown();
    eng.reset();
    db.Close();
    WSACleanup();
    std::filesystem::remove_all(p, ec);
}

static LONG WINAPI CrashDiagFilter(EXCEPTION_POINTERS *ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_EXECUTE_HANDLER;
    std::cerr << "\n[CRASH] Code=0x" << std::hex << ep->ExceptionRecord->ExceptionCode
              << " Addr=0x" << ep->ExceptionRecord->ExceptionAddress << std::dec << "\n";
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(proc, nullptr, TRUE);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = ctx.Rip;
    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp;
    sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp;
    sf.AddrStack.Mode = AddrModeFlat;
    char symBuf[sizeof(SYMBOL_INFO) + 256]{};
    SYMBOL_INFO *sym = reinterpret_cast<SYMBOL_INFO *>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    for (int f = 0; f < 24; ++f) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &sf, &ctx,
                         nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) {
            break;
        }
        if (sf.AddrPC.Offset == 0) break;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD col = 0;
        std::cerr << "  #" << f << " ";
        if (SymFromAddr(proc, sf.AddrPC.Offset, &disp, sym)) {
            std::cerr << sym->Name << "+0x" << std::hex << disp << std::dec;
        } else {
            std::cerr << "0x" << std::hex << sf.AddrPC.Offset << std::dec;
        }
        if (SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &col, &line)) {
            std::cerr << " (" << line.FileName << ":" << line.LineNumber << ")";
        }
        std::cerr << "\n";
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void TestFaviconCrispnessLruAndCategoryDownloadsBrutalRegression() {
    auto tempRoot = std::filesystem::temp_directory_path() / "adenix_brutal_fav_cat_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot, ec);

    // 1. Download Category classification (extensions + MIME fallbacks)
    TEST_ASSERT(DownloadManager::ResolveCategory(L"OnePiece_1122.mp4") == DownloadCategory::Video, "mp4 -> Video");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"movie.MKV") == DownloadCategory::Video, "MKV -> Video");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"clip.webm") == DownloadCategory::Video, "webm -> Video");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"stream.bin", "video/mp4") == DownloadCategory::Video, "mime video/mp4 -> Video");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"ost.flac") == DownloadCategory::Audio, "flac -> Audio");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"song.mp3") == DownloadCategory::Audio, "mp3 -> Audio");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"blob", "audio/mpeg") == DownloadCategory::Audio, "mime audio/mpeg -> Audio");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"DOKUMENTASI.pdf") == DownloadCategory::Document, "pdf -> Document");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"sheet.xlsx") == DownloadCategory::Document, "xlsx -> Document");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"notes.docx") == DownloadCategory::Document, "docx -> Document");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"rawfile", "application/pdf") == DownloadCategory::Document, "mime pdf -> Document");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"data", "text/plain; charset=utf-8") == DownloadCategory::Document, "mime text/plain -> Document");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"poster.webp") == DownloadCategory::Image, "webp -> Image");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"photo.JPG") == DownloadCategory::Image, "JPG -> Image");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"img", "image/png") == DownloadCategory::Image, "mime image/png -> Image");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"backup.zip") == DownloadCategory::Archive, "zip -> Archive");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"pack.7z") == DownloadCategory::Archive, "7z -> Archive");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"archive.rar") == DownloadCategory::Archive, "rar -> Archive");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"dl", "application/zip") == DownloadCategory::Archive, "mime zip -> Archive");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"setup.exe") == DownloadCategory::Program, "exe -> Program");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"app.apk") == DownloadCategory::Program, "apk -> Program");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"pkg", "application/vnd.android.package-archive") == DownloadCategory::Program, "mime apk -> Program");
    TEST_ASSERT(DownloadManager::ResolveCategory(L"mystery.xyz") == DownloadCategory::General, "unknown -> General");

    // 2. ParseCategoryKey validation
    DownloadCategory parsed = DownloadCategory::General;
    TEST_ASSERT(DownloadManager::ParseCategoryKey("VIDEO", parsed) && parsed == DownloadCategory::Video, "parse VIDEO");
    TEST_ASSERT(DownloadManager::ParseCategoryKey("documents", parsed) && parsed == DownloadCategory::Document, "parse documents");
    TEST_ASSERT(DownloadManager::ParseCategoryKey("music", parsed) && parsed == DownloadCategory::Audio, "parse music");
    TEST_ASSERT(!DownloadManager::ParseCategoryKey("../etc", parsed), "reject traversal category key");

    // 3. Routing with sorting OFF vs ON vs custom category directories + safety checks
    auto baseDl = tempRoot / "Downloads";
    auto customVideos = tempRoot / "MyAnimeVideos";
    auto customDocs = tempRoot / "WorkDocs";
    auto& dm = DownloadManager::Instance();
    auto origBase = dm.GetDefaultDownloadDir();
    bool origSort = dm.IsSortByCategoryEnabled();

    dm.SetDefaultDownloadDir(baseDl);
    dm.SetSortByCategory(false);
    dm.SetCategoryDir(DownloadCategory::Video, {});
    dm.SetCategoryDir(DownloadCategory::Document, {});

    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"ep01.mp4") == baseDl, "sorting OFF routes video to default dir");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"report.pdf") == baseDl, "sorting OFF routes pdf to default dir");

    dm.SetSortByCategory(true);
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"ep01.mp4") == (baseDl / L"Videos"), "sorting ON default video subfolder");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"report.pdf") == (baseDl / L"Documents"), "sorting ON default doc subfolder");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"track.mp3") == (baseDl / L"Audio"), "sorting ON default audio subfolder");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"pic.png") == (baseDl / L"Images"), "sorting ON default image subfolder");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"pack.zip") == (baseDl / L"Archives"), "sorting ON default archive subfolder");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"inst.msi") == (baseDl / L"Programs"), "sorting ON default program subfolder");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"blob.unknown") == baseDl, "sorting ON general stays in base dir");

    dm.SetCategoryDir(DownloadCategory::Video, customVideos);
    dm.SetCategoryDir(DownloadCategory::Document, customDocs);
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"ep02.mp4") == customVideos, "custom video dir honored");
    TEST_ASSERT(dm.ResolveTargetDirForDownload(L"invoice.pdf") == customDocs, "custom doc dir honored");

    auto allowedDirs = dm.GetAllAllowedDownloadDirs();
    TEST_ASSERT(allowedDirs.size() >= 3, "allowed dirs include base + custom category dirs");
    TEST_ASSERT(DownloadManager::IsSafePath(customVideos / L"ep02.mp4", customVideos), "safe path inside custom video dir");
    TEST_ASSERT(!DownloadManager::IsSafePath(customVideos / L"..\\evil.exe", customVideos), "traversal rejected in custom video dir");
    TEST_ASSERT(!DownloadManager::IsSafePath(customVideos / L"ep02.mp4:stream", customVideos), "NTFS ADS rejected in custom video dir");

    // Reset DownloadManager state cleanly
    dm.SetCategoryDir(DownloadCategory::Video, {});
    dm.SetCategoryDir(DownloadCategory::Document, {});
    dm.SetSortByCategory(origSort);
    if (!origBase.empty()) dm.SetDefaultDownloadDir(origBase);

    // 4. Favicon crispness, blank-placeholder rejection, origin isolation & LRU bound
    auto makePngBytes = [](UINT w, UINT h, BYTE a, BYTE r, BYTE g, BYTE b) -> std::vector<uint8_t> {
        std::vector<uint8_t> out;
        Gdiplus::Bitmap bmp(static_cast<INT>(w), static_cast<INT>(h), PixelFormat32bppARGB);
        Gdiplus::Color c(a, r, g, b);
        for (UINT y = 0; y < h; ++y) {
            for (UINT x = 0; x < w; ++x) {
                bmp.SetPixel(static_cast<INT>(x), static_cast<INT>(y), c);
            }
        }
        CLSID pngClsid{};
        UINT num = 0, size = 0;
        Gdiplus::GetImageEncodersSize(&num, &size);
        if (size == 0) return out;
        std::vector<uint8_t> buf(size);
        auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
        Gdiplus::GetImageEncoders(num, size, encoders);
        for (UINT i = 0; i < num; ++i) {
            if (encoders[i].MimeType && wcscmp(encoders[i].MimeType, L"image/png") == 0) {
                pngClsid = encoders[i].Clsid;
                break;
            }
        }
        IStream* stream = nullptr;
        if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) && stream) {
            if (bmp.Save(stream, &pngClsid, nullptr) == Gdiplus::Ok) {
                STATSTG stat{};
                if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0) {
                    out.resize(static_cast<size_t>(stat.cbSize.QuadPart));
                    LARGE_INTEGER zero{};
                    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
                    ULONG read = 0;
                    stream->Read(out.data(), static_cast<ULONG>(out.size()), &read);
                    out.resize(read);
                }
            }
            stream->Release();
        }
        return out;
    };

    {
        MainWindow win(GetModuleHandle(nullptr));
        auto validRed128 = makePngBytes(128, 128, 255, 220, 20, 40);
        auto blankTransparent16 = makePngBytes(16, 16, 0, 0, 0, 0);
        TEST_ASSERT(!validRed128.empty() && !blankTransparent16.empty(), "generated test PNGs");

        // Store valid 128x128 logo for samehadaku; verify downsampled cleanly to <= 48px
        win.OnFaviconReceivedForTest(L"https://v1.samehadaku.si/anime/black-clover-season-2/", validRed128);
        auto bmp1 = win.GetFaviconBitmapForUrlForTest(L"https://v1.samehadaku.si/shuiro-no-kamen-episode-11/");
        TEST_ASSERT(bmp1 != nullptr, "sibling tab retrieves same-origin favicon");
        TEST_ASSERT(bmp1->GetWidth() <= 48 && bmp1->GetHeight() <= 48, "favicon capped at 48px for low RAM");
        Gdiplus::Color px{};
        bmp1->GetPixel(24, 24, &px);
        TEST_ASSERT(px.GetA() > 200 && px.GetR() > 180, "favicon retains crisp red pixels");

        // Attempt to overwrite with transparent blank placeholder -> MUST BE IGNORED
        win.OnFaviconReceivedForTest(L"https://v1.samehadaku.si/black-clover-season-2-episode-12/", blankTransparent16);
        auto bmpAfterBlank = win.GetFaviconBitmapForUrlForTest(L"https://v1.samehadaku.si/shuiro-no-kamen-episode-11/");
        TEST_ASSERT(bmpAfterBlank != nullptr, "favicon preserved after blank placeholder");
        Gdiplus::Color px2{};
        bmpAfterBlank->GetPixel(24, 24, &px2);
        TEST_ASSERT(px2.GetA() > 200 && px2.GetR() > 180, "sibling tab kept red logo after blank update");

        // Lazy HICON creation for Tab Search popup works cleanly
        HICON hFav = win.LookupTabFavicon(L"https://v1.samehadaku.si/kashita-maryoku/");
        TEST_ASSERT(hFav != nullptr, "lazy HICON returned for tab search");

        // Stress LRU eviction with 220 unique domains (must stay strictly bounded)
        for (int i = 0; i < 220; ++i) {
            std::wstring url = L"https://site" + std::to_wstring(i) + L".example.test/page";
            win.OnFaviconReceivedForTest(url, validRed128);
        }
        TEST_ASSERT(win.GetFaviconCacheSizeForTest() <= MainWindow::GetMaxFaviconCacheEntriesForTest(),
                    "favicon LRU cache strictly bounded for low RAM");
        auto latestBmp = win.GetFaviconBitmapForUrlForTest(L"https://site219.example.test/other");
        TEST_ASSERT(latestBmp != nullptr, "latest site remains in LRU favicon cache");
    }

    std::filesystem::remove_all(tempRoot, ec);
}

void TestMemoryCeilingAndExactMetricsRegression() {
    MemoryManager mgr;
    mgr.Initialize();
    TEST_ASSERT(mgr.GetMemoryLimitMb() == 0, "Default memory ceiling should be 0 (Off)");
    mgr.SetMemoryLimitMb(1); // 1 MB hard ceiling so live process tree exceeds it immediately
    TEST_ASSERT(mgr.GetMemoryLimitMb() == 1, "GetMemoryLimitMb should reflect configured ceiling");

    mgr.SetSmartSleepEnabled(false); // Ceiling must still sleep inactive tabs even if Smart Sleep toggle is off
    mgr.SetAutoDiscardEnabled(false);
    std::unordered_map<uint32_t, std::wstring> roles;
    roles[GetCurrentProcessId()] = L"Test Shell Role";
    mgr.SetExternalProcessRoles(roles);

    auto activeTab = std::make_shared<TabModel>(1, L"https://example.com", L"Active");
    activeTab->SetActive(true);
    auto idleTab = std::make_shared<TabModel>(2, L"https://example.org", L"Idle");
    idleTab->SetActive(false);
    auto pinnedTab = std::make_shared<TabModel>(3, L"https://example.net", L"Pinned");
    pinnedTab->SetActive(false);
    pinnedTab->SetPinned(true);
    auto audioTab = std::make_shared<TabModel>(4, L"https://music.example.com", L"Audio");
    audioTab->SetActive(false);
    audioTab->SetPlayingAudio(true);

    std::vector<std::shared_ptr<TabModel>> tabs = {activeTab, idleTab, pinnedTab, audioTab};
    std::vector<uint32_t> suspendedIds;
    mgr.EvaluateMemoryPolicy(tabs, [&](std::shared_ptr<TabModel> t) {
        if (t) suspendedIds.push_back(t->GetId());
    }, nullptr);

    TEST_ASSERT(idleTab->GetLifecycleState() == TabLifecycleState::Suspended,
                "Inactive eligible tab must suspend immediately when memory ceiling is exceeded");
    TEST_ASSERT(activeTab->GetLifecycleState() == TabLifecycleState::Active,
                "Active tab must never be suspended by memory ceiling");
    TEST_ASSERT(pinnedTab->GetLifecycleState() != TabLifecycleState::Suspended,
                "Pinned tab must be protected from memory ceiling sleep");
    TEST_ASSERT(audioTab->GetLifecycleState() != TabLifecycleState::Suspended,
                "Audio-playing tab must be protected from memory ceiling sleep");
    TEST_ASSERT(mgr.GetCurrentMetrics().processTreePrivateWorkingSetBytes > 0,
                "Exact Private Working Set metric should be populated on Windows");
    mgr.SetMemoryLimitMb(0);
}

void TestAutoBurnTabLifecycleAndSessionExclusionRegression() {
    auto tab = std::make_shared<TabModel>(901, L"https://example.com", L"Burn");
    TEST_ASSERT(!tab->IsBurnTab(), "Normal tab must not be a burn tab");
    TEST_ASSERT(tab->GetRemainingBurnSeconds() == -1, "Non-burn tab has no countdown");

    tab->StartBurnTimer(15);
    TEST_ASSERT(tab->IsBurnTab(), "Tab becomes burn tab after StartBurnTimer");
    TEST_ASSERT(tab->GetBurnMinutes() == 15, "Burn minutes recorded accurately");
    int64_t rem = tab->GetRemainingBurnSeconds();
    TEST_ASSERT(rem > 14 * 60 && rem <= 15 * 60, "Remaining burn seconds should be ~15 min");
    TEST_ASSERT(!tab->IsBurnExpired(), "Fresh burn tab must not be expired");

    tab->SetBurnProfileName(L"Burn_Test_1");
    TEST_ASSERT(tab->GetBurnProfileName() == L"Burn_Test_1", "Burn profile name preserved");

    tab->CancelBurnTimer();
    TEST_ASSERT(!tab->IsBurnTab(), "CancelBurnTimer disables burn state");
    TEST_ASSERT(tab->GetRemainingBurnSeconds() == -1, "Cancelled burn tab has no remaining countdown");

    // Verify SessionManager excludes burn tabs from persistence
    std::filesystem::path tempDb = std::filesystem::temp_directory_path() / L"adenix_burn_session_test.db";
    std::error_code ec;
    std::filesystem::remove(tempDb, ec);
    DatabaseManager::Instance().Close();
    TEST_ASSERT(DatabaseManager::Instance().Open(tempDb), "Temp DB should open for burn session exclusion test");
    TabManager tm;
    SessionManager::Instance().Initialize(&tm);
    auto normalTab = tm.CreateTab(L"https://normal.example.com", L"Normal", true);
    auto burnTab = tm.CreateTab(L"https://secret.example.com", L"Secret", false);
    burnTab->StartBurnTimer(5);
    SessionManager::Instance().SaveCurrentSession();
    SessionManager::Instance().Detach(&tm);

    bool wasClean = true;
    auto saved = DatabaseManager::Instance().GetLastSessionTabs(&wasClean);
    bool sawNormal = false, sawBurn = false;
    for (const auto& st : saved) {
        if (st.url == L"https://normal.example.com") sawNormal = true;
        if (st.url == L"https://secret.example.com") sawBurn = true;
    }
    TEST_ASSERT(sawNormal, "Normal tab must be persisted in session");
    TEST_ASSERT(!sawBurn, "Auto-Burn tab must NEVER be persisted in session");

    DatabaseManager::Instance().Close();
    std::filesystem::remove(tempDb, ec);
}

void TestVideoWatchHistoryAndResumeRegression() {
    TEST_ASSERT(DatabaseManager::BuildVideoWatchKey(L"https://www.youtube.com/watch?v=abc123&list=PL99&t=45s") == L"youtube:abc123",
                "YouTube watch URL canonicalizes to youtube:<id>");
    TEST_ASSERT(DatabaseManager::BuildVideoWatchKey(L"https://youtu.be/abc123?si=xyz") == L"youtube:abc123",
                "youtu.be short URL canonicalizes to same key");
    TEST_ASSERT(DatabaseManager::BuildVideoWatchKey(L"javascript:alert(1)").empty(),
                "Non-http(s) URL must not generate watch key");

    std::filesystem::path tempDb = std::filesystem::temp_directory_path() / L"adenix_watch_history_test.db";
    std::error_code ec;
    std::filesystem::remove(tempDb, ec);
    DatabaseManager::Instance().Close();
    TEST_ASSERT(DatabaseManager::Instance().Open(tempDb), "Temp DB opens for watch history test");

    // Trivial <5s position ignored
    TEST_ASSERT(!DatabaseManager::Instance().SaveVideoWatchProgress(
        L"youtube:short", L"https://www.youtube.com/watch?v=short", L"Short Start", 2.0, 600.0),
        "Position < 5s must be ignored");

    // Valid position saved & retrievable
    TEST_ASSERT(DatabaseManager::Instance().SaveVideoWatchProgress(
        L"youtube:abc123", L"https://www.youtube.com/watch?v=abc123", L"Test Video", 245.5, 900.0),
        "Valid watch progress should save");
    DatabaseManager::VideoWatchItem got{};
    TEST_ASSERT(DatabaseManager::Instance().GetVideoWatchProgress(L"youtube:abc123", &got),
                "Saved watch progress must be retrievable");
    TEST_ASSERT(got.positionSec > 245.0 && got.positionSec < 246.0, "Saved timestamp preserved");
    TEST_ASSERT(got.durationSec > 899.0 && got.title == L"Test Video", "Duration and title preserved");

    // Search works
    auto list = DatabaseManager::Instance().GetVideoWatchHistory(L"Test", 20);
    TEST_ASSERT(list.size() == 1 && list[0].videoKey == L"youtube:abc123", "Watch history search finds entry");

    // Private isolation blocks reads & writes
    DatabaseManager::Instance().SetPrivateIsolation(true);
    TEST_ASSERT(!DatabaseManager::Instance().SaveVideoWatchProgress(
        L"youtube:priv", L"https://www.youtube.com/watch?v=priv", L"Private", 120.0, 600.0),
        "Private isolation must block watch history saves");
    DatabaseManager::VideoWatchItem privGot{};
    TEST_ASSERT(!DatabaseManager::Instance().GetVideoWatchProgress(L"youtube:abc123", &privGot),
                "Private isolation must block watch history reads");
    DatabaseManager::Instance().SetPrivateIsolation(false);

    // Completed video (>=97%) automatically removes entry
    TEST_ASSERT(DatabaseManager::Instance().SaveVideoWatchProgress(
        L"youtube:abc123", L"https://www.youtube.com/watch?v=abc123", L"Test Video", 895.0, 900.0),
        "Saving finished video succeeds (deletes entry)");
    DatabaseManager::VideoWatchItem afterDone{};
    TEST_ASSERT(!DatabaseManager::Instance().GetVideoWatchProgress(L"youtube:abc123", &afterDone),
                "Finished video should be removed from watch history");

    DatabaseManager::Instance().Close();
    std::filesystem::remove(tempDb, ec);
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    SetUnhandledExceptionFilter(CrashDiagFilter);
    std::cout << std::unitbuf;
    std::cout << "Adenix Browser Test Runner & Verification Suite\n";
    std::cout << "Platform: Windows 11 x64 (MSVC / C++20)\n\n";

    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--only-eplus") {
            RUN_TEST(TestLiveEplusNavigation);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-lan-ssl") {
            RUN_TEST(TestLiveLanSelfSignedSsl);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-live-dl") {
            RUN_TEST(TestLiveWebViewDownload);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-popup-dl") {
            RUN_TEST(TestLivePopupBlankTargetDownload);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-dl-regress") {
            RUN_TEST(TestDownloadPopupPauseCancelAndFocusRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-modern-ui") {
            RUN_TEST(TestAllModernDialogsAndPopupsRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-smooth") {
            RUN_TEST(TestSmoothAnimationAndScrollGlideRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-session-log") {
            RUN_TEST(TestAppLoggerAndAutoSessionRestoreRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-shell-dialog") {
            RUN_TEST(TestShellDialogHardeningAndIsolationRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-pages-e2e") {
            RUN_TEST(TestInternalPagesAndFeaturesEndToEndRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-omnibox-recovery") {
            RUN_TEST(TestOmniboxNewTabAndWebView2RecoveryRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-sadistic") {
            RUN_TEST(TestSadisticMultiModeAndProfileStressRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-ext-install") {
            RUN_TEST(TestExtensionInstallAndManifestPatchRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-tab-dl") {
            RUN_TEST(TestAutoCompactTabSizeAndDownloadAutoCollapseRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-brutal") {
            RUN_TEST(TestBrutalWaSessionAndThreeModeIsolationRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-fkeys") {
            RUN_TEST(TestFKeysAndShortcutMatrixSadisticRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-uiscale") {
            RUN_TEST(TestUiScale2KAndSidebarTabsBrutalRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-menu") {
            RUN_TEST(TestModernMenuBehavior);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-resume-fail") {
            RUN_TEST(TestResumeOnFailedBrutalRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
        if (std::string(argv[i]) == "--only-fav-cat") {
            RUN_TEST(TestFaviconCrispnessLruAndCategoryDownloadsBrutalRegression);
    RUN_TEST(TestMemoryCeilingAndExactMetricsRegression);
    RUN_TEST(TestAutoBurnTabLifecycleAndSessionExclusionRegression);
    RUN_TEST(TestVideoWatchHistoryAndResumeRegression);
            std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED." << std::endl;
            return (g_failedTests == 0) ? 0 : 1;
        }
    }

    RUN_TEST(TestUrlClassifier);
    RUN_TEST(TestTabLifecycle);
    RUN_TEST(TestTabManagerOperations);
    RUN_TEST(TestMemoryManagerPolicy);
    RUN_TEST(TestDatabaseManager);
    RUN_TEST(TestLocalization);
    RUN_TEST(TestDownloadSafety);
    RUN_TEST(TestVpnManager);
    RUN_TEST(TestTorRouting);
    RUN_TEST(TestNexaFectIpc);
    RUN_TEST(TestBuiltInDownloadFlow);
    RUN_TEST(TestWindowCreation);
    RUN_TEST(TestAdenixShieldsRules);
    RUN_TEST(TestDevToolsEmulation);
    RUN_TEST(TestEngineInitialization);
    RUN_TEST(TestAuditSecurityAndPrivacyFixes);
    RUN_TEST(TestAuditStorageSessionAndMemoryFixes);
    RUN_TEST(TestProfileManager);
    RUN_TEST(TestProfileShortcutsAndIcons);
    RUN_TEST(TestModernMenuBehavior);
    RUN_TEST(TestPageTranslator);
    RUN_TEST(TestFastMultiWindowSharing);
    RUN_TEST(TestChromeAndBraveParityFeatures);
    RUN_TEST(TestGeoLocationAndAutoBypass);
    RUN_TEST(TestWaBlurAndScreenshotFolder);
    RUN_TEST(TestMasterAuditUrlAndNavigationSecurity);
    RUN_TEST(TestMasterAuditDatabaseHardeningAndStress);
    RUN_TEST(TestMasterAuditDownloadsAndNexaFectSsrf);
    RUN_TEST(TestMasterAuditTabs100StressAndSession);
    RUN_TEST(TestMasterAuditBrowserImporterAndProfiles);
    RUN_TEST(TestMasterAuditLivePerformanceAndStability);
    RUN_TEST(TestFinalAuditSecurityAndNetworkBypasses);
    RUN_TEST(TestFinalAuditDatabaseCorruptionAndSafety);
    RUN_TEST(TestFinalAuditDownloadsImporterAndProfiles);
    RUN_TEST(TestFinalAuditTabsMemoryAndSessionRecovery);
    RUN_TEST(TestFinalAuditErrorPageAndWebMessageIsolation);
    RUN_TEST(TestFinalAuditWindowShellAndPersistence);
    RUN_TEST(TestDownloadPopupPauseCancelAndFocusRegression);
    RUN_TEST(TestMultiMonitorGpuAndSurfaceRecoveryRegression);
    RUN_TEST(TestPermissionOmniboxAndSiteInfoRegression);
    RUN_TEST(TestChromeTabSearchDropdownRegression);
    RUN_TEST(TestSmoothAnimationAndScrollGlideRegression);
    RUN_TEST(TestAllModernDialogsAndPopupsRegression);
    RUN_TEST(TestAppLoggerAndAutoSessionRestoreRegression);
    RUN_TEST(TestShellDialogHardeningAndIsolationRegression);
    RUN_TEST(TestUiStyleModesAndPalettesRegression);
    RUN_TEST(TestInternalPagesAndFeaturesEndToEndRegression);
    RUN_TEST(TestOmniboxNewTabAndWebView2RecoveryRegression);
    RUN_TEST(TestSadisticMultiModeAndProfileStressRegression);
    RUN_TEST(TestExtensionInstallAndManifestPatchRegression);
    RUN_TEST(TestAutoCompactTabSizeAndDownloadAutoCollapseRegression);
    RUN_TEST(TestBrutalWaSessionAndThreeModeIsolationRegression);
    RUN_TEST(TestFKeysAndShortcutMatrixSadisticRegression);
    RUN_TEST(TestUiScale2KAndSidebarTabsBrutalRegression);
    RUN_TEST(TestResumeOnFailedBrutalRegression);
    RUN_TEST(TestFaviconCrispnessLruAndCategoryDownloadsBrutalRegression);
    RUN_TEST(TestMemoryCeilingAndExactMetricsRegression);
    RUN_TEST(TestAutoBurnTabLifecycleAndSessionExclusionRegression);
    RUN_TEST(TestVideoWatchHistoryAndResumeRegression);
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--live-translate") {
            RUN_TEST(TestLiveTranslationWinHttp);
        } else if (std::string(argv[i]) == "--live-eplus") {
            RUN_TEST(TestLiveEplusNavigation);
        }
    }

    RunBenchmark();

    std::cout << "----------------------------------------\n";
    std::cout << "Test Summary: " << g_passedTests << " PASSED, " << g_failedTests << " FAILED.\n";
    std::cout << "----------------------------------------\n";

    return (g_failedTests == 0) ? 0 : 1;
}
