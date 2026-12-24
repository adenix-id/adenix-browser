#ifndef _WIN32

#include "download_accelerator_linux.h"
#include "download_manager.h"
#include "../network/secure_dns_proxy_linux.h"
#include "../utils/platform_utils.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <sstream>

namespace adenix {

namespace {

struct ParsedHttpUrl {
    bool isHttps = false;
    std::string host;
    uint16_t port = 80;
    std::string path; // always begins with '/'
    bool valid = false;
};

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string TrimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

ParsedHttpUrl ParseHttpUrl(const std::string& rawUrl) {
    ParsedHttpUrl out;
    std::string u = TrimAscii(rawUrl);
    size_t pos = 0;
    if (u.rfind("https://", 0) == 0) {
        out.isHttps = true;
        out.port = 443;
        pos = 8;
    } else if (u.rfind("http://", 0) == 0) {
        out.isHttps = false;
        out.port = 80;
        pos = 7;
    } else {
        return out;
    }

    size_t slash = u.find('/', pos);
    std::string authority = (slash == std::string::npos) ? u.substr(pos) : u.substr(pos, slash - pos);
    out.path = (slash == std::string::npos) ? "/" : u.substr(slash);

    // Strip fragment from path
    size_t hash = out.path.find('#');
    if (hash != std::string::npos) out.path.resize(hash);
    if (out.path.empty()) out.path = "/";

    // Strip userinfo if present
    size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);

    if (authority.empty()) return out;

    if (authority.front() == '[') {
        size_t close = authority.find(']');
        if (close == std::string::npos) return out;
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == ':') {
            int p = std::atoi(authority.substr(close + 2).c_str());
            if (p <= 0 || p > 65535) return out;
            out.port = static_cast<uint16_t>(p);
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            out.host = authority.substr(0, colon);
            int p = std::atoi(authority.substr(colon + 1).c_str());
            if (p <= 0 || p > 65535) return out;
            out.port = static_cast<uint16_t>(p);
        } else {
            out.host = authority;
        }
    }

    out.valid = !out.host.empty();
    return out;
}

std::string ResolveRedirectUrl(const std::string& baseUrl, const std::string& location) {
    std::string loc = TrimAscii(location);
    if (loc.empty()) return {};
    if (loc.rfind("http://", 0) == 0 || loc.rfind("https://", 0) == 0) return loc;
    ParsedHttpUrl base = ParseHttpUrl(baseUrl);
    if (!base.valid) return {};
    std::string scheme = base.isHttps ? "https://" : "http://";
    if (loc.rfind("//", 0) == 0) return scheme + loc.substr(2);
    std::string hostPort = (base.host.find(':') != std::string::npos) ? ("[" + base.host + "]") : base.host;
    bool defaultPort = (base.isHttps && base.port == 443) || (!base.isHttps && base.port == 80);
    if (!defaultPort) hostPort += ":" + std::to_string(base.port);
    if (loc.front() == '/') return scheme + hostPort + loc;
    // Relative path
    std::string dir = base.path;
    size_t q = dir.find('?');
    if (q != std::string::npos) dir.resize(q);
    size_t lastSlash = dir.rfind('/');
    dir = (lastSlash == std::string::npos) ? "/" : dir.substr(0, lastSlash + 1);
    return scheme + hostPort + dir + loc;
}

std::string PercentDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() &&
            std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
                return 10 + (c - 'A');
            };
            out.push_back(static_cast<char>((hexVal(s[i + 1]) << 4) | hexVal(s[i + 2])));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string ExtractFilenameFromContentDisposition(const std::string& cd) {
    if (cd.empty()) return {};
    std::string lower = ToLowerAscii(cd);
    // Prefer RFC 5987 filename*=UTF-8''...
    size_t posStar = lower.find("filename*=");
    if (posStar != std::string::npos) {
        std::string val = TrimAscii(cd.substr(posStar + 10));
        size_t semi = val.find(';');
        if (semi != std::string::npos) val.resize(semi);
        val = TrimAscii(val);
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
            val = val.substr(1, val.size() - 2);
        }
        size_t q2 = val.find("''");
        if (q2 != std::string::npos) val = val.substr(q2 + 2);
        std::string decoded = PercentDecode(val);
        if (!decoded.empty()) return decoded;
    }
    size_t pos = lower.find("filename=");
    if (pos != std::string::npos) {
        std::string val = TrimAscii(cd.substr(pos + 9));
        if (!val.empty() && val.front() == '"') {
            size_t endQ = val.find('"', 1);
            if (endQ != std::string::npos) return val.substr(1, endQ - 1);
        }
        size_t semi = val.find(';');
        if (semi != std::string::npos) val.resize(semi);
        val = TrimAscii(val);
        if (!val.empty()) return PercentDecode(val);
    }
    return {};
}

std::string ExtractFilenameFromUrl(const std::string& url) {
    ParsedHttpUrl p = ParseHttpUrl(url);
    if (!p.valid) return "download";
    std::string path = p.path;
    size_t q = path.find('?');
    if (q != std::string::npos) path.resize(q);
    size_t slash = path.rfind('/');
    std::string tail = (slash == std::string::npos) ? path : path.substr(slash + 1);
    tail = PercentDecode(tail);
    return tail.empty() ? "download" : tail;
}

bool IsNumericIpOrLocal(const std::string& host) {
    if (host == "localhost" || host == "127.0.0.1" || host == "::1") return true;
    struct in_addr a4{};
    struct in6_addr a6{};
    if (::inet_pton(AF_INET, host.c_str(), &a4) == 1) return true;
    if (::inet_pton(AF_INET6, host.c_str(), &a6) == 1) return true;
    return false;
}

int ConnectTcpSocket(const std::string& host, uint16_t port, int timeoutSec,
                     const std::atomic<bool>& stopA, const std::atomic<bool>& stopB) {
    auto tryConnectAddr = [&](const struct sockaddr* addr, socklen_t len, int family, int socktype, int proto) -> int {
        int fd = ::socket(family, socktype | SOCK_NONBLOCK, proto);
        if (fd < 0) return -1;
        int rc = ::connect(fd, addr, len);
        if (rc == 0) return fd;
        if (errno != EINPROGRESS) {
            ::close(fd);
            return -1;
        }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSec);
        while (std::chrono::steady_clock::now() < deadline) {
            if (stopA.load() || stopB.load()) {
                ::close(fd);
                return -1;
            }
            struct pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLOUT;
            int pr = ::poll(&pfd, 1, 150);
            if (pr > 0) {
                int soErr = 0;
                socklen_t soLen = sizeof(soErr);
                if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &soLen) == 0 && soErr == 0) {
                    return fd;
                }
                ::close(fd);
                return -1;
            }
            if (pr < 0 && errno != EINTR) {
                ::close(fd);
                return -1;
            }
        }
        ::close(fd);
        return -1;
    };

    // Use Adenix DoH resolver when Secure DNS is active so ISP-blocked downloads work too!
    if (!IsNumericIpOrLocal(host) && SecureDnsProxy::Instance().IsRunning()) {
        auto ips = SecureDnsProxy::Instance().ResolveHostViaDoH(host);
        for (const auto& ip : ips) {
            if (stopA.load() || stopB.load()) return -1;
            struct sockaddr_in sin{};
            sin.sin_family = AF_INET;
            sin.sin_port = htons(port);
            if (::inet_pton(AF_INET, ip.c_str(), &sin.sin_addr) == 1) {
                int fd = tryConnectAddr(reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin), AF_INET, SOCK_STREAM, IPPROTO_TCP);
                if (fd >= 0) return fd;
            }
        }
    }

    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    if (::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        return -1;
    }

    int connectedFd = -1;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (stopA.load() || stopB.load()) break;
        connectedFd = tryConnectAddr(p->ai_addr, p->ai_addrlen, p->ai_family, p->ai_socktype, p->ai_protocol);
        if (connectedFd >= 0) break;
    }
    ::freeaddrinfo(res);
    return connectedFd;
}

class HttpTransport {
public:
    HttpTransport() = default;
    ~HttpTransport() { Close(); }

    HttpTransport(const HttpTransport&) = delete;
    HttpTransport& operator=(const HttpTransport&) = delete;

    bool Connect(const ParsedHttpUrl& u, const std::atomic<bool>& stopA, const std::atomic<bool>& stopB) {
        auto tryHandshake = [&](int sockFd) -> bool {
            fd_ = sockFd;
            if (!u.isHttps) return true;

            ctx_ = SSL_CTX_new(TLS_client_method());
            if (!ctx_) { Close(); return false; }
            SSL_CTX_set_default_verify_paths(ctx_);
            SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
            // OpenSSL 3.0+: many HTTP/1.1 servers close TCP on Connection:close without TLS close_notify
            SSL_CTX_set_options(ctx_, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif

            ssl_ = SSL_new(ctx_);
            if (!ssl_) { Close(); return false; }
            SSL_set_fd(ssl_, fd_);
            SSL_set_tlsext_host_name(ssl_, u.host.c_str());
            SSL_set1_host(ssl_, u.host.c_str());

            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
            while (std::chrono::steady_clock::now() < deadline) {
                if (stopA.load() || stopB.load()) { Close(); return false; }
                int rc = SSL_connect(ssl_);
                if (rc == 1) return true;
                int err = SSL_get_error(ssl_, rc);
                if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                    struct pollfd pfd{};
                    pfd.fd = fd_;
                    pfd.events = (err == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
                    ::poll(&pfd, 1, 150);
                    continue;
                }
                Close();
                return false;
            }
            Close();
            return false;
        };

        Close();
        // Fast path: direct TCP (with DoH IP resolution when SecureDnsProxy is running)
        int directFd = ConnectTcpSocket(u.host, u.port, 10, stopA, stopB);
        if (directFd >= 0 && tryHandshake(directFd)) {
            return true;
        }
        Close();

        // Anti-DPI fallback: if direct HTTPS handshake was reset by ISP SNI DPI,
        // tunnel through local SecureDnsProxy HTTP CONNECT (which fragments TLS ClientHello).
        if (u.isHttps && !IsNumericIpOrLocal(u.host) && SecureDnsProxy::Instance().IsRunning() &&
            !stopA.load() && !stopB.load()) {
            uint16_t proxyPort = SecureDnsProxy::Instance().GetPort();
            if (proxyPort > 0) {
                int pfd = ConnectTcpSocket("127.0.0.1", proxyPort, 6, stopA, stopB);
                if (pfd >= 0) {
                    std::string hostPort = (u.host.find(':') != std::string::npos)
                                               ? ("[" + u.host + "]:" + std::to_string(u.port))
                                               : (u.host + ":" + std::to_string(u.port));
                    std::string connReq = "CONNECT " + hostPort + " HTTP/1.1\r\nHost: " + hostPort + "\r\n\r\n";
                    fd_ = pfd;
                    bool sentOk = WriteAll(connReq.data(), connReq.size(), stopA, stopB);
                    std::string resp;
                    char tmp[512];
                    while (sentOk && resp.find("\r\n\r\n") == std::string::npos && resp.size() < 2048) {
                        ssize_t r = ReadSome(tmp, sizeof(tmp), stopA, stopB, 8);
                        if (r <= 0) { sentOk = false; break; }
                        resp.append(tmp, static_cast<size_t>(r));
                    }
                    if (sentOk && resp.find(" 200") != std::string::npos) {
                        int tunFd = fd_;
                        fd_ = -1; // hand ownership to tryHandshake without closing
                        if (tryHandshake(tunFd)) return true;
                    }
                    Close();
                }
            }
        }
        return false;
    }

    bool WriteAll(const char* data, size_t len, const std::atomic<bool>& stopA, const std::atomic<bool>& stopB) {
        size_t sent = 0;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (sent < len) {
            if (stopA.load() || stopB.load()) return false;
            if (std::chrono::steady_clock::now() >= deadline) return false;
            if (ssl_) {
                int n = SSL_write(ssl_, data + sent, static_cast<int>(len - sent));
                if (n > 0) {
                    sent += static_cast<size_t>(n);
                    continue;
                }
                int err = SSL_get_error(ssl_, n);
                if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                    struct pollfd pfd{};
                    pfd.fd = fd_;
                    pfd.events = (err == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
                    ::poll(&pfd, 1, 150);
                    continue;
                }
                return false;
            } else {
                ssize_t n = ::send(fd_, data + sent, len - sent, MSG_NOSIGNAL);
                if (n > 0) {
                    sent += static_cast<size_t>(n);
                    continue;
                }
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                    struct pollfd pfd{};
                    pfd.fd = fd_;
                    pfd.events = POLLOUT;
                    ::poll(&pfd, 1, 150);
                    continue;
                }
                return false;
            }
        }
        return true;
    }

    // Returns >0 bytes read, 0 on clean EOF, -1 on error/stop/timeout.
    ssize_t ReadSome(char* buf, size_t cap, const std::atomic<bool>& stopA, const std::atomic<bool>& stopB, int idleTimeoutSec = 20) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(idleTimeoutSec);
        while (std::chrono::steady_clock::now() < deadline) {
            if (stopA.load() || stopB.load()) return -1;
            if (ssl_) {
                int n = SSL_read(ssl_, buf, static_cast<int>(cap));
                if (n > 0) return n;
                int err = SSL_get_error(ssl_, n);
                if (err == SSL_ERROR_ZERO_RETURN) return 0;
                if (err == SSL_ERROR_SYSCALL && n == 0 && errno == 0) return 0;
                if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                    struct pollfd pfd{};
                    pfd.fd = fd_;
                    pfd.events = (err == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
                    ::poll(&pfd, 1, 150);
                    continue;
                }
                return -1;
            } else {
                ssize_t n = ::recv(fd_, buf, cap, 0);
                if (n >= 0) return n;
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    struct pollfd pfd{};
                    pfd.fd = fd_;
                    pfd.events = POLLIN;
                    ::poll(&pfd, 1, 150);
                    continue;
                }
                return -1;
            }
        }
        return -1;
    }

    void Close() {
        if (ssl_) {
            SSL_shutdown(ssl_);
            SSL_free(ssl_);
            ssl_ = nullptr;
        }
        if (ctx_) {
            SSL_CTX_free(ctx_);
            ctx_ = nullptr;
        }
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
    SSL_CTX* ctx_ = nullptr;
    SSL* ssl_ = nullptr;
};

struct HttpResponseHead {
    int statusCode = 0;
    std::unordered_map<std::string, std::string> headers; // lowercased keys
    std::string leftoverBody;
};

bool ReadHttpResponseHead(HttpTransport& transport, HttpResponseHead& out,
                          const std::atomic<bool>& stopA, const std::atomic<bool>& stopB) {
    std::string raw;
    raw.reserve(2048);
    char buf[4096];
    size_t headerEnd = std::string::npos;

    while (headerEnd == std::string::npos) {
        ssize_t n = transport.ReadSome(buf, sizeof(buf), stopA, stopB, 15);
        if (n <= 0) return false;
        raw.append(buf, static_cast<size_t>(n));
        headerEnd = raw.find("\r\n\r\n");
        if (raw.size() > 65536 && headerEnd == std::string::npos) return false;
    }

    std::string headBlock = raw.substr(0, headerEnd);
    out.leftoverBody = raw.substr(headerEnd + 4);
    out.headers.clear();
    out.statusCode = 0;

    std::istringstream iss(headBlock);
    std::string statusLine;
    if (!std::getline(iss, statusLine)) return false;
    // HTTP/1.1 206 Partial Content
    {
        std::istringstream sl(statusLine);
        std::string httpVer;
        sl >> httpVer >> out.statusCode;
    }
    if (out.statusCode <= 0) return false;

    std::string line;
    while (std::getline(iss, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = ToLowerAscii(TrimAscii(line.substr(0, colon)));
        std::string val = TrimAscii(line.substr(colon + 1));
        if (!key.empty()) out.headers[key] = val;
    }
    return true;
}

std::string BuildHttpRequest(const ParsedHttpUrl& u, const std::string& method,
                             const std::string& rangeHeader,
                             const std::string& ua, const std::string& referrer, const std::string& cookies) {
    std::ostringstream req;
    std::string hostHdr = (u.host.find(':') != std::string::npos) ? ("[" + u.host + "]") : u.host;
    bool defaultPort = (u.isHttps && u.port == 443) || (!u.isHttps && u.port == 80);
    if (!defaultPort) hostHdr += ":" + std::to_string(u.port);

    req << method << " " << u.path << " HTTP/1.1\r\n"
        << "Host: " << hostHdr << "\r\n"
        << "User-Agent: " << (ua.empty() ? "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/605.1.15 Adenix/1.3.39" : ua) << "\r\n"
        << "Accept: */*\r\n"
        << "Accept-Encoding: identity\r\n"
        << "Connection: close\r\n";
    if (!rangeHeader.empty()) req << "Range: " << rangeHeader << "\r\n";
    if (!referrer.empty()) req << "Referer: " << referrer << "\r\n";
    if (!cookies.empty()) req << "Cookie: " << cookies << "\r\n";
    req << "\r\n";
    return req.str();
}

bool PwriteAll(int fd, const char* data, size_t len, int64_t offset) {
    size_t written = 0;
    while (written < len) {
        ssize_t n = ::pwrite(fd, data + written, len - written, static_cast<off_t>(offset + static_cast<int64_t>(written)));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

int ChooseSegmentCount(int64_t totalBytes, int64_t minSplitBytes, int maxOverride) {
    if (totalBytes < minSplitBytes || totalBytes <= 0) return 1;
    int segs = 4;
    if (totalBytes >= 100LL * 1024 * 1024) segs = 8;
    else if (totalBytes >= 20LL * 1024 * 1024) segs = 6;
    if (maxOverride > 0) segs = std::clamp(maxOverride, 1, 16);
    if (static_cast<int64_t>(segs) > totalBytes) segs = static_cast<int>(totalBytes);
    return std::max(1, segs);
}

} // namespace

DownloadAcceleratorLinux& DownloadAcceleratorLinux::Instance() {
    static DownloadAcceleratorLinux inst;
    return inst;
}

DownloadAcceleratorLinux::~DownloadAcceleratorLinux() {
    Shutdown();
}

bool DownloadAcceleratorLinux::IsSupportedUrl(const std::wstring& url) {
    return url.rfind(L"http://", 0) == 0 || url.rfind(L"https://", 0) == 0;
}

uint64_t DownloadAcceleratorLinux::StartDownload(const AcceleratedDownloadRequest& req) {
    if (!IsSupportedUrl(req.url)) return 0;

    std::string urlUtf8 = platform::WideToUtf8(req.url);
    if (!ParseHttpUrl(urlUtf8).valid) return 0;

    auto& dm = DownloadManager::Instance();
    std::filesystem::path baseDir = req.targetDir.empty() ? dm.GetDefaultDownloadDir() : req.targetDir;
    std::error_code ec;
    std::filesystem::create_directories(baseDir, ec);

    std::wstring initName = req.suggestedFilename;
    if (initName.empty()) {
        initName = platform::Utf8ToWide(ExtractFilenameFromUrl(urlUtf8));
    }

    uint64_t dlId = dm.CreateDownload(req.url, initName, 0);
    std::filesystem::path dest = DownloadManager::SanitizeAndDeduplicate(baseDir, initName);
    dm.SetTargetPath(dlId, dest);

    auto job = std::make_shared<Job>();
    job->dlId = dlId;
    job->url = urlUtf8;
    job->finalUrl = urlUtf8;
    job->referrer = platform::WideToUtf8(req.referrer);
    job->cookies = platform::WideToUtf8(req.cookies);
    job->userAgent = platform::WideToUtf8(req.userAgent);
    job->suggestedFilename = req.suggestedFilename;
    job->targetDir = baseDir;
    job->finalPath = dest;
    job->partPath = std::filesystem::path(dest.string() + ".adenixpart");
    job->maxSegmentsOverride = req.maxSegments;
    job->minSplitBytes = req.minSplitBytes;
    job->onUpdated = req.onUpdated;
    job->onAuthFallback = req.onAuthFallback;

    {
        std::lock_guard<std::mutex> lock(jobsMutex_);
        jobs_[dlId] = job;
    }

    dm.SetOperationControls(
        dlId,
        [dlId]() { DownloadAcceleratorLinux::Instance().PauseDownload(dlId); },
        [dlId]() { DownloadAcceleratorLinux::Instance().ResumeDownload(dlId); },
        [dlId]() { DownloadAcceleratorLinux::Instance().CancelDownload(dlId); },
        nullptr);

    NotifyUpdated(job, true, false);

    {
        std::lock_guard<std::mutex> life(job->lifecycleMutex);
        LaunchCoordinatorLocked(job);
    }
    return dlId;
}

bool DownloadAcceleratorLinux::PauseDownload(uint64_t dlId) {
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> lock(jobsMutex_);
        auto it = jobs_.find(dlId);
        if (it == jobs_.end()) return false;
        job = it->second;
    }
    if (!job || job->cancelRequested.load()) return false;
    job->pauseRequested.store(true);
    return true;
}

bool DownloadAcceleratorLinux::ResumeDownload(uint64_t dlId) {
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> lock(jobsMutex_);
        auto it = jobs_.find(dlId);
        if (it == jobs_.end()) return false;
        job = it->second;
    }
    if (!job || job->cancelRequested.load()) return false;

    // If previous pause is still winding down, wait briefly before relaunching
    if (job->running.load()) {
        if (!job->pauseRequested.load()) return true; // already running normally
        WaitForIdle(dlId, 2500);
    }
    std::lock_guard<std::mutex> life(job->lifecycleMutex);
    if (job->running.load()) return false;
    if (job->coordinator.joinable()) job->coordinator.join();

    auto item = DownloadManager::Instance().GetDownload(dlId);
    if (!item || item->state != DownloadState::Paused) return false;
    if (!job->supportsRange) {
        // Non-range download cleanly restarts from byte 0 on Resume
        job->totalReceived.store(0);
        for (auto& s : job->segments) {
            if (s) { s->current.store(0); s->done.store(false); }
        }
    }

    job->pauseRequested.store(false);
    job->failed.store(false);
    DownloadManager::Instance().MarkResumed(dlId);
    NotifyUpdated(job, false, false);
    LaunchCoordinatorLocked(job);
    return true;
}

bool DownloadAcceleratorLinux::CancelDownload(uint64_t dlId) {
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> lock(jobsMutex_);
        auto it = jobs_.find(dlId);
        if (it == jobs_.end()) return false;
        job = it->second;
    }
    if (!job) return false;
    job->cancelRequested.store(true);
    job->pauseRequested.store(false);

    // If the job is currently paused (no coordinator running), clean up immediately
    std::lock_guard<std::mutex> life(job->lifecycleMutex);
    if (!job->running.load()) {
        if (job->coordinator.joinable()) job->coordinator.join();
        std::error_code ec;
        std::filesystem::remove(job->partPath, ec);
        DownloadManager::Instance().CancelDownload(dlId);
        NotifyUpdated(job, false, true);
    }
    return true;
}

int DownloadAcceleratorLinux::GetSegmentCount(uint64_t dlId) const {
    std::lock_guard<std::mutex> lock(jobsMutex_);
    auto it = jobs_.find(dlId);
    if (it == jobs_.end() || !it->second) return 1;
    return std::max(1, it->second->segmentCount);
}

bool DownloadAcceleratorLinux::WaitForIdle(uint64_t dlId, int timeoutMs) {
    std::shared_ptr<Job> job;
    {
        std::lock_guard<std::mutex> lock(jobsMutex_);
        auto it = jobs_.find(dlId);
        if (it == jobs_.end()) return true;
        job = it->second;
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (job->running.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!job->running.load()) {
        std::lock_guard<std::mutex> life(job->lifecycleMutex);
        if (job->coordinator.joinable()) job->coordinator.join();
        return true;
    }
    return false;
}

void DownloadAcceleratorLinux::Shutdown() {
    std::vector<std::shared_ptr<Job>> snapshot;
    {
        std::lock_guard<std::mutex> lock(jobsMutex_);
        for (auto& kv : jobs_) {
            if (kv.second) {
                kv.second->cancelRequested.store(true);
                snapshot.push_back(kv.second);
            }
        }
        jobs_.clear();
    }
    for (auto& job : snapshot) {
        std::lock_guard<std::mutex> life(job->lifecycleMutex);
        if (job->coordinator.joinable()) job->coordinator.join();
        std::error_code ec;
        if (job->cancelRequested.load() && std::filesystem::exists(job->partPath, ec)) {
            std::filesystem::remove(job->partPath, ec);
        }
    }
}

void DownloadAcceleratorLinux::LaunchCoordinatorLocked(const std::shared_ptr<Job>& job) {
    if (job->coordinator.joinable()) job->coordinator.join();
    job->running.store(true);
    job->coordinator = std::thread([this, job]() {
        RunJob(job);
    });
}

void DownloadAcceleratorLinux::NotifyUpdated(const std::shared_ptr<Job>& job, bool isNew, bool isCompleted) {
    if (job && job->onUpdated) {
        job->onUpdated(job->dlId, isNew, isCompleted);
    }
}

bool DownloadAcceleratorLinux::ProbeUrl(const std::shared_ptr<Job>& job) {
    std::string curUrl = job->url;
    for (int hop = 0; hop < 10; ++hop) {
        if (job->cancelRequested.load() || job->pauseRequested.load()) return false;
        ParsedHttpUrl parsed = ParseHttpUrl(curUrl);
        if (!parsed.valid) return false;

        HttpTransport transport;
        if (!transport.Connect(parsed, job->pauseRequested, job->cancelRequested)) {
            if (job->onAuthFallback && !job->cancelRequested.load() && !job->pauseRequested.load()) {
                job->authFallbackTriggered = true;
            }
            return false;
        }
        std::string req = BuildHttpRequest(parsed, "GET", "bytes=0-0", job->userAgent, job->referrer, job->cookies);
        if (!transport.WriteAll(req.data(), req.size(), job->pauseRequested, job->cancelRequested)) {
            if (job->onAuthFallback && !job->cancelRequested.load() && !job->pauseRequested.load()) {
                job->authFallbackTriggered = true;
            }
            return false;
        }

        HttpResponseHead head;
        if (!ReadHttpResponseHead(transport, head, job->pauseRequested, job->cancelRequested)) {
            if (job->onAuthFallback && !job->cancelRequested.load() && !job->pauseRequested.load()) {
                job->authFallbackTriggered = true;
            }
            return false;
        }
        transport.Close();

        if ((head.statusCode == 301 || head.statusCode == 302 || head.statusCode == 303 ||
             head.statusCode == 307 || head.statusCode == 308) &&
            head.headers.count("location")) {
            std::string next = ResolveRedirectUrl(curUrl, head.headers["location"]);
            if (next.empty()) return false;
            curUrl = next;
            continue;
        }

        // Some servers reject Range requests with 416 (e.g. empty 0-byte file)
        if (head.statusCode == 416) {
            job->finalUrl = curUrl;
            job->totalBytes = 0;
            job->supportsRange = false;
            job->probed = true;
            return true;
        }
        // Any HTTP error (400/401/403/404/405/429/5xx — e.g. cookie-gated, Cloudflare, one-time token)
        // seamlessly falls back to browser's native WebKitGTK download with full cookies & HTTP/2!
        if (head.statusCode < 200 || head.statusCode >= 300) {
            if (job->onAuthFallback) {
                job->authFallbackTriggered = true;
            }
            return false;
        }

        // Detect login wall / Cloudflare HTML challenge returned instead of a binary file
        if (job->onAuthFallback && head.headers.count("content-type")) {
            std::string ct = ToLowerAscii(head.headers["content-type"]);
            if (ct.find("text/html") != std::string::npos) {
                std::string ext = ToLowerAscii(job->finalPath.extension().string());
                bool expectingHtml = (ext == ".html" || ext == ".htm" || ext == ".xhtml" || ext == ".mhtml");
                if (!expectingHtml && !job->suggestedFilename.empty()) {
                    job->authFallbackTriggered = true;
                    return false;
                }
            }
        }

        job->finalUrl = curUrl;

        // Refine filename from Content-Disposition or redirected URL if suggested filename was empty/generic
        std::string cdName;
        if (head.headers.count("content-disposition")) {
            cdName = ExtractFilenameFromContentDisposition(head.headers["content-disposition"]);
        }
        bool wasGeneric = job->suggestedFilename.empty() || job->suggestedFilename == L"download";
        std::string betterName = !cdName.empty() ? cdName : (wasGeneric ? ExtractFilenameFromUrl(curUrl) : "");
        if (!betterName.empty() && betterName != "download") {
            std::filesystem::path refined = DownloadManager::SanitizeAndDeduplicate(
                job->targetDir, platform::Utf8ToWide(betterName));
            if (refined != job->finalPath) {
                job->finalPath = refined;
                job->partPath = std::filesystem::path(refined.string() + ".adenixpart");
                DownloadManager::Instance().SetTargetPath(job->dlId, refined);
            }
        }

        if (head.statusCode == 206) {
            job->supportsRange = true;
            auto it = head.headers.find("content-range");
            if (it != head.headers.end()) {
                // Format: bytes 0-0/123456
                size_t slash = it->second.rfind('/');
                if (slash != std::string::npos) {
                    std::string totalStr = TrimAscii(it->second.substr(slash + 1));
                    if (totalStr != "*") {
                        try { job->totalBytes = std::stoll(totalStr); } catch (...) {}
                    }
                }
            }
        } else {
            // 200 OK
            auto clIt = head.headers.find("content-length");
            if (clIt != head.headers.end()) {
                try { job->totalBytes = std::stoll(clIt->second); } catch (...) {}
            }
            auto arIt = head.headers.find("accept-ranges");
            if (arIt != head.headers.end() && ToLowerAscii(arIt->second).find("bytes") != std::string::npos &&
                job->totalBytes > 0) {
                job->supportsRange = true;
            } else {
                job->supportsRange = false;
            }
        }

        job->probed = true;
        return true;
    }
    return false;
}

bool DownloadAcceleratorLinux::DownloadSegment(const std::shared_ptr<Job>& job, int fd, size_t segIdx) {
    Segment* seg = job->segments[segIdx].get();
    if (!seg || seg->done.load()) return true;

    const int maxAttempts = 3;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (job->pauseRequested.load() || job->cancelRequested.load() || job->failed.load()) {
            return false;
        }
        if (attempt > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(350 * attempt));
            if (job->pauseRequested.load() || job->cancelRequested.load() || job->failed.load()) {
                return false;
            }
        }

        std::string curUrl = job->finalUrl;
        HttpTransport transport;
        HttpResponseHead head;
        bool gotResponse = false;

        for (int hop = 0; hop < 6; ++hop) {
            ParsedHttpUrl parsed = ParseHttpUrl(curUrl);
            if (!parsed.valid) break;
            if (!transport.Connect(parsed, job->pauseRequested, job->cancelRequested)) break;

            int64_t curPos = seg->current.load();
            std::string rangeHdr;
            if (job->supportsRange && seg->end >= curPos) {
                rangeHdr = "bytes=" + std::to_string(curPos) + "-" + std::to_string(seg->end);
            }

            std::string req = BuildHttpRequest(parsed, "GET", rangeHdr, job->userAgent, job->referrer, job->cookies);
            if (!transport.WriteAll(req.data(), req.size(), job->pauseRequested, job->cancelRequested)) break;

            if (!ReadHttpResponseHead(transport, head, job->pauseRequested, job->cancelRequested)) break;

            if ((head.statusCode == 301 || head.statusCode == 302 || head.statusCode == 303 ||
                 head.statusCode == 307 || head.statusCode == 308) &&
                head.headers.count("location")) {
                transport.Close();
                curUrl = ResolveRedirectUrl(curUrl, head.headers["location"]);
                if (curUrl.empty()) break;
                continue;
            }
            gotResponse = true;
            break;
        }

        if (!gotResponse) continue;

        if (job->supportsRange) {
            if (head.statusCode != 206) {
                // If single-stream and server replied 200 starting from 0, allow it cleanly
                if (job->segmentCount == 1 && head.statusCode == 200 && seg->current.load() == 0) {
                    job->supportsRange = false;
                } else {
                    continue;
                }
            }
        } else if (head.statusCode != 200 && head.statusCode != 206) {
            continue;
        }

        bool isChunked = head.headers.count("transfer-encoding") &&
                         ToLowerAscii(head.headers["transfer-encoding"]).find("chunked") != std::string::npos;

        int64_t writeOffset = seg->current.load();
        int64_t endOffset = seg->end; // inclusive, or -1 if unknown

        auto writeChunk = [&](const char* ptr, size_t n) -> bool {
            if (n == 0) return true;
            size_t toWrite = n;
            if (endOffset >= 0) {
                int64_t remaining = (endOffset - writeOffset) + 1;
                if (remaining <= 0) return true;
                if (static_cast<int64_t>(toWrite) > remaining) {
                    toWrite = static_cast<size_t>(remaining);
                }
            }
            if (!PwriteAll(fd, ptr, toWrite, writeOffset)) return false;
            writeOffset += static_cast<int64_t>(toWrite);
            seg->current.store(writeOffset);
            job->totalReceived.fetch_add(static_cast<int64_t>(toWrite));
            return true;
        };

        bool ioOk = true;
        if (isChunked) {
            // Decode HTTP/1.1 Transfer-Encoding: chunked for unknown-size single-stream responses
            std::string buf = std::move(head.leftoverBody);
            char tmp[32768];
            bool finishedChunks = false;

            auto ensureBytes = [&](size_t need) -> bool {
                while (buf.size() < need) {
                    if (job->pauseRequested.load() || job->cancelRequested.load() || job->failed.load()) return false;
                    ssize_t r = transport.ReadSome(tmp, sizeof(tmp), job->pauseRequested, job->cancelRequested);
                    if (r <= 0) return false;
                    buf.append(tmp, static_cast<size_t>(r));
                }
                return true;
            };

            while (!finishedChunks) {
                size_t crlf = buf.find("\r\n");
                while (crlf == std::string::npos) {
                    if (job->pauseRequested.load() || job->cancelRequested.load() || job->failed.load()) { ioOk = false; break; }
                    ssize_t r = transport.ReadSome(tmp, sizeof(tmp), job->pauseRequested, job->cancelRequested);
                    if (r <= 0) { ioOk = false; break; }
                    buf.append(tmp, static_cast<size_t>(r));
                    crlf = buf.find("\r\n");
                }
                if (!ioOk) break;
                std::string sizeHex = buf.substr(0, crlf);
                size_t semi = sizeHex.find(';');
                if (semi != std::string::npos) sizeHex.resize(semi);
                size_t chunkLen = 0;
                try { chunkLen = std::stoull(TrimAscii(sizeHex), nullptr, 16); }
                catch (...) { ioOk = false; break; }
                buf.erase(0, crlf + 2);
                if (chunkLen == 0) {
                    finishedChunks = true;
                    break;
                }
                if (!ensureBytes(chunkLen + 2)) { ioOk = false; break; }
                if (!writeChunk(buf.data(), chunkLen)) { ioOk = false; break; }
                buf.erase(0, chunkLen + 2);
            }
        } else {
            if (!head.leftoverBody.empty()) {
                if (!writeChunk(head.leftoverBody.data(), head.leftoverBody.size())) {
                    ioOk = false;
                }
            }
            char buf[65536];
            while (ioOk) {
                if (endOffset >= 0 && writeOffset > endOffset) break;
                if (job->pauseRequested.load() || job->cancelRequested.load() || job->failed.load()) {
                    ioOk = false;
                    break;
                }
                ssize_t r = transport.ReadSome(buf, sizeof(buf), job->pauseRequested, job->cancelRequested);
                if (r > 0) {
                    if (!writeChunk(buf, static_cast<size_t>(r))) {
                        ioOk = false;
                        break;
                    }
                } else if (r == 0) {
                    // Clean EOF
                    break;
                } else {
                    ioOk = false;
                    break;
                }
            }
        }

        transport.Close();

        if (job->pauseRequested.load() || job->cancelRequested.load()) {
            return false;
        }

        bool reachedEnd = (endOffset < 0) ? ioOk : (writeOffset > endOffset);
        if (ioOk && reachedEnd) {
            seg->done.store(true);
            return true;
        }
        // Otherwise retry from updated seg->current if supportsRange (or restart from 0 if not)
        if (!job->supportsRange) {
            int64_t prev = seg->current.exchange(0);
            job->totalReceived.fetch_sub(prev);
        }
    }

    job->failed.store(true);
    return false;
}

void DownloadAcceleratorLinux::RunJob(const std::shared_ptr<Job>& job) {
    struct RunningGuard {
        std::shared_ptr<Job> j;
        ~RunningGuard() { j->running.store(false); }
    } guard{job};

    if (!job->probed) {
        if (!ProbeUrl(job)) {
            if (job->authFallbackTriggered && job->onAuthFallback) {
                DownloadManager::Instance().RemoveDownload(job->dlId);
                NotifyUpdated(job, false, false);
                job->onAuthFallback(job->dlId, platform::Utf8ToWide(job->url));
                return;
            }
            if (job->cancelRequested.load()) {
                DownloadManager::Instance().CancelDownload(job->dlId);
            } else if (job->pauseRequested.load()) {
                DownloadManager::Instance().MarkPaused(job->dlId, false);
            } else {
                DownloadManager::Instance().MarkFailed(job->dlId);
            }
            NotifyUpdated(job, false, true);
            return;
        }

        // Partition segments on initial run
        if (job->supportsRange && job->totalBytes > 0) {
            job->segmentCount = ChooseSegmentCount(job->totalBytes, job->minSplitBytes, job->maxSegmentsOverride);
            job->segments.clear();
            int64_t baseChunk = job->totalBytes / job->segmentCount;
            int64_t pos = 0;
            for (int i = 0; i < job->segmentCount; ++i) {
                auto seg = std::make_unique<Segment>();
                seg->start = pos;
                seg->end = (i == job->segmentCount - 1) ? (job->totalBytes - 1) : (pos + baseChunk - 1);
                seg->current.store(seg->start);
                seg->done.store(false);
                pos = seg->end + 1;
                job->segments.push_back(std::move(seg));
            }
        } else {
            job->segmentCount = 1;
            job->segments.clear();
            auto seg = std::make_unique<Segment>();
            seg->start = 0;
            seg->end = (job->totalBytes > 0) ? (job->totalBytes - 1) : -1;
            seg->current.store(0);
            seg->done.store(job->totalBytes == 0);
            job->segments.push_back(std::move(seg));
        }

        DownloadManager::Instance().SetActiveSegments(job->dlId, job->segmentCount, job->supportsRange);
        DownloadManager::Instance().UpdateProgress(job->dlId, 0, std::max<int64_t>(0, job->totalBytes));
        NotifyUpdated(job, false, false);
    }

    int openFlags = O_RDWR | O_CREAT;
    int fd = ::open(job->partPath.c_str(), openFlags, 0644);
    if (fd < 0) {
        DownloadManager::Instance().MarkFailed(job->dlId);
        NotifyUpdated(job, false, true);
        return;
    }

    if (job->totalBytes > 0 && job->totalReceived.load() == 0) {
        if (::ftruncate(fd, static_cast<off_t>(job->totalBytes)) != 0) {
            // Non-fatal on filesystems that dislike sparse ftruncate; pwrite will extend automatically
        }
    }

    // Launch worker threads for all unfinished segments
    std::atomic<int> activeWorkers{0};
    std::vector<std::thread> workers;
    workers.reserve(job->segments.size());
    for (size_t i = 0; i < job->segments.size(); ++i) {
        if (job->segments[i]->done.load()) continue;
        activeWorkers.fetch_add(1);
        workers.emplace_back([this, job, fd, i, &activeWorkers]() {
            DownloadSegment(job, fd, i);
            activeWorkers.fetch_sub(1);
        });
    }

    // Periodic progress ticker (~150ms) while workers are downloading
    while (activeWorkers.load() > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        int64_t rec = job->totalReceived.load();
        int64_t tot = std::max<int64_t>(0, job->totalBytes);
        DownloadManager::Instance().UpdateProgress(job->dlId, rec, tot);
        NotifyUpdated(job, false, false);
    }

    for (auto& w : workers) {
        if (w.joinable()) w.join();
    }
    ::close(fd);

    // Finalize outcome
    if (job->cancelRequested.load()) {
        std::error_code ec;
        std::filesystem::remove(job->partPath, ec);
        DownloadManager::Instance().CancelDownload(job->dlId);
        NotifyUpdated(job, false, true);
        return;
    }

    if (job->pauseRequested.load()) {
        int64_t rec = job->totalReceived.load();
        int64_t tot = std::max<int64_t>(0, job->totalBytes);
        DownloadManager::Instance().UpdateProgress(job->dlId, rec, tot);
        DownloadManager::Instance().MarkPaused(job->dlId, job->supportsRange);
        NotifyUpdated(job, false, false);
        return;
    }

    bool allDone = !job->failed.load();
    for (const auto& s : job->segments) {
        if (!s->done.load()) { allDone = false; break; }
    }

    if (allDone) {
        std::error_code ec;
        std::filesystem::rename(job->partPath, job->finalPath, ec);
        if (ec) {
            // Cross-device fallback
            std::filesystem::copy_file(job->partPath, job->finalPath, std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec) std::filesystem::remove(job->partPath, ec);
        }
        if (!ec) {
            int64_t finalBytes = (job->totalBytes >= 0) ? job->totalBytes : job->totalReceived.load();
            DownloadManager::Instance().UpdateProgress(job->dlId, finalBytes, finalBytes);
            DownloadManager::Instance().MarkCompleted(job->dlId);
            NotifyUpdated(job, false, true);
            return;
        }
    }

    // Failed
    std::error_code ec;
    std::filesystem::remove(job->partPath, ec);
    DownloadManager::Instance().MarkFailed(job->dlId);
    NotifyUpdated(job, false, true);
}

} // namespace adenix

#endif // !_WIN32
