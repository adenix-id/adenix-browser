#pragma once

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <shlobj.h>
#include <windows.h>
#else
#include <limits.h>
#include <pwd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace adenix::platform {

inline std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
#ifdef _WIN32
    int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return L"";
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), size);
    return result;
#else
    std::wstring out;
    out.reserve(utf8.size());
    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        uint32_t cp = 0;
        size_t extra = 0;
        if (c < 0x80) {
            cp = c;
            extra = 0;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            extra = 3;
        } else {
            out.push_back(L'\xFFFD');
            ++i;
            continue;
        }
        if (i + extra >= n) {
            out.push_back(L'\xFFFD');
            break;
        }
        bool ok = true;
        for (size_t j = 1; j <= extra; ++j) {
            unsigned char cc = static_cast<unsigned char>(utf8[i + j]);
            if ((cc & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) {
            out.push_back(L'\xFFFD');
            ++i;
            continue;
        }
        out.push_back(static_cast<wchar_t>(cp));
        i += 1 + extra;
    }
    return out;
#endif
}

inline std::wstring Utf8ToWide(const char* utf8) {
    if (!utf8 || !*utf8) return L"";
    return Utf8ToWide(std::string(utf8));
}

inline std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return "";
#ifdef _WIN32
    int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return "";
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), result.data(), size, nullptr, nullptr);
    return result;
#else
    std::string out;
    out.reserve(wide.size());
    for (wchar_t wc : wide) {
        uint32_t cp = static_cast<uint32_t>(wc);
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out += "\xEF\xBF\xBD";
        }
    }
    return out;
#endif
}

inline std::filesystem::path GetExecutablePath() {
#ifdef _WIN32
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() - 1) {
            buf.resize(len);
            return std::filesystem::path(buf);
        }
        if (buf.size() >= 32768) {
            buf.resize(len);
            return std::filesystem::path(buf);
        }
        buf.resize(buf.size() * 2);
    }
#else
    char buf[PATH_MAX] = {0};
    ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        return std::filesystem::path(buf);
    }
    return std::filesystem::current_path() / "AdenixBrowser";
#endif
}

inline std::filesystem::path GetExecutableDir() {
    return GetExecutablePath().parent_path();
}

inline std::filesystem::path ResolveResourcesDir() {
    std::error_code ec;
    std::filesystem::path exeDir = GetExecutableDir();
    // Never resolve resources from untrusted current_path() (prevents CWD binary/page hijacking)
    std::filesystem::path candidates[] = {
        exeDir / "resources",
        exeDir.parent_path() / "share" / "adenix-browser" / "resources",
        exeDir.parent_path() / "resources",
        exeDir.parent_path().parent_path() / "resources",
        std::filesystem::path("/usr/share/adenix-browser/resources")
    };
    for (const auto& c : candidates) {
        if (!c.empty() && std::filesystem::exists(c, ec) && std::filesystem::is_directory(c, ec)) {
            return c;
        }
    }
    return exeDir / "resources";
}

inline std::filesystem::path GetHomeDir() {
#ifdef _WIN32
    const char* up = std::getenv("USERPROFILE");
    return up ? std::filesystem::path(up) : std::filesystem::path("C:\\");
#else
    const char* home = std::getenv("HOME");
    if (home && *home) return std::filesystem::path(home);
    struct passwd* pw = ::getpwuid(::getuid());
    if (pw && pw->pw_dir) return std::filesystem::path(pw->pw_dir);
    return std::filesystem::path("/tmp");
#endif
}

inline std::filesystem::path GetUserDataRootDir() {
#ifdef _WIN32
    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        std::filesystem::path p = std::filesystem::path(localAppData) / "Adenix" / "AdenixBrowser";
        CoTaskMemFree(localAppData);
        return p;
    }
    return GetExecutableDir() / "UserData";
#else
    const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
    if (xdgConfig && *xdgConfig) {
        return std::filesystem::path(xdgConfig) / "AdenixBrowser";
    }
    return GetHomeDir() / ".config" / "AdenixBrowser";
#endif
}

inline std::filesystem::path GetUserDownloadsDir() {
#ifdef _WIN32
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &path))) {
        std::filesystem::path result(path);
        CoTaskMemFree(path);
        return result;
    }
    return std::filesystem::path("C:\\Downloads");
#else
    // Parse ~/.config/user-dirs.dirs for XDG_DOWNLOAD_DIR if present
    std::filesystem::path home = GetHomeDir();
    std::filesystem::path userDirsFile = home / ".config" / "user-dirs.dirs";
    std::ifstream ifs(userDirsFile);
    if (ifs.is_open()) {
        std::string line;
        while (std::getline(ifs, line)) {
            const std::string prefix = "XDG_DOWNLOAD_DIR=";
            if (line.rfind(prefix, 0) == 0) {
                std::string val = line.substr(prefix.size());
                if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                    val = val.substr(1, val.size() - 2);
                }
                const std::string homeToken = "$HOME";
                if (val.rfind(homeToken, 0) == 0) {
                    val = home.string() + val.substr(homeToken.size());
                }
                if (!val.empty()) {
                    return std::filesystem::path(val);
                }
            }
        }
    }
    return home / "Downloads";
#endif
}

inline std::filesystem::path GetDesktopDir() {
#ifdef _WIN32
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &path))) {
        std::filesystem::path result(path);
        CoTaskMemFree(path);
        return result;
    }
    return GetHomeDir() / "Desktop";
#else
    std::filesystem::path home = GetHomeDir();
    std::filesystem::path userDirsFile = home / ".config" / "user-dirs.dirs";
    std::ifstream ifs(userDirsFile);
    if (ifs.is_open()) {
        std::string line;
        while (std::getline(ifs, line)) {
            const std::string prefix = "XDG_DESKTOP_DIR=";
            if (line.rfind(prefix, 0) == 0) {
                std::string val = line.substr(prefix.size());
                if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                    val = val.substr(1, val.size() - 2);
                }
                const std::string homeToken = "$HOME";
                if (val.rfind(homeToken, 0) == 0) {
                    val = home.string() + val.substr(homeToken.size());
                }
                if (!val.empty()) {
                    return std::filesystem::path(val);
                }
            }
        }
    }
    return home / "Desktop";
#endif
}

#ifndef _WIN32
inline void SpawnDetached(const std::vector<std::string>& args) {
    if (args.empty()) return;
    pid_t pid = ::fork();
    if (pid == 0) {
        ::setsid();
        pid_t pid2 = ::fork();
        if (pid2 == 0) {
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& a : args) {
                argv.push_back(const_cast<char*>(a.c_str()));
            }
            argv.push_back(nullptr);
            ::execvp(argv[0], argv.data());
            ::_exit(127);
        }
        ::_exit(0);
    } else if (pid > 0) {
        int status = 0;
        ::waitpid(pid, &status, 0);
    }
}

inline void OpenWithSystemDefault(const std::filesystem::path& path) {
    SpawnDetached({"xdg-open", path.string()});
}
#endif

} // namespace adenix::platform
