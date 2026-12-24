#include "tor_manager.h"
#include "../utils/platform_utils.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shlobj.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cwctype>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <string>
#include <vector>
#include <filesystem>
#include <regex>
#include <algorithm>
#include <chrono>
#include <thread>

namespace adenix {

TorManager& TorManager::Instance() {
    static TorManager instance;
    return instance;
}

TorManager::TorManager() = default;

TorManager::~TorManager() {
    StopTorProcess();
}

const std::vector<GeoRegionProfile>& TorManager::GetGeoProfiles() {
    static const std::vector<GeoRegionProfile> kProfiles = {
        {"direct", L"ID", L"🇮🇩 Direct (Indonesia / Normal)", "", "Asia/Jakarta", "id-ID", "id-ID,id;q=0.9,en-US;q=0.8,en;q=0.7", -6.2088, 106.8456},
        {"auto",   L"AUTO", L"🌍 Auto Tunnel (SG → JP → US)", "{sg},{jp},{us}", "Asia/Singapore", "en-SG", "en-SG,en-US;q=0.9,en;q=0.8", 1.3521, 103.8198},
        {"sg",     L"SG", L"🇸🇬 Singapura (Asia Terdekat)", "{sg},{jp}", "Asia/Singapore", "en-SG", "en-SG,en-US;q=0.9,en;q=0.8", 1.3521, 103.8198},
        {"jp",     L"JP", L"🇯🇵 Jepang (Tokyo)", "{jp},{sg}", "Asia/Tokyo", "ja-JP", "ja-JP,ja;q=0.9,en-US;q=0.8,en;q=0.7", 35.6762, 139.6503},
        {"us",     L"US", L"🇺🇸 Amerika Serikat (New York)", "{us}", "America/New_York", "en-US", "en-US,en;q=0.9", 40.7128, -74.0060},
        {"kr",     L"KR", L"🇰🇷 Korea Selatan (Seoul + Fallback JP)", "{kr},{jp},{sg}", "Asia/Seoul", "ko-KR", "ko-KR,ko;q=0.9,en-US;q=0.8,en;q=0.7", 37.5665, 126.9780},
        {"de",     L"DE", L"🇩🇪 Jerman (Frankfurt)", "{de}", "Europe/Berlin", "de-DE", "de-DE,de;q=0.9,en-US;q=0.8,en;q=0.7", 50.1109, 8.6821},
        {"nl",     L"NL", L"🇳🇱 Belanda (Amsterdam)", "{nl}", "Europe/Amsterdam", "nl-NL", "nl-NL,nl;q=0.9,en-US;q=0.8,en;q=0.7", 52.3676, 4.9041},
        {"gb",     L"GB", L"🇬🇧 Inggris (London)", "{gb}", "Europe/London", "en-GB", "en-GB,en;q=0.9", 51.5074, -0.1278},
    };
    return kProfiles;
}

const GeoRegionProfile& TorManager::GetGeoProfile(const std::string& countryCode) {
    std::string lower = countryCode;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    const auto& profiles = GetGeoProfiles();
    for (const auto& p : profiles) {
        if (p.code == lower) {
            return p;
        }
    }
    return profiles[0]; // "direct"
}

std::string TorManager::GetActiveExitNodesExpr() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto& prof = GetGeoProfile(exitCountry_);
    if (!prof.torExitNodes.empty()) {
        return prof.torExitNodes;
    }
    return "{sg},{jp},{nl}";
}

void TorManager::SetExitCountry(const std::string& countryCode) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::string normalized = GetGeoProfile(countryCode).code;
    if (normalized == "direct") {
        normalized = "auto";
    }
    bool changed = (normalized != exitCountry_);
    exitCountry_ = normalized;
    if (changed && hTorProcess_) {
        // Restart managed Tor daemon cleanly so the new --ExitNodes takes effect immediately
        StopTorProcess();
    }
}

void TorManager::Initialize(const std::filesystem::path& userDataDir) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    userDataDir_ = userDataDir;
    onionProfileDir_ = userDataDir / "Profiles" / "Onion";
    std::error_code ec;
    std::filesystem::create_directories(onionProfileDir_, ec);
}

bool TorManager::IsValidOnionV3Address(const std::wstring& host) {
    std::wstring lower = host;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);

    // Strip optional numeric port if present
    auto colonPos = lower.find(L':');
    if (colonPos != std::wstring::npos) {
        std::wstring portPart = lower.substr(colonPos + 1);
        if (portPart.empty() || portPart.size() > 5 ||
            !std::all_of(portPart.begin(), portPart.end(), ::iswdigit)) {
            return false;
        }
        int portNum = 0;
        try { portNum = std::stoi(portPart); } catch (...) { return false; }
        if (portNum < 1 || portNum > 65535) return false;
        lower = lower.substr(0, colonPos);
    }

    // Tor v3 onion address is 56 chars base32 ([a-z2-7]{56}) + .onion (with optional subdomains)
    static const std::wregex onionV3Pattern(LR"(^([a-z0-9\-]+\.)*[a-z2-7]{56}\.onion$)");
    return std::regex_match(lower, onionV3Pattern);
}

std::wstring TorManager::GetTorProxyCommandLine() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    // SOCKS5 proxy + strict remote DNS resolution & WebRTC non-proxied UDP block to prevent IP/DNS leaks
    int port = (socksPort_ >= 1 && socksPort_ <= 65535) ? socksPort_ : 9050;
    std::wstring portStr = std::to_wstring(port);
    return L"--proxy-server=\"socks5://127.0.0.1:" + portStr +
           L"\" --host-resolver-rules=\"MAP * ~NOTFOUND , EXCLUDE 127.0.0.1\" "
           L"--force-webrtc-ip-handling-policy=disable_non_proxied_udp";
}

bool TorManager::IsTorServiceAvailable() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto testPort = [](int port) -> bool {
        if (port <= 0 || port > 65535) return false;
#ifdef _WIN32
        WSADATA wsaData;
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            return false;
        }

        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) {
            WSACleanup();
            return false;
        }

        u_long nonBlock = 1;
        ioctlsocket(s, FIONBIO, &nonBlock);

        sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<u_short>(port));
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

        bool ok = false;
        int rc = connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        if (rc == 0) {
            ok = true;
        } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{0, 180000};
            if (select(0, nullptr, &wfds, nullptr, &tv) > 0) {
                int soErr = -1;
                int errLen = sizeof(soErr);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &errLen) == 0 && soErr == 0) {
                    ok = true;
                }
            }
        }

        if (ok) {
            u_long blockMode = 0;
            ioctlsocket(s, FIONBIO, &blockMode);
            DWORD timeoutMs = 200;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            const char greeting[3] = {'\x05', '\x01', '\x00'};
            char reply[2] = {0, 0};
            if (send(s, greeting, 3, 0) == 3 && recv(s, reply, 2, 0) == 2) {
                ok = (reply[0] == '\x05' && reply[1] == '\x00');
            } else {
                ok = false;
            }
        }

        closesocket(s);
        WSACleanup();
        return ok;
#else
        int s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s < 0) return false;

        int flags = ::fcntl(s, F_GETFL, 0);
        ::fcntl(s, F_SETFL, flags | O_NONBLOCK);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(port));
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

        bool ok = false;
        int rc = ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        if (rc == 0) {
            ok = true;
        } else if (errno == EINPROGRESS) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{0, 180000};
            if (::select(s + 1, nullptr, &wfds, nullptr, &tv) > 0) {
                int soErr = -1;
                socklen_t errLen = sizeof(soErr);
                if (::getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &errLen) == 0 && soErr == 0) {
                    ok = true;
                }
            }
        }

        if (ok) {
            ::fcntl(s, F_SETFL, flags);
            timeval tv{0, 200000};
            ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            const char greeting[3] = {'\x05', '\x01', '\x00'};
            char reply[2] = {0, 0};
            if (::send(s, greeting, 3, MSG_NOSIGNAL) == 3 && ::recv(s, reply, 2, 0) == 2) {
                ok = (reply[0] == '\x05' && reply[1] != '\xFF');
            } else {
                ok = false;
            }
        }

        ::close(s);
        return ok;
#endif
    };

    int targetPort = (socksPort_ > 0) ? socksPort_ : 9050;
    if (testPort(targetPort)) {
        socksPort_ = targetPort;
        torRunning_ = true;
        return true;
    }

    // Never fall back to an external unowned daemon (9050/9150) when an explicit exitCountry_ is active!
    if (exitCountry_ == "auto") {
        if (targetPort != 9050 && testPort(9050)) {
            socksPort_ = 9050;
            torRunning_ = true;
            return true;
        }

        if (targetPort != 9150 && testPort(9150)) {
            socksPort_ = 9150;
            torRunning_ = true;
            return true;
        }
    }

    torRunning_ = false;
    return false;
}

std::filesystem::path TorManager::FindTorExecutable() const {
    std::filesystem::path appDir = platform::GetExecutableDir();
    std::filesystem::path resDir = platform::ResolveResourcesDir();

#ifdef _WIN32
    std::vector<std::filesystem::path> candidatePaths = {
        resDir / "tor" / "tor.exe",
        resDir / "tor" / "tor" / "tor.exe",
        appDir / "tor.exe",
        L"C:\\Program Files\\Tor Browser\\Browser\\TorBrowser\\Tor\\tor.exe",
        L"C:\\Program Files\\Tor\\tor.exe",
        L"C:\\Program Files (x86)\\Tor\\tor.exe"
    };

    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        candidatePaths.push_back(std::filesystem::path(localAppData) / "Programs" / "Tor Browser" / "Browser" / "TorBrowser" / "Tor" / "tor.exe");
        candidatePaths.push_back(std::filesystem::path(localAppData) / "Adenix" / "AdenixBrowser" / "Tor" / "tor.exe");
        CoTaskMemFree(localAppData);
    }
#else
    std::vector<std::filesystem::path> candidatePaths = {
        resDir / "tor" / "tor",
        appDir / "tor",
        userDataDir_ / "Tor" / "tor",
        "/usr/bin/tor",
        "/usr/local/bin/tor",
        "/usr/sbin/tor"
    };
#endif

    for (const auto& path : candidatePaths) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && !std::filesystem::is_directory(path, ec)) {
            return path;
        }
    }

    return {};
}

bool TorManager::StartTorProcess() {
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    // Only reuse an unowned external Tor daemon (e.g., Tor Browser on 9050/9150) when exitCountry == "auto";
    // when user chose an explicit Exit Country, spawn Adenix's dedicated Tor daemon on a dedicated port if 9050 is occupied!
    if (exitCountry_ == "auto" && IsTorServiceAvailable()) {
        torRunning_ = true;
        return true;
    }
    if (torProcessOwned_ && IsTorServiceAvailable()) {
        torRunning_ = true;
        return true;
    }

#ifdef _WIN32
    if (hTorProcess_) {
        DWORD exitCode = 0;
        if (GetExitCodeProcess((HANDLE)hTorProcess_, &exitCode) && exitCode == STILL_ACTIVE) {
            if (IsTorServiceAvailable()) {
                torRunning_ = true;
                return true;
            }
            // Wait briefly for in-flight child bootstrap before assuming it hung
            HANDLE existingProc = (HANDLE)hTorProcess_;
            for (int w = 0; w < 10; ++w) {
                lock.unlock();
                Sleep(150);
                lock.lock();
                if (!hTorProcess_ || hTorProcess_ != existingProc) break;
                if (IsTorServiceAvailable()) {
                    torRunning_ = true;
                    return true;
                }
            }
            if (hTorProcess_ == existingProc) {
                StopTorProcess();
            }
        } else {
            StopTorProcess();
        }
    }
#else
    if (hTorProcess_) {
        pid_t pid = static_cast<pid_t>(reinterpret_cast<intptr_t>(hTorProcess_));
        int status = 0;
        if (pid > 0 && ::waitpid(pid, &status, WNOHANG) == 0) {
            if (IsTorServiceAvailable()) {
                torRunning_ = true;
                return true;
            }
        } else {
            StopTorProcess();
        }
    }
#endif

    std::filesystem::path torExe = FindTorExecutable();
    if (torExe.empty()) {
        if (IsTorServiceAvailable()) {
            torRunning_ = true;
            return true;
        }
        return false;
    }

    // If an external daemon is already holding default port 9050 when explicit Exit Country is selected,
    // use a private port (19050) for Adenix's managed tor.exe so ExitNodes cannot be silently ignored.
    if (exitCountry_ != "auto" && IsTorServiceAvailable() && !torProcessOwned_) {
        socksPort_ = 19050;
    }

    std::filesystem::path torDataDir = userDataDir_ / "TorData";
    std::error_code ec;
    std::filesystem::create_directories(torDataDir, ec);

    std::filesystem::path geoipPath = torExe.parent_path() / "data" / "geoip";
    if (!std::filesystem::exists(geoipPath, ec)) {
        geoipPath = torExe.parent_path() / "geoip";
    }
    if (!std::filesystem::exists(geoipPath, ec)) {
        geoipPath = "/usr/share/tor/geoip";
    }
    std::filesystem::path geoip6Path = torExe.parent_path() / "data" / "geoip6";
    if (!std::filesystem::exists(geoip6Path, ec)) {
        geoip6Path = torExe.parent_path() / "geoip6";
    }
    if (!std::filesystem::exists(geoip6Path, ec)) {
        geoip6Path = "/usr/share/tor/geoip6";
    }

    if (socksPort_ <= 0 || socksPort_ > 65535) {
        socksPort_ = 9050;
    }

#ifdef _WIN32
    auto quoteWinArg = [](const std::wstring& s) -> std::wstring {
        std::wstring out = L"\"";
        size_t bsCount = 0;
        for (wchar_t c : s) {
            if (c == L'\\') {
                ++bsCount;
            } else if (c == L'"') {
                out.append(bsCount * 2 + 1, L'\\');
                out.push_back(L'"');
                bsCount = 0;
            } else {
                out.append(bsCount, L'\\');
                out.push_back(c);
                bsCount = 0;
            }
        }
        out.append(bsCount * 2, L'\\');
        out.push_back(L'"');
        return out;
    };

    std::wstring cmdArgs = quoteWinArg(torExe.wstring()) + L" --SocksPort " + std::to_wstring(socksPort_) +
                           L" --DataDirectory " + quoteWinArg(torDataDir.wstring()) + L" --AvoidDiskWrites 1";

    if (std::filesystem::exists(geoipPath, ec)) {
        cmdArgs += L" --GeoIPFile " + quoteWinArg(geoipPath.wstring());
        std::string expr = GetActiveExitNodesExpr();
        std::wstring wExpr(expr.begin(), expr.end());
        cmdArgs += L" --ExitNodes " + quoteWinArg(wExpr) + L" --StrictNodes 0";
    }
    if (std::filesystem::exists(geoip6Path, ec)) {
        cmdArgs += L" --GeoIPv6File " + quoteWinArg(geoip6Path.wstring());
    }

    HANDLE hJob = CreateJobObjectW(nullptr, nullptr);
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {0};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {0};

    std::vector<wchar_t> cmdBuffer(cmdArgs.begin(), cmdArgs.end());
    cmdBuffer.push_back(L'\0');

    BOOL success = CreateProcessW(
        torExe.c_str(),
        cmdBuffer.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED,
        nullptr,
        torExe.parent_path().c_str(),
        &si,
        &pi
    );

    if (!success) {
        if (hJob) CloseHandle(hJob);
        return false;
    }

    if (hJob) {
        if (AssignProcessToJobObject(hJob, pi.hProcess)) {
            hTorJob_ = hJob;
        } else {
            CloseHandle(hJob);
        }
    }

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    hTorProcess_ = pi.hProcess;
    torProcessOwned_ = true;

    for (int i = 0; i < 25; ++i) {
        HANDLE procSnap = (HANDLE)hTorProcess_;
        lock.unlock();
        Sleep(150);
        lock.lock();
        if (!hTorProcess_ || hTorProcess_ != procSnap) {
            return false;
        }
        if (IsTorServiceAvailable()) {
            torRunning_ = true;
            return true;
        }
        DWORD exitCode = 0;
        if (GetExitCodeProcess((HANDLE)hTorProcess_, &exitCode) && exitCode != STILL_ACTIVE) {
            StopTorProcess();
            return false;
        }
    }

    StopTorProcess();
    return false;
#else
    std::vector<std::string> args = {
        torExe.string(),
        "--SocksPort", std::to_string(socksPort_),
        "--DataDirectory", torDataDir.string(),
        "--AvoidDiskWrites", "1"
    };
    if (std::filesystem::exists(geoipPath, ec)) {
        args.push_back("--GeoIPFile");
        args.push_back(geoipPath.string());
        args.push_back("--ExitNodes");
        args.push_back(GetActiveExitNodesExpr());
        args.push_back("--StrictNodes");
        args.push_back("0");
    }
    if (std::filesystem::exists(geoip6Path, ec)) {
        args.push_back("--GeoIPv6File");
        args.push_back(geoip6Path.string());
    }

    pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (auto& a : args) argv.push_back(a.data());
        argv.push_back(nullptr);
        ::execv(torExe.c_str(), argv.data());
        ::_exit(127);
    }

    hTorProcess_ = reinterpret_cast<void*>(static_cast<intptr_t>(pid));
    for (int i = 0; i < 25; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        if (IsTorServiceAvailable()) {
            torRunning_ = true;
            return true;
        }
        int status = 0;
        if (::waitpid(pid, &status, WNOHANG) != 0) {
            hTorProcess_ = nullptr;
            torRunning_ = false;
            return false;
        }
    }

    StopTorProcess();
    return false;
#endif
}

void TorManager::StopTorProcess() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
#ifdef _WIN32
    if (hTorProcess_) {
        TerminateProcess((HANDLE)hTorProcess_, 0);
        CloseHandle((HANDLE)hTorProcess_);
        hTorProcess_ = nullptr;
    }
    if (hTorJob_) {
        CloseHandle((HANDLE)hTorJob_);
        hTorJob_ = nullptr;
    }
#else
    if (hTorProcess_) {
        pid_t pid = static_cast<pid_t>(reinterpret_cast<intptr_t>(hTorProcess_));
        if (pid > 0) {
            ::kill(pid, SIGTERM);
            int status = 0;
            for (int i = 0; i < 10; ++i) {
                if (::waitpid(pid, &status, WNOHANG) != 0) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, WNOHANG);
        }
        hTorProcess_ = nullptr;
    }
#endif
    torRunning_ = false;
    torProcessOwned_ = false;
}

} // namespace adenix
