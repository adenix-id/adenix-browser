#pragma once

#include <string>

namespace adenix {

enum class UrlCategory {
    InternalAdenix,
    StandardHttp,
    StandardHttps,
    OnionService,
    SearchQuery,
    FileLocal,
    InvalidOrUnsafe
};

class NavigationController {
public:
    static UrlCategory ClassifyInput(const std::wstring& input);
    static std::wstring NormalizeToUrl(const std::wstring& input, const std::wstring& defaultSearchEngineUrl = L"https://www.google.com/search?q=");
    
    static bool IsOnionUrl(const std::wstring& url);
    static bool IsInternalUrl(const std::wstring& url);
    static bool IsSafeNavigationScheme(const std::wstring& url);
    static bool IsSafeWebNavigationScheme(const std::wstring& url);
    
    static std::wstring ExtractHost(const std::wstring& url);
};

} // namespace adenix
