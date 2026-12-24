#pragma once

#include <string>
#include <cstdint>
#include <vector>
#include <memory>
#include <functional>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace adenix {

class TabModel;

enum class MemoryPressureTier {
    Normal,
    Moderate,
    High,
    Critical
};

enum class MemoryTargetPreset {
    UltraLean,
    Balanced,
    Performance
};

struct ProcessResourceInfo {
    uint32_t pid = 0;
    std::wstring processName;
    std::wstring role;
    size_t workingSetBytes = 0;
    size_t privateBytes = 0;
    size_t privateWorkingSetBytes = 0;
    double cpuPercent = 0.0;
};

struct MemoryMetrics {
    size_t workingSetBytes = 0;
    size_t privateBytes = 0;
    size_t processTreeWorkingSetBytes = 0;
    size_t processTreePrivateWorkingSetBytes = 0;
    size_t systemTotalPhysicalBytes = 0;
    size_t systemAvailablePhysicalBytes = 0;
    double systemMemoryLoadPercent = 0.0;
    double processTreeCpuPercent = 0.0;

    size_t activeTabsCount = 0;
    size_t inactiveTabsCount = 0;
    size_t sleepingTabsCount = 0;
    size_t discardedTabsCount = 0;
};

class MemoryManager {
public:
    MemoryManager();
    ~MemoryManager();

    void Initialize();
    
    // Evaluate memory pressure and apply tab policies
    void EvaluateMemoryPolicy(std::vector<std::shared_ptr<TabModel>>& tabs,
                             std::function<void(std::shared_ptr<TabModel>)> onSuspendTab,
                             std::function<void(std::shared_ptr<TabModel>)> onDiscardTab);

    MemoryMetrics GetCurrentMetrics() const;
    std::vector<ProcessResourceInfo> GetProcessBreakdown();
    MemoryPressureTier GetCurrentTier() const;

    // Manual or triggered memory trimming
    void TrimWorkingSet();

    // Configuration
    void SetSmartSleepEnabled(bool enabled);
    bool IsSmartSleepEnabled() const;

    void SetAutoDiscardEnabled(bool enabled);
    bool IsAutoDiscardEnabled() const;

    void SetSleepTimeoutSeconds(uint64_t seconds);
    uint64_t GetSleepTimeoutSeconds() const;

    void SetMemoryTarget(MemoryTargetPreset preset);
    MemoryTargetPreset GetMemoryTarget() const;

    // Optional user-defined RAM ceiling (in MB, 0 = disabled)
    void SetMemoryLimitMb(size_t limitMb);
    size_t GetMemoryLimitMb() const;

    // Optional exact role map supplied by WebView2 ICoreWebView2Environment8::GetProcessInfos()
    void SetExternalProcessRoles(const std::unordered_map<uint32_t, std::wstring>& roles);

    static size_t GetProcessWorkingSetBytes(uint32_t pid);
    static std::wstring FormatBytes(size_t bytes);

private:
    void RefreshSystemAndProcessMetricsLocked(const std::vector<uint32_t>* precollectedPids = nullptr);
    std::vector<uint32_t> TrimWorkingSetLocked(const std::vector<uint32_t>* precollectedPids = nullptr);

    mutable std::mutex mutex_;
    bool smartSleepEnabled_ = true;
    bool autoDiscardEnabled_ = true;
    uint64_t sleepTimeoutSeconds_ = 300; // Refined by RAM-adaptive Initialize() and memory target preset
    size_t memoryLimitMb_ = 0; // 0 = no hard ceiling
    MemoryTargetPreset memoryTarget_ = MemoryTargetPreset::Balanced;
    std::unordered_map<uint32_t, std::wstring> externalProcessRoles_;
    MemoryPressureTier currentTier_ = MemoryPressureTier::Normal;
    MemoryMetrics cachedMetrics_;
    std::chrono::steady_clock::time_point lastEvaluationTime_;
    std::chrono::steady_clock::time_point lastAutoTrimTime_{};

    // Bidirectional hysteresis counters
    int pressureUpCounter_ = 0;
    int pressureDownCounter_ = 0;

    struct CpuSample {
        uint64_t procTime100ns = 0;
        uint64_t createTime100ns = 0;
        std::chrono::steady_clock::time_point wallTime{};
    };
    std::unordered_map<uint32_t, CpuSample> lastCpuSamples_;
    std::vector<ProcessResourceInfo> cachedProcessBreakdown_;
};

} // namespace adenix
