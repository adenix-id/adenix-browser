#include "tab_manager.h"
#include <string>
#include <vector>
#include <memory>
#include <algorithm>

namespace adenix {

TabManager::TabManager() = default;
TabManager::~TabManager() = default;

std::shared_ptr<TabModel> TabManager::CreateTab(const std::wstring& url,
                                                const std::wstring& title,
                                                bool makeActive,
                                                bool insertAfterActive,
                                                uint32_t afterTabId) {
    if (nextTabId_ == 0) nextTabId_ = 1;
    while (GetTabById(nextTabId_) != nullptr) {
        ++nextTabId_;
        if (nextTabId_ == 0) nextTabId_ = 1;
    }
    auto tab = std::make_shared<TabModel>(nextTabId_++, url, title);
    if (nextTabId_ == 0) nextTabId_ = 1;

    if (afterTabId != 0 && !tabs_.empty()) {
        size_t anchorIdx = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i]->GetId() == afterTabId) {
                anchorIdx = i;
                break;
            }
        }
        if (anchorIdx < tabs_.size()) {
            size_t insertIdx = anchorIdx + 1;
            // Never insert an unpinned tab ahead of pinned tabs.
            while (insertIdx < tabs_.size() && tabs_[insertIdx]->IsPinned()) {
                ++insertIdx;
            }
            tabs_.insert(tabs_.begin() + insertIdx, tab);
            lastChildParentId_ = 0;
            lastChildTabId_ = 0;
        } else {
            tabs_.push_back(tab);
        }
    } else if (insertAfterActive && !tabs_.empty() && activeTab_) {
        size_t activeIdx = tabs_.size();
        for (size_t i = 0; i < tabs_.size(); ++i) {
            if (tabs_[i]->GetId() == activeTab_->GetId()) {
                activeIdx = i;
                break;
            }
        }

        if (activeIdx < tabs_.size()) {
            size_t insertIdx = activeIdx + 1;
            // When opening multiple background child tabs from the same active parent,
            // keep them ordered sequentially right beside the active tab.
            if (!makeActive && lastChildParentId_ == activeTab_->GetId() && lastChildTabId_ != 0) {
                for (size_t i = activeIdx + 1; i < tabs_.size(); ++i) {
                    if (tabs_[i]->GetId() == lastChildTabId_) {
                        insertIdx = i + 1;
                        break;
                    }
                }
            }
            // Never insert an unpinned tab ahead of pinned tabs.
            while (insertIdx < tabs_.size() && tabs_[insertIdx]->IsPinned()) {
                ++insertIdx;
            }
            tabs_.insert(tabs_.begin() + insertIdx, tab);

            if (!makeActive) {
                lastChildParentId_ = activeTab_->GetId();
                lastChildTabId_ = tab->GetId();
            } else {
                lastChildParentId_ = 0;
                lastChildTabId_ = 0;
            }
        } else {
            tabs_.push_back(tab);
        }
    } else {
        tabs_.push_back(tab);
    }

    if (onTabCreated_) {
        onTabCreated_(tab);
    }

    if (makeActive || tabs_.size() == 1) {
        SelectTab(tab->GetId());
    } else {
        tab->SetLifecycleState(TabLifecycleState::Inactive);
    }

    return tab;
}

bool TabManager::CloseTab(uint32_t tabId) {
    auto it = std::find_if(tabs_.begin(), tabs_.end(), [tabId](const auto& t) {
        return t->GetId() == tabId;
    });

    if (it == tabs_.end()) return false;

    auto tabToClose = *it;
    std::wstring closeUrl = tabToClose->GetUrl();
    size_t cStart = closeUrl.find_first_not_of(L" \t\r\n");
    std::wstring closeLower = (cStart != std::wstring::npos) ? closeUrl.substr(cStart) : L"";
    for (auto& c : closeLower) c = static_cast<wchar_t>(::towlower(c));
    bool persistClosed = !closeLower.empty() && closeLower != L"about:blank" &&
        closeLower.rfind(L"data:", 0) != 0 &&
        closeLower.rfind(L"javascript:", 0) != 0 &&
        closeLower.rfind(L"blob:", 0) != 0 &&
        closeLower.find(L".onion") == std::wstring::npos &&
        closeLower != L"adenix://tor" &&
        closeLower.find(L"error.html") == std::wstring::npos;
    if (persistClosed) {
        closedTabsHistory_.push_back({closeUrl, tabToClose->GetTitle()});
        if (closedTabsHistory_.size() > 25) {
            closedTabsHistory_.erase(closedTabsHistory_.begin());
        }
    }
    bool wasActive = (activeTab_ == tabToClose) || tabToClose->IsActive();
    tabToClose->SetActive(false);
    tabToClose->SetLifecycleState(TabLifecycleState::Closed);

    if (tabId == lastChildParentId_ || tabId == lastChildTabId_) {
        lastChildParentId_ = 0;
        lastChildTabId_ = 0;
    }
    size_t index = std::distance(tabs_.begin(), it);

    tabs_.erase(it);
    if (tabToClose->GetGroupId() != 0) {
        uint32_t gid = tabToClose->GetGroupId();
        tabToClose->SetGroupId(0);
        bool anyLeft = false;
        for (const auto& t : tabs_) {
            if (t && t->GetGroupId() == gid) {
                anyLeft = true;
                break;
            }
        }
        if (!anyLeft) {
            groups_.erase(
                std::remove_if(groups_.begin(), groups_.end(),
                               [gid](const TabGroup& g) { return g.id == gid; }),
                groups_.end());
        }
    }

    // Update activeTab_ BEFORE firing onTabClosed_ so GetActiveTab() never returns the closed tab
    if (wasActive && !tabs_.empty()) {
        size_t nextIndex = (index >= tabs_.size()) ? tabs_.size() - 1 : index;
        activeTab_ = nullptr;
        SelectTab(tabs_[nextIndex]->GetId());
    } else if (tabs_.empty()) {
        auto prev = activeTab_;
        activeTab_ = nullptr;
        if (onActiveTabChanged_ && prev) {
            onActiveTabChanged_(prev, nullptr);
        }
    }

    if (onTabClosed_) {
        onTabClosed_(tabId);
    }

    return true;
}

bool TabManager::SelectTab(uint32_t tabId) {
    auto targetIt = std::find_if(tabs_.begin(), tabs_.end(), [tabId](const auto& t) {
        return t->GetId() == tabId;
    });

    if (targetIt == tabs_.end()) return false;

    auto previousActive = activeTab_;
    if (previousActive && previousActive->GetId() == tabId) {
        return true; // Already active
    }

    lastChildParentId_ = 0;
    lastChildTabId_ = 0;

    if (previousActive) {
        previousActive->SetActive(false);
    }

    activeTab_ = *targetIt;
    activeTab_->SetActive(true);
    if (activeTab_->GetGroupId() != 0) {
        for (auto& g : groups_) {
            if (g.id == activeTab_->GetGroupId()) {
                g.collapsed = false;
                break;
            }
        }
    }

    if (onActiveTabChanged_) {
        onActiveTabChanged_(previousActive, activeTab_);
    }

    return true;
}

std::shared_ptr<TabModel> TabManager::DuplicateTab(uint32_t tabId) {
    auto tab = GetTabById(tabId);
    if (!tab) return nullptr;
    auto dup = CreateTab(tab->GetUrl(), tab->GetTitle(), true, false, tabId);
    if (dup) {
        dup->SetPinned(tab->IsPinned());
        dup->SetMuted(tab->IsMuted());
        dup->SetUaProfileIndex(tab->GetUaProfileIndex());
        dup->SetGeoCountryCode(tab->GetGeoCountryCode());
        if (tab->GetGroupId() != 0) {
            AddTabToGroup(dup->GetId(), tab->GetGroupId());
        }
        // Maintain pinned-tabs-first invariant and place right beside the duplicated pinned tab
        if (dup->IsPinned()) {
            size_t origIdx = tabs_.size();
            size_t dupIdx = tabs_.size();
            for (size_t i = 0; i < tabs_.size(); ++i) {
                if (tabs_[i] == tab) origIdx = i;
                else if (tabs_[i] == dup) dupIdx = i;
            }
            if (origIdx < tabs_.size() && dupIdx < tabs_.size() && origIdx + 1 < dupIdx) {
                MoveTab(dupIdx, origIdx + 1);
            }
        }
        if (onTabStateChanged_) {
            onTabStateChanged_(dup);
        }
    }
    return dup;
}

bool TabManager::PinTab(uint32_t tabId, bool pinned) {
    auto tab = GetTabById(tabId);
    if (!tab) return false;
    tab->SetPinned(pinned);
    if (onTabStateChanged_) onTabStateChanged_(tab);
    return true;
}

bool TabManager::MoveTab(size_t fromIndex, size_t toIndex) {
    if (fromIndex >= tabs_.size() || toIndex >= tabs_.size() || fromIndex == toIndex) {
        return false;
    }
    if (tabs_[fromIndex] && tabs_[toIndex] &&
        tabs_[fromIndex]->IsPinned() != tabs_[toIndex]->IsPinned()) {
        return false;
    }
    lastChildParentId_ = 0;
    lastChildTabId_ = 0;
    auto tab = tabs_[fromIndex];
    tabs_.erase(tabs_.begin() + fromIndex);
    tabs_.insert(tabs_.begin() + toIndex, tab);
    return true;
}

std::shared_ptr<TabModel> TabManager::ReopenLastClosedTab() {
    if (closedTabsHistory_.empty()) return nullptr;
    auto last = closedTabsHistory_.back();
    closedTabsHistory_.pop_back();
    return CreateTab(last.first, last.second, true);
}

std::shared_ptr<TabModel> TabManager::GetActiveTab() const {
    return activeTab_;
}

std::shared_ptr<TabModel> TabManager::GetTabById(uint32_t tabId) const {
    for (const auto& tab : tabs_) {
        if (tab->GetId() == tabId) return tab;
    }
    return nullptr;
}

uint32_t TabManager::CreateTabGroup(const std::vector<uint32_t>& tabIds,
                                    const std::wstring& title,
                                    uint32_t colorRgb) {
    // Reject empty or invalid tab lists & deduplicate IDs
    std::vector<std::shared_ptr<TabModel>> validTabs;
    validTabs.reserve(tabIds.size());
    for (uint32_t tid : tabIds) {
        bool seen = false;
        for (const auto& vt : validTabs) {
            if (vt->GetId() == tid) { seen = true; break; }
        }
        if (seen) continue;
        if (auto t = GetTabById(tid)) {
            validTabs.push_back(t);
        }
    }
    if (validTabs.empty()) return 0;

    if (nextGroupId_ == 0) nextGroupId_ = 1;
    uint32_t gid = nextGroupId_++;
    if (nextGroupId_ == 0) nextGroupId_ = 1;
    TabGroup grp;
    grp.id = gid;
    grp.title = title;
    grp.colorRgb = colorRgb;
    grp.collapsed = false;
    groups_.push_back(grp);
    for (const auto& t : validTabs) {
        if (t->GetGroupId() != 0) {
            RemoveTabFromGroup(t->GetId());
        }
        t->SetGroupId(gid);
        if (onTabStateChanged_) onTabStateChanged_(t);
    }
    return gid;
}

void TabManager::AddTabToGroup(uint32_t tabId, uint32_t groupId) {
    auto tab = GetTabById(tabId);
    if (!tab || !GetGroup(groupId)) return;
    if (tab->GetGroupId() == groupId) return;
    if (tab->GetGroupId() != 0) {
        RemoveTabFromGroup(tabId);
    }
    tab->SetGroupId(groupId);
    if (onTabStateChanged_) onTabStateChanged_(tab);
}

void TabManager::RemoveTabFromGroup(uint32_t tabId) {
    auto tab = GetTabById(tabId);
    if (!tab) return;
    uint32_t oldGid = tab->GetGroupId();
    if (oldGid == 0) return;
    tab->SetGroupId(0);
    bool anyLeft = false;
    for (const auto& t : tabs_) {
        if (t && t->GetGroupId() == oldGid) {
            anyLeft = true;
            break;
        }
    }
    if (!anyLeft) {
        groups_.erase(
            std::remove_if(groups_.begin(), groups_.end(),
                           [oldGid](const TabGroup& g) { return g.id == oldGid; }),
            groups_.end());
    }
    if (onTabStateChanged_) onTabStateChanged_(tab);
}

void TabManager::ToggleGroupCollapsed(uint32_t groupId) {
    for (auto& g : groups_) {
        if (g.id == groupId) {
            g.collapsed = !g.collapsed;
            break;
        }
    }
}

void TabManager::UpdateTabGroup(uint32_t groupId, const std::wstring& title, uint32_t colorRgb) {
    for (auto& g : groups_) {
        if (g.id == groupId) {
            g.title = title;
            g.colorRgb = colorRgb;
            break;
        }
    }
}

const TabGroup* TabManager::GetGroup(uint32_t groupId) const {
    for (const auto& g : groups_) {
        if (g.id == groupId) return &g;
    }
    return nullptr;
}

std::vector<std::shared_ptr<TabModel>> TabManager::GetTabsInGroup(uint32_t groupId) const {
    std::vector<std::shared_ptr<TabModel>> res;
    for (const auto& t : tabs_) {
        if (t && t->GetGroupId() == groupId) res.push_back(t);
    }
    return res;
}

} // namespace adenix
