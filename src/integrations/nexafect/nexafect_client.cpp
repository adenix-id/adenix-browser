#include "nexafect_client.h"
#include "../../utils/platform_utils.h"
#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <cwctype>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif
#include <string>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace adenix {

namespace {
std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

std::string ToUtf8JsonEscaped(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    std::string utf8 = platform::WideToUtf8(wstr);
    if (utf8.empty()) return "";

    std::string escaped;
    escaped.reserve(utf8.size() + 16);
    for (char c : utf8) {
        if (c == '"') escaped += "\\\"";
        else if (c == '\\') escaped += "\\\\";
        else if (c == '\b') escaped += "\\b";
        else if (c == '\f') escaped += "\\f";
        else if (c == '\n') escaped += "\\n";
        else if (c == '\r') escaped += "\\r";
        else if (c == '\t') escaped += "\\t";
        else if (static_cast<unsigned char>(c) < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
            escaped += buf;
        } else {
            escaped += c;
        }
    }
    return escaped;
}

#ifndef _WIN32
bool LoopbackHttpRequest(const std::string& host, int port,
                         const std::string& method, const std::string& path,
                         const std::string& extraHeaders, const std::string& body,
                         int timeoutSec, int& outStatus, std::string& outBody) {
    outStatus = 0;
    outBody.clear();
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    timeval tv{timeoutSec, 0};
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    ::inet_pton(AF_INET, host.empty() ? "127.0.0.1" : host.c_str(), &addr.sin_addr);
    if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(s);
        return false;
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n"
        << "Host: " << (host.empty() ? "127.0.0.1" : host) << ":" << port << "\r\n"
        << "User-Agent: AdenixBrowser-NexaDown/1.0\r\n"
        << extraHeaders;
    if (!body.empty()) {
        req << "Content-Length: " << body.size() << "\r\n";
    }
    req << "Connection: close\r\n\r\n" << body;

    std::string reqStr = req.str();
    ssize_t sent = ::send(s, reqStr.data(), reqStr.size(), MSG_NOSIGNAL);
    if (sent <= 0) {
        ::close(s);
        return false;
    }

    std::string raw;
    char buf[4096];
    while (raw.size() < 16384) {
        ssize_t n = ::recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
    }
    ::close(s);

    size_t hdrEnd = raw.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) return false;
    std::string headers = raw.substr(0, hdrEnd);
    outBody = raw.substr(hdrEnd + 4);
    size_t sp = headers.find(' ');
    if (sp != std::string::npos) {
        try { outStatus = std::stoi(headers.substr(sp + 1)); } catch (...) { outStatus = 0; }
    }
    return outStatus > 0;
}
#endif
} // namespace

// MockNexaFectClient Implementation
MockNexaFectClient::MockNexaFectClient() = default;

bool MockNexaFectClient::Connect() {
    if (simulateAuthFailure_) {
        state_ = NexaFectConnectionState::AuthenticationFailed;
        return false;
    }
    state_ = NexaFectConnectionState::Connected;
    return true;
}

void MockNexaFectClient::Disconnect() {
    state_ = NexaFectConnectionState::Disconnected;
}

bool MockNexaFectClient::EnqueueDownload(const NexaFectDownloadRequest& request, std::string* outTaskId) {
    if (state_ != NexaFectConnectionState::Connected) {
        return false;
    }
    enqueuedRequests_.push_back(request);
    std::string id = "task_" + std::to_string(taskCounter_++);
    if (outTaskId) *outTaskId = id;
    return true;
}

bool MockNexaFectClient::CancelTask(const std::string& taskId) {
    (void)taskId;
    return true;
}

bool MockNexaFectClient::GetTaskStatus(const std::string& taskId, NexaFectTaskStatus* outStatus) {
    if (!outStatus) return false;
    outStatus->taskId = taskId;
    outStatus->state = "downloading";
    outStatus->totalBytes = 10485760; // 10 MB
    outStatus->downloadedBytes = 5242880; // 5 MB
    outStatus->speedBytesPerSec = 1048576; // 1 MB/s
    return true;
}

// NexaFectHttpClient Implementation
NexaFectHttpClient::NexaFectHttpClient(std::wstring host, int port)
    : host_(std::move(host)), port_(port) {}

NexaFectConnectionState NexaFectHttpClient::GetState() const {
    return state_;
}

bool NexaFectHttpClient::Connect() {
#ifdef _WIN32
    HINTERNET hSession = WinHttpOpen(
        L"AdenixBrowser-NexaDown/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    WinHttpSetTimeouts(hSession, 800, 800, 800, 800);

    HINTERNET hConnect = WinHttpConnect(hSession, host_.c_str(), static_cast<INTERNET_PORT>(port_), 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        L"/api/ping",
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        0);

    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    BOOL sent = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(
            hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX);
        if (statusCode == 200) {
            state_ = NexaFectConnectionState::Connected;
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return true;
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    state_ = NexaFectConnectionState::Disconnected;
    return false;
#else
    int statusCode = 0;
    std::string respBody;
    if (LoopbackHttpRequest(platform::WideToUtf8(host_), port_, "GET", "/api/ping", "", "", 1, statusCode, respBody) &&
        statusCode == 200) {
        state_ = NexaFectConnectionState::Connected;
        return true;
    }
    state_ = NexaFectConnectionState::Disconnected;
    return false;
#endif
}

void NexaFectHttpClient::Disconnect() {
    state_ = NexaFectConnectionState::Disconnected;
}

bool NexaFectHttpClient::EnqueueDownload(const NexaFectDownloadRequest& request, std::string* outTaskId) {
    std::string uaJson = request.userAgent.empty()
        ? "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
        : ToUtf8JsonEscaped(request.userAgent);

    auto jsonEscAscii = [](const std::string& s) -> std::string {
        std::string out;
        out.reserve(s.size() + 8);
        for (unsigned char c : s) {
            if (c == '"') out += "\\\"";
            else if (c == '\\') out += "\\\\";
            else if (c == '\r') out += "\\r";
            else if (c == '\n') out += "\\n";
            else if (c == '\t') out += "\\t";
            else if (c < 0x20) continue;
            else out.push_back(static_cast<char>(c));
        }
        return out;
    };
    // Sanitize suggestedFilename to basename-only (strip traversal/path separators/control chars)
    std::wstring safeName = request.suggestedFilename;
    size_t lastSep = safeName.find_last_of(L"/\\");
    if (lastSep != std::wstring::npos) safeName = safeName.substr(lastSep + 1);
    safeName.erase(std::remove_if(safeName.begin(), safeName.end(), [](wchar_t c) {
        return c < 0x20 || c == 0x7F || c == L':' || c == L'/' || c == L'\\';
    }), safeName.end());
    while (!safeName.empty() && safeName.front() == L'.') safeName.erase(safeName.begin());
    if (safeName == L"." || safeName == L"..") safeName.clear();

    std::string jsonPayload = "{";
    jsonPayload += "\"protocolVersion\":\"" + jsonEscAscii(request.protocolVersion) + "\",";
    jsonPayload += "\"requestId\":\"" + jsonEscAscii(request.requestId) + "\",";
    jsonPayload += "\"url\":\"" + ToUtf8JsonEscaped(request.url) + "\",";
    jsonPayload += "\"filename\":\"" + ToUtf8JsonEscaped(safeName) + "\",";
    jsonPayload += "\"destinationDir\":\"\",";
    jsonPayload += "\"referrer\":\"" + ToUtf8JsonEscaped(request.referrer) + "\",";
    jsonPayload += "\"routingContext\":\"" + jsonEscAscii(request.routingContext) + "\",";
    jsonPayload += "\"cookies\":\"" + ToUtf8JsonEscaped(request.cookies) + "\",";
    jsonPayload += "\"userAgent\":\"" + uaJson + "\",";
    jsonPayload += "\"silent\":" + std::string(request.silent ? "true" : "false") + ",";
    jsonPayload += "\"startSilent\":" + std::string(request.startSilent ? "true" : "false");
    jsonPayload += "}";

#ifdef _WIN32
    HINTERNET hSession = WinHttpOpen(
        L"AdenixBrowser-NexaDown/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    WinHttpSetTimeouts(hSession, 1000, 1000, 2000, 5000);

    HINTERNET hConnect = WinHttpConnect(hSession, host_.c_str(), static_cast<INTERNET_PORT>(port_), 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"POST",
        L"/api/downloads",
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        0);

    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    std::wstring wAuth;
    for (unsigned char c : request.authToken) {
        if (c >= 0x20 && c < 0x7F) wAuth.push_back(static_cast<wchar_t>(c));
    }
    std::wstring reqHeaders = L"Content-Type: application/json; charset=utf-8\r\nX-Adenix-Auth: " + wAuth + L"\r\n";
    BOOL sent = WinHttpSendRequest(
        hRequest,
        reqHeaders.c_str(),
        static_cast<DWORD>(-1L),
        reinterpret_cast<LPVOID>(const_cast<char*>(jsonPayload.data())),
        static_cast<DWORD>(jsonPayload.size()),
        static_cast<DWORD>(jsonPayload.size()),
        0);

    if (!sent) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    BOOL received = WinHttpReceiveResponse(hRequest, nullptr);
    if (!received) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(
        hRequest,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &statusCode,
        &statusSize,
        WINHTTP_NO_HEADER_INDEX);

    std::string respBody;
    if (statusCode >= 200 && statusCode <= 202) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0 && respBody.size() < 8192) {
            DWORD remaining = static_cast<DWORD>(8192 - respBody.size());
            DWORD toRead = (std::min)(avail, remaining);
            std::string chunk(toRead, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, &chunk[0], toRead, &read) || read == 0) break;
            chunk.resize(read);
            respBody += chunk;
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
#else
    int statusCode = 0;
    std::string respBody;
    std::string headers = "Content-Type: application/json; charset=utf-8\r\nX-Adenix-Auth: " + request.authToken + "\r\n";
    if (!LoopbackHttpRequest(platform::WideToUtf8(host_), port_, "POST", "/api/downloads", headers, jsonPayload, 5, statusCode, respBody)) {
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
#endif

    if (statusCode >= 200 && statusCode <= 202) {
        if (respBody.find("\"success\":false") != std::string::npos ||
            respBody.find("\"success\": false") != std::string::npos) {
            return false;
        }
        std::string parsedId;
        for (const char* key : {"\"taskId\"", "\"id\""}) {
            size_t kpos = respBody.find(key);
            if (kpos != std::string::npos) {
                size_t colon = respBody.find(':', kpos + strlen(key));
                if (colon != std::string::npos) {
                    size_t q1 = respBody.find('"', colon + 1);
                    size_t q2 = (q1 != std::string::npos) ? respBody.find('"', q1 + 1) : std::string::npos;
                    if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1 && q2 - q1 <= 128) {
                        parsedId = respBody.substr(q1 + 1, q2 - q1 - 1);
                        break;
                    }
                }
            }
        }
        bool hasExplicitSuccess =
            (respBody.find("\"success\":true") != std::string::npos ||
             respBody.find("\"success\": true") != std::string::npos);
        if (!hasExplicitSuccess && parsedId.empty()) {
            return false;
        }
        if (request.silent && parsedId.empty() &&
            respBody.find("Add Download dialog") != std::string::npos) {
            return false;
        }
        state_ = NexaFectConnectionState::Connected;
        if (!request.authToken.empty()) {
            std::lock_guard<std::mutex> lk(httpMutex_);
            authToken_ = request.authToken;
        }
        if (outTaskId) {
            if (parsedId.empty()) {
                parsedId = "nexadown_" + std::to_string(taskSeq_.fetch_add(1));
            }
            *outTaskId = parsedId;
        }
        return true;
    }

    return false;
}

bool NexaFectHttpClient::CancelTask(const std::string& taskId) {
    if (taskId.empty() || taskId.size() > 128) return false;
    for (unsigned char c : taskId) {
        if (!std::isalnum(c) && c != '-' && c != '_') return false;
    }
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(httpMutex_);
        tok = authToken_;
    }
#ifdef _WIN32
    HINTERNET hSession = WinHttpOpen(
        L"AdenixBrowser-NexaDown/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    WinHttpSetTimeouts(hSession, 800, 800, 1500, 3000);
    HINTERNET hConnect = WinHttpConnect(hSession, host_.c_str(), static_cast<INTERNET_PORT>(port_), 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    std::wstring path = L"/api/downloads/" + platform::Utf8ToWide(taskId) + L"/cancel";
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    std::wstring wAuth = platform::Utf8ToWide(tok);
    std::wstring hdr = L"X-Adenix-Auth: " + wAuth + L"\r\n";
    BOOL sent = WinHttpSendRequest(hRequest, hdr.c_str(), static_cast<DWORD>(-1L),
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    bool ok = false;
    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
                                WINHTTP_NO_HEADER_INDEX)) {
            ok = (statusCode >= 200 && statusCode <= 204);
        }
    } else {
        state_ = NexaFectConnectionState::Disconnected;
    }
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
#else
    int statusCode = 0;
    std::string respBody;
    std::string hdr = tok.empty() ? "" : ("X-Adenix-Auth: " + tok + "\r\n");
    if (!LoopbackHttpRequest(platform::WideToUtf8(host_), port_, "POST",
                             "/api/downloads/" + taskId + "/cancel", hdr, "", 3, statusCode, respBody)) {
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    return (statusCode >= 200 && statusCode <= 204);
#endif
}

bool NexaFectHttpClient::GetTaskStatus(const std::string& taskId, NexaFectTaskStatus* outStatus) {
    if (!outStatus || taskId.empty() || taskId.size() > 128) return false;
    for (unsigned char c : taskId) {
        if (!std::isalnum(c) && c != '-' && c != '_') return false;
    }
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(httpMutex_);
        tok = authToken_;
    }
#ifdef _WIN32
    HINTERNET hSession = WinHttpOpen(
        L"AdenixBrowser-NexaDown/1.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    WinHttpSetTimeouts(hSession, 800, 800, 1500, 3000);
    HINTERNET hConnect = WinHttpConnect(hSession, host_.c_str(), static_cast<INTERNET_PORT>(port_), 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    std::wstring path = L"/api/downloads/" + platform::Utf8ToWide(taskId);
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        state_ = NexaFectConnectionState::Disconnected;
        return false;
    }
    std::wstring wAuth = platform::Utf8ToWide(tok);
    std::wstring hdr = L"X-Adenix-Auth: " + wAuth + L"\r\n";
    std::string body;
    DWORD statusCode = 0;
    bool ok = false;
    if (WinHttpSendRequest(hRequest, hdr.c_str(), static_cast<DWORD>(-1L),
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
                                WINHTTP_NO_HEADER_INDEX) && statusCode == 200) {
            DWORD avail = 0;
            constexpr size_t kMaxRespBytes = 1024 * 1024;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0 && body.size() < kMaxRespBytes) {
                DWORD remaining = static_cast<DWORD>(kMaxRespBytes - body.size());
                DWORD toRead = (std::min)(avail, remaining);
                std::vector<char> buf(toRead);
                DWORD readBytes = 0;
                if (WinHttpReadData(hRequest, buf.data(), toRead, &readBytes) && readBytes > 0) {
                    body.append(buf.data(), readBytes);
                } else {
                    break;
                }
            }
            ok = true;
        }
    } else {
        state_ = NexaFectConnectionState::Disconnected;
    }
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    if (!ok) return false;
#else
    int statusCode = 0;
    std::string body;
    std::string hdr = tok.empty() ? "" : ("X-Adenix-Auth: " + tok + "\r\n");
    if (!LoopbackHttpRequest(platform::WideToUtf8(host_), port_, "GET",
                             "/api/downloads/" + taskId, hdr, "", 3, statusCode, body) ||
        statusCode != 200) {
        return false;
    }
#endif
    outStatus->taskId = taskId;
    outStatus->state.clear();
    auto extractStr = [&](const char* key) -> std::string {
        std::string needle = std::string("\"") + key + "\"";
        size_t pos = body.find(needle);
        if (pos == std::string::npos) return "";
        pos = body.find(':', pos + needle.size());
        if (pos == std::string::npos) return "";
        size_t p = pos + 1;
        while (p < body.size() && (body[p] == ' ' || body[p] == '\t')) ++p;
        if (p >= body.size() || body[p] != '"') return "";
        size_t end = body.find('"', p + 1);
        return (end != std::string::npos) ? body.substr(p + 1, end - p - 1) : "";
    };
    auto extractNum = [&](const char* key) -> int64_t {
        std::string needle = std::string("\"") + key + "\"";
        size_t pos = body.find(needle);
        if (pos == std::string::npos) return 0;
        pos = body.find(':', pos + needle.size());
        if (pos == std::string::npos) return 0;
        size_t p = pos + 1;
        while (p < body.size() && (body[p] == ' ' || body[p] == '\t' || body[p] == '\r' || body[p] == '\n')) ++p;
        if (p >= body.size() || (body[p] != '-' && (body[p] < '0' || body[p] > '9'))) {
            return 0; // null, boolean, or string -> do NOT scan into next JSON key!
        }
        try { return std::stoll(body.substr(p)); } catch (...) { return 0; }
    };
    outStatus->state = extractStr("state");
    outStatus->totalBytes = extractNum("totalBytes");
    outStatus->downloadedBytes = extractNum("downloadedBytes");
    outStatus->speedBytesPerSec = extractNum("speedBytesPerSec");
    return !outStatus->state.empty();
}

// NexaFectIntegrationManager Implementation
NexaFectIntegrationManager& NexaFectIntegrationManager::Instance() {
    static NexaFectIntegrationManager instance;
    return instance;
}

NexaFectIntegrationManager::NexaFectIntegrationManager() {
#ifdef _WIN32
    char* envTok = nullptr;
    size_t envLen = 0;
    if (_dupenv_s(&envTok, &envLen, "ADENIX_NEXAFECT_TOKEN") == 0 && envTok) {
        if (*envTok) authToken_ = envTok;
        free(envTok);
    }
#else
    if (const char* envTok = std::getenv("ADENIX_NEXAFECT_TOKEN"); envTok && *envTok) {
        authToken_ = envTok;
    }
#endif
    client_ = std::make_unique<NexaFectHttpClient>();
}

NexaFectIntegrationManager::~NexaFectIntegrationManager() = default;

void NexaFectIntegrationManager::Initialize(std::unique_ptr<INexaFectClient> client) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (client) {
        client_ = std::move(client);
    } else {
        client_ = std::make_unique<NexaFectHttpClient>();
    }
    lastProbeConnected_ = false;
    lastProbeTime_ = std::chrono::steady_clock::time_point{};
}

void NexaFectIntegrationManager::SetClient(std::unique_ptr<INexaFectClient> client) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    client_ = std::move(client);
    lastProbeConnected_ = false;
    lastProbeTime_ = std::chrono::steady_clock::time_point{};
}

void NexaFectIntegrationManager::SetAuthToken(const std::string& token) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!token.empty()) {
        authToken_ = token;
        if (client_) client_->SetAuthToken(authToken_);
    }
}

void NexaFectIntegrationManager::SetClientAuthToken() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (client_ && !authToken_.empty()) {
        client_->SetAuthToken(authToken_);
    }
}

bool NexaFectIntegrationManager::IsConnected() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!client_) return false;
    if (client_->GetState() == NexaFectConnectionState::Connected) {
        lastProbeConnected_ = true;
        lastProbeTime_ = std::chrono::steady_clock::now();
        return true;
    }
    bool ok = client_->Connect();
    lastProbeConnected_ = ok;
    lastProbeTime_ = std::chrono::steady_clock::now();
    return ok;
}

bool NexaFectIntegrationManager::IsConnectedCached() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!client_) return false;
    if (client_->GetState() == NexaFectConnectionState::Connected) return true;
    auto now = std::chrono::steady_clock::now();
    if (lastProbeTime_.time_since_epoch().count() > 0 &&
        std::chrono::duration_cast<std::chrono::seconds>(now - lastProbeTime_).count() < 5) {
        return lastProbeConnected_;
    }
    return false;
}

NexaFectConnectionState NexaFectIntegrationManager::GetState() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return client_ ? client_->GetState() : NexaFectConnectionState::Disconnected;
}

bool NexaFectIntegrationManager::IsRestrictedSessionUrl(const std::wstring& url) {
    if (url.empty()) return false;
    std::wstring lower = ToLower(url);
    return lower.find(L"myaccount.google.com") != std::wstring::npos ||
           lower.find(L"accounts.google.com") != std::wstring::npos ||
           lower.find(L"mail.google.com") != std::wstring::npos ||
           lower.find(L"contribution.usercontent.google.com") != std::wstring::npos ||
           lower.find(L"two-step-verification") != std::wstring::npos ||
           lower.find(L"backupcodes") != std::wstring::npos ||
           lower.find(L"backup-codes") != std::wstring::npos ||
           lower.find(L"login.live.com") != std::wstring::npos ||
           lower.find(L"account.microsoft.com") != std::wstring::npos ||
           lower.find(L"appleid.apple.com") != std::wstring::npos ||
           lower.find(L"icloud.com") != std::wstring::npos ||
           lower.find(L"whatsapp.com") != std::wstring::npos ||
           lower.find(L"whatsapp.net") != std::wstring::npos ||
           lower.find(L"web.telegram.org") != std::wstring::npos ||
           lower.find(L"chatgpt.com") != std::wstring::npos ||
           lower.find(L"claude.ai") != std::wstring::npos;
}

bool NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(const std::wstring& url) {
    if (url.empty()) return false;
    std::wstring lower = ToLower(url);
    if (lower.rfind(L"blob:", 0) == 0) {
        return true;
    }
    // Strict scheme allowlist: NEVER match javascript:, data:, file:, or adenix: (prevents top-level UXSS!)
    if (lower.rfind(L"https://", 0) != 0 && lower.rfind(L"http://", 0) != 0) {
        return false;
    }

    if (lower.find(L"myaccount.google.com") != std::wstring::npos ||
        lower.find(L"accounts.google.com") != std::wstring::npos ||
        lower.find(L"two-step-verification") != std::wstring::npos ||
        lower.find(L"backupcodes") != std::wstring::npos ||
        lower.find(L"login.live.com") != std::wstring::npos ||
        lower.find(L"account.microsoft.com") != std::wstring::npos ||
        lower.find(L"appleid.apple.com") != std::wstring::npos) {
        if (lower.find(L"download") != std::wstring::npos ||
            lower.find(L"export") != std::wstring::npos ||
            lower.find(L"backup") != std::wstring::npos ||
            lower.find(L"attachment") != std::wstring::npos) {
            return true;
        }
    }

    // Separate path from query/fragment so tracker scripts like /api/downloads/track.php
    // or /downloads web pages are not misclassified as direct binary downloads.
    size_t cut = lower.find_first_of(L"?#");
    std::wstring pathOnly = (cut != std::wstring::npos) ? lower.substr(0, cut) : lower;

    bool isExplicitAttachmentQuery =
        lower.find(L"export=download") != std::wstring::npos ||
        lower.find(L"response-content-disposition=attachment") != std::wstring::npos;

    static const wchar_t* const pageScriptExts[] = {
        L".php", L".html", L".htm", L".asp", L".aspx", L".jsp"
    };
    for (const wchar_t* ext : pageScriptExts) {
        size_t extLen = wcslen(ext);
        if (pathOnly.length() >= extLen &&
            pathOnly.compare(pathOnly.length() - extLen, extLen, ext) == 0) {
            return isExplicitAttachmentQuery;
        }
    }

    if (isExplicitAttachmentQuery ||
        lower.find(L"action=download") != std::wstring::npos ||
        lower.find(L"?download=1") != std::wstring::npos ||
        lower.find(L"&download=1") != std::wstring::npos ||
        lower.find(L"?download=true") != std::wstring::npos ||
        lower.find(L"&download=true") != std::wstring::npos) {
        return true;
    }

    static const wchar_t* const fileExts[] = {
        L".txt", L".pdf", L".zip", L".rar", L".7z", L".tar", L".gz",
        L".exe", L".msi", L".iso", L".dmg", L".apk", L".bin",
        L".csv", L".xlsx", L".xls", L".docx", L".doc", L".pptx", L".ppt"
    };
    for (const wchar_t* ext : fileExts) {
        size_t extLen = wcslen(ext);
        if (pathOnly.length() >= extLen &&
            pathOnly.compare(pathOnly.length() - extLen, extLen, ext) == 0) {
            return true;
        }
    }
    return false;
}

bool NexaFectIntegrationManager::ValidateDownloadUrl(const std::wstring& url, const std::string& routingContext, std::string* outReason) {
    std::wstring lower = ToLower(url);

    // Reject unsafe schemes
    if (lower.rfind(L"javascript:", 0) == 0 ||
        lower.rfind(L"data:", 0) == 0 ||
        lower.rfind(L"file:", 0) == 0 ||
        lower.rfind(L"adenix:", 0) == 0 ||
        lower.rfind(L"blob:", 0) == 0) {
        if (outReason) *outReason = "Unsafe or forbidden URL scheme rejected.";
        return false;
    }

    // Require standard HTTP or HTTPS
    if (lower.rfind(L"http://", 0) != 0 && lower.rfind(L"https://", 0) != 0) {
        if (outReason) *outReason = "Only HTTP and HTTPS URLs can be handed off.";
        return false;
    }

    // Protect Onion Mode, Private Mode, and VPN Mode from clearnet external downloader handoff
    if (routingContext == "onion" || routingContext == "private" || routingContext == "vpn" ||
        lower.find(L".onion") != std::wstring::npos) {
        if (outReason) *outReason = "Private/Onion/VPN Mode prevents automatic handoff to external downloaders to protect privacy and anonymity.";
        return false;
    }

    // Block SSRF to loopback / cloud metadata / link-local endpoints via external downloader
    size_t schemePos = lower.find(L"://");
    size_t hostStart = (schemePos != std::wstring::npos) ? schemePos + 3 : 0;
    size_t hostEnd = lower.find_first_of(L"/?#\\", hostStart);
    std::wstring host = (hostEnd != std::wstring::npos) ? lower.substr(hostStart, hostEnd - hostStart) : lower.substr(hostStart);
    size_t atP = host.rfind(L'@');
    if (atP != std::wstring::npos) host = host.substr(atP + 1);
    if (!host.empty() && host.front() == L'[') {
        size_t cb = host.find(L']');
        if (cb != std::wstring::npos) host = host.substr(0, cb + 1);
    } else {
        size_t cp = host.find(L':');
        if (cp != std::wstring::npos) host = host.substr(0, cp);
    }
    while (!host.empty() && host.back() == L'.') host.pop_back();
    if (host.empty() || host == L"localhost" || host == L"[::1]" || host == L"[::]" ||
        host == L"0.0.0.0" ||
        host.rfind(L"127.", 0) == 0 || host.rfind(L"169.254.", 0) == 0 ||
        host.rfind(L"10.", 0) == 0 || host.rfind(L"192.168.", 0) == 0 ||
        host.rfind(L"0.", 0) == 0 ||
        host.ends_with(L".localhost") || host.ends_with(L".local") ||
        host.ends_with(L".internal") || host.ends_with(L".onion")) {
        if (outReason) *outReason = "Loopback, private LAN, link-local, or onion targets cannot be handed off to external downloader.";
        return false;
    }

    // Canonical RFC1918/Loopback/CGNAT/Link-Local/ULA IPv4 & IPv6 SSRF validation (immune to shorthand, zone ID, expanded IPv6 & mapped IPv4 bypasses)
    auto isDisallowedIpv4 = [](uint32_t ip) -> bool {
        uint32_t a = (ip >> 24) & 0xFFu;
        uint32_t b = (ip >> 16) & 0xFFu;
        if (a == 0 || a == 10 || a == 127) return true;
        if (a == 169 && b == 254) return true;
        if (a == 172 && b >= 16 && b <= 31) return true;
        if (a == 100 && b >= 64 && b <= 127) return true;
        if (a == 192 && b == 168) return true;
        if (a >= 224) return true; // Multicast / reserved
        return false;
    };

    auto tryParseIpv4 = [](const std::wstring& s, uint32_t& outIp) -> bool {
        std::vector<std::wstring> parts;
        std::wstringstream ss(s);
        std::wstring tok;
        while (std::getline(ss, tok, L'.')) parts.push_back(tok);
        if (parts.empty() || parts.size() > 4) return false;
        std::vector<uint64_t> vals;
        for (const auto& p : parts) {
            if (p.empty()) return false;
            int base = 10;
            size_t idx = 0;
            if (p.size() >= 2 && p[0] == L'0' && (p[1] == L'x' || p[1] == L'X')) {
                base = 16; idx = 2;
            } else if (p.size() >= 2 && p[0] == L'0') {
                base = 8; idx = 1;
            }
            if (idx >= p.size()) return false;
            uint64_t val = 0;
            for (; idx < p.size(); ++idx) {
                wchar_t c = p[idx];
                int d = -1;
                if (c >= L'0' && c <= L'9') d = c - L'0';
                else if (base == 16 && c >= L'a' && c <= L'f') d = 10 + (c - L'a');
                else if (base == 16 && c >= L'A' && c <= L'F') d = 10 + (c - L'A');
                if (d < 0 || d >= base) return false;
                val = val * base + static_cast<uint64_t>(d);
                if (val > 0xFFFFFFFFULL) return false;
            }
            vals.push_back(val);
        }
        for (size_t i = 0; i + 1 < vals.size(); ++i) {
            if (vals[i] > 255ULL) return false;
        }
        if (vals.size() == 1) {
            outIp = static_cast<uint32_t>(vals[0]);
        } else if (vals.size() == 2) {
            if (vals[1] > 0xFFFFFFULL) return false;
            outIp = static_cast<uint32_t>((vals[0] << 24) | vals[1]);
        } else if (vals.size() == 3) {
            if (vals[2] > 0xFFFFULL) return false;
            outIp = static_cast<uint32_t>((vals[0] << 24) | (vals[1] << 16) | vals[2]);
        } else {
            if (vals[3] > 255ULL) return false;
            outIp = static_cast<uint32_t>((vals[0] << 24) | (vals[1] << 16) | (vals[2] << 8) | vals[3]);
        }
        return true;
    };

    if (!host.empty() && host.front() == L'[') {
        std::wstring inner = host;
        if (inner.size() >= 2 && inner.back() == L']') {
            inner = inner.substr(1, inner.size() - 2);
        }
        // Strip IPv6 zone ID (e.g. %eth0 or %25lo0)
        size_t pct = inner.find(L'%');
        if (pct != std::wstring::npos) inner = inner.substr(0, pct);

        uint16_t hextets[8] = {};
        std::vector<uint16_t> head, tail;
        bool seenDoubleColon = false;
        size_t dbl = inner.find(L"::");
        auto parseHextetSeq = [&](const std::wstring& seg, std::vector<uint16_t>& out, bool allowIpv4Tail) -> bool {
            if (seg.empty()) return true;
            std::wstringstream ss(seg);
            std::wstring tok;
            std::vector<std::wstring> tokens;
            while (std::getline(ss, tok, L':')) tokens.push_back(tok);
            if (!seg.empty() && seg.back() == L':') return false;
            for (size_t k = 0; k < tokens.size(); ++k) {
                if (allowIpv4Tail && k + 1 == tokens.size() && tokens[k].find(L'.') != std::wstring::npos) {
                    uint32_t v4 = 0;
                    if (!tryParseIpv4(tokens[k], v4)) return false;
                    out.push_back(static_cast<uint16_t>((v4 >> 16) & 0xFFFFu));
                    out.push_back(static_cast<uint16_t>(v4 & 0xFFFFu));
                    return true;
                }
                if (tokens[k].empty() || tokens[k].size() > 4) return false;
                uint16_t hv = 0;
                for (wchar_t c : tokens[k]) {
                    hv <<= 4;
                    if (c >= L'0' && c <= L'9') hv |= static_cast<uint16_t>(c - L'0');
                    else if (c >= L'a' && c <= L'f') hv |= static_cast<uint16_t>(10 + (c - L'a'));
                    else if (c >= L'A' && c <= L'F') hv |= static_cast<uint16_t>(10 + (c - L'A'));
                    else return false;
                }
                out.push_back(hv);
            }
            return true;
        };

        bool parsedV6 = false;
        if (dbl != std::wstring::npos) {
            seenDoubleColon = true;
            if (inner.find(L"::", dbl + 2) == std::wstring::npos) {
                parsedV6 = parseHextetSeq(inner.substr(0, dbl), head, false) &&
                           parseHextetSeq(inner.substr(dbl + 2), tail, true) &&
                           (head.size() + tail.size() < 8);
            }
        } else {
            parsedV6 = parseHextetSeq(inner, head, true) && head.size() == 8;
        }
        if (!parsedV6) {
            if (outReason) *outReason = "Malformed bracketed IPv6 host rejected.";
            return false;
        }
        size_t idx = 0;
        for (uint16_t h : head) hextets[idx++] = h;
        if (seenDoubleColon) {
            size_t zeros = 8 - head.size() - tail.size();
            idx += zeros;
            for (uint16_t h : tail) hextets[idx++] = h;
        }
        bool headZeros5 = (hextets[0] == 0 && hextets[1] == 0 && hextets[2] == 0 && hextets[3] == 0 && hextets[4] == 0);
        bool isV6LoopOrUnspec = (headZeros5 && hextets[5] == 0 && hextets[6] == 0 && hextets[7] <= 1);
        bool isV6LinkLocal = ((hextets[0] & 0xFFC0u) == 0xFE80u); // fe80::/10
        bool isV6Ula = ((hextets[0] & 0xFE00u) == 0xFC00u);       // fc00::/7
        bool isV6MappedOrCompat = (headZeros5 && (hextets[5] == 0xFFFFu || hextets[5] == 0));
        uint32_t embV4 = (static_cast<uint32_t>(hextets[6]) << 16) | hextets[7];
        if (isV6LoopOrUnspec || isV6LinkLocal || isV6Ula ||
            (isV6MappedOrCompat && isDisallowedIpv4(embV4))) {
            if (outReason) *outReason = "Private, link-local, or loopback IPv6 targets cannot be handed off.";
            return false;
        }
    } else {
        uint32_t parsedIp = 0;
        if (tryParseIpv4(host, parsedIp)) {
            if (isDisallowedIpv4(parsedIp)) {
                if (outReason) *outReason = "Private, loopback, or obfuscated IPv4 address blocked.";
                return false;
            }
        }
    }

    // Authenticated account, end-to-end encrypted messaging, and security endpoints require browser session cookies/keys and must be downloaded natively in-browser
    if (IsRestrictedSessionUrl(lower)) {
        if (outReason) *outReason = "Authenticated account or web-app session download must be completed inside browser session.";
        return false;
    }

    return true;
}

bool NexaFectIntegrationManager::TryHandoffDownload(const std::wstring& url, const std::wstring& suggestedFilename,
                                                  const std::wstring& referrer, const std::string& routingContext,
                                                  std::string* outTaskId,
                                                  const std::wstring& cookies,
                                                  const std::wstring& userAgent) {
    std::string reason;
    if (!ValidateDownloadUrl(url, routingContext, &reason)) {
        return false;
    }

    // Internal browser pages (adenix://newtab, file://, about:blank, etc.) are valid launch contexts:
    // sanitize internal referrers rather than rejecting direct HTTPS downloads triggered from the address bar.
    std::wstring cleanReferrer;
    if (!referrer.empty()) {
        std::wstring lowerRef = ToLower(referrer);
        if (lowerRef.find(L".onion") != std::wstring::npos || IsRestrictedSessionUrl(lowerRef)) {
            return false;
        }
        if (lowerRef.rfind(L"http://", 0) == 0 || lowerRef.rfind(L"https://", 0) == 0) {
            cleanReferrer = referrer;
        }
    }

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!client_) return false;

    NexaFectDownloadRequest req;
    req.protocolVersion = "1.0";
    req.requestId = "req_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    req.url = url;
    req.suggestedFilename = suggestedFilename;
    req.referrer = cleanReferrer;
    req.cookies = cookies;
    req.userAgent = userAgent;
    req.routingContext = routingContext;
    req.authToken = authToken_;

    return client_->EnqueueDownload(req, outTaskId);
}

} // namespace adenix
