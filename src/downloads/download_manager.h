#pragma once

#include <string>
#include <vector>
#include <memory>
#include <filesystem>
#include <cstdint>
#include <functional>
#include <mutex>
#include <chrono>
#include <map>

namespace adenix {

enum class DownloadCategory {
    General,
    Video,
    Audio,
    Document,
    Image,
    Archive,
    Program
};

enum class DownloadState {
    InProgress,
    Completed,
    Cancelled,
    Failed,
    Paused
};

struct DownloadItem {
    uint64_t id = 0;
    std::wstring url;
    std::filesystem::path targetPath;
    std::wstring originalFilename;
    int64_t totalBytes = 0;
    int64_t receivedBytes = 0;
    DownloadState state = DownloadState::InProgress;
    std::string mimeType;
    bool isDangerousExecutable = false;
    double progressPercent = 0.0;
    bool isPaused = false;
    bool canResume = false;
    int activeSegments = 1;
    int64_t speedBytesPerSec = 0;
    int64_t estimatedSecondsRemaining = -1;
    int64_t startTimeEpoch = 0;
    std::chrono::steady_clock::time_point lastSpeedSampleTime{};
    int64_t lastSpeedSampleBytes = 0;
    std::function<void()> pauseAction;
    std::function<void()> resumeAction;
    std::function<void()> cancelAction;
    std::function<void()> pollAction;
};

class DownloadManager {
public:
    static DownloadManager& Instance();

    void Initialize(const std::filesystem::path& defaultDownloadDir);
    std::filesystem::path GetDefaultDownloadDir() const;
    void SetDefaultDownloadDir(const std::filesystem::path& dir);

    // Category-based download routing
    void SetSortByCategory(bool enabled);
    bool IsSortByCategoryEnabled() const;
    void SetCategoryDir(DownloadCategory category, const std::filesystem::path& dir);
    std::filesystem::path GetCategoryDir(DownloadCategory category) const;
    std::filesystem::path ResolveTargetDirForDownload(const std::wstring& filename,
                                                      const std::string& mimeType = "") const;
    std::vector<std::filesystem::path> GetAllAllowedDownloadDirs() const;
    static DownloadCategory ResolveCategory(const std::wstring& filename,
                                            const std::string& mimeType = "");
    static std::string CategoryKey(DownloadCategory category);
    static bool ParseCategoryKey(const std::string& key, DownloadCategory& outCategory);
    static std::wstring CategoryDefaultSubfolder(DownloadCategory category);

    // Path safety validation
    static bool IsSafePath(const std::filesystem::path& path, const std::filesystem::path& allowedBaseDir);
    static std::filesystem::path SanitizeAndDeduplicate(const std::filesystem::path& targetDir, const std::wstring& filename);
    static bool IsPotentiallyDangerousExtension(const std::filesystem::path& path);

    // Download tracking
    uint64_t CreateDownload(const std::wstring& url, const std::wstring& suggestedFilename, int64_t totalBytes, const std::string& mimeType = "");
    void SetTargetPath(uint64_t id, const std::filesystem::path& path);
    void SetActiveSegments(uint64_t id, int segments, bool canResume);
    void SetOperationControls(uint64_t id,
                              std::function<void()> pauseAction,
                              std::function<void()> resumeAction,
                              std::function<void()> cancelAction,
                              std::function<void()> pollAction = nullptr);
    void PollActiveOperations();
    bool UpdateProgress(uint64_t id, int64_t receivedBytes, int64_t totalBytes);
    bool MarkPaused(uint64_t id, bool canResume = true);
    bool MarkResumed(uint64_t id);
    bool MarkCompleted(uint64_t id);
    bool MarkFailed(uint64_t id, bool canResume = false);
    bool CancelDownload(uint64_t id);
    bool RemoveDownload(uint64_t id);

    // UI action requests forwarding to underlying WebView2 DownloadOperation
    bool RequestPause(uint64_t id);
    bool RequestResume(uint64_t id);
    bool RequestCancel(uint64_t id);
    void ClearSessionHistory();

    int GetActiveCount() const;
    void GetAggregateProgress(int* outActiveCount, int* outPausedCount, double* outPercent, bool* outIndeterminate) const;

    std::shared_ptr<DownloadItem> GetDownload(uint64_t id);
    std::vector<std::shared_ptr<DownloadItem>> GetAllDownloads() const;

private:
    DownloadManager();
    ~DownloadManager();

    std::shared_ptr<DownloadItem> FindUnlocked(uint64_t id) const;

    mutable std::mutex mutex_;
    std::filesystem::path defaultDownloadDir_;
    bool sortByCategory_ = false;
    std::map<DownloadCategory, std::filesystem::path> categoryDirs_;
    uint64_t nextId_ = 1;
    std::vector<std::shared_ptr<DownloadItem>> downloads_;
};

} // namespace adenix
