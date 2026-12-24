#pragma once

#include <string>
#include <unordered_map>
#include <filesystem>
#include <mutex>

namespace adenix {

class LocalizationManager {
public:
    static LocalizationManager& Instance();

    void Initialize(const std::filesystem::path& localesDir, const std::string& defaultLocale = "en-US");
    bool SetLocale(const std::string& localeCode);
    std::string GetCurrentLocale() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return currentLocale_;
    }

    std::wstring GetString(const std::string& key) const;
    std::wstring GetStringOr(const std::string& key, const std::wstring& fallback) const;
    std::string GetStringUtf8(const std::string& key) const;

    // Helper for formatting strings with arguments
    std::wstring FormatString(const std::string& key, const std::wstring& arg) const;

private:
    LocalizationManager() = default;
    void LoadDictionary(const std::filesystem::path& filePath);

    mutable std::recursive_mutex mutex_;
    std::filesystem::path localesDir_;
    std::string currentLocale_ = "en-US";
    std::unordered_map<std::string, std::wstring> strings_;
};

} // namespace adenix
