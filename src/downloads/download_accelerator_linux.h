#pragma once

#ifndef _WIN32

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace adenix {

struct AcceleratedDownloadRequest {
    std::wstring url;
    std::wstring suggestedFilename;
    std::wstring referrer;
    std::wstring cookies;
    std::wstring userAgent;
    std::filesystem::path targetDir;
    int maxSegments = 0;       // 0 = adaptive (4..8 based on file size)
    int64_t minSplitBytes = 512 * 1024; // minimum size to split into parallel segments
    std::function<void(uint64_t dlId, bool isNew, bool isCompleted)> onUpdated;
    std::function<void(uint64_t dlId, const std::wstring& url)> onAuthFallback;
};

// Native C++20 multi-segment parallel HTTP/HTTPS download engine for Linux
// (IDM / NexaFetch-Lite style): supports 4-8 parallel Range streams, lock-free pwrite,
// Pause & Resume across segments, per-segment auto-retry, DoH-aware DNS, and fallback
// for non-Range or chunked responses.
class DownloadAcceleratorLinux {
public:
    static DownloadAcceleratorLinux& Instance();

    // Starts a new accelerated download and returns its DownloadManager ID (0 on invalid URL).
    uint64_t StartDownload(const AcceleratedDownloadRequest& req);

    bool PauseDownload(uint64_t dlId);
    bool ResumeDownload(uint64_t dlId);
    bool CancelDownload(uint64_t dlId);

    // Wait for a specific download to reach a non-running state (Paused/Completed/Failed/Cancelled).
    // Primarily used by tests and clean shutdown.
    bool WaitForIdle(uint64_t dlId, int timeoutMs = 15000);

    // Returns the active parallel segment count for a download id (1..8).
    int GetSegmentCount(uint64_t dlId) const;

    // Cancels all active downloads and joins worker threads cleanly before process exit.
    void Shutdown();

    static bool IsSupportedUrl(const std::wstring& url);

private:
    struct Segment {
        int64_t start = 0;
        int64_t end = -1; // inclusive; -1 means unknown length single-stream
        std::atomic<int64_t> current{0};
        std::atomic<bool> done{false};
    };

    struct Job {
        uint64_t dlId = 0;
        std::string url;
        std::string finalUrl;
        std::string referrer;
        std::string cookies;
        std::string userAgent;
        std::wstring suggestedFilename;
        std::filesystem::path targetDir;
        std::filesystem::path finalPath;
        std::filesystem::path partPath;

        int maxSegmentsOverride = 0;
        int64_t minSplitBytes = 512 * 1024;
        std::function<void(uint64_t, bool, bool)> onUpdated;
        std::function<void(uint64_t, const std::wstring&)> onAuthFallback;
        bool authFallbackTriggered = false;

        int64_t totalBytes = -1;
        bool supportsRange = false;
        bool probed = false;
        int segmentCount = 1;
        std::vector<std::unique_ptr<Segment>> segments;

        std::atomic<int64_t> totalReceived{0};
        std::atomic<bool> pauseRequested{false};
        std::atomic<bool> cancelRequested{false};
        std::atomic<bool> failed{false};
        std::atomic<bool> running{false};

        std::mutex lifecycleMutex;
        std::thread coordinator;
    };

    DownloadAcceleratorLinux() = default;
    ~DownloadAcceleratorLinux();

    DownloadAcceleratorLinux(const DownloadAcceleratorLinux&) = delete;
    DownloadAcceleratorLinux& operator=(const DownloadAcceleratorLinux&) = delete;

    void LaunchCoordinatorLocked(const std::shared_ptr<Job>& job);
    void RunJob(const std::shared_ptr<Job>& job);
    bool ProbeUrl(const std::shared_ptr<Job>& job);
    bool DownloadSegment(const std::shared_ptr<Job>& job, int fd, size_t segIdx);
    void NotifyUpdated(const std::shared_ptr<Job>& job, bool isNew, bool isCompleted);

    mutable std::mutex jobsMutex_;
    std::unordered_map<uint64_t, std::shared_ptr<Job>> jobs_;
};

} // namespace adenix

#endif // !_WIN32
