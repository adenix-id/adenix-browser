#include "session_manager.h"
#include "../storage/database_manager.h"

namespace adenix {

namespace {
bool ShouldPersistUrl(const std::wstring& url) {
    size_t start = url.find_first_not_of(L" \t\r\n");
    if (start == std::wstring::npos) return false;
    std::wstring low = url.substr(start);
    for (auto& c : low) c = static_cast<wchar_t>(::towlower(c));
    if (low == L"about:blank" ||
        low.rfind(L"data:", 0) == 0 ||
        low.rfind(L"javascript:", 0) == 0 ||
        low.find(L"error.html") != std::wstring::npos ||
        low.find(L".onion") != std::wstring::npos ||
        low == L"adenix://tor") {
        return false;
    }
    return true;
}
} // namespace

SessionManager& SessionManager::Instance() {
    static SessionManager instance;
    return instance;
}

SessionManager::SessionManager() = default;
SessionManager::~SessionManager() = default;

void SessionManager::Initialize(TabManager* tabManager) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    tabManager_ = tabManager;
    previousTabs_.clear();
    needsCrashRecovery_ = false;
    lastSavedDigest_ = 0;
    currentSessionId_ = 0;

    if (DatabaseManager::Instance().IsPrivateIsolation()) {
        return;
    }

    bool wasClean = true;
    auto lastTabs = DatabaseManager::Instance().GetLastSessionTabs(&wasClean);
    for (const auto& t : lastTabs) {
        if (ShouldPersistUrl(t.url)) {
            previousTabs_.push_back(t);
        }
    }
    needsCrashRecovery_ = (!wasClean && !previousTabs_.empty());
    currentSessionId_ = DatabaseManager::Instance().CreateSession();
    DatabaseManager::Instance().PruneOldSessions(4);
}

void SessionManager::Rebind(TabManager* tabManager) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!tabManager || DatabaseManager::Instance().IsPrivateIsolation()) {
        return;
    }
    tabManager_ = tabManager;
    lastSavedDigest_ = 0;
    if (currentSessionId_ == 0) {
        currentSessionId_ = DatabaseManager::Instance().CreateSession();
    }
}

void SessionManager::Detach(TabManager* tabManager) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (tabManager == nullptr || tabManager_ == tabManager) {
        tabManager_ = nullptr;
        currentSessionId_ = 0;
        lastSavedDigest_ = 0;
    }
}

void SessionManager::SaveCurrentSession() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!tabManager_ || currentSessionId_ == 0 || DatabaseManager::Instance().IsPrivateIsolation()) {
        return;
    }

    std::vector<SavedSessionTab> savedTabs;
    const auto& tabs = tabManager_->GetTabs();
    int pos = 0;
    bool hasNonNewTab = false;
    for (size_t i = 0; i < tabs.size(); ++i) {
        const auto& tab = tabs[i];
        if (!tab || tab->IsBurnTab() || !ShouldPersistUrl(tab->GetUrl())) continue;
        std::wstring lowUrl = tab->GetUrl();
        for (auto& ch : lowUrl) ch = static_cast<wchar_t>(::towlower(ch));
        if (lowUrl != L"adenix://newtab") {
            hasNonNewTab = true;
        }
        SavedSessionTab st;
        st.sessionId = currentSessionId_;
        st.url = tab->GetUrl();
        st.title = tab->GetTitle();
        st.position = pos++;
        st.isPinned = tab->IsPinned();
        st.wasActive = tab->IsActive();
        savedTabs.push_back(st);
    }
    // Preserve prior crash-recovery session if current window hasn't opened real tabs beyond single New Tab yet
    if (needsCrashRecovery_ && !previousTabs_.empty() && savedTabs.size() <= 1 && !hasNonNewTab) {
        return;
    }
    if (!savedTabs.empty() && hasNonNewTab) {
        needsCrashRecovery_ = false;
    }
    // Deduplicate SQLite writes when tab set & active state have not changed
    uint64_t digest = 14695981039346656037ULL;
    auto mixVal = [&digest](uint64_t v) {
        digest ^= v;
        digest *= 1099511628211ULL;
    };
    auto mixWstr = [&mixVal](const std::wstring& s) {
        mixVal(static_cast<uint64_t>(s.size()));
        for (wchar_t ch : s) {
            mixVal(static_cast<uint64_t>(ch));
        }
    };
    mixVal(static_cast<uint64_t>(savedTabs.size()));
    for (const auto& st : savedTabs) {
        mixWstr(st.url);
        mixWstr(st.title);
        mixVal(static_cast<uint64_t>(st.isPinned ? 1 : 0));
        mixVal(static_cast<uint64_t>(st.wasActive ? 2 : 0));
    }
    if (digest == lastSavedDigest_ && !savedTabs.empty()) {
        return;
    }
    if (DatabaseManager::Instance().SaveSessionTabs(currentSessionId_, savedTabs)) {
        lastSavedDigest_ = digest;
    }
}

bool SessionManager::RestoreLastSession() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!tabManager_ || DatabaseManager::Instance().IsPrivateIsolation()) return false;

    std::vector<SavedSessionTab> source = previousTabs_;
    if (source.empty()) {
        source = DatabaseManager::Instance().GetLastSessionTabs();
    }
    if (source.empty()) return false;

    uint32_t activeTabId = 0;
    for (const auto& st : source) {
        if (!ShouldPersistUrl(st.url)) continue;
        auto tab = tabManager_->CreateTab(st.url, st.title, false);
        if (tab) {
            tab->SetPinned(st.isPinned);
            // Keep inactive restored tabs Discarded so memory remains minimal until clicked
            if (!st.wasActive) {
                tab->SetLifecycleState(TabLifecycleState::Discarded);
            } else {
                activeTabId = tab->GetId();
            }
        }
    }

    if (tabManager_->GetTabCount() == 0) {
        return false;
    }

    if (activeTabId != 0) {
        tabManager_->SelectTab(activeTabId);
    } else {
        auto firstTab = tabManager_->GetTabs()[0];
        tabManager_->SelectTab(firstTab->GetId());
    }
    // Ensure the active restored tab is NEVER left stuck in Discarded state and fire change state cleanly
    if (auto act = tabManager_->GetActiveTab()) {
        if (act->GetLifecycleState() == TabLifecycleState::Discarded) {
            act->SetLifecycleState(TabLifecycleState::Active);
            act->SetActive(true);
        }
    }
    previousTabs_.clear();
    needsCrashRecovery_ = false;
    lastSavedDigest_ = 0;
    return true;
}

void SessionManager::OnCleanShutdown() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (currentSessionId_ != 0 && !DatabaseManager::Instance().IsPrivateIsolation()) {
        // Save current session cleanly even when crash recovery wasn't explicitly clicked,
        // and resolve any older pending recovery sessions so normal shutdown doesn't loop crash recovery.
        needsCrashRecovery_ = false;
        previousTabs_.clear();
        lastSavedDigest_ = 0;
        SaveCurrentSession();
        DatabaseManager::Instance().MarkCleanShutdown(currentSessionId_);
    }
    currentSessionId_ = 0;
    tabManager_ = nullptr;
    lastSavedDigest_ = 0;
}

} // namespace adenix
