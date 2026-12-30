#pragma once

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <mutex>

namespace adenix {

enum class VpnConnectionState {
    Disconnected,
    Connecting,
    Connected,
    Reconnecting,
    Disconnecting,
    Error
};

struct VpnServerInfo {
    std::string id;
    std::wstring name;
    std::string countryCode;
    std::string ipAddress;
    int pingMs = 0;
};

struct VpnDiagnostics {
    std::string activeProtocol = "None";
    std::wstring activeServerName = L"";
    std::string assignedVpnIp = "";
    bool killSwitchEnabled = true;
    bool dnsLeakProtectionEnabled = true;
    std::string lastErrorMessage = "";
};

class IVpnProvider {
public:
    virtual ~IVpnProvider() = default;
    virtual std::string GetProviderName() const = 0;
    virtual VpnConnectionState GetState() const = 0;
    virtual std::vector<VpnServerInfo> GetAvailableServers() = 0;
    virtual bool Connect(const std::string& serverId) = 0;
    virtual bool Disconnect() = 0;
    virtual VpnDiagnostics GetDiagnostics() const = 0;
};

// Deterministic test double provider
class MockVpnProvider : public IVpnProvider {
public:
    MockVpnProvider();
    std::string GetProviderName() const override { return "Adenix Mock Provider"; }
    VpnConnectionState GetState() const override { return state_; }
    std::vector<VpnServerInfo> GetAvailableServers() override;
    bool Connect(const std::string& serverId) override;
    bool Disconnect() override;
    VpnDiagnostics GetDiagnostics() const override;

    // Test control hooks
    void SetSimulateError(bool error) { simulateError_ = error; }

private:
    VpnConnectionState state_ = VpnConnectionState::Disconnected;
    std::string selectedServerId_;
    bool simulateError_ = false;
};

class VpnManager {
public:
    static VpnManager& Instance();

    void Initialize(std::unique_ptr<IVpnProvider> provider = nullptr);
    void SetProvider(std::unique_ptr<IVpnProvider> provider);

    VpnConnectionState GetState() const;
    std::vector<VpnServerInfo> GetServers();
    bool Connect(const std::string& serverId);
    bool Disconnect();
    VpnDiagnostics GetDiagnostics() const;

    void SetStateChangeCallback(std::function<void(VpnConnectionState)> callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        stateChangeCallback_ = std::move(callback);
    }

private:
    VpnManager();
    ~VpnManager();

    mutable std::mutex mutex_;
    std::shared_ptr<IVpnProvider> provider_;
    std::function<void(VpnConnectionState)> stateChangeCallback_;
};

} // namespace adenix
