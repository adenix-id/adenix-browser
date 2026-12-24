#pragma once

#ifndef _WIN32

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace adenix {

// Built-in local HTTP/CONNECT proxy that resolves hostnames over encrypted DNS-over-HTTPS (DoH)
// directly to provider IPs (bypassing ISP DNS poisoning) and applies RFC-safe TCP ClientHello
// segmentation (defeating ISP SNI DPI) while keeping full end-to-end TLS verification in WebKitGTK.
class SecureDnsProxy {
public:
    static SecureDnsProxy& Instance();

    bool Start(int providerIndex = 0);
    void Stop();

    bool IsRunning() const { return running_.load(); }
    uint16_t GetPort() const { return port_.load(); }
    std::string GetProxyUri() const;

    void SetProvider(int providerIndex);
    int GetProvider() const { return providerIndex_.load(); }
    void ClearCache();

    // Public helper for diagnostics & unit tests
    std::vector<std::string> ResolveHostViaDoH(const std::string& host);

private:
    SecureDnsProxy() = default;
    ~SecureDnsProxy();

    SecureDnsProxy(const SecureDnsProxy&) = delete;
    SecureDnsProxy& operator=(const SecureDnsProxy&) = delete;

    void AcceptLoop();
    void HandleClient(int clientFd);
    int ConnectUpstream(const std::string& host, uint16_t port);
    std::vector<std::string> QueryDoHServer(const std::string& serverIp,
                                            const std::string& sniHost,
                                            const std::string& pathPrefix,
                                            const std::string& domain,
                                            int& outTtl);

    struct CacheEntry {
        std::vector<std::string> ips;
        int64_t expiresAtEpoch = 0;
    };

    std::atomic<bool> running_{false};
    std::atomic<uint16_t> port_{0};
    std::atomic<int> providerIndex_{0};
    std::atomic<int> activeWorkers_{0};
    int listenFd_ = -1;
    std::thread acceptThread_;

    std::mutex cacheMutex_;
    std::unordered_map<std::string, CacheEntry> dnsCache_;
};

} // namespace adenix

#endif // !_WIN32
