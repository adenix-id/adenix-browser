#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <mutex>

namespace adenix {

struct GeoRegionProfile {
    std::string code;           // "direct", "auto", "sg", "jp", "us", "kr", "de", "nl", "gb"
    std::wstring shortBadge;    // L"ID", L"AUTO", L"SG", L"JP", L"US", L"KR", L"DE", L"NL", L"GB"
    std::wstring displayName;   // Label for UI menu
    std::string torExitNodes;   // e.g. "{sg},{jp}", "{us}"
    std::string timezoneId;     // e.g. "Asia/Tokyo"
    std::string locale;         // e.g. "ja-JP"
    std::string acceptLanguage; // e.g. "ja-JP,ja;q=0.9,en-US;q=0.8,en;q=0.7"
    double latitude = 0.0;
    double longitude = 0.0;
};

class TorManager {
public:
    static TorManager& Instance();

    void Initialize(const std::filesystem::path& userDataDir);
    
    // Address format validation (Tor v3: 56 chars base32 + .onion)
    static bool IsValidOnionV3Address(const std::wstring& host);

    // Profile path for isolated Onion browsing
    std::filesystem::path GetOnionProfileDir() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return onionProfileDir_;
    }

    // SOCKS5 proxy string for WebView2
    std::wstring GetTorProxyCommandLine() const;

    // Check if Tor proxy is currently reachable on socksPort_ or 9150
    bool IsTorServiceAvailable();

    // Start background Tor daemon process
    bool StartTorProcess();

    // Terminate Tor daemon
    void StopTorProcess();

    // Locate tor.exe binary
    std::filesystem::path FindTorExecutable() const;

    bool IsTorRunning() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return torRunning_;
    }

    void SetTorSocksPort(int port) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (port >= 1 && port <= 65535) {
            socksPort_ = port;
        }
    }
    int GetTorSocksPort() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return socksPort_;
    }

    // Multi-Country Exit Node & Geo-Location Profiles
    static const std::vector<GeoRegionProfile>& GetGeoProfiles();
    static const GeoRegionProfile& GetGeoProfile(const std::string& countryCode);
    void SetExitCountry(const std::string& countryCode);
    std::string GetExitCountry() const {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return exitCountry_;
    }
    std::string GetActiveExitNodesExpr() const;

private:
    TorManager();
    ~TorManager();

    mutable std::recursive_mutex mutex_;
    std::filesystem::path onionProfileDir_;
    std::filesystem::path userDataDir_;
    int socksPort_ = 9050; // Standard Tor SOCKS port (or 9150 for Tor Browser)
    std::string exitCountry_ = "auto";
    bool torRunning_ = false;
    void* hTorProcess_ = nullptr;
    void* hTorJob_ = nullptr;
    bool torProcessOwned_ = false;
};

} // namespace adenix
