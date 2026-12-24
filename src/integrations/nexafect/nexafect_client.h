#pragma once

#include <string>
#include <memory>
#include <vector>
#include <cstdint>
#include <mutex>
#include <atomic>
#include <chrono>

namespace adenix {

enum class NexaFectConnectionState {
    Disconnected,
    Connecting,
    Connected,
    AuthenticationFailed,
    VersionMismatch,
    Error
};

struct NexaFectDownloadRequest {
    std::string protocolVersion = "1.0";
    std::string requestId;
    std::wstring url;
    std::wstring suggestedFilename;
    std::wstring referrer;
    std::wstring cookies;
    std::wstring userAgent;
    std::string mimeType;
    std::string routingContext = "normal"; // "normal", "vpn", "onion"
    std::string authToken;
    bool silent = false;
    bool startSilent = false;
};

struct NexaFectTaskStatus {
    std::string taskId;
    std::string state; // "queued", "downloading", "completed", "failed", "cancelled"
    int64_t totalBytes = 0;
    int64_t downloadedBytes = 0;
    int64_t speedBytesPerSec = 0;
};

class INexaFectClient {
public:
    virtual ~INexaFectClient() = default;
    virtual NexaFectConnectionState GetState() const = 0;
    virtual bool Connect() = 0;
    virtual void Disconnect() = 0;
    virtual bool EnqueueDownload(const NexaFectDownloadRequest& request, std::string* outTaskId = nullptr) = 0;
    virtual bool CancelTask(const std::string& taskId) = 0;
    virtual bool GetTaskStatus(const std::string& taskId, NexaFectTaskStatus* outStatus) = 0;
    virtual void SetAuthToken(const std::string& token) { (void)token; }
};

// Deterministic test double client
class MockNexaFectClient : public INexaFectClient {
public:
    MockNexaFectClient();
    NexaFectConnectionState GetState() const override { return state_; }
    bool Connect() override;
    void Disconnect() override;
    bool EnqueueDownload(const NexaFectDownloadRequest& request, std::string* outTaskId = nullptr) override;
    bool CancelTask(const std::string& taskId) override;
    bool GetTaskStatus(const std::string& taskId, NexaFectTaskStatus* outStatus) override;

    // Test hooks
    void SetSimulateConnected(bool connected) { state_ = connected ? NexaFectConnectionState::Connected : NexaFectConnectionState::Disconnected; }
    void SetSimulateAuthFailure(bool fail) { simulateAuthFailure_ = fail; }
    size_t GetEnqueuedCount() const { return enqueuedRequests_.size(); }

private:
    NexaFectConnectionState state_ = NexaFectConnectionState::Connected;
    bool simulateAuthFailure_ = false;
    std::vector<NexaFectDownloadRequest> enqueuedRequests_;
    uint64_t taskCounter_ = 1;
};

// Live HTTP client communicating with NexaDown/NexaFetch desktop app via loopback port 41789
class NexaFectHttpClient : public INexaFectClient {
public:
    NexaFectHttpClient(std::wstring host = L"127.0.0.1", int port = 41789);
    ~NexaFectHttpClient() override = default;

    NexaFectConnectionState GetState() const override;
    bool Connect() override;
    void Disconnect() override;
    bool EnqueueDownload(const NexaFectDownloadRequest& request, std::string* outTaskId = nullptr) override;
    bool CancelTask(const std::string& taskId) override;
    bool GetTaskStatus(const std::string& taskId, NexaFectTaskStatus* outStatus) override;
    void SetAuthToken(const std::string& token) override {
        std::lock_guard<std::mutex> lock(httpMutex_);
        authToken_ = token;
    }

private:
    mutable std::mutex httpMutex_;
    std::wstring host_;
    int port_;
    std::string authToken_;
    std::atomic<uint64_t> taskSeq_{1};
    mutable std::atomic<NexaFectConnectionState> state_{NexaFectConnectionState::Disconnected};
};

class NexaFectIntegrationManager {
public:
    static NexaFectIntegrationManager& Instance();

    void Initialize(std::unique_ptr<INexaFectClient> client = nullptr);
    void SetClient(std::unique_ptr<INexaFectClient> client);

    bool IsConnected() const;
    bool IsConnectedCached() const;
    NexaFectConnectionState GetState() const;
    void SetAuthToken(const std::string& token);
    void SetClientAuthToken();

    // Evaluates URL scheme and routing context before handoff
    bool TryHandoffDownload(const std::wstring& url, const std::wstring& suggestedFilename,
                            const std::wstring& referrer, const std::string& routingContext,
                            std::string* outTaskId = nullptr,
                            const std::wstring& cookies = L"",
                            const std::wstring& userAgent = L"");

    static bool ValidateDownloadUrl(const std::wstring& url, const std::string& routingContext, std::string* outReason = nullptr);
    static bool IsRestrictedSessionUrl(const std::wstring& url);
    static bool ShouldTreatPopupAsDownloadStream(const std::wstring& url);

private:
    NexaFectIntegrationManager();
    ~NexaFectIntegrationManager();

    mutable std::recursive_mutex mutex_;
    std::unique_ptr<INexaFectClient> client_;
    std::string authToken_ = "adenix_nexafect_secure_token_v1";
    mutable std::chrono::steady_clock::time_point lastProbeTime_{};
    mutable bool lastProbeConnected_ = false;
};

} // namespace adenix
