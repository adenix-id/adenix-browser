#include "shields_engine.h"
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <unordered_set>
#include <mutex>
#include "../utils/platform_utils.h"

namespace adenix {

namespace {

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

// Built-in high performance ad, tracker, telemetry, popunder & video ad domains
const std::wstring BUILTIN_BLOCKED_HOSTS[] = {
    // Google & Big Tech Telemetry / Ads
    L"doubleclick.net",
    L"googlesyndication.com",
    L"googleadservices.com",
    L"adservice.google.com",
    L"google-analytics.com",
    L"analytics.google.com",
    L"pagead2.googlesyndication.com",
    L"adnxs.com",
    L"criteo.com",
    L"criteo.net",
    L"outbrain.com",
    L"taboola.com",
    L"adroll.com",
    L"pubmatic.com",
    L"rubiconproject.com",
    L"amazon-adsystem.com",
    L"scorecardresearch.com",
    L"quantserve.com",
    L"moatads.com",
    L"openx.net",
    L"casalemedia.com",
    L"bidswitch.net",
    L"advertising.com",
    L"adcolony.com",
    L"chartbeat.com",
    L"zedo.com",
    L"smartadserver.com",
    L"contextweb.com",
    L"lijit.com",
    L"segment.io",
    L"mixpanel.com",
    L"hotjar.com",
    L"clarity.ms",
    L"connect.facebook.net",
    L"analytics.tiktok.com",
    L"ads-twitter.com",
    L"ads.twitter.com",
    L"analytics.twitter.com",
    L"mc.yandex.ru",
    // Known cryptojacking / malware / aggressive malvertising hosts
    L"authedmine.com",
    L"crypto-webminer.com",
    L"webminepool.com",
    L"minero.cc",

    // Aggressive Popunder / Push / Redirect Networks
    L"popads.net",
    L"propellerads.com",
    L"adsterra.com",
    L"highcpmgate.com",
    L"effectivecpmgate.com",
    L"exoclick.com",
    L"monetag.com",
    L"hilltopads.com",
    L"clickadu.com",
    L"galaksion.com",
    L"ad-maven.com",
    L"adtrue.com",
    L"adpushup.com",
    L"propu.sh",
    L"bidgear.com",
    L"mgid.com",
    L"revcontent.com",
    L"infolinks.com",
    L"yadro.ru",
    L"onclickalgo.com",
    L"onclickperformance.com",
    L"richaudience.com",
    L"ptengine.com",
    L"adtng.com",
    L"coinhive.com",
    L"coin-have.com",
    L"crypto-loot.com",
    L"trafficjunky.net",
    L"trafficjunky.com",
    L"ero-advertising.com",
    L"juicyads.com",
    L"plugrush.com",
    L"redirectthisclick.com",
    L"realizationnewestfangs.com",
    L"highratecpm.com",
    L"al5sm.com",
    L"hilltopads.net",
    L"lustgoddess.com",
    L"nutaku.net",
    L"exosrv.com",
    L"popcash.net",
    L"onclickbids.com",
    L"onclickmega.com",
    L"directrev.com",
    L"tsyndicate.com",
    L"livejasmin.com",
    L"chaturbate.com",
    L"stripchat.com",
    L"bongacams.com",
    L"humeraldurezza.com",
    L"kettledroopingcontinuation.com",
    L"histats.com",
    L"samletfalco.com",
    L"btbcampus.org",
    L"exdynsrv.com",
    L"popmyads.com",
    L"admaven.com",
    L"yllix.com",
    L"adxadserv.com",
    L"trafficstars.com",
    L"yelloads.com",
    L"magsrv.com",
    L"realsrv.com",
    L"acscdn.com",
    L"onclkds.com",
    L"onclickmax.com",
    L"pushame.com",
    L"notifpush.com",
    L"rtmark.net",
    L"alwingulla.com",
    L"runative.com",
    L"runative-syndicate.com",
    L"dodgyfactoidprecut.com",
    L"acclaimedbread.com",
    L"chubbyexemplaryhardiness.com",
    L"sangleygunsman.com",
    L"hdbtop.com",
    L"famulusgirshes.com",
    L"ragtagscanella.com",
    L"wpadmngr.com",
    L"metricswpsh.com",
    L"betteradsystem.com",
    L"baggycurrent.com",
    L"pleasingstudio.com"
};

bool IsHexChar(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
}

bool IsAsciiLowerAlpha(wchar_t c) {
    return (c >= L'a' && c <= L'z');
}

// Fast zero-regex detector for daily-rotating DGA ad-proxy hosts:
// matches <8-16 hex>.<8-16 hex>.<2-4 alpha> (e.g. a1b2c3d4e5.f6a7b8c9d0.com)
bool IsDgaAdHost(const std::wstring& host) {
    size_t d1 = host.find(L'.');
    if (d1 == std::wstring::npos || d1 < 8 || d1 > 16) return false;
    size_t d2 = host.find(L'.', d1 + 1);
    if (d2 == std::wstring::npos) return false;
    if (host.find(L'.', d2 + 1) != std::wstring::npos) return false;
    size_t l2 = d2 - d1 - 1;
    size_t l3 = host.size() - d2 - 1;
    if (l2 < 8 || l2 > 16 || l3 < 2 || l3 > 4) return false;
    for (size_t i = 0; i < d1; ++i) if (!IsHexChar(host[i])) return false;
    for (size_t i = d1 + 1; i < d2; ++i) if (!IsHexChar(host[i])) return false;
    for (size_t i = d2 + 1; i < host.size(); ++i) if (!IsAsciiLowerAlpha(host[i])) return false;
    return true;
}

// Fast zero-regex detector for hashed ad-loader script paths: /<32 hex>.js
bool IsDgaScriptPath(const std::wstring& pathOnly) {
    if (pathOnly.size() < 36) return false;
    size_t pos = 0;
    while ((pos = pathOnly.find(L'/', pos)) != std::wstring::npos) {
        if (pos + 36 <= pathOnly.size() &&
            pathOnly[pos + 33] == L'.' &&
            pathOnly[pos + 34] == L'j' &&
            pathOnly[pos + 35] == L's') {
            wchar_t after = (pos + 36 < pathOnly.size()) ? pathOnly[pos + 36] : L'\0';
            if (after == L'\0' || after == L'?' || after == L'#' || after == L'&') {
                bool allHex = true;
                for (size_t i = 1; i <= 32; ++i) {
                    if (!IsHexChar(pathOnly[pos + i])) { allHex = false; break; }
                }
                if (allHex) return true;
            }
        }
        ++pos;
    }
    return false;
}

std::unordered_set<std::wstring> g_blockedHosts;
std::recursive_mutex g_shieldsMutex;
bool g_initialized = false;

bool ParseFilterFileToSet(const std::filesystem::path& filterFilePath, std::unordered_set<std::wstring>& outSet) {
    std::ifstream file(filterFilePath);
    if (!file.is_open()) return false;

    std::string line;
    while (std::getline(file, line)) {
        // Strip carriage returns and leading spaces
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos) continue;
        if (line[start] == '#' || line[start] == '!') continue; // Comments

        std::string token = line.substr(start);

        // Remove 0.0.0.0 or 127.0.0.1 hosts prefix
        if (token.rfind("0.0.0.0 ", 0) == 0 || token.rfind("0.0.0.0\t", 0) == 0) {
            token = token.substr(8);
        } else if (token.rfind("127.0.0.1 ", 0) == 0 || token.rfind("127.0.0.1\t", 0) == 0) {
            token = token.substr(10);
        }

        // Trim token
        size_t dStart = token.find_first_not_of(" \t");
        if (dStart != std::string::npos) {
            token = token.substr(dStart);
            size_t dEnd = token.find_first_of(" \t#");
            if (dEnd != std::string::npos) {
                token = token.substr(0, dEnd);
            }
        }

        // Skip Adblock Plus / EasyList rules or invalid hostname characters
        if (token.length() > 3 && token.find('.') != std::string::npos &&
            token.find_first_of("/*^$#@[]|:") == std::string::npos) {
            std::wstring wDomain;
            wDomain.reserve(token.size());
            for (unsigned char ch : token) {
                wDomain.push_back(static_cast<wchar_t>(ch));
            }
            outSet.insert(ToLower(wDomain));
        }
    }
    return true;
}

} // namespace

void ShieldsEngine::Initialize() {
    {
        std::lock_guard<std::recursive_mutex> lock(g_shieldsMutex);
        if (g_initialized) return;
        for (const auto& domain : BUILTIN_BLOCKED_HOSTS) {
            g_blockedHosts.insert(domain);
        }
        g_initialized = true;
    }

    // Parse external filter file off-lock so concurrent navigation lookups never stall on file I/O
    std::filesystem::path hostPath = platform::ResolveResourcesDir() / "filters" / "adblock_hosts.txt";
    std::error_code ec;
    if (std::filesystem::exists(hostPath, ec) && !ec) {
        std::unordered_set<std::wstring> extraHosts;
        if (ParseFilterFileToSet(hostPath, extraHosts) && !extraHosts.empty()) {
            std::lock_guard<std::recursive_mutex> lock(g_shieldsMutex);
            g_blockedHosts.insert(extraHosts.begin(), extraHosts.end());
        }
    }
}

bool ShieldsEngine::LoadFilterList(const std::filesystem::path& filterFilePath) {
    std::unordered_set<std::wstring> extraHosts;
    if (!ParseFilterFileToSet(filterFilePath, extraHosts)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_shieldsMutex);
    g_blockedHosts.insert(extraHosts.begin(), extraHosts.end());
    return true;
}

void ShieldsEngine::AddBlockedHost(const std::wstring& host) {
    std::lock_guard<std::recursive_mutex> lock(g_shieldsMutex);
    if (!host.empty()) {
        g_blockedHosts.insert(ToLower(host));
    }
}

std::wstring ShieldsEngine::ExtractHost(const std::wstring& url) {
    if (url.empty()) return L"";
    std::wstring lower = ToLower(url);

    size_t schemePos = lower.find(L"://");
    size_t start = (schemePos != std::wstring::npos) ? schemePos + 3 : 0;

    // Include '\\' as authority terminator to match WHATWG URL / Chromium behavior
    size_t end = lower.find_first_of(L"/?#\\", start);
    std::wstring host = (end != std::wstring::npos) ? lower.substr(start, end - start) : lower.substr(start);

    // Strip userinfo (user:pass@)
    size_t atPos = host.rfind(L'@');
    if (atPos != std::wstring::npos) {
        host = host.substr(atPos + 1);
    }

    // Handle bracketed IPv6 [::1]:8080
    if (!host.empty() && host.front() == L'[') {
        size_t closeBr = host.find(L']');
        if (closeBr != std::wstring::npos) {
            return host.substr(0, closeBr + 1);
        }
        return L"";
    }

    // Strip port if present
    size_t colon = host.find(L':');
    if (colon != std::wstring::npos) {
        host = host.substr(0, colon);
    }
    // Strip trailing FQDN dots (e.g. "doubleclick.net." -> "doubleclick.net")
    while (!host.empty() && host.back() == L'.') {
        host.pop_back();
    }
    return host;
}

bool ShieldsEngine::IsAdOrTracker(const std::wstring& url) {
    if (url.empty()) return false;
    std::wstring lower = ToLower(url);

    // Never block browser extensions, internal adenix pages, or raw data/blob URIs
    if (lower.rfind(L"chrome-extension://", 0) == 0 ||
        lower.rfind(L"adenix://", 0) == 0 ||
        lower.rfind(L"data:", 0) == 0 ||
        lower.rfind(L"blob:", 0) == 0) {
        return false;
    }
    Initialize();

    std::wstring host = ExtractHost(lower);

    // First-party safe domain check: Never block application scripts / APIs on trusted content delivery sites
    if (host == L"gofile.io" || host.ends_with(L".gofile.io") ||
        host == L"pixeldrain.com" || host.ends_with(L".pixeldrain.com")) {
        return false;
    }

    // 1. Host & Suffix/Subdomain lookup (cap label checks to prevent O(K^2) CPU amplification)
    if (!host.empty()) {
        std::lock_guard<std::recursive_mutex> lock(g_shieldsMutex);
        if (g_blockedHosts.contains(host)) {
            return true;
        }

        // Check parent domains (e.g. ad.doubleclick.net -> doubleclick.net)
        size_t dotPos = 0;
        int labelsChecked = 0;
        if (host.size() > 255) {
            // For abnormally deep hostnames, check the last 6 labels from the right
            size_t tail = host.size();
            int dots = 0;
            while (tail > 0 && dots < 6) {
                --tail;
                if (host[tail] == L'.') ++dots;
            }
            dotPos = tail;
        }
        while (labelsChecked < 16 && (dotPos = host.find(L'.', dotPos)) != std::wstring::npos) {
            std::wstring parentDomain = host.substr(dotPos + 1);
            if (parentDomain.find(L'.') != std::wstring::npos) {
                if (g_blockedHosts.contains(parentDomain)) {
                    return true;
                }
            }
            dotPos++;
            labelsChecked++;
        }
    }

    // 2. Path & Host-Scoped Pattern Matching
    std::wstring pathOnly;
    size_t schemePos = lower.find(L"://");
    size_t pathStart = (schemePos != std::wstring::npos) ? lower.find(L'/', schemePos + 3) : std::wstring::npos;
    if (pathStart != std::wstring::npos) {
        pathOnly = lower.substr(pathStart);
    }
    if ((host == L"facebook.com" || host == L"www.facebook.com") &&
        (pathOnly == L"/tr" || pathOnly.rfind(L"/tr/", 0) == 0 || pathOnly.rfind(L"/tr?", 0) == 0)) {
        return true;
    }
    if ((host == L"yandex.ru" || host == L"mc.yandex.ru") &&
        (pathOnly == L"/metrika" || pathOnly.rfind(L"/metrika/", 0) == 0 || pathOnly.rfind(L"/metrika?", 0) == 0)) {
        return true;
    }
    if (lower.find(L"/pagead/") != std::wstring::npos ||
        lower.find(L"&ad_type=") != std::wstring::npos ||
        lower.find(L"/advertisement/") != std::wstring::npos ||
        lower.find(L"/banner_ads/") != std::wstring::npos ||
        lower.find(L"/popunder") != std::wstring::npos ||
        lower.find(L"/ads/serve") != std::wstring::npos ||
        lower.find(L"/p/pop/direct") != std::wstring::npos ||
        lower.find(L"/lv/esnk/") != std::wstring::npos ||
        lower.find(L"/sdk/v1/dd.p.js") != std::wstring::npos ||
        lower.find(L"video.instant.message.js") != std::wstring::npos ||
        lower.find(L"admanager.js") != std::wstring::npos ||
        lower.find(L"admanager.m.js") != std::wstring::npos ||
        lower.find(L"omid-session-client") != std::wstring::npos ||
        lower.find(L"/omweb-v1.js") != std::wstring::npos ||
        lower.find(L"/jwpsrv.js") != std::wstring::npos ||
        lower.find(L"/vast.xml") != std::wstring::npos ||
        lower.find(L"/vmap.xml") != std::wstring::npos ||
        lower.find(L"/preroll.xml") != std::wstring::npos ||
        lower.find(L"google-analytics.com/analytics.js") != std::wstring::npos ||
        lower.find(L"googletagmanager.com/gtm.js") != std::wstring::npos ||
        lower.find(L"googletagservices.com") != std::wstring::npos) {
        return true;
    }

    // 3. Daily-rotating DGA ad-proxy hosts & 32-hex hashed script loaders
    bool isTrustedDgaExempt =
        host == L"youtube.com" || host.ends_with(L".youtube.com") ||
        host == L"ytimg.com" || host.ends_with(L".ytimg.com") ||
        host == L"googlevideo.com" || host.ends_with(L".googlevideo.com") ||
        host == L"google.com" || host.ends_with(L".google.com") ||
        host == L"gstatic.com" || host.ends_with(L".gstatic.com") ||
        host == L"googleapis.com" || host.ends_with(L".googleapis.com") ||
        host == L"github.com" || host.ends_with(L".github.com") ||
        host == L"githubusercontent.com" || host.ends_with(L".githubusercontent.com") ||
        host == L"cloudflare.com" || host.ends_with(L".cloudflare.com") ||
        host == L"openai.com" || host.ends_with(L".openai.com") ||
        host == L"chatgpt.com" || host.ends_with(L".chatgpt.com");
    if (!isTrustedDgaExempt && (IsDgaAdHost(host) || IsDgaScriptPath(pathOnly))) {
        return true;
    }

    // 4. Cloaked gambling popunder search redirects (without blocking legitimate "pcie slot" or "css slotted" queries)
    if (lower.find(L"/search?") != std::wstring::npos &&
        (lower.find(L"citibet") != std::wstring::npos ||
         lower.find(L"bet88") != std::wstring::npos ||
         lower.find(L"gacor") != std::wstring::npos ||
         lower.find(L"togel") != std::wstring::npos ||
         lower.find(L"situs+slot") != std::wstring::npos ||
         lower.find(L"judi+slot") != std::wstring::npos ||
         lower.find(L"judi+online") != std::wstring::npos)) {
        return true;
    }

    return false;
}

bool ShieldsEngine::ShouldBlock(const std::wstring& url, bool shieldsEnabled) {
    if (!shieldsEnabled) return false;
    return IsAdOrTracker(url);
}

bool ShieldsEngine::IsScriptResource(const std::wstring& url) {
    std::wstring lower = ToLower(url);
    size_t qPos = lower.find_first_of(L"?#");
    std::wstring pathPart = (qPos != std::wstring::npos) ? lower.substr(0, qPos) : lower;
    if (pathPart.ends_with(L".js") ||
        pathPart.ends_with(L".mjs") ||
        pathPart.find(L"/js/") != std::wstring::npos ||
        pathPart.find(L"analytics.js") != std::wstring::npos ||
        pathPart.find(L"gtm.js") != std::wstring::npos) {
        return true;
    }
    return false;
}

bool ShieldsEngine::IsImageResource(const std::wstring& url) {
    std::wstring lower = ToLower(url);
    size_t qPos = lower.find_first_of(L"?#");
    std::wstring pathPart = (qPos != std::wstring::npos) ? lower.substr(0, qPos) : lower;
    if (pathPart.ends_with(L".png") ||
        pathPart.ends_with(L".jpg") ||
        pathPart.ends_with(L".jpeg") ||
        pathPart.ends_with(L".gif") ||
        pathPart.ends_with(L".webp") ||
        pathPart.ends_with(L".svg") ||
        pathPart.ends_with(L".ico")) {
        return true;
    }
    return false;
}

size_t ShieldsEngine::GetRuleCount() {
    Initialize();
    std::lock_guard<std::recursive_mutex> lock(g_shieldsMutex);
    return g_blockedHosts.size();
}

} // namespace adenix

