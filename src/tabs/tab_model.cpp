#include "tab_model.h"
#include "../navigation/navigation_controller.h"
#include <string>
#include <chrono>
#include <cstdint>

namespace adenix {

namespace {
bool IsRealtimeHost(const std::wstring& host) {
    return host == L"web.whatsapp.com" ||
           host == L"web.telegram.org" ||
           host == L"mail.google.com" ||
           host == L"discord.com" || host.ends_with(L".discord.com") ||
           host == L"tradingview.com" || host.ends_with(L".tradingview.com");
}
} // namespace

TabModel::TabModel(uint32_t id, const std::wstring& url, const std::wstring& title)
    : id_(id), url_(url), title_(title) {
    auto now = std::chrono::steady_clock::now();
    lastActiveTime_ = now;
    lastNavigationTime_ = now;
    std::wstring lowUrl = url;
    for (auto& ch : lowUrl) ch = static_cast<wchar_t>(::towlower(ch));
    if (!url.empty() && lowUrl != L"about:blank" &&
        lowUrl.rfind(L"data:", 0) != 0 &&
        lowUrl.rfind(L"javascript:", 0) != 0 &&
        lowUrl.find(L"error.html") == std::wstring::npos) {
        historyStack_.push_back({url, title.empty() ? url : title});
        historyIndex_ = 0;
    }
    std::wstring host = NavigationController::ExtractHost(url);
    isKeepAwake_ = IsRealtimeHost(host);
}

TabModel::~TabModel() = default;

void TabModel::SetUrl(const std::wstring& url) {
    std::wstring prevHost = NavigationController::ExtractHost(url_);
    url_ = url;
    isTranslated_ = false;
    lastNavigationTime_ = std::chrono::steady_clock::now();

    std::wstring host = NavigationController::ExtractHost(url);
    if (!host.empty() && host != prevHost) {
        geoBypassAttempted_ = false;
        anycastBypassAttempted_ = false;
    }
    isKeepAwake_ = IsRealtimeHost(host);
}

void TabModel::SetActive(bool active) {
    isActive_ = active;
    if (active) {
        TouchActiveTime();
        SetLifecycleState(TabLifecycleState::Active);
    } else {
        if (lifecycleState_ == TabLifecycleState::Active ||
            lifecycleState_ == TabLifecycleState::Created) {
            SetLifecycleState(TabLifecycleState::Inactive);
        }
    }
}

void TabModel::SetLifecycleState(TabLifecycleState state) {
    lifecycleState_ = state;
    if (state == TabLifecycleState::Active) {
        isActive_ = true;
    } else if (state == TabLifecycleState::Inactive ||
               state == TabLifecycleState::Suspended ||
               state == TabLifecycleState::Discarded ||
               state == TabLifecycleState::Closed) {
        isActive_ = false;
    }
}

uint64_t TabModel::GetIdleDurationSeconds() const {
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - lastActiveTime_).count();
    return elapsed > 0 ? static_cast<uint64_t>(elapsed) : 0;
}

bool TabModel::IsDiscardEligible(uint64_t minIdleSeconds) const {
    if (isActive_) return false;
    if (isPinned_) return false;
    if (IsKeepAwake()) return false;
    if (isPlayingAudio_) return false;
    if (hasActiveDownload_) return false;
    std::wstring host = NavigationController::ExtractHost(url_);
    if (host == L"web.whatsapp.com" || host == L"web.telegram.org") return false;
    if (lifecycleState_ == TabLifecycleState::Discarded ||
        lifecycleState_ == TabLifecycleState::Closed ||
        lifecycleState_ == TabLifecycleState::Loading) return false;

    return GetIdleDurationSeconds() >= minIdleSeconds;
}

void TabModel::StartBurnTimer(int minutes) {
    if (minutes <= 0) minutes = 15;
    isBurnTab_ = true;
    burnMinutes_ = minutes;
    burnDeadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(minutes);
}

void TabModel::CancelBurnTimer() {
    isBurnTab_ = false;
    burnMinutes_ = 0;
    burnDeadline_ = std::chrono::steady_clock::time_point{};
}

int64_t TabModel::GetRemainingBurnSeconds() const {
    if (!isBurnTab_ || burnDeadline_.time_since_epoch().count() == 0) return -1;
    auto now = std::chrono::steady_clock::now();
    auto diff = std::chrono::duration_cast<std::chrono::seconds>(burnDeadline_ - now).count();
    return diff > 0 ? diff : 0;
}

bool TabModel::IsBurnExpired() const {
    if (!isBurnTab_ || burnDeadline_.time_since_epoch().count() == 0) return false;
    return std::chrono::steady_clock::now() >= burnDeadline_;
}

void TabModel::PushHistoryEntry(const std::wstring& url, const std::wstring& title) {
    std::wstring trimmed = url;
    size_t s = trimmed.find_first_not_of(L" \t\r\n");
    if (s == std::wstring::npos) return;
    trimmed = trimmed.substr(s);
    std::wstring lower = trimmed;
    for (auto& c : lower) c = static_cast<wchar_t>(::towlower(c));
    if (lower == L"about:blank" ||
        lower.rfind(L"data:", 0) == 0 ||
        lower.rfind(L"javascript:", 0) == 0 ||
        lower.find(L"error.html") != std::wstring::npos) {
        return;
    }

    if (isNavigatingHistory_) {
        isNavigatingHistory_ = false;
        if (historyIndex_ >= 0 && historyIndex_ < static_cast<int>(historyStack_.size())) {
            historyStack_[historyIndex_].url = url;
            if (!title.empty() && title != L"New Tab" &&
                title.find(L"Unreachable") == std::wstring::npos &&
                title.find(L"Tidak Dapat Dijangkau") == std::wstring::npos) {
                historyStack_[historyIndex_].title = title;
            }
        }
        return;
    }

    // Check if same URL as current index
    if (historyIndex_ >= 0 && historyIndex_ < static_cast<int>(historyStack_.size())) {
        if (historyStack_[historyIndex_].url == url) {
            if (!title.empty() && title != L"New Tab" &&
                title.find(L"Unreachable") == std::wstring::npos &&
                title.find(L"Tidak Dapat Dijangkau") == std::wstring::npos) {
                historyStack_[historyIndex_].title = title;
            }
            return;
        }
    }

    // New navigation: truncate forward history if any (bounds-guarded against negative index)
    if (historyIndex_ < -1) historyIndex_ = -1;
    if (historyIndex_ + 1 >= 0 && historyIndex_ + 1 < static_cast<int>(historyStack_.size())) {
        historyStack_.erase(historyStack_.begin() + historyIndex_ + 1, historyStack_.end());
    }

    std::wstring entryTitle = (!title.empty() && title != L"New Tab" &&
                               title.find(L"Unreachable") == std::wstring::npos &&
                               title.find(L"Tidak Dapat Dijangkau") == std::wstring::npos)
                                  ? title
                                  : url;
    historyStack_.push_back({url, entryTitle});
    historyIndex_ = static_cast<int>(historyStack_.size()) - 1;

    // Limit stack size to 50
    if (historyStack_.size() > 50) {
        historyStack_.erase(historyStack_.begin());
        if (historyIndex_ > 0) historyIndex_--;
    }
}

void TabModel::UpdateCurrentHistoryTitle(const std::wstring& title) {
    if (title.empty() || title == L"New Tab" ||
        title.find(L"Unreachable") != std::wstring::npos ||
        title.find(L"Tidak Dapat Dijangkau") != std::wstring::npos) {
        return;
    }
    if (historyIndex_ >= 0 && historyIndex_ < static_cast<int>(historyStack_.size())) {
        historyStack_[historyIndex_].title = title;
    }
}

} // namespace adenix
