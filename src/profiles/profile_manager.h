#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <mutex>
#include <cstdint>

struct sqlite3;

namespace adenix {

struct BrowserProfile {
    std::string id;
    std::wstring name;
    std::wstring avatarEmoji;
    std::string colorHex;
    std::string avatarImage; // "" (person for default, initials for others), "preset:<name>", or "custom:<filename>"
    bool isLocked = false;
    int64_t createdAt = 0;
};

/**
 * @brief Manages persistent Chrome-style desktop browser profiles on Windows.
 *
 * Each profile stores its own isolated WebView2 UserDataDir (cookies, cache,
 * localStorage, extensions) and its own SQLite adenix.db (history, bookmarks,
 * passwords, site permissions, settings) under:
 *   <baseUserDataDir>/Profiles/<folderName>/
 */
class ProfileManager {
public:
    static ProfileManager& Instance();

    bool Initialize(const std::filesystem::path& baseUserDataDir);
    void Close();
    bool IsInitialized() const;

    std::vector<BrowserProfile> GetProfiles() const;
    bool GetProfile(const std::string& id, BrowserProfile* outProfile) const;

    std::string GetActiveProfileId() const;
    bool SetActiveProfileId(const std::string& id);

    std::filesystem::path GetProfileDirectory(const std::string& id) const;
    std::filesystem::path GetBaseUserDataDir() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return baseUserDataDir_;
    }

    bool CreateProfile(const std::wstring& name,
                       const std::wstring& avatarEmoji,
                       const std::string& colorHex,
                       const std::wstring& password,
                       BrowserProfile* outCreated = nullptr,
                       const std::string& avatarImage = "");

    bool UpdateProfile(const std::string& id,
                       const std::wstring& name,
                       const std::wstring& avatarEmoji,
                       const std::string& colorHex,
                       const std::string* optAvatarImage = nullptr);

    bool SetProfileAvatarImage(const std::string& id, const std::string& avatarImage);

    bool SetProfilePassword(const std::string& id,
                            const std::wstring& currentPassword,
                            const std::wstring& newPassword);

    bool VerifyProfilePassword(const std::string& id, const std::wstring& password) const;
    bool DeleteProfile(const std::string& id);

    static std::string SanitizeProfileId(const std::string& rawId);
    static bool IsValidAvatarImageTag(const std::string& avatarImage);
    static std::string HashPasswordWithSalt(const std::wstring& password, const std::string& saltHex);
    static std::string GenerateRandomSaltHex(size_t numBytes = 16);

private:
    ProfileManager() = default;
    ~ProfileManager();

    bool ApplyMigrations();
    bool EnsureDefaultProfileLocked();
    std::string GetFolderNameForId(const std::string& id) const;

    mutable std::recursive_mutex mutex_;
    sqlite3* db_ = nullptr;
    std::filesystem::path baseUserDataDir_;
};

} // namespace adenix
