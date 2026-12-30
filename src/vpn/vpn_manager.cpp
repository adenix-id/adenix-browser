#include "vpn_manager.h"
#include <string>
#include <vector>
#include <memory>

namespace adenix {

// MockVpnProvider Implementation
MockVpnProvider::MockVpnProvider() = default;

std::vector<VpnServerInfo> MockVpnProvider::GetAvailableServers() {
    return {
        {"sg-01", L"Singapore - Fast Node", "SG", "10.8.0.1", 12},
        {"jp-01", L"Tokyo - Low Latency", "JP", "10.8.1.1", 45},
        {"us-01", L"United States - Secure", "US", "10.8.2.1", 160},
        {"de-01", L"Frankfurt - Privacy", "DE", "10.8.3.1", 175}
    };
}

bool MockVpnProvider::Connect(const std::string& serverId) {
    if (simulateError_) {
        state_ = VpnConnectionState::Error;
        return false;
    }
    selectedServerId_ = serverId;
    state_ = VpnConnectionState::Connected;
    return true;
}

bool MockVpnProvider::Disconnect() {
    state_ = VpnConnectionState::Disconnected;
    selectedServerId_.clear();
    return true;
}

VpnDiagnostics MockVpnProvider::GetDiagnostics() const {
    VpnDiagnostics d;
    d.activeProtocol = (state_ == VpnConnectionState::Connected) ? "WireGuard" : "None";
    d.assignedVpnIp = (state_ == VpnConnectionState::Connected) ? "10.8.0.42" : "";
    d.killSwitchEnabled = true;
    d.dnsLeakProtectionEnabled = true;
    if (state_ == VpnConnectionState::Connected) {
        d.activeServerName = L"Singapore - Fast Node";
    }
    if (state_ == VpnConnectionState::Error) {
        d.lastErrorMessage = "Authentication failed or handshake timed out";
    }
    return d;
}

// VpnManager Implementation
VpnManager& VpnManager::Instance() {
    static VpnManager instance;
    return instance;
}

VpnManager::VpnManager() {
    // Do NOT attach MockVpnProvider by default in production (prevents fake VPN / clearnet traffic exposure).
    // Tests explicitly inject MockVpnProvider via Initialize() / SetProvider().
    provider_ = nullptr;
}

VpnManager::~VpnManager() = default;

void VpnManager::Initialize(std::unique_ptr<IVpnProvider> provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (provider) {
        provider_ = std::shared_ptr<IVpnProvider>(std::move(provider));
    }
}

void VpnManager::SetProvider(std::unique_ptr<IVpnProvider> provider) {
    std::shared_ptr<IVpnProvider> oldProvider;
    std::function<void(VpnConnectionState)> cb;
    VpnConnectionState newState = VpnConnectionState::Disconnected;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        oldProvider = std::move(provider_);
        provider_ = std::shared_ptr<IVpnProvider>(std::move(provider));
        newState = provider_ ? provider_->GetState() : VpnConnectionState::Disconnected;
        cb = stateChangeCallback_;
    }
    if (oldProvider) {
        oldProvider->Disconnect();
    }
    if (cb) {
        cb(newState);
    }
}

VpnConnectionState VpnManager::GetState() const {
    std::shared_ptr<IVpnProvider> p;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
    }
    return p ? p->GetState() : VpnConnectionState::Disconnected;
}

std::vector<VpnServerInfo> VpnManager::GetServers() {
    std::shared_ptr<IVpnProvider> p;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
    }
    return p ? p->GetAvailableServers() : std::vector<VpnServerInfo>{};
}

bool VpnManager::Connect(const std::string& serverId) {
    std::shared_ptr<IVpnProvider> p;
    std::function<void(VpnConnectionState)> cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
        cb = stateChangeCallback_;
    }
    if (!p) return false;
    if (cb) cb(VpnConnectionState::Connecting);
    // Re-check provider after callback in case callback re-entrantly swapped/cleared provider_
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
        cb = stateChangeCallback_;
    }
    if (!p) return false;
    bool ok = p->Connect(serverId);
    VpnConnectionState st = p->GetState();
    if (cb) cb(st);
    return ok;
}

bool VpnManager::Disconnect() {
    std::shared_ptr<IVpnProvider> p;
    std::function<void(VpnConnectionState)> cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
        cb = stateChangeCallback_;
    }
    if (!p) return false;
    if (cb) cb(VpnConnectionState::Disconnecting);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
        cb = stateChangeCallback_;
    }
    if (!p) return false;
    bool ok = p->Disconnect();
    VpnConnectionState st = p->GetState();
    if (cb) cb(st);
    return ok;
}

VpnDiagnostics VpnManager::GetDiagnostics() const {
    std::shared_ptr<IVpnProvider> p;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        p = provider_;
    }
    return p ? p->GetDiagnostics() : VpnDiagnostics{};
}

} // namespace adenix
