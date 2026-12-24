#pragma once

#include <string>
#include <vector>
#include <chrono>
#include <cstdint>
#include <memory>

namespace adenix {

class IBrowserView;
class IBrowserEngineAdapter;

struct TabHistoryEntry {
    std::wstring url;
    std::wstring title;
};

struct TabViewportState {
    bool active = false;
    int width = 0;
    int height = 0;
    double dpr = 1.0;
    bool mobile = false;
    bool touch = false;
    int angle = 0;
    std::wstring name;
};

enum class TabLifecycleState {
    Created,
    Loading,
    Active,
    Inactive,
    Suspended,
    Discarded,
    Crashed,
    Closed
};

class TabModel {
public:
    TabModel(uint32_t id, const std::wstring& url = L"adenix://newtab", const std::wstring& title = L"New Tab");
    ~TabModel();

    uint32_t GetId() const { return id_; }
    
    std::wstring GetUrl() const { return url_; }
    void SetUrl(const std::wstring& url);

    std::wstring GetTitle() const { return title_; }
    void SetTitle(const std::wstring& title) { title_ = title; }

    bool IsActive() const { return isActive_; }
    void SetActive(bool active);

    bool IsLoading() const { return isLoading_; }
    void SetLoading(bool loading) { isLoading_ = loading; }

    bool IsPinned() const { return isPinned_; }
    void SetPinned(bool pinned) { isPinned_ = pinned; }

    bool IsKeepAwake() const { return isKeepAwake_ || isManualKeepAwake_; }
    void SetKeepAwake(bool awake) { isManualKeepAwake_ = awake; isKeepAwake_ = awake; }

    bool IsMuted() const { return isMuted_; }
    void SetMuted(bool muted) { isMuted_ = muted; }

    bool IsPlayingAudio() const { return isPlayingAudio_; }
    void SetPlayingAudio(bool playing) { isPlayingAudio_ = playing; }

    bool HasActiveDownload() const { return hasActiveDownload_; }
    void SetHasActiveDownload(bool active) { hasActiveDownload_ = active; }

    bool IsTranslated() const { return isTranslated_; }
    void SetTranslated(bool t) { isTranslated_ = t; }
    uint64_t GetTranslateGeneration() const { return translateGeneration_; }
    uint64_t NextTranslateGeneration() { return ++translateGeneration_; }

    TabLifecycleState GetLifecycleState() const { return lifecycleState_; }
    void SetLifecycleState(TabLifecycleState state);

    std::chrono::steady_clock::time_point GetLastActiveTime() const { return lastActiveTime_; }
    void TouchActiveTime() { lastActiveTime_ = std::chrono::steady_clock::now(); }

    uint64_t GetIdleDurationSeconds() const;

    size_t GetEstimatedMemoryBytes() const { return estimatedMemoryBytes_; }
    void SetEstimatedMemoryBytes(size_t bytes) { estimatedMemoryBytes_ = bytes; }

    bool IsDiscardEligible(uint64_t minIdleSeconds = 300) const;

    // Per-tab Viewport Emulation & User-Agent state
    const TabViewportState& GetViewportState() const { return viewportState_; }
    TabViewportState& MutableViewportState() { return viewportState_; }
    void ResetViewportState() { viewportState_ = TabViewportState{}; }
    bool IsViewportEmulationActive() const { return viewportState_.active; }

    // Auto-Burn Temporary Private Tab (Ember-style self-destructing tab)
    bool IsBurnTab() const { return isBurnTab_; }
    int GetBurnMinutes() const { return burnMinutes_; }
    void StartBurnTimer(int minutes);
    void CancelBurnTimer();
    int64_t GetRemainingBurnSeconds() const;
    bool IsBurnExpired() const;
    std::wstring GetBurnProfileName() const { return burnProfileName_; }
    void SetBurnProfileName(const std::wstring& name) { burnProfileName_ = name; }

    int GetUaProfileIndex() const { return uaProfileIndex_; }
    void SetUaProfileIndex(int idx) { uaProfileIndex_ = idx; }

    uint32_t GetGroupId() const { return groupId_; }
    void SetGroupId(uint32_t groupId) { groupId_ = groupId; }

    // Live browser view binding
    std::shared_ptr<IBrowserView> GetBrowserView() const { return browserView_; }
    void SetBrowserView(std::shared_ptr<IBrowserView> view) { browserView_ = view; }
    std::shared_ptr<IBrowserEngineAdapter> GetCustomEngine() const { return customEngine_; }
    void SetCustomEngine(std::shared_ptr<IBrowserEngineAdapter> engine) { customEngine_ = std::move(engine); }
    std::string GetGeoCountryCode() const { return geoCountryCode_; }
    void SetGeoCountryCode(const std::string& code) { geoCountryCode_ = code; }
    bool HasAttemptedAnycastBypass() const { return anycastBypassAttempted_; }
    void MarkAnycastBypassAttempted() { anycastBypassAttempted_ = true; }
    bool HasAttemptedGeoBypass() const { return geoBypassAttempted_; }
    void MarkGeoBypassAttempted() { geoBypassAttempted_ = true; }
    void ResetGeoBypassAttempted() { geoBypassAttempted_ = false; }

    // Session Navigation History
    void PushHistoryEntry(const std::wstring& url, const std::wstring& title = L"");
    void UpdateCurrentHistoryTitle(const std::wstring& title);
    const std::vector<TabHistoryEntry>& GetHistoryStack() const { return historyStack_; }
    int GetHistoryIndex() const { return historyIndex_; }
    void SetHistoryIndex(int idx) {
        int maxIdx = static_cast<int>(historyStack_.size()) - 1;
        if (idx < -1) idx = -1;
        if (idx > maxIdx) idx = maxIdx;
        historyIndex_ = idx;
    }
    void SetNavigatingHistory(bool nav) { isNavigatingHistory_ = nav; }
    bool IsNavigatingHistory() const { return isNavigatingHistory_; }

private:
    uint32_t id_;
    std::wstring url_;
    std::wstring title_;
    bool isActive_ = false;
    bool isLoading_ = false;
    bool isPinned_ = false;
    bool isKeepAwake_ = false;
    bool isManualKeepAwake_ = false;
    bool isMuted_ = false;
    bool isPlayingAudio_ = false;
    bool hasActiveDownload_ = false;
    bool isTranslated_ = false;
    uint64_t translateGeneration_ = 0;
    TabLifecycleState lifecycleState_ = TabLifecycleState::Created;
    std::chrono::steady_clock::time_point lastActiveTime_;
    std::chrono::steady_clock::time_point lastNavigationTime_;
    size_t estimatedMemoryBytes_ = 0;

    std::vector<TabHistoryEntry> historyStack_;
    int historyIndex_ = -1;
    bool isNavigatingHistory_ = false;
    TabViewportState viewportState_;
    int uaProfileIndex_ = 0;
    uint32_t groupId_ = 0;

    std::shared_ptr<IBrowserView> browserView_;
    std::shared_ptr<IBrowserEngineAdapter> customEngine_;
    std::string geoCountryCode_ = "direct";
    bool anycastBypassAttempted_ = false;
    bool geoBypassAttempted_ = false;

    bool isBurnTab_ = false;
    int burnMinutes_ = 0;
    std::chrono::steady_clock::time_point burnDeadline_{};
    std::wstring burnProfileName_;
};

} // namespace adenix
