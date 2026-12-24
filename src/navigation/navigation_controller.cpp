#include "navigation_controller.h"
#include "../utils/platform_utils.h"
#include <string>
#include <algorithm>
#include <cwctype>
#include <regex>
#include <sstream>
#include <iomanip>
#include <filesystem>

namespace adenix {

namespace {
std::wstring ToLower(std::wstring s) {
    for (auto& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + (L'a' - L'A'));
        else c = static_cast<wchar_t>(::towlower(c));
    }
    return s;
}

std::wstring UrlEncode(const std::wstring& value) {
    if (value.empty()) return L"";
    std::string utf8 = platform::WideToUtf8(value);
    if (utf8.empty()) return L"";

    std::wostringstream escaped;
    escaped << std::hex << std::uppercase << std::setfill(L'0');
    for (unsigned char c : utf8) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << static_cast<wchar_t>(c);
        } else if (c == ' ') {
            escaped << L'+';
        } else {
            escaped << L'%' << std::setw(2) << static_cast<int>(c);
        }
    }
    return escaped.str();
}

bool LooksLikeLocalRelativePath(const std::wstring& input) {
    return input.find(L'\\') != std::wstring::npos ||
           input.find(L'/') != std::wstring::npos ||
           input.rfind(L".\\", 0) == 0 ||
           input.rfind(L"./", 0) == 0;
}
} // namespace

UrlCategory NavigationController::ClassifyInput(const std::wstring& rawInput) {
    if (rawInput.empty()) return UrlCategory::InvalidOrUnsafe;

    // Trim leading/trailing whitespace & C0 control characters (matches WHATWG URL parser)
    auto isTrimChar = [](wchar_t c) { return c <= 0x20 || c == 0x7F; };
    size_t first = 0;
    while (first < rawInput.size() && isTrimChar(rawInput[first])) ++first;
    if (first >= rawInput.size()) return UrlCategory::InvalidOrUnsafe;
    size_t last = rawInput.size() - 1;
    while (last > first && isTrimChar(rawInput[last])) --last;
    std::wstring input = rawInput.substr(first, last - first + 1);

    // Strip enclosing double or single quotes if present (e.g. "C:\Users\...\file.pdf")
    if (input.size() >= 2 && ((input.front() == L'"' && input.back() == L'"') ||
                             (input.front() == L'\'' && input.back() == L'\''))) {
        input = input.substr(1, input.size() - 2);
        size_t s = 0;
        while (s < input.size() && isTrimChar(input[s])) ++s;
        if (s >= input.size()) return UrlCategory::InvalidOrUnsafe;
        size_t e = input.size() - 1;
        while (e > s && isTrimChar(input[e])) --e;
        input = input.substr(s, e - s + 1);
    }

    // Build WHATWG-normalized scheme probe (strips embedded ASCII tab/CR/LF and C0 controls)
    std::wstring schemeProbe;
    schemeProbe.reserve(input.size());
    for (wchar_t c : input) {
        if (c < 0x20 || c == 0x7F) continue;
        schemeProbe.push_back(static_cast<wchar_t>(towlower(c)));
    }
    std::wstring lower = ToLower(input);

    if (schemeProbe.rfind(L"javascript:", 0) == 0 || schemeProbe.rfind(L"data:", 0) == 0 ||
        schemeProbe.rfind(L"vbscript:", 0) == 0) {
        return UrlCategory::InvalidOrUnsafe;
    }

    if (lower.rfind(L"adenix://", 0) == 0 || lower == L"about:blank") {
        return UrlCategory::InternalAdenix;
    }

    if (lower.rfind(L"file:///", 0) == 0) {
        std::wstring rest = lower.substr(8);
        std::replace(rest.begin(), rest.end(), L'\\', L'/');
        // Reject mixed-slash UNC SMB shares like file:///\\server\share or file:////server/share
        if (rest.empty() || rest.front() == L'/') {
            return UrlCategory::InvalidOrUnsafe;
        }
        return UrlCategory::FileLocal;
    }
    if (lower.rfind(L"file://", 0) == 0) {
        // Block remote UNC file://server/share (NTLM credential leak risk); allow only file://localhost/<local>
        std::wstring rest = lower.substr(7);
        std::replace(rest.begin(), rest.end(), L'\\', L'/');
        if (rest.rfind(L"localhost/", 0) == 0) {
            std::wstring afterHost = rest.substr(10);
            if (!afterHost.empty() && afterHost.front() != L'/') {
                return UrlCategory::FileLocal;
            }
        }
        return UrlCategory::InvalidOrUnsafe;
    }

    // Windows local path check: require path separator after drive letter (e.g. C:\... or C:/..., NOT "a:b")
    if (input.length() >= 3 && iswalpha(input[0]) && input[1] == L':' &&
        (input[2] == L'\\' || input[2] == L'/')) {
        return UrlCategory::FileLocal;
    }
    // Reject UNC paths (\\server\share) from auto-converting to file:// SMB connections (NTLM leak)
    if (input.rfind(L"\\\\", 0) == 0) {
        return UrlCategory::InvalidOrUnsafe;
    }
    // POSIX absolute path: /path/to/file
    if (input.size() >= 2 && input[0] == L'/' && input[1] != L'/') {
        return UrlCategory::FileLocal;
    }

    if (lower.rfind(L"https://", 0) == 0) {
        return IsOnionUrl(lower) ? UrlCategory::OnionService : UrlCategory::StandardHttps;
    }

    if (lower.rfind(L"http://", 0) == 0) {
        return IsOnionUrl(lower) ? UrlCategory::OnionService : UrlCategory::StandardHttp;
    }

    // Check relative/local file ONLY if input has path separators (avoid synchronous disk I/O per omnibox keystroke)
    if (LooksLikeLocalRelativePath(input)) {
        std::error_code ec;
        if (std::filesystem::exists(input, ec) && !ec) {
            return UrlCategory::FileLocal;
        }
    }

    if (IsOnionUrl(lower)) {
        return UrlCategory::OnionService;
    }

    // Guard regex against overly long inputs to prevent catastrophic backtracking / stack overflow
    if (input.size() <= 2048) {
        try {
            static const std::wregex domainPattern(
                LR"(^([a-zA-Z0-9]([a-zA-Z0-9\-]{0,61}[a-zA-Z0-9])?\.)+[a-zA-Z]{2,}(:\d+)?([/?#].*)?$)"
            );
            static const std::wregex localhostPattern(
                LR"(^(localhost|(\[::1\]|((25[0-5]|2[0-4]\d|[01]?\d\d?)\.){3}(25[0-5]|2[0-4]\d|[01]?\d\d?)))(:\d+)?([/?#].*)?$)"
            );

            if (std::regex_match(lower, localhostPattern)) {
                return UrlCategory::StandardHttp;
            }

            if (std::regex_match(input, domainPattern)) {
                return UrlCategory::StandardHttps;
            }
        } catch (...) {
            return UrlCategory::SearchQuery;
        }
    }

    return UrlCategory::SearchQuery;
}

std::wstring NavigationController::NormalizeToUrl(const std::wstring& rawInput, const std::wstring& defaultSearchEngineUrl) {
    UrlCategory category = ClassifyInput(rawInput);

    auto isTrimChar = [](wchar_t c) { return c <= 0x20 || c == 0x7F; };
    size_t first = 0;
    while (first < rawInput.size() && isTrimChar(rawInput[first])) ++first;
    if (first >= rawInput.size()) return L"adenix://newtab";
    size_t last = rawInput.size() - 1;
    while (last > first && isTrimChar(rawInput[last])) --last;
    std::wstring input = rawInput.substr(first, last - first + 1);

    if (input.size() >= 2 && ((input.front() == L'"' && input.back() == L'"') ||
                             (input.front() == L'\'' && input.back() == L'\''))) {
        input = input.substr(1, input.size() - 2);
        first = 0;
        while (first < input.size() && isTrimChar(input[first])) ++first;
        if (first >= input.size()) return L"adenix://newtab";
        last = input.size() - 1;
        while (last > first && isTrimChar(input[last])) --last;
        input = input.substr(first, last - first + 1);
    }

    if (category != UrlCategory::SearchQuery) {
        std::wstring cleaned;
        cleaned.reserve(input.size());
        for (wchar_t c : input) {
            if (c < 0x20 || c == 0x7F) continue;
            cleaned.push_back(c);
        }
        input = std::move(cleaned);
        if (input.empty()) return L"adenix://newtab";
    }

    switch (category) {
        case UrlCategory::InternalAdenix: {
            if (ToLower(input) == L"about:blank") return L"about:blank";
            // Normalize scheme & host to lowercase (e.g. ADENIX://Settings -> adenix://settings)
            size_t slash = input.find_first_of(L"/?#", 9);
            if (slash == std::wstring::npos) return ToLower(input);
            return ToLower(input.substr(0, slash)) + input.substr(slash);
        }

        case UrlCategory::FileLocal: {
            std::wstring path = input;
            std::wstring lowerPath = ToLower(path);
            if (lowerPath.rfind(L"file:///", 0) == 0) {
                std::wstring rest = path.substr(8);
                std::replace(rest.begin(), rest.end(), L'\\', L'/');
                if (rest.empty() || rest.front() == L'/') {
                    return L"adenix://newtab";
                }
                return L"file:///" + rest;
            }
            if (lowerPath.rfind(L"file://localhost/", 0) == 0) {
                std::wstring rest = path.substr(17); // strip "file://localhost/"
                std::replace(rest.begin(), rest.end(), L'\\', L'/');
                if (rest.empty() || rest.front() == L'/') {
                    return L"adenix://newtab";
                }
                return L"file:///" + rest;
            }
            if (lowerPath.rfind(L"file://", 0) == 0) {
                std::wstring rest = path.substr(7);
                std::replace(rest.begin(), rest.end(), L'\\', L'/');
                if (!rest.empty() && rest[0] == L'/') {
                    return L"file://" + rest;
                }
                if (rest.size() >= 2 && iswalpha(rest[0]) && rest[1] == L':') {
                    return L"file:///" + rest;
                }
                return L"adenix://newtab";
            }
            if (path.length() >= 2 && iswalpha(path[0]) && path[1] == L':') {
                std::replace(path.begin(), path.end(), L'\\', L'/');
                return L"file:///" + path;
            }
            if (path.rfind(L"\\\\", 0) == 0) {
                std::replace(path.begin(), path.end(), L'\\', L'/');
                return L"file:" + path;
            }
            if (!path.empty() && path[0] == L'/') {
                return L"file://" + path;
            }
            std::error_code ec;
            auto canon = std::filesystem::canonical(path, ec);
            if (!ec) {
                std::wstring g = canon.generic_wstring();
                if (!g.empty() && g[0] == L'/') return L"file://" + g;
                return L"file:///" + g;
            }
            std::replace(path.begin(), path.end(), L'\\', L'/');
            if (!path.empty() && path[0] == L'/') return L"file://" + path;
            return L"file:///" + path;
        }

        case UrlCategory::StandardHttps:
            if (ToLower(input).rfind(L"http://", 0) != 0 && ToLower(input).rfind(L"https://", 0) != 0) {
                return L"https://" + input;
            }
            return input;

        case UrlCategory::StandardHttp:
            if (ToLower(input).rfind(L"http://", 0) != 0 && ToLower(input).rfind(L"https://", 0) != 0) {
                return L"http://" + input;
            }
            return input;

        case UrlCategory::OnionService:
            if (ToLower(input).rfind(L"http://", 0) != 0 && ToLower(input).rfind(L"https://", 0) != 0) {
                return L"http://" + input;
            }
            return input;

        case UrlCategory::SearchQuery: {
            std::wstring encoded = UrlEncode(input);
            std::wstring tmpl = defaultSearchEngineUrl;
            size_t pct = tmpl.find(L"%s");
            if (pct != std::wstring::npos) {
                tmpl.replace(pct, 2, encoded);
                return tmpl;
            }
            size_t brace = tmpl.find(L"{query}");
            if (brace != std::wstring::npos) {
                tmpl.replace(brace, 7, encoded);
                return tmpl;
            }
            return tmpl + encoded;
        }

        case UrlCategory::InvalidOrUnsafe:
        default:
            return L"adenix://newtab";
    }
}

bool NavigationController::IsOnionUrl(const std::wstring& url) {
    std::wstring host = ExtractHost(url);
    if (host.empty()) return false;
    return host.ends_with(L".onion");
}

bool NavigationController::IsInternalUrl(const std::wstring& url) {
    return ToLower(url).rfind(L"adenix://", 0) == 0;
}

bool NavigationController::IsSafeNavigationScheme(const std::wstring& url) {
    std::wstring lower = ToLower(url);
    if (lower.rfind(L"https://", 0) == 0 ||
        lower.rfind(L"http://", 0) == 0 ||
        lower.rfind(L"adenix://", 0) == 0 ||
        lower == L"about:blank") {
        return true;
    }
    if (lower.rfind(L"file:///", 0) == 0) {
        return true;
    }
    return false;
}

bool NavigationController::IsSafeWebNavigationScheme(const std::wstring& url) {
    std::wstring lower = ToLower(url);
    return lower.rfind(L"https://", 0) == 0 ||
           lower.rfind(L"http://", 0) == 0;
}

std::wstring NavigationController::ExtractHost(const std::wstring& url) {
    std::wstring lower = ToLower(url);
    if (lower.rfind(L"file:///", 0) == 0 || lower.rfind(L"file://localhost/", 0) == 0) {
        return L"localhost";
    }
    if (lower.rfind(L"file://", 0) == 0) {
        std::wstring rest = lower.substr(7);
        size_t end = rest.find_first_of(L"/?#\\");
        std::wstring host = (end == std::wstring::npos) ? rest : rest.substr(0, end);
        return host.empty() ? L"localhost" : host;
    }
    if (lower.rfind(L"adenix://", 0) == 0 || lower.rfind(L"about:", 0) == 0 ||
        lower.rfind(L"data:", 0) == 0 || lower.rfind(L"javascript:", 0) == 0 ||
        lower.rfind(L"blob:", 0) == 0) {
        return L"";
    }

    size_t schemeEnd = lower.find(L"://");
    size_t start = (schemeEnd != std::wstring::npos) ? schemeEnd + 3 : 0;
    // Reject inputs containing spaces (search queries) when no scheme was provided
    if (schemeEnd == std::wstring::npos && lower.find_first_of(L" \t\r\n") != std::wstring::npos) {
        return L"";
    }

    // Include '\\' as authority terminator to match WHATWG URL / Chromium
    size_t authorityEnd = lower.find_first_of(L"/?#\\", start);
    std::wstring authority = (authorityEnd == std::wstring::npos)
        ? lower.substr(start)
        : lower.substr(start, authorityEnd - start);

    // Strip userinfo (user:pass@) so port/host parsing is never fooled by colons in credentials
    size_t atPos = authority.rfind(L'@');
    if (atPos != std::wstring::npos) {
        authority = authority.substr(atPos + 1);
    }

    // Handle bracketed IPv6 [::1]:8080
    if (!authority.empty() && authority.front() == L'[') {
        size_t closeBr = authority.find(L']');
        if (closeBr != std::wstring::npos) {
            return authority.substr(0, closeBr + 1);
        }
        return L"";
    }

    size_t colonPos = authority.find(L':');
    if (colonPos != std::wstring::npos) {
        authority = authority.substr(0, colonPos);
    }
    // Strip trailing FQDN dots (e.g. "example.onion." -> "example.onion")
    while (!authority.empty() && authority.back() == L'.') {
        authority.pop_back();
    }
    return authority;
}

} // namespace adenix
