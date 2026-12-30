#pragma once

#include "../tabs/tab_manager.h"
#include "../storage/database_manager.h"
#include <memory>
#include <vector>
#include <cstdint>
#include <mutex>

namespace adenix {

class SessionManager {
public:
    static SessionManager& Instance();

    void Initialize(TabManager* tabManager);
    void Rebind(TabManager* tabManager);
    void Detach(TabManager* tabManager);
    bool HasSessionFor(const TabManager* tabManager) const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return tabManager_ == tabManager && currentSessionId_ != 0;
    }
    void SaveCurrentSession();
    bool RestoreLastSession();
    bool HasPreviousSession() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return !previousTabs_.empty();
    }
    bool NeedsCrashRecovery() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return needsCrashRecovery_;
    }
    void OnCleanShutdown();

private:
    SessionManager();
    ~SessionManager();

    mutable std::recursive_mutex mutex_;
    TabManager* tabManager_ = nullptr;
    int64_t currentSessionId_ = 0;
    bool needsCrashRecovery_ = false;
    uint64_t lastSavedDigest_ = 0;
    std::vector<SavedSessionTab> previousTabs_;
};

} // namespace adenix
