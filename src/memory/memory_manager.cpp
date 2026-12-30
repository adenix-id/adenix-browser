#include "memory_manager.h"
#include "../tabs/tab_model.h"
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#pragma comment(lib, "psapi.lib")
#else
#include <dirent.h>
#include <fstream>
#include <malloc.h>
#include <unistd.h>
#endif
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <unordered_set>

namespace adenix {

namespace {
uint64_t ComputeBalancedSleepTimeoutSeconds(size_t totalPhysicalBytes) {
    if (totalPhysicalBytes == 0) return 300;
    uint64_t ramGb = totalPhysicalBytes / (1024ULL * 1024ULL * 1024ULL);
    if (ramGb <= 4) return 120;
    if (ramGb <= 8) return 240;
    return 360;
}

#ifdef _WIN32
static uint64_t GetProcessCreationTime100ns(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    FILETIME create{}, exitT{}, kernel{}, user{};
    uint64_t res = 0;
    if (GetProcessTimes(h, &create, &exitT, &kernel, &user)) {
        res = (static_cast<uint64_t>(create.dwHighDateTime) << 32) | create.dwLowDateTime;
    }
    CloseHandle(h);
    return res;
}

std::vector<uint32_t> GetAllDescendantPids(uint32_t rootPid) {
    std::vector<uint32_t> pids = {rootPid};
    std::unordered_set<uint32_t> visited = {rootPid};
    std::unordered_map<DWORD, uint64_t> createTimes;
    auto getCreateTime = [&](DWORD pid) -> uint64_t {
        auto it = createTimes.find(pid);
        if (it != createTimes.end()) return it->second;
        uint64_t t = GetProcessCreationTime100ns(pid);
        createTimes.emplace(pid, t);
        return t;
    };

    uint64_t rootCreateTime = getCreateTime(rootPid);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return pids;

    std::unordered_map<DWORD, std::vector<DWORD>> childrenMap;
    childrenMap.reserve(64);
    PROCESSENTRY32 pe;
    pe.dwSize = sizeof(PROCESSENTRY32);
    if (Process32First(snapshot, &pe)) {
        do {
            if (pe.th32ProcessID != pe.th32ParentProcessID) {
                childrenMap[pe.th32ParentProcessID].push_back(pe.th32ProcessID);
            }
        } while (Process32Next(snapshot, &pe));
    }
    CloseHandle(snapshot);

    size_t scanIdx = 0;
    while (scanIdx < pids.size()) {
        DWORD curParent = pids[scanIdx++];
        auto it = childrenMap.find(curParent);
        if (it == childrenMap.end()) continue;
        uint64_t curParentCreate = getCreateTime(curParent);
        for (DWORD childPid : it->second) {
            if (visited.find(childPid) != visited.end()) continue;
            // Verify child was created after both root and immediate parent to prevent PID-reuse misattribution
            uint64_t childCreate = getCreateTime(childPid);
            if (childCreate > 0 && ((rootCreateTime > 0 && childCreate < rootCreateTime) ||
                                    (curParentCreate > 0 && childCreate < curParentCreate))) {
                continue;
            }
            visited.insert(childPid);
            pids.push_back(childPid);
        }
    }
    return pids;
}
#else
std::vector<uint32_t> GetAllDescendantPids(uint32_t rootPid) {
    std::vector<uint32_t> pids = {rootPid};
    std::unordered_set<uint32_t> visited = {rootPid};

    // Fast path: walk /proc/<pid>/task/*/children (only visits browser descendants, ~5 files vs 400+)
    bool usedFastChildren = false;
    size_t scanIdx = 0;
    while (scanIdx < pids.size()) {
        uint32_t cur = pids[scanIdx++];
        std::string taskPath = "/proc/" + std::to_string(cur) + "/task";
        DIR* tdir = ::opendir(taskPath.c_str());
        if (!tdir) continue;
        struct dirent* tent = nullptr;
        while ((tent = ::readdir(tdir)) != nullptr) {
            if (tent->d_name[0] < '0' || tent->d_name[0] > '9') continue;
            std::ifstream cf(taskPath + "/" + std::string(tent->d_name) + "/children");
            if (!cf.is_open()) continue;
            usedFastChildren = true;
            uint32_t childPid = 0;
            while (cf >> childPid) {
                if (visited.insert(childPid).second) {
                    pids.push_back(childPid);
                }
            }
        }
        ::closedir(tdir);
    }
    if (usedFastChildren) return pids;

    // Fallback: full /proc scan if kernel lacks CONFIG_PROC_CHILDREN
    std::unordered_map<uint32_t, std::vector<uint32_t>> childrenMap;
    DIR* dir = ::opendir("/proc");
    if (!dir) return pids;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
        uint32_t pid = static_cast<uint32_t>(std::strtoul(ent->d_name, nullptr, 10));
        std::ifstream statFile("/proc/" + std::string(ent->d_name) + "/stat");
        if (!statFile.is_open()) continue;
        std::string line;
        if (!std::getline(statFile, line)) continue;
        size_t rparen = line.rfind(')');
        if (rparen == std::string::npos || rparen + 2 >= line.size()) continue;
        std::istringstream iss(line.substr(rparen + 2));
        char state = 0;
        uint32_t ppid = 0;
        if (iss >> state >> ppid && pid != ppid) {
            childrenMap[ppid].push_back(pid);
        }
    }
    ::closedir(dir);

    scanIdx = 0;
    while (scanIdx < pids.size()) {
        uint32_t curParent = pids[scanIdx++];
        auto it = childrenMap.find(curParent);
        if (it == childrenMap.end()) continue;
        for (uint32_t childPid : it->second) {
            if (visited.insert(childPid).second) {
                pids.push_back(childPid);
            }
        }
    }
    return pids;
}

bool ReadLinuxProcessMemory(uint32_t pid, size_t& outRssBytes, size_t& outPrivateBytes) {
    outRssBytes = 0;
    outPrivateBytes = 0;
    long pageSize = ::sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) pageSize = 4096;

    std::ifstream statm("/proc/" + std::to_string(pid) + "/statm");
    if (!statm.is_open()) return false;
    size_t sizePages = 0, residentPages = 0, sharedPages = 0;
    if (!(statm >> sizePages >> residentPages >> sharedPages)) return false;

    outRssBytes = residentPages * static_cast<size_t>(pageSize);
    size_t privPages = (residentPages > sharedPages) ? (residentPages - sharedPages) : residentPages;
    outPrivateBytes = privPages * static_cast<size_t>(pageSize);
    return true;
}

bool ReadLinuxSystemMemory(size_t& outTotalBytes, size_t& outAvailBytes) {
    outTotalBytes = 0;
    outAvailBytes = 0;
    std::ifstream meminfo("/proc/meminfo");
    if (!meminfo.is_open()) return false;
    std::string key;
    size_t valueKb = 0;
    std::string unit;
    while (meminfo >> key >> valueKb) {
        std::getline(meminfo, unit);
        if (key == "MemTotal:") {
            outTotalBytes = valueKb * 1024ULL;
        } else if (key == "MemAvailable:") {
            outAvailBytes = valueKb * 1024ULL;
        }
        if (outTotalBytes > 0 && outAvailBytes > 0) break;
    }
    return outTotalBytes > 0;
}
#endif
} // namespace

MemoryManager::MemoryManager() {
    lastEvaluationTime_ = std::chrono::steady_clock::now();
}

MemoryManager::~MemoryManager() = default;

void MemoryManager::Initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    RefreshSystemAndProcessMetricsLocked();
    sleepTimeoutSeconds_ = ComputeBalancedSleepTimeoutSeconds(cachedMetrics_.systemTotalPhysicalBytes);
}

size_t MemoryManager::GetProcessWorkingSetBytes(uint32_t pid) {
#ifdef _WIN32
    HANDLE proc = (pid == GetCurrentProcessId())
        ? GetCurrentProcess()
        : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return 0;
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    size_t ws = 0;
    if (GetProcessMemoryInfo(proc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        ws = pmc.WorkingSetSize;
    }
    if (pid != GetCurrentProcessId()) CloseHandle(proc);
    return ws;
#else
    size_t rss = 0, priv = 0;
    if (ReadLinuxProcessMemory(pid, rss, priv)) return rss;
    return 0;
#endif
}

void MemoryManager::RefreshSystemAndProcessMetricsLocked(const std::vector<uint32_t>* precollectedPids) {
    size_t totalTreeWorkingSet = 0;
    size_t totalTreePrivateWorkingSet = 0;
#ifdef _WIN32
    uint32_t currentPid = GetCurrentProcessId();
#else
    uint32_t currentPid = static_cast<uint32_t>(::getpid());
#endif
    std::vector<uint32_t> ownedPids;
    const std::vector<uint32_t>* allPids = precollectedPids;
    if (!allPids) {
        ownedPids = GetAllDescendantPids(currentPid);
        allPids = &ownedPids;
    }

#ifdef _WIN32
    cachedProcessBreakdown_.clear();
    double totalTreeCpu = 0.0;
    auto nowWall = std::chrono::steady_clock::now();
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    DWORD numCpu = (sysInfo.dwNumberOfProcessors > 0) ? sysInfo.dwNumberOfProcessors : 1;
    std::unordered_map<uint32_t, CpuSample> nextCpuSamples;

    for (uint32_t pid : *allPids) {
        // PROCESS_QUERY_LIMITED_INFORMATION works reliably on AppContainer/low-integrity WebView2 renderers
        HANDLE proc = (pid == currentPid)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc) {
            ProcessResourceInfo info;
            info.pid = pid;
            wchar_t imgBuf[MAX_PATH] = {};
            DWORD imgLen = MAX_PATH;
            if (QueryFullProcessImageNameW(proc, 0, imgBuf, &imgLen) && imgLen > 0) {
                std::wstring full(imgBuf, imgLen);
                size_t slash = full.find_last_of(L"\\/");
                info.processName = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
            }
            if (pid == currentPid) {
                info.role = L"Adenix Browser (Main Shell)";
            } else {
                auto roleIt = externalProcessRoles_.find(pid);
                if (roleIt != externalProcessRoles_.end() && !roleIt->second.empty()) {
                    info.role = roleIt->second;
                } else {
                    std::wstring lowName = info.processName;
                    for (auto& ch : lowName) ch = static_cast<wchar_t>(::towlower(ch));
                    if (lowName.find(L"msedgewebview2") != std::wstring::npos) {
                        info.role = L"WebView2 Engine Process";
                    } else if (lowName.find(L"tor") != std::wstring::npos) {
                        info.role = L"Tor Daemon";
                    } else {
                        info.role = L"Subprocess";
                    }
                }
            }

            size_t ws = 0;
            size_t priv = 0;
            size_t privWs = 0;
            bool gotMem = false;
#if defined(PROCESS_MEMORY_COUNTERS_EX2) || defined(_WIN32_WINNT)
            {
                PROCESS_MEMORY_COUNTERS_EX2 pmc2{};
                pmc2.cb = sizeof(pmc2);
                if (GetProcessMemoryInfo(proc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc2), sizeof(pmc2))) {
                    ws = pmc2.WorkingSetSize;
                    priv = pmc2.PrivateUsage;
                    privWs = pmc2.PrivateWorkingSetSize > 0
                        ? pmc2.PrivateWorkingSetSize
                        : (std::min)(ws, priv);
                    gotMem = true;
                }
            }
#endif
            if (!gotMem) {
                PROCESS_MEMORY_COUNTERS_EX pmc{};
                if (GetProcessMemoryInfo(proc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
                    ws = pmc.WorkingSetSize;
                    priv = pmc.PrivateUsage;
                    privWs = (std::min)(ws, priv);
                    gotMem = true;
                }
            }
            if (gotMem) {
                totalTreeWorkingSet += ws;
                totalTreePrivateWorkingSet += privWs;
                info.workingSetBytes = ws;
                info.privateBytes = priv;
                info.privateWorkingSetBytes = privWs;
                if (pid == currentPid) {
                    cachedMetrics_.workingSetBytes = ws;
                    cachedMetrics_.privateBytes = priv;
                }
            }

            FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
            if (GetProcessTimes(proc, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
                ULARGE_INTEGER cr{}, k{}, u{};
                cr.LowPart = ftCreate.dwLowDateTime; cr.HighPart = ftCreate.dwHighDateTime;
                k.LowPart = ftKernel.dwLowDateTime; k.HighPart = ftKernel.dwHighDateTime;
                u.LowPart = ftUser.dwLowDateTime; u.HighPart = ftUser.dwHighDateTime;
                uint64_t create100ns = cr.QuadPart;
                uint64_t total100ns = k.QuadPart + u.QuadPart;

                auto prevIt = lastCpuSamples_.find(pid);
                bool sameProcess = (prevIt != lastCpuSamples_.end() &&
                                    (prevIt->second.createTime100ns == 0 || prevIt->second.createTime100ns == create100ns) &&
                                    total100ns >= prevIt->second.procTime100ns);
                if (sameProcess) {
                    double wallUs = static_cast<double>(
                        std::chrono::duration_cast<std::chrono::microseconds>(nowWall - prevIt->second.wallTime).count());
                    if (wallUs > 10000.0) { // Only compute & roll sample forward if >= 10ms elapsed so rapid polls keep valid CPU delta
                        double cpuUs = static_cast<double>(total100ns - prevIt->second.procTime100ns) * 0.1;
                        double pct = (cpuUs / (wallUs * static_cast<double>(numCpu))) * 100.0;
                        if (pct < 0.0) pct = 0.0;
                        if (pct > 100.0) pct = 100.0;
                        info.cpuPercent = pct;
                        totalTreeCpu += pct;
                        nextCpuSamples[pid] = {total100ns, create100ns, nowWall};
                    } else {
                        nextCpuSamples[pid] = prevIt->second;
                    }
                } else {
                    nextCpuSamples[pid] = {total100ns, create100ns, nowWall};
                }
            }
            cachedProcessBreakdown_.push_back(std::move(info));
            if (pid != currentPid) {
                CloseHandle(proc);
            }
        }
    }
    lastCpuSamples_ = std::move(nextCpuSamples);
    cachedMetrics_.processTreeWorkingSetBytes = totalTreeWorkingSet;
    cachedMetrics_.processTreePrivateWorkingSetBytes = totalTreePrivateWorkingSet;
    cachedMetrics_.processTreeCpuPercent = (totalTreeCpu > 100.0) ? 100.0 : totalTreeCpu;

    MEMORYSTATUSEX memStatus{};
    memStatus.dwLength = sizeof(MEMORYSTATUSEX);
    if (GlobalMemoryStatusEx(&memStatus)) {
        cachedMetrics_.systemTotalPhysicalBytes = memStatus.ullTotalPhys;
        cachedMetrics_.systemAvailablePhysicalBytes = memStatus.ullAvailPhys;
        cachedMetrics_.systemMemoryLoadPercent = static_cast<double>(memStatus.dwMemoryLoad);
    }
#else
    for (uint32_t pid : *allPids) {
        size_t rss = 0, priv = 0;
        if (ReadLinuxProcessMemory(pid, rss, priv)) {
            totalTreeWorkingSet += rss;
            totalTreePrivateWorkingSet += priv;
            if (pid == currentPid) {
                cachedMetrics_.workingSetBytes = rss;
                cachedMetrics_.privateBytes = priv;
            }
        }
    }
    cachedMetrics_.processTreeWorkingSetBytes = totalTreeWorkingSet;
    cachedMetrics_.processTreePrivateWorkingSetBytes = totalTreePrivateWorkingSet;

    size_t totalSys = 0, availSys = 0;
    if (ReadLinuxSystemMemory(totalSys, availSys)) {
        cachedMetrics_.systemTotalPhysicalBytes = totalSys;
        cachedMetrics_.systemAvailablePhysicalBytes = availSys;
        double usedPct = totalSys > 0
            ? (static_cast<double>(totalSys - (std::min)(totalSys, availSys)) * 100.0 / static_cast<double>(totalSys))
            : 0.0;
        cachedMetrics_.systemMemoryLoadPercent = usedPct;
    }
#endif
}

MemoryMetrics MemoryManager::GetCurrentMetrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cachedMetrics_;
}

MemoryPressureTier MemoryManager::GetCurrentTier() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentTier_;
}

void MemoryManager::SetSmartSleepEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    smartSleepEnabled_ = enabled;
}

bool MemoryManager::IsSmartSleepEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return smartSleepEnabled_;
}

void MemoryManager::SetAutoDiscardEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    autoDiscardEnabled_ = enabled;
}

bool MemoryManager::IsAutoDiscardEnabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return autoDiscardEnabled_;
}

void MemoryManager::SetSleepTimeoutSeconds(uint64_t seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    sleepTimeoutSeconds_ = seconds;
}

uint64_t MemoryManager::GetSleepTimeoutSeconds() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sleepTimeoutSeconds_;
}

void MemoryManager::SetMemoryTarget(MemoryTargetPreset preset) {
    std::lock_guard<std::mutex> lock(mutex_);
    memoryTarget_ = preset;
    uint64_t balanced = ComputeBalancedSleepTimeoutSeconds(cachedMetrics_.systemTotalPhysicalBytes);
    if (preset == MemoryTargetPreset::UltraLean) {
        sleepTimeoutSeconds_ = (std::min)(balanced, static_cast<uint64_t>(120));
    } else if (preset == MemoryTargetPreset::Balanced) {
        sleepTimeoutSeconds_ = balanced;
    } else if (preset == MemoryTargetPreset::Performance) {
        sleepTimeoutSeconds_ = (std::max)(balanced, static_cast<uint64_t>(1800));
    }
}

std::vector<ProcessResourceInfo> MemoryManager::GetProcessBreakdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    RefreshSystemAndProcessMetricsLocked();
    return cachedProcessBreakdown_;
}

MemoryTargetPreset MemoryManager::GetMemoryTarget() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return memoryTarget_;
}

void MemoryManager::SetMemoryLimitMb(size_t limitMb) {
    std::lock_guard<std::mutex> lock(mutex_);
    memoryLimitMb_ = limitMb;
}

size_t MemoryManager::GetMemoryLimitMb() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return memoryLimitMb_;
}

void MemoryManager::SetExternalProcessRoles(const std::unordered_map<uint32_t, std::wstring>& roles) {
    std::lock_guard<std::mutex> lock(mutex_);
    externalProcessRoles_ = roles;
}

std::vector<uint32_t> MemoryManager::TrimWorkingSetLocked(const std::vector<uint32_t>* precollectedPids) {
#ifdef _WIN32
    uint32_t currentPid = GetCurrentProcessId();
#else
    uint32_t currentPid = static_cast<uint32_t>(::getpid());
#endif
    std::vector<uint32_t> ownedPids;
    const std::vector<uint32_t>* allPids = precollectedPids;
    if (!allPids) {
        ownedPids = GetAllDescendantPids(currentPid);
        allPids = &ownedPids;
    }

#ifdef _WIN32
    for (uint32_t pid : *allPids) {
        HANDLE proc = (pid == currentPid)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc) {
            if (!EmptyWorkingSet(proc)) {
                SetProcessWorkingSetSizeEx(proc, static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
            }
            if (pid != currentPid) {
                CloseHandle(proc);
            }
        }
    }
#else
    ::malloc_trim(0);
#endif

    RefreshSystemAndProcessMetricsLocked(allPids);
    return *allPids;
}

void MemoryManager::TrimWorkingSet() {
    std::lock_guard<std::mutex> lock(mutex_);
    TrimWorkingSetLocked();
}

void MemoryManager::EvaluateMemoryPolicy(std::vector<std::shared_ptr<TabModel>>& tabs,
                                       std::function<void(std::shared_ptr<TabModel>)> onSuspendTab,
                                       std::function<void(std::shared_ptr<TabModel>)> onDiscardTab) {
    std::vector<std::shared_ptr<TabModel>> toSuspend;
    std::vector<std::shared_ptr<TabModel>> toDiscard;
    bool shouldTrim = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        lastEvaluationTime_ = std::chrono::steady_clock::now();
        RefreshSystemAndProcessMetricsLocked();

        size_t activeCount = 0;
        size_t inactiveCount = 0;
        size_t sleepingCount = 0;
        size_t discardedCount = 0;

        for (const auto& tab : tabs) {
            if (!tab) continue;
            switch (tab->GetLifecycleState()) {
                case TabLifecycleState::Active:
                case TabLifecycleState::Loading:
                case TabLifecycleState::Created:
                    activeCount++;
                    break;
                case TabLifecycleState::Inactive:
                    inactiveCount++;
                    break;
                case TabLifecycleState::Suspended:
                    sleepingCount++;
                    break;
                case TabLifecycleState::Discarded:
                    discardedCount++;
                    break;
                default:
                    break;
            }
        }
        cachedMetrics_.activeTabsCount = activeCount;
        cachedMetrics_.inactiveTabsCount = inactiveCount;
        cachedMetrics_.sleepingTabsCount = sleepingCount;
        cachedMetrics_.discardedTabsCount = discardedCount;

        // Thresholds adapt smoothly to chosen MemoryTargetPreset
        double modLoad = 55.0, highLoad = 70.0, critLoad = 82.0;
        size_t modMb = 380, highMb = 600, critMb = 950;
        if (memoryTarget_ == MemoryTargetPreset::UltraLean) {
            modLoad = 40.0; highLoad = 55.0; critLoad = 70.0;
            modMb = 260; highMb = 420; critMb = 650;
        } else if (memoryTarget_ == MemoryTargetPreset::Performance) {
            modLoad = 70.0; highLoad = 82.0; critLoad = 90.0;
            modMb = 750; highMb = 1200; critMb = 1750;
        }

        double memLoad = cachedMetrics_.systemMemoryLoadPercent;
        size_t effectiveTreeBytes = (cachedMetrics_.processTreePrivateWorkingSetBytes > 0)
            ? cachedMetrics_.processTreePrivateWorkingSetBytes
            : cachedMetrics_.processTreeWorkingSetBytes;
        size_t treeMb = effectiveTreeBytes / (1024 * 1024);

        MemoryPressureTier targetTier = MemoryPressureTier::Normal;
        bool overCeiling = (memoryLimitMb_ > 0 && treeMb > memoryLimitMb_);
        if (memLoad > critLoad || treeMb > critMb ||
            (overCeiling && treeMb > memoryLimitMb_ + (std::max)(static_cast<size_t>(64), memoryLimitMb_ / 6))) {
            targetTier = MemoryPressureTier::Critical;
        } else if (memLoad > highLoad || treeMb > highMb || overCeiling) {
            targetTier = MemoryPressureTier::High;
        } else if (memLoad > modLoad || treeMb > modMb) {
            targetTier = MemoryPressureTier::Moderate;
        }

        // Bidirectional hysteresis: respond quickly upward, recover cleanly downward to Normal
        if (targetTier > currentTier_) {
            pressureUpCounter_++;
            pressureDownCounter_ = 0;
            if (targetTier == MemoryPressureTier::Critical || overCeiling || pressureUpCounter_ >= 2 ||
                (memoryTarget_ == MemoryTargetPreset::UltraLean && targetTier >= MemoryPressureTier::Moderate)) {
                currentTier_ = targetTier;
                pressureUpCounter_ = 0;
            }
        } else if (targetTier < currentTier_) {
            pressureDownCounter_++;
            pressureUpCounter_ = 0;
            if (pressureDownCounter_ >= 2) {
                currentTier_ = targetTier;
                pressureDownCounter_ = 0;
            }
        } else {
            pressureUpCounter_ = 0;
            pressureDownCounter_ = 0;
        }

        // 1. Smart Sleep for Inactive (or Created-background) Tabs
        if (smartSleepEnabled_ || overCeiling) {
            uint64_t effectiveTimeout = sleepTimeoutSeconds_;
            if (overCeiling) {
                effectiveTimeout = 0; // Respect user RAM ceiling immediately
            } else {
                if (currentTier_ == MemoryPressureTier::Moderate) {
                    effectiveTimeout = (std::min)(effectiveTimeout, static_cast<uint64_t>(90));
                } else if (currentTier_ >= MemoryPressureTier::High) {
                    effectiveTimeout = (std::min)(effectiveTimeout, static_cast<uint64_t>(45));
                }
                if (memoryTarget_ == MemoryTargetPreset::UltraLean) {
                    effectiveTimeout = (std::min)(effectiveTimeout, static_cast<uint64_t>(45));
                }
            }

            for (auto& tab : tabs) {
                if (!tab || tab->IsActive()) continue;
                auto st = tab->GetLifecycleState();
                if ((st == TabLifecycleState::Inactive || st == TabLifecycleState::Created) &&
                    tab->GetIdleDurationSeconds() >= effectiveTimeout &&
                    !tab->IsPlayingAudio() && !tab->HasActiveDownload() &&
                    !tab->IsPinned() && !tab->IsKeepAwake()) {
                    tab->SetLifecycleState(TabLifecycleState::Suspended);
                    toSuspend.push_back(tab);
                }
            }
        }

        // 2. Auto-Discard under High / Critical Pressure (exclude tabs just suspended in this cycle!)
        if (autoDiscardEnabled_ &&
            (currentTier_ >= MemoryPressureTier::High ||
             (memoryTarget_ == MemoryTargetPreset::UltraLean && currentTier_ >= MemoryPressureTier::Moderate))) {
            uint64_t minIdle = (currentTier_ == MemoryPressureTier::Critical) ? 30 : 90;
            if (memoryTarget_ == MemoryTargetPreset::UltraLean) {
                minIdle = (currentTier_ == MemoryPressureTier::Critical) ? 20 : 45;
            }

            std::vector<std::shared_ptr<TabModel>> eligibleTabs;
            for (auto& tab : tabs) {
                if (!tab) continue;
                if (std::find(toSuspend.begin(), toSuspend.end(), tab) != toSuspend.end()) continue;
                if (tab->IsDiscardEligible(minIdle)) {
                    eligibleTabs.push_back(tab);
                }
            }

            std::sort(eligibleTabs.begin(), eligibleTabs.end(), [](const auto& a, const auto& b) {
                return a->GetLastActiveTime() < b->GetLastActiveTime();
            });

            size_t discardCount = (currentTier_ == MemoryPressureTier::Critical)
                ? eligibleTabs.size()
                : (!eligibleTabs.empty() ? 1 : 0);

            for (size_t i = 0; i < discardCount; ++i) {
                eligibleTabs[i]->SetLifecycleState(TabLifecycleState::Discarded);
                toDiscard.push_back(eligibleTabs[i]);
            }
        }

        // Reserve automatic EmptyWorkingSet strictly for Critical pressure emergencies with cooldown
        // so normal tab switching avoids hard page faults / Standby thrashing.
        if (currentTier_ == MemoryPressureTier::Critical) {
            auto now = lastEvaluationTime_;
            bool cooldownPassed = (lastAutoTrimTime_.time_since_epoch().count() == 0) ||
                                  (std::chrono::duration_cast<std::chrono::seconds>(now - lastAutoTrimTime_).count() >= 15);
            if (cooldownPassed) {
                lastAutoTrimTime_ = now;
                shouldTrim = true;
            }
        }
    }

    // Invoke tab view callbacks outside mutex_ to avoid re-entrant deadlocks
    for (const auto& t : toSuspend) {
        if (onSuspendTab) onSuspendTab(t);
    }
    for (const auto& t : toDiscard) {
        if (onDiscardTab) onDiscardTab(t);
    }

    // Trim at most ONCE per evaluation cycle
    if (shouldTrim) {
        TrimWorkingSet();
    }
}

std::wstring MemoryManager::FormatBytes(size_t bytes) {
    double kb = static_cast<double>(bytes) / 1024.0;
    double mb = kb / 1024.0;
    double gb = mb / 1024.0;

    std::wostringstream oss;
    oss << std::fixed << std::setprecision(1);
    if (gb >= 1.0) {
        oss << gb << L" GB";
    } else if (mb >= 1.0) {
        oss << mb << L" MB";
    } else if (kb >= 1.0) {
        oss << kb << L" KB";
    } else {
        oss << bytes << L" B";
    }
    return oss.str();
}

} // namespace adenix
