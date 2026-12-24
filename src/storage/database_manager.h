#pragma once

#include <string>
#include <vector>
#include <memory>
#include <filesystem>
#include <cstdint>
#include <mutex>
#include <unordered_map>

struct sqlite3;

namespace adenix {

struct BookmarkItem {
    int64_t id = 0;
    int64_t parentId = 0;
    std::wstring title;
    std::wstring url;
    int64_t createdAt = 0;
    int sortOrder = 0;
};

struct HistoryItem {
    int64_t id = 0;
    std::wstring url;
    std::wstring title;
    int64_t visitedAt = 0;
    int visitCount = 1;
};

struct SavedSessionTab {
    int64_t id = 0;
    int64_t sessionId = 0;
    std::wstring url;
    std::wstring title;
    int position = 0;
    bool isPinned = false;
    bool wasActive = false;
};

struct SitePermissionEntry {
    std::wstring origin;
    std::wstring permissionType;
    std::wstring decision;
    int64_t updatedAt = 0;
};

struct SavedPasswordItem {
    int64_t id = 0;
    std::wstring origin;
    std::wstring username;
    std::wstring password; // Empty unless explicitly revealed
    int64_t updatedAt = 0;
};

class DatabaseManager {
public:
    static DatabaseManager& Instance();

    bool Open(const std::filesystem::path& dbPath);
    bool OpenReadOnly(const std::filesystem::path& dbPath);
    void Close();
    bool IsOpen() const;

    void SetPrivateIsolation(bool isolated);
    bool IsPrivateIsolation() const;

    // Bookmarks
    bool AddBookmark(const std::wstring& title, const std::wstring& url, int64_t parentId = 0, int sortOrder = -1, int64_t* outInsertedId = nullptr);
    bool UpdateBookmark(int64_t id, const std::wstring& title, const std::wstring& url);
    bool DeleteBookmark(int64_t id);
    bool MoveBookmarkToFolder(int64_t id, int64_t newParentId);
    bool ReorderBookmarks(int64_t parentId, const std::vector<int64_t>& orderedIds);
    std::vector<BookmarkItem> GetBookmarks(int64_t parentId = 0);
    std::vector<BookmarkItem> GetAllBookmarks();
    bool IsBookmarked(const std::wstring& url);

    // History
    bool RecordVisit(const std::wstring& url, const std::wstring& title);
    std::vector<HistoryItem> SearchHistory(const std::wstring& query, int limit = 200);
    bool DeleteHistoryItem(int64_t id);
    bool ClearHistory();
    bool ClearHistoryOlderThan(int64_t timestampSeconds);
    bool ClearHistoryAfter(int64_t minTimestampSeconds);
    void SetHistoryRecordingEnabled(bool enabled);
    bool IsHistoryRecordingEnabled() const;

    // Settings
    bool SetSetting(const std::string& key, const std::string& value);
    std::string GetSetting(const std::string& key, const std::string& defaultValue = "");

    // Sessions
    int64_t CreateSession();
    bool SaveSessionTabs(int64_t sessionId, const std::vector<SavedSessionTab>& tabs);
    std::vector<SavedSessionTab> GetLastSessionTabs(bool* wasCleanShutdown = nullptr);
    bool MarkCleanShutdown(int64_t sessionId);
    void PruneOldSessions(int keepCount = 3);

    // Site Permissions
    bool SetSitePermission(const std::wstring& origin, const std::wstring& permissionType, const std::wstring& decision);
    std::wstring GetSitePermission(const std::wstring& origin, const std::wstring& permissionType);
    std::vector<SitePermissionEntry> GetAllSitePermissions();
    bool ClearSitePermissions(const std::wstring& origin = L"");

    // Encrypted Passwords (DPAPI) & Never-Save Sites
    bool SavePassword(const std::wstring& origin, const std::wstring& username, const std::wstring& password);
    bool DeletePassword(int64_t id);
    bool ClearAllPasswords();
    std::vector<SavedPasswordItem> GetSavedPasswords(const std::wstring& query = L"", bool decryptPasswords = false);
    std::wstring RevealPassword(int64_t id);
    bool AddNeverSaveSite(const std::wstring& origin);
    bool RemoveNeverSaveSite(const std::wstring& origin);
    std::vector<std::wstring> GetNeverSaveSites();

    // Persisted Site Favicons
    bool SaveFavicon(const std::wstring& hostKey, const std::vector<uint8_t>& pngBytes);
    std::vector<uint8_t> GetFavicon(const std::wstring& hostKey);
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> GetAllFavicons(int limit = 128);

    // Persistent Realtime Mode Sites
    struct RealtimeSiteEntry {
        std::wstring host;
        bool enabled = true;
        int64_t updatedAt = 0;
    };
    bool SetRealtimeSite(const std::wstring& hostKey, bool enabled);
    bool DeleteRealtimeSite(const std::wstring& hostKey);
    bool IsRealtimeSite(const std::wstring& hostKey, bool* outHasExplicit = nullptr);
    std::vector<RealtimeSiteEntry> GetAllRealtimeSites();

    // Reading List ("Daftar Bacaan")
    struct ReadingListItem {
        int64_t id = 0;
        std::wstring title;
        std::wstring url;
        bool isRead = false;
        int64_t createdAt = 0;
    };
    bool AddReadingListItem(const std::wstring& title, const std::wstring& url);
    bool SetReadingListRead(int64_t id, bool isRead);
    bool DeleteReadingListItem(int64_t id);
    std::vector<ReadingListItem> GetReadingList(bool includeRead = true);

    // Video Watch History ("History Tontonan" & Auto-Resume)
    struct VideoWatchItem {
        std::wstring videoKey;
        std::wstring url;
        std::wstring title;
        double positionSec = 0.0;
        double durationSec = 0.0;
        int64_t updatedAt = 0;
    };
    static std::wstring BuildVideoWatchKey(const std::wstring& url);
    bool SaveVideoWatchProgress(const std::wstring& videoKey,
                                const std::wstring& url,
                                const std::wstring& title,
                                double positionSec,
                                double durationSec);
    bool GetVideoWatchProgress(const std::wstring& videoKey, VideoWatchItem* outItem) const;
    std::vector<VideoWatchItem> GetVideoWatchHistory(const std::wstring& query = L"", int limit = 100);
    bool DeleteVideoWatchItem(const std::wstring& videoKey);
    bool ClearVideoWatchHistory();

private:
    DatabaseManager();
    ~DatabaseManager();

    bool ApplyMigrations();

    mutable std::recursive_mutex dbMutex_;
    sqlite3* db_ = nullptr;
    std::filesystem::path dbPath_;
    bool historyRecordingEnabled_ = true;
    bool privateIsolation_ = false;
    std::unordered_map<std::wstring, std::unordered_map<std::wstring, std::wstring>> memoryPermissions_;
    std::unordered_map<std::string, std::string> memorySettings_;
};

} // namespace adenix
