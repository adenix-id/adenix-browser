#pragma once

#include "tab_model.h"
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <cstdint>

namespace adenix {

struct TabGroup {
    uint32_t id = 0;
    std::wstring title;
    uint32_t colorRgb = 0x06B6D4;
    bool collapsed = false;
};

class TabManager {
public:
    TabManager();
    ~TabManager();

    std::shared_ptr<TabModel> CreateTab(const std::wstring& url = L"adenix://newtab",
                                       const std::wstring& title = L"New Tab",
                                       bool makeActive = true,
                                       bool insertAfterActive = false,
                                       uint32_t afterTabId = 0);
    bool CloseTab(uint32_t tabId);
    bool SelectTab(uint32_t tabId);
    std::shared_ptr<TabModel> DuplicateTab(uint32_t tabId);
    bool PinTab(uint32_t tabId, bool pinned);
    bool MoveTab(size_t fromIndex, size_t toIndex);
    std::shared_ptr<TabModel> ReopenLastClosedTab();

    std::shared_ptr<TabModel> GetActiveTab() const;
    std::shared_ptr<TabModel> GetTabById(uint32_t tabId) const;
    std::vector<std::shared_ptr<TabModel>>& GetTabs() { return tabs_; }
    const std::vector<std::shared_ptr<TabModel>>& GetTabs() const { return tabs_; }

    size_t GetTabCount() const { return tabs_.size(); }

    // Tab Groups
    uint32_t CreateTabGroup(const std::vector<uint32_t>& tabIds,
                            const std::wstring& title = L"",
                            uint32_t colorRgb = 0x06B6D4);
    void AddTabToGroup(uint32_t tabId, uint32_t groupId);
    void RemoveTabFromGroup(uint32_t tabId);
    void ToggleGroupCollapsed(uint32_t groupId);
    void UpdateTabGroup(uint32_t groupId, const std::wstring& title, uint32_t colorRgb);
    const TabGroup* GetGroup(uint32_t groupId) const;
    const std::vector<TabGroup>& GetGroups() const { return groups_; }
    std::vector<std::shared_ptr<TabModel>> GetTabsInGroup(uint32_t groupId) const;
    const std::vector<std::pair<std::wstring, std::wstring>>& GetClosedTabsHistory() const {
        return closedTabsHistory_;
    }

    // Event hooks
    void SetOnTabCreated(std::function<void(std::shared_ptr<TabModel>)> cb) { onTabCreated_ = cb; }
    void SetOnTabClosed(std::function<void(uint32_t)> cb) { onTabClosed_ = cb; }
    void SetOnActiveTabChanged(std::function<void(std::shared_ptr<TabModel>, std::shared_ptr<TabModel>)> cb) {
        onActiveTabChanged_ = cb;
    }
    void SetOnTabStateChanged(std::function<void(std::shared_ptr<TabModel>)> cb) { onTabStateChanged_ = cb; }

private:
    uint32_t nextTabId_ = 1;
    uint32_t nextGroupId_ = 1;
    uint32_t lastChildParentId_ = 0;
    uint32_t lastChildTabId_ = 0;
    std::vector<std::shared_ptr<TabModel>> tabs_;
    std::vector<TabGroup> groups_;
    std::shared_ptr<TabModel> activeTab_;
    std::vector<std::pair<std::wstring, std::wstring>> closedTabsHistory_; // url, title

    std::function<void(std::shared_ptr<TabModel>)> onTabCreated_;
    std::function<void(uint32_t)> onTabClosed_;
    std::function<void(std::shared_ptr<TabModel>, std::shared_ptr<TabModel>)> onActiveTabChanged_;
    std::function<void(std::shared_ptr<TabModel>)> onTabStateChanged_;
};

} // namespace adenix
