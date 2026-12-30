#pragma once

#include <string>
#include <vector>
#include <unordered_set>
#include <filesystem>

namespace adenix {

class ShieldsEngine {
public:
    static bool IsAdOrTracker(const std::wstring& url);
    static bool ShouldBlock(const std::wstring& url, bool shieldsEnabled);
    static bool IsScriptResource(const std::wstring& url);
    static bool IsImageResource(const std::wstring& url);
    static size_t GetRuleCount();

    // Host & Filter List management
    static void Initialize();
    static bool LoadFilterList(const std::filesystem::path& filterFilePath);
    static void AddBlockedHost(const std::wstring& host);
    static std::wstring ExtractHost(const std::wstring& url);
};

} // namespace adenix

