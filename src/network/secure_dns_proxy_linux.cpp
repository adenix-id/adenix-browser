#ifndef _WIN32

#include "secure_dns_proxy_linux.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <sstream>

namespace adenix {

namespace {

struct DohProviderSpec {
    const char* primaryIp;
    const char* secondaryIp;
    const char* sniHost;
    const char* pathPrefix; // domain appended directly
};

// Exact parity with Windows DNS_PROVIDERS[] in src/shell/main_window.cpp
constexpr DohProviderSpec kDohProviders[4] = {
    {"1.1.1.1", "1.0.0.1", "cloudflare-dns.com", "/dns-query?type=A&name="},
    {"8.8.8.8", "8.8.4.4", "dns.google", "/resolve?type=A&name="},
    {"94.140.14.14", "94.140.15.15", "dns.adguard-dns.com", "/resolve?type=A&name="},
    {"9.9.9.9", "149.112.112.112", "dns.quad9.net", "/dns-query?type=A&name="}
};

constexpr int kMaxConcurrentTunnels = 128;

int64_t NowEpochSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool IsIpLiteral(const std::string& host) {
    struct in_addr a4{};
    if (::inet_pton(AF_INET, host.c_str(), &a4) == 1) return true;
    struct in6_addr a6{};
    if (::inet_pton(AF_INET6, host.c_str(), &a6) == 1) return true;
    return false;
}

bool IsLocalOrLanHost(const std::string& lowerHost) {
    if (lowerHost.empty() || lowerHost == "localhost" || lowerHost == "::1" ||
        lowerHost.find('.') == std::string::npos) {
        return true;
    }
    auto endsWith = [&](const char* suffix) {
        size_t sl = std::strlen(suffix);
        return lowerHost.size() >= sl &&
               lowerHost.compare(lowerHost.size() - sl, sl, suffix) == 0;
    };
    return endsWith(".local") || endsWith(".localhost") || endsWith(".lan") || endsWith(".home");
}

bool IsValidDomainChars(const std::string& host) {
    if (host.empty() || host.size() > 253) return false;
    for (unsigned char c : host) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_')) {
            return false;
        }
    }
    return true;
}

std::string DecodeChunkedBody(const std::string& raw) {
    std::string out;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) break;
        std::string sizeHex = raw.substr(pos, lineEnd - pos);
        size_t semi = sizeHex.find(';');
        if (semi != std::string::npos) sizeHex.resize(semi);
        size_t chunkLen = 0;
        try {
            chunkLen = std::stoul(sizeHex, nullptr, 16);
        } catch (...) {
            break;
        }
        pos = lineEnd + 2;
        if (chunkLen == 0) break;
        if (pos + chunkLen > raw.size()) {
            out.append(raw.data() + pos, raw.size() - pos);
            break;
        }
        out.append(raw.data() + pos, chunkLen);
        pos += chunkLen;
        if (pos + 2 <= raw.size() && raw[pos] == '\r' && raw[pos + 1] == '\n') {
            pos += 2;
        }
    }
    return out;
}

bool SendAll(int fd, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

int ConnectTcpWithTimeout(const struct sockaddr* addr, socklen_t addrLen, int timeoutMs) {
    int fd = ::socket(addr->sa_family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;

    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc = ::connect(fd, addr, addrLen);
    if (rc != 0 && errno != EINPROGRESS) {
        ::close(fd);
        return -1;
    }

    if (rc != 0) {
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int pr = ::poll(&pfd, 1, timeoutMs);
        if (pr <= 0) {
            ::close(fd);
            return -1;
        }
        int soErr = -1;
        socklen_t errLen = sizeof(soErr);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &errLen) != 0 || soErr != 0) {
            ::close(fd);
            return -1;
        }
    }

    if (flags >= 0) ::fcntl(fd, F_SETFL, flags);
    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

int ConnectIpV4(const std::string& ip, uint16_t port, int timeoutMs) {
    struct sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    if (::inet_pton(AF_INET, ip.c_str(), &sa.sin_addr) != 1) return -1;
    return ConnectTcpWithTimeout(reinterpret_cast<const struct sockaddr*>(&sa), sizeof(sa), timeoutMs);
}

int ConnectIpV6(const std::string& ip, uint16_t port, int timeoutMs) {
    struct sockaddr_in6 sa{};
    sa.sin6_family = AF_INET6;
    sa.sin6_port = htons(port);
    if (::inet_pton(AF_INET6, ip.c_str(), &sa.sin6_addr) != 1) return -1;
    return ConnectTcpWithTimeout(reinterpret_cast<const struct sockaddr*>(&sa), sizeof(sa), timeoutMs);
}

// Parse JSON DoH response Answer array for A records (type == 1) and minimum TTL.
void ParseDohJsonAnswers(const std::string& body, std::vector<std::string>& outIps, int& outTtl) {
    outTtl = 180;
    size_t ansPos = body.find("\"Answer\"");
    if (ansPos == std::string::npos) return;
    size_t arrStart = body.find('[', ansPos);
    if (arrStart == std::string::npos) return;

    size_t pos = arrStart + 1;
    int depth = 1;
    while (pos < body.size() && depth > 0) {
        if (body[pos] == '[') {
            ++depth;
            ++pos;
            continue;
        }
        if (body[pos] == ']') {
            --depth;
            ++pos;
            continue;
        }
        if (body[pos] == '{') {
            size_t objStart = pos;
            int odepth = 1;
            bool inStr = false, esc = false;
            ++pos;
            while (pos < body.size() && odepth > 0) {
                char c = body[pos++];
                if (esc) { esc = false; continue; }
                if (c == '\\' && inStr) { esc = true; continue; }
                if (c == '"') { inStr = !inStr; continue; }
                if (!inStr) {
                    if (c == '{') ++odepth;
                    else if (c == '}') --odepth;
                }
            }
            std::string obj = body.substr(objStart, pos - objStart);

            // Check "type":1 (A record)
            auto extractInt = [&](const char* key, int defVal) -> int {
                size_t k = obj.find(key);
                if (k == std::string::npos) return defVal;
                size_t col = obj.find(':', k + std::strlen(key));
                if (col == std::string::npos) return defVal;
                ++col;
                while (col < obj.size() && (obj[col] == ' ' || obj[col] == '\t')) ++col;
                try { return std::stoi(obj.substr(col)); } catch (...) { return defVal; }
            };
            auto extractStr = [&](const char* key) -> std::string {
                size_t k = obj.find(key);
                if (k == std::string::npos) return "";
                size_t col = obj.find(':', k + std::strlen(key));
                if (col == std::string::npos) return "";
                size_t q1 = obj.find('"', col + 1);
                if (q1 == std::string::npos) return "";
                size_t q2 = obj.find('"', q1 + 1);
                if (q2 == std::string::npos) return "";
                return obj.substr(q1 + 1, q2 - q1 - 1);
            };

            int recType = extractInt("\"type\"", 0);
            if (recType == 1) {
                std::string ip = extractStr("\"data\"");
                struct in_addr a4{};
                if (!ip.empty() && ::inet_pton(AF_INET, ip.c_str(), &a4) == 1) {
                    // Reject null/loopback spoofed answers
                    if (ip != "0.0.0.0" && ip.rfind("127.", 0) != 0) {
                        if (std::find(outIps.begin(), outIps.end(), ip) == outIps.end()) {
                            outIps.push_back(ip);
                        }
                        int ttl = extractInt("\"TTL\"", 180);
                        if (ttl > 0 && ttl < outTtl) outTtl = ttl;
                    }
                }
            }
            continue;
        }
        ++pos;
    }
    outTtl = std::clamp(outTtl, 60, 600);
}

bool ParseHostPort(const std::string& authority, uint16_t defaultPort, std::string& outHost, uint16_t& outPort) {
    outHost.clear();
    outPort = defaultPort;
    if (authority.empty()) return false;

    if (authority.front() == '[') {
        size_t rb = authority.find(']');
        if (rb == std::string::npos) return false;
        outHost = authority.substr(1, rb - 1);
        if (rb + 1 < authority.size() && authority[rb + 1] == ':') {
            try {
                int p = std::stoi(authority.substr(rb + 2));
                if (p > 0 && p <= 65535) outPort = static_cast<uint16_t>(p);
            } catch (...) {
                return false;
            }
        }
        return !outHost.empty();
    }

    size_t col = authority.rfind(':');
    if (col != std::string::npos && authority.find(':') == col) {
        outHost = authority.substr(0, col);
        try {
            int p = std::stoi(authority.substr(col + 1));
            if (p > 0 && p <= 65535) outPort = static_cast<uint16_t>(p);
            else return false;
        } catch (...) {
            return false;
        }
    } else {
        outHost = authority;
    }
    return !outHost.empty();
}

void RelayBidirectional(int clientFd, int upstreamFd, bool fragmentFirstClientHello, const std::atomic<bool>& running) {
    bool sentFirstClientPacket = false;
    char buf[16384];
    struct pollfd pfds[2]{};
    pfds[0].fd = clientFd;
    pfds[0].events = POLLIN;
    pfds[1].fd = upstreamFd;
    pfds[1].events = POLLIN;

    while (running.load()) {
        int rc = ::poll(pfds, 2, 120000);
        if (rc <= 0) {
            if (rc < 0 && errno == EINTR) continue;
            break;
        }

        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = ::recv(clientFd, buf, sizeof(buf), 0);
            if (n <= 0) break;

            if (fragmentFirstClientHello && !sentFirstClientPacket) {
                sentFirstClientPacket = true;
                // Detect TLS ClientHello handshake record (0x16 0x03 ...).
                // Splitting the first TCP write across two TCP segments with TCP_NODELAY
                // keeps the TLS record 100% RFC-identical while preventing single-packet SNI DPI blocks.
                if (n > 12 && static_cast<unsigned char>(buf[0]) == 0x16 &&
                    static_cast<unsigned char>(buf[1]) == 0x03) {
                    size_t split = 5;
                    if (!SendAll(upstreamFd, buf, split)) break;
                    ::usleep(400);
                    if (!SendAll(upstreamFd, buf + split, static_cast<size_t>(n) - split)) break;
                } else {
                    if (!SendAll(upstreamFd, buf, static_cast<size_t>(n))) break;
                }
            } else {
                if (!SendAll(upstreamFd, buf, static_cast<size_t>(n))) break;
            }
        }

        if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = ::recv(upstreamFd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            if (!SendAll(clientFd, buf, static_cast<size_t>(n))) break;
        }
    }
}

} // namespace

SecureDnsProxy& SecureDnsProxy::Instance() {
    static SecureDnsProxy instance;
    return instance;
}

SecureDnsProxy::~SecureDnsProxy() {
    Stop();
}

bool SecureDnsProxy::Start(int providerIndex) {
    providerIndex_.store(std::clamp(providerIndex, 0, 3));
    if (running_.load() && port_.load() > 0) {
        return true;
    }

    int fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return false;

    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0; // ephemeral free port

    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(fd, 128) != 0) {
        ::close(fd);
        return false;
    }

    struct sockaddr_in bound{};
    socklen_t boundLen = sizeof(bound);
    if (::getsockname(fd, reinterpret_cast<struct sockaddr*>(&bound), &boundLen) != 0) {
        ::close(fd);
        return false;
    }

    listenFd_ = fd;
    port_.store(ntohs(bound.sin_port));
    running_.store(true);
    acceptThread_ = std::thread(&SecureDnsProxy::AcceptLoop, this);
    return true;
}

void SecureDnsProxy::Stop() {
    if (!running_.exchange(false)) return;
    if (listenFd_ >= 0) {
        ::shutdown(listenFd_, SHUT_RDWR);
        ::close(listenFd_);
        listenFd_ = -1;
    }
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    port_.store(0);
}

std::string SecureDnsProxy::GetProxyUri() const {
    uint16_t p = port_.load();
    if (!running_.load() || p == 0) return "";
    return "http://127.0.0.1:" + std::to_string(p);
}

void SecureDnsProxy::SetProvider(int providerIndex) {
    int clamped = std::clamp(providerIndex, 0, 3);
    if (providerIndex_.exchange(clamped) != clamped) {
        ClearCache();
    }
}

void SecureDnsProxy::ClearCache() {
    std::lock_guard<std::mutex> lock(cacheMutex_);
    dnsCache_.clear();
}

std::vector<std::string> SecureDnsProxy::QueryDoHServer(const std::string& serverIp,
                                                        const std::string& sniHost,
                                                        const std::string& pathPrefix,
                                                        const std::string& domain,
                                                        int& outTtl) {
    std::vector<std::string> ips;
    int sock = ConnectIpV4(serverIp, 443, 3500);
    if (sock < 0) return ips;

    timeval tv{4, 0};
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
        ::close(sock);
        return ips;
    }
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);

    SSL* ssl = SSL_new(ctx);
    SSL_set_fd(ssl, sock);
    SSL_set_tlsext_host_name(ssl, sniHost.c_str());
    SSL_set1_host(ssl, sniHost.c_str());

    if (SSL_connect(ssl) != 1 || SSL_get_verify_result(ssl) != X509_V_OK) {
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        ::close(sock);
        return ips;
    }

    std::ostringstream req;
    req << "GET " << pathPrefix << domain << " HTTP/1.1\r\n"
        << "Host: " << sniHost << "\r\n"
        << "Accept: application/dns-json\r\n"
        << "Connection: close\r\n\r\n";
    std::string reqStr = req.str();

    bool writeOk = true;
    size_t totalWritten = 0;
    while (totalWritten < reqStr.size()) {
        int n = SSL_write(ssl, reqStr.data() + totalWritten,
                          static_cast<int>(reqStr.size() - totalWritten));
        if (n <= 0) {
            writeOk = false;
            break;
        }
        totalWritten += static_cast<size_t>(n);
    }

    std::string rawResp;
    if (writeOk) {
        char buf[4096];
        while (rawResp.size() < 65536) {
            int n = SSL_read(ssl, buf, sizeof(buf));
            if (n <= 0) break;
            rawResp.append(buf, static_cast<size_t>(n));
        }
    }

    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ::close(sock);

    size_t hdrEnd = rawResp.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) return ips;

    std::string headers = ToLowerAscii(rawResp.substr(0, hdrEnd));
    std::string body = rawResp.substr(hdrEnd + 4);
    if (headers.find("transfer-encoding: chunked") != std::string::npos) {
        body = DecodeChunkedBody(body);
    }

    ParseDohJsonAnswers(body, ips, outTtl);
    return ips;
}

std::vector<std::string> SecureDnsProxy::ResolveHostViaDoH(const std::string& host) {
    if (IsIpLiteral(host)) return {host};

    std::string lower = ToLowerAscii(host);
    if (IsLocalOrLanHost(lower) || !IsValidDomainChars(lower)) {
        return {};
    }

    int64_t now = NowEpochSec();
    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        auto it = dnsCache_.find(lower);
        if (it != dnsCache_.end() && it->second.expiresAtEpoch > now && !it->second.ips.empty()) {
            return it->second.ips;
        }
    }

    int pIdx = std::clamp(providerIndex_.load(), 0, 3);
    const auto& spec = kDohProviders[pIdx];
    int ttl = 180;

    std::vector<std::string> ips = QueryDoHServer(spec.primaryIp, spec.sniHost, spec.pathPrefix, lower, ttl);
    if (ips.empty() && spec.secondaryIp && *spec.secondaryIp) {
        ips = QueryDoHServer(spec.secondaryIp, spec.sniHost, spec.pathPrefix, lower, ttl);
    }
    // Cross-provider fallback if selected DoH server is temporarily unreachable
    if (ips.empty()) {
        int fbIdx = (pIdx == 0) ? 1 : 0;
        const auto& fb = kDohProviders[fbIdx];
        ips = QueryDoHServer(fb.primaryIp, fb.sniHost, fb.pathPrefix, lower, ttl);
    }

    if (!ips.empty()) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (dnsCache_.size() > 2048) {
            dnsCache_.clear();
        }
        dnsCache_[lower] = CacheEntry{ips, NowEpochSec() + ttl};
    }
    return ips;
}

int SecureDnsProxy::ConnectUpstream(const std::string& host, uint16_t port) {
    // 1. Direct IP literal
    if (IsIpLiteral(host)) {
        if (host.find(':') != std::string::npos) return ConnectIpV6(host, port, 6000);
        return ConnectIpV4(host, port, 6000);
    }

    // 2. Encrypted DoH resolution (bypasses ISP DNS poisoning)
    std::vector<std::string> dohIps = ResolveHostViaDoH(host);
    for (size_t i = 0; i < dohIps.size() && i < 3; ++i) {
        int fd = ConnectIpV4(dohIps[i], port, 6000);
        if (fd >= 0) return fd;
    }

    // 3. Fallback to OS resolver for LAN / localhost / offline / AAAA-only hosts
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    std::string portStr = std::to_string(port);
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        return -1;
    }
    int fd = -1;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        fd = ConnectTcpWithTimeout(p->ai_addr, p->ai_addrlen, 6000);
        if (fd >= 0) break;
    }
    ::freeaddrinfo(res);
    return fd;
}

void SecureDnsProxy::AcceptLoop() {
    while (running_.load()) {
        struct pollfd pfd{};
        pfd.fd = listenFd_;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, 200);
        if (pr <= 0) continue;

        struct sockaddr_in clientAddr{};
        socklen_t clientLen = sizeof(clientAddr);
        int clientFd = ::accept(listenFd_, reinterpret_cast<struct sockaddr*>(&clientAddr), &clientLen);
        if (clientFd < 0) continue;

        // Only accept loopback connections
        if (ntohl(clientAddr.sin_addr.s_addr) != INADDR_LOOPBACK) {
            ::close(clientFd);
            continue;
        }

        if (activeWorkers_.load() >= kMaxConcurrentTunnels) {
            ::close(clientFd);
            continue;
        }

        int one = 1;
        ::setsockopt(clientFd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        activeWorkers_.fetch_add(1);
        std::thread([this, clientFd]() {
            HandleClient(clientFd);
            ::close(clientFd);
            activeWorkers_.fetch_sub(1);
        }).detach();
    }
}

void SecureDnsProxy::HandleClient(int clientFd) {
    timeval tv{10, 0};
    ::setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string req;
    req.reserve(1024);
    char buf[4096];
    size_t hdrEnd = std::string::npos;

    while (req.size() < 32768) {
        ssize_t n = ::recv(clientFd, buf, sizeof(buf), 0);
        if (n <= 0) return;
        req.append(buf, static_cast<size_t>(n));
        hdrEnd = req.find("\r\n\r\n");
        if (hdrEnd != std::string::npos) break;
    }
    if (hdrEnd == std::string::npos) return;

    size_t firstLineEnd = req.find("\r\n");
    if (firstLineEnd == std::string::npos) return;
    std::string reqLine = req.substr(0, firstLineEnd);

    std::istringstream iss(reqLine);
    std::string method, target, version;
    if (!(iss >> method >> target >> version)) return;

    // Clear short handshake timeout before long-lived relay
    timeval zeroTv{0, 0};
    ::setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &zeroTv, sizeof(zeroTv));
    ::setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &zeroTv, sizeof(zeroTv));

    if (method == "CONNECT") {
        std::string host;
        uint16_t port = 443;
        if (!ParseHostPort(target, 443, host, port)) {
            const char* bad = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
            SendAll(clientFd, bad, std::strlen(bad));
            return;
        }

        int upstreamFd = ConnectUpstream(host, port);
        if (upstreamFd < 0) {
            const char* fail = "HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\n\r\n";
            SendAll(clientFd, fail, std::strlen(fail));
            return;
        }

        const char* okResp = "HTTP/1.1 200 Connection Established\r\n\r\n";
        if (!SendAll(clientFd, okResp, std::strlen(okResp))) {
            ::close(upstreamFd);
            return;
        }

        // Forward any pipelined bytes sent immediately after CONNECT headers
        size_t extraStart = hdrEnd + 4;
        if (extraStart < req.size()) {
            if (!SendAll(upstreamFd, req.data() + extraStart, req.size() - extraStart)) {
                ::close(upstreamFd);
                return;
            }
        }

        RelayBidirectional(clientFd, upstreamFd, port == 443, running_);
        ::close(upstreamFd);
        return;
    }

    // Plain HTTP proxy request: METHOD http://host[:port]/path HTTP/1.1
    std::string host;
    uint16_t port = 80;
    std::string relPath = target;

    if (target.rfind("http://", 0) == 0) {
        std::string rest = target.substr(7);
        size_t slash = rest.find('/');
        std::string authority = (slash == std::string::npos) ? rest : rest.substr(0, slash);
        relPath = (slash == std::string::npos) ? "/" : rest.substr(slash);
        if (!ParseHostPort(authority, 80, host, port)) {
            const char* bad = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
            SendAll(clientFd, bad, std::strlen(bad));
            return;
        }
    } else {
        // Fallback: read Host header
        size_t hPos = req.find("\r\nHost:");
        if (hPos == std::string::npos) hPos = req.find("\r\nhost:");
        if (hPos == std::string::npos) return;
        size_t vStart = hPos + 7;
        while (vStart < hdrEnd && req[vStart] == ' ') ++vStart;
        size_t vEnd = req.find("\r\n", vStart);
        if (vEnd == std::string::npos) vEnd = hdrEnd;
        if (!ParseHostPort(req.substr(vStart, vEnd - vStart), 80, host, port)) return;
    }

    int upstreamFd = ConnectUpstream(host, port);
    if (upstreamFd < 0) {
        const char* fail = "HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\n\r\n";
        SendAll(clientFd, fail, std::strlen(fail));
        return;
    }

    // Rebuild HTTP request with origin-form target and strip Proxy-Connection header
    std::ostringstream outReq;
    outReq << method << " " << relPath << " " << version << "\r\n";
    size_t lineStart = firstLineEnd + 2;
    while (lineStart < hdrEnd) {
        size_t lineEnd = req.find("\r\n", lineStart);
        if (lineEnd == std::string::npos || lineEnd > hdrEnd) lineEnd = hdrEnd;
        std::string line = req.substr(lineStart, lineEnd - lineStart);
        std::string lowLine = ToLowerAscii(line);
        if (lowLine.rfind("proxy-connection:", 0) != 0) {
            outReq << line << "\r\n";
        }
        lineStart = lineEnd + 2;
    }
    outReq << "\r\n";

    std::string rebuilt = outReq.str();
    if (!SendAll(upstreamFd, rebuilt.data(), rebuilt.size())) {
        ::close(upstreamFd);
        return;
    }
    size_t bodyStart = hdrEnd + 4;
    if (bodyStart < req.size()) {
        if (!SendAll(upstreamFd, req.data() + bodyStart, req.size() - bodyStart)) {
            ::close(upstreamFd);
            return;
        }
    }

    RelayBidirectional(clientFd, upstreamFd, false, running_);
    ::close(upstreamFd);
}

} // namespace adenix

#endif // !_WIN32
