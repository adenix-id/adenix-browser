#include "localization_manager.h"
#include "../utils/platform_utils.h"
#include <string>
#include <fstream>

namespace adenix {

namespace {
std::wstring Utf8ToWide(const std::string& utf8) {
    return platform::Utf8ToWide(utf8);
}

std::string WideToUtf8(const std::wstring& wide) {
    return platform::WideToUtf8(wide);
}
} // namespace

LocalizationManager& LocalizationManager::Instance() {
    static LocalizationManager instance;
    return instance;
}

void LocalizationManager::Initialize(const std::filesystem::path& localesDir, const std::string& defaultLocale) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    localesDir_ = localesDir;
    std::error_code ec;
    if (!std::filesystem::exists(localesDir_, ec) || ec) {
        std::filesystem::path resolved = platform::ResolveResourcesDir() / "locales";
        if (std::filesystem::exists(resolved, ec) && !ec) {
            localesDir_ = resolved;
        }
    }
    SetLocale(defaultLocale);
}

bool LocalizationManager::SetLocale(const std::string& localeCode) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    // Reject path traversal, invalid identifiers, or Windows reserved DOS device names (e.g. CON, NUL)
    bool validCode = !localeCode.empty() && localeCode.size() <= 32;
    std::string upperCode;
    for (unsigned char c : localeCode) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            validCode = false;
            break;
        }
        upperCode.push_back(static_cast<char>(std::toupper(c)));
    }
    if (upperCode == "CON" || upperCode == "PRN" || upperCode == "AUX" || upperCode == "NUL" ||
        (upperCode.size() == 4 &&
         (upperCode.rfind("COM", 0) == 0 || upperCode.rfind("LPT", 0) == 0) &&
         upperCode[3] >= '0' && upperCode[3] <= '9')) {
        validCode = false;
    }
    std::string targetLocale = validCode ? localeCode : "en-US";
    std::string effectiveLocale = targetLocale;
    std::filesystem::path localePath = localesDir_ / (targetLocale + ".json");
    std::error_code ec;
    std::filesystem::path fallbackEnPath = localesDir_ / "en-US.json";
    if (!std::filesystem::exists(localePath, ec) || ec) {
        effectiveLocale = "en-US";
        localePath = fallbackEnPath;
        if (!std::filesystem::exists(localePath, ec) || ec) {
            strings_["app_name"] = L"Adenix Browser";
            strings_["new_tab"] = L"New Tab";
            strings_["close_tab"] = L"Close Tab";
            strings_["address_placeholder"] = L"Search or enter address...";
            currentLocale_ = "en-US";
            return false;
        }
    }
    strings_.clear();
    if (effectiveLocale != "en-US" && std::filesystem::exists(fallbackEnPath, ec) && !ec) {
        LoadDictionary(fallbackEnPath);
    }
    LoadDictionary(localePath);
    currentLocale_ = effectiveLocale;
    return validCode && (effectiveLocale == localeCode);
}

void LocalizationManager::LoadDictionary(const std::filesystem::path& filePath) {
    std::error_code ec;
    auto fsize = std::filesystem::file_size(filePath, ec);
    if (ec || fsize == 0 || fsize > 2 * 1024 * 1024) return;
    std::ifstream file(filePath, std::ios::binary);
    if (!file.is_open()) return;

    std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    // Parse JSON key-value string pairs properly including \uXXXX (with surrogate pairs) and multiline layouts
    size_t i = 0;
    auto skipWs = [&]() {
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n' || raw[i] == ',')) {
            ++i;
        }
    };
    auto appendCodepointUtf8 = [](std::string& dst, uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    auto readHex4 = [&](uint32_t& outVal) -> bool {
        if (i + 4 > raw.size()) return false;
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = raw[i + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        i += 4;
        outVal = v;
        return true;
    };
    auto readJsonString = [&](std::string& out) -> bool {
        if (i >= raw.size() || raw[i] != '"') return false;
        ++i;
        out.clear();
        while (i < raw.size()) {
            char ch = raw[i++];
            if (ch == '"') return true;
            if (ch == '\\' && i < raw.size()) {
                char esc = raw[i++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (readHex4(cp)) {
                            if (cp >= 0xD800 && cp <= 0xDBFF && i + 2 <= raw.size() &&
                                raw[i] == '\\' && raw[i + 1] == 'u') {
                                size_t save = i;
                                i += 2;
                                uint32_t lo = 0;
                                if (readHex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                                } else {
                                    i = save;
                                }
                            }
                            appendCodepointUtf8(out, cp);
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(ch);
            }
        }
        return false;
    };

    while (i < raw.size()) {
        skipWs();
        if (i >= raw.size()) break;
        if (raw[i] == '{' || raw[i] == '}') { ++i; continue; }
        if (raw[i] == '"') {
            std::string key;
            if (!readJsonString(key)) break;
            while (i < raw.size() && raw[i] != ':') ++i;
            if (i < raw.size() && raw[i] == ':') ++i;
            while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n')) ++i;
            if (i < raw.size() && raw[i] == '"') {
                std::string valUtf8;
                if (readJsonString(valUtf8)) {
                    strings_[key] = Utf8ToWide(valUtf8);
                }
            }
        } else {
            ++i;
        }
    }
}

std::wstring LocalizationManager::GetString(const std::string& key) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = strings_.find(key);
    if (it != strings_.end()) {
        return it->second;
    }
    return Utf8ToWide(key);
}

std::wstring LocalizationManager::GetStringOr(const std::string& key, const std::wstring& fallback) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = strings_.find(key);
    if (it != strings_.end()) {
        return it->second;
    }
    return fallback;
}

std::string LocalizationManager::GetStringUtf8(const std::string& key) const {
    return WideToUtf8(GetString(key));
}

std::wstring LocalizationManager::FormatString(const std::string& key, const std::wstring& arg) const {
    std::wstring templateStr = GetString(key);
    size_t pos = 0;
    while ((pos = templateStr.find(L"%s", pos)) != std::wstring::npos) {
        templateStr.replace(pos, 2, arg);
        pos += arg.size();
    }
    return templateStr;
}

} // namespace adenix
