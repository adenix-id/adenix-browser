#ifndef _WIN32

#include "browser_engine_adapter.h"
#include "../downloads/download_accelerator_linux.h"
#include "../downloads/download_manager.h"
#include "../integrations/nexafect/nexafect_client.h"
#include "../localization/localization_manager.h"
#include "../navigation/navigation_controller.h"
#include "../shields/shields_engine.h"
#include "../storage/database_manager.h"
#include "../utils/platform_utils.h"

#include <cairo/cairo.h>
#include <gtk/gtk.h>
#include <jsc/jsc.h>
#include <webkit2/webkit2.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace adenix {

namespace {

std::string GuessMimeType(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".webp") return "image/webp";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".woff") return "font/woff";
    if (ext == ".ttf") return "font/ttf";
    if (ext == ".txt") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

std::string Base64EncodeBytes(const uint8_t* data, size_t len) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64[(v >> 18) & 0x3F]);
        out.push_back(kB64[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kB64[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kB64[v & 0x3F] : '=');
    }
    return out;
}

cairo_status_t CairoWritePngVec(void* closure, const unsigned char* data, unsigned int length) {
    auto* vec = reinterpret_cast<std::vector<uint8_t>*>(closure);
    vec->insert(vec->end(), data, data + length);
    return CAIRO_STATUS_SUCCESS;
}

std::string EscapeJsSingleQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\'': out += "\\'"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string ReadFileBytes(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::string ParseSimpleJsonField(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return "";
    ++pos;
    std::string out;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            ++pos;
        }
        out.push_back(json[pos++]);
    }
    return out;
}

// Registry of installed extensions / userscripts (including built-in NexaFetch)
struct LinuxExtensionRecord {
    std::wstring id;
    std::wstring name;
    bool isEnabled = true;
    std::filesystem::path folderPath;
    std::wstring popupRelPath;
    std::wstring iconRelPath;
    bool isBuiltin = false;
};

std::mutex g_extMutex;
std::vector<LinuxExtensionRecord> g_extensions;
bool g_extLoaded = false;

std::string EscapeHtml(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::filesystem::path GetLinuxExtensionsRegistryPath() {
    return platform::GetUserDataRootDir() / "extensions_linux.txt";
}

void SaveUserExtensionsRegistryLocked() {
    std::filesystem::path regPath = GetLinuxExtensionsRegistryPath();
    std::error_code ec;
    std::filesystem::create_directories(regPath.parent_path(), ec);
    std::ofstream ofs(regPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;
    for (const auto& rec : g_extensions) {
        if (rec.isBuiltin) continue;
        ofs << platform::WideToUtf8(rec.id) << "\t"
            << (rec.isEnabled ? "1" : "0") << "\t"
            << rec.folderPath.string() << "\n";
    }
}

void LoadExtensionFromFolderLocked(const std::filesystem::path& dir, const std::wstring& forcedId, bool enabled) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return;
    std::string manifest = ReadFileBytes(dir / "manifest.json");
    std::string name = ParseSimpleJsonField(manifest, "name");
    if (name.empty()) name = dir.filename().string();
    std::string popup = ParseSimpleJsonField(manifest, "default_popup");
    std::string icon = ParseSimpleJsonField(manifest, "48");
    if (icon.empty()) icon = ParseSimpleJsonField(manifest, "128");
    if (icon.empty()) icon = ParseSimpleJsonField(manifest, "32");
    if (icon.empty()) icon = ParseSimpleJsonField(manifest, "16");
    std::wstring extId = forcedId.empty() ? platform::Utf8ToWide("ext_" + dir.filename().string()) : forcedId;

    LinuxExtensionRecord rec;
    rec.id = extId;
    rec.name = platform::Utf8ToWide(name);
    rec.isEnabled = enabled;
    rec.folderPath = dir;
    rec.popupRelPath = platform::Utf8ToWide(popup);
    rec.iconRelPath = platform::Utf8ToWide(icon);
    rec.isBuiltin = false;

    g_extensions.erase(
        std::remove_if(g_extensions.begin(), g_extensions.end(),
                       [&](const LinuxExtensionRecord& r) { return r.id == extId; }),
        g_extensions.end());
    g_extensions.push_back(std::move(rec));
}

void EnsureBuiltinExtensionsLoaded() {
    std::lock_guard<std::mutex> lock(g_extMutex);
    if (g_extLoaded) return;
    g_extLoaded = true;

    std::filesystem::path nexaDir = platform::ResolveResourcesDir() / "extensions" / "nexafetch";
    std::error_code ec;
    if (std::filesystem::exists(nexaDir, ec)) {
        LinuxExtensionRecord rec;
        rec.id = L"nexafetch";
        rec.name = L"NexaFetch Download Manager";
        rec.isEnabled = true;
        rec.folderPath = nexaDir;
        rec.popupRelPath = L"popup.html";
        rec.iconRelPath = L"icons/icon-48.png";
        rec.isBuiltin = true;
        g_extensions.push_back(rec);
    }

    std::filesystem::path waDir = platform::ResolveResourcesDir() / "extensions" / "whatsapp-blur";
    if (std::filesystem::exists(waDir, ec)) {
        LinuxExtensionRecord rec;
        rec.id = L"wa_privacy_blur";
        rec.name = L"WA Privacy Blur";
        rec.isEnabled = true;
        rec.folderPath = waDir;
        rec.popupRelPath = L"popup.html";
        rec.iconRelPath = L"";
        rec.isBuiltin = true;
        g_extensions.push_back(rec);
    }

    // Load persisted user unpacked extensions
    std::ifstream ifs(GetLinuxExtensionsRegistryPath(), std::ios::binary);
    if (ifs.is_open()) {
        std::string line;
        while (std::getline(ifs, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t t1 = line.find('\t');
            size_t t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
            if (t1 == std::string::npos || t2 == std::string::npos) continue;
            std::wstring id = platform::Utf8ToWide(line.substr(0, t1));
            bool en = (line.substr(t1 + 1, t2 - t1 - 1) != "0");
            std::filesystem::path dir(line.substr(t2 + 1));
            LoadExtensionFromFolderLocked(dir, id, en);
        }
    }
}

void ServeFileToSchemeRequest(WebKitURISchemeRequest* request, const std::filesystem::path& filePath) {
    std::string data = ReadFileBytes(filePath);
    if (data.empty()) {
        GError* err = g_error_new(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Resource not found: %s", filePath.c_str());
        webkit_uri_scheme_request_finish_error(request, err);
        g_error_free(err);
        return;
    }
    GInputStream* stream = g_memory_input_stream_new_from_data(
        g_memdup2(data.data(), data.size()),
        static_cast<gssize>(data.size()),
        g_free);
    std::string mime = GuessMimeType(filePath);
    webkit_uri_scheme_request_finish(request, stream, static_cast<gint64>(data.size()), mime.c_str());
    g_object_unref(stream);
}

void OnAdenixSchemeRequest(WebKitURISchemeRequest* request, gpointer /*user_data*/) {
    const char* uri = webkit_uri_scheme_request_get_uri(request);
    if (!uri) return;
    std::string uriStr(uri);

    // Strip "adenix://"
    std::string rest = uriStr;
    const std::string scheme = "adenix://";
    if (rest.rfind(scheme, 0) == 0) {
        rest = rest.substr(scheme.size());
    }
    // Strip query and hash
    size_t cut = rest.find_first_of("?#");
    if (cut != std::string::npos) {
        rest = rest.substr(0, cut);
    }
    while (!rest.empty() && rest.back() == '/') rest.pop_back();

    // Split host and optional subpath
    std::string host = rest;
    std::string subPath;
    size_t slash = rest.find('/');
    if (slash != std::string::npos) {
        host = rest.substr(0, slash);
        subPath = rest.substr(slash + 1);
    }

    // Security: disallow path traversal
    if (rest.find("..") != std::string::npos) {
        GError* err = g_error_new(G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "Invalid resource path");
        webkit_uri_scheme_request_finish_error(request, err);
        g_error_free(err);
        return;
    }

    std::filesystem::path resDir = platform::ResolveResourcesDir();
    std::filesystem::path pagesDir = resDir / "pages";
    std::error_code ec;

    // 1. Direct relative asset under pages/ (e.g. adenix://newtab/adenix-shell.css or adenix://settings/adenix-shell.js)
    if (!subPath.empty()) {
        std::filesystem::path p1 = pagesDir / subPath;
        if (std::filesystem::exists(p1, ec) && std::filesystem::is_regular_file(p1, ec)) {
            ServeFileToSchemeRequest(request, p1);
            return;
        }
        std::filesystem::path p2 = resDir / subPath;
        if (std::filesystem::exists(p2, ec) && std::filesystem::is_regular_file(p2, ec)) {
            ServeFileToSchemeRequest(request, p2);
            return;
        }
    }

    // 2. Direct asset when host itself is a filename (e.g. adenix://icons/adenix_logo.png or adenix://adenix-shell.css)
    if (host == "icons" || host == "scripts" || host == "locales" || host == "extensions") {
        std::filesystem::path p = resDir / host / subPath;
        if (std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec)) {
            ServeFileToSchemeRequest(request, p);
            return;
        }
    }
    std::filesystem::path directPage = pagesDir / host;
    if (std::filesystem::exists(directPage, ec) && std::filesystem::is_regular_file(directPage, ec)) {
        ServeFileToSchemeRequest(request, directPage);
        return;
    }

    // 3. Map internal route names -> pages/<name>.html
    std::string lowerHost = host;
    std::transform(lowerHost.begin(), lowerHost.end(), lowerHost.begin(), ::tolower);
    if (lowerHost.empty()) lowerHost = "newtab";

    std::filesystem::path htmlPath = pagesDir / (lowerHost + ".html");
    if (!std::filesystem::exists(htmlPath, ec)) {
        htmlPath = pagesDir / "error.html";
    }
    ServeFileToSchemeRequest(request, htmlPath);
}

void OnAdenixExtSchemeRequest(WebKitURISchemeRequest* request, gpointer /*user_data*/) {
    EnsureBuiltinExtensionsLoaded();
    const char* uri = webkit_uri_scheme_request_get_uri(request);
    if (!uri) return;
    std::string rest(uri);
    const std::string scheme = "adenix-ext://";
    if (rest.rfind(scheme, 0) == 0) rest = rest.substr(scheme.size());
    size_t cut = rest.find_first_of("?#");
    if (cut != std::string::npos) rest = rest.substr(0, cut);
    if (rest.find("..") != std::string::npos) {
        GError* err = g_error_new(G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "Invalid path");
        webkit_uri_scheme_request_finish_error(request, err);
        g_error_free(err);
        return;
    }

    size_t slash = rest.find('/');
    std::string extId = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string rel = (slash == std::string::npos) ? "popup.html" : rest.substr(slash + 1);

    std::filesystem::path baseDir;
    {
        std::lock_guard<std::mutex> lock(g_extMutex);
        std::wstring wId = platform::Utf8ToWide(extId);
        for (const auto& rec : g_extensions) {
            if (rec.id == wId) {
                baseDir = rec.folderPath;
                break;
            }
        }
    }
    if (baseDir.empty()) {
        baseDir = platform::ResolveResourcesDir() / "extensions" / extId;
    }
    ServeFileToSchemeRequest(request, baseDir / rel);
}

// Bridge shim injected into WebKit pages so all 14 existing adenix:// HTML/JS pages
// and page_translator.cpp work identically via window.chrome.webview!
const char* kWebViewBridgeShimJs = R"JS(
(function() {
  if (window.__adenixBridgeInstalled) return;
  window.__adenixBridgeInstalled = true;
  const listeners = new Set();
  window.__adenixDispatchMessage = function(payload) {
    let data = payload;
    if (typeof payload === 'string') {
      try { data = JSON.parse(payload); } catch (_) { data = payload; }
    }
    const evt = { data: data, type: 'message' };
    listeners.forEach(function(fn) {
      try { fn(evt); } catch (e) { console.error('Adenix bridge listener error:', e); }
    });
  };
  window.chrome = window.chrome || {};
  window.chrome.webview = {
    postMessage: function(msg) {
      const str = (typeof msg === 'string') ? msg : JSON.stringify(msg);
      if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.adenixBridge) {
        window.webkit.messageHandlers.adenixBridge.postMessage(str);
      }
    },
    addEventListener: function(type, fn) {
      if (type === 'message' && typeof fn === 'function') listeners.add(fn);
    },
    removeEventListener: function(type, fn) {
      if (type === 'message') listeners.delete(fn);
    }
  };
})();
)JS";

// Cosmetic + runtime script Adenix Shields protection (stealth parity with Windows v1.3.46)
const char* kShieldsScriptJs = R"JS(
(function() {
  if (window.location.protocol === 'adenix:' || window.location.protocol === 'adenix-ext:') return;
  if (window.__adenixShieldsActive) return;
  window.__adenixShieldsActive = true;
  const blockedPatterns = [
    'doubleclick.net', 'googlesyndication.com', 'googleadservices.com',
    'adservice.google.', 'google-analytics.com', 'googletagmanager.com',
    'connect.facebook.net', 'popads.net', 'popcash.net', 'popmyads.com',
    'adsterra.com', 'highcpmgate.com', 'effectivecpmgate.com', 'propellerads.com',
    'criteo.net', 'taboola.com', 'outbrain.com', 'monetag.com', 'hilltopads.com',
    'clickadu.com', 'galaksion.com', 'ad-maven.com', 'admaven.com', 'exoclick.com',
    'exdynsrv.com', 'exosrv.com', 'tsyndicate.com', 'magsrv.com', 'realsrv.com',
    'acscdn.com', 'onclkds.com', 'onclickmax.com', 'onclickalgo.com',
    'pushame.com', 'notifpush.com', 'rtmark.net', 'juicyads.com', 'runative',
    'samletfalco.com', 'btbcampus.org', 'baggycurrent.com', 'pleasingstudio.com',
    'wpadmngr.com', 'metricswpsh.com', 'famulusgirshes.com', 'ragtagscanella.com',
    'dodgyfactoid', 'acclaimedbread', 'chubbyexemplary', 'sangleygunsman',
    'hdbtop.com', 'betteradsystem.com', 'kettledroopingcontinuation', 'humeraldurezza'
  ];
  const affiliatePatterns = [
    's.shopee.co.id', 'spf.shopee.co.id', 'shope.ee',
    'vt.tokopedia.com', 'tokopedia.link', 'c.lazada.co.id',
    'invol.co', 'accesstrade'
  ];
  function isOAuthUrl(u) {
    const low = String(u || '').toLowerCase();
    return low.indexOf('accounts.google.') !== -1 ||
           low.indexOf('login.microsoftonline.') !== -1 ||
           low.indexOf('appleid.apple.com') !== -1 ||
           low.indexOf('facebook.com/dialog') !== -1 ||
           low.indexOf('/oauth') !== -1 ||
           low.indexOf('/auth/') !== -1 ||
           low.indexOf('/signin') !== -1 ||
           low.indexOf('meta.com') !== -1;
  }
  function isDgaAdUrl(u) {
    try {
      const parsed = new URL(String(u || ''), window.location.href);
      const h = (parsed.hostname || '').toLowerCase();
      const p = (parsed.pathname || '').toLowerCase();
      if (h.indexOf('youtube.com') !== -1 || h.indexOf('google.com') !== -1 ||
          h.indexOf('github.com') !== -1 || h.indexOf('cloudflare.com') !== -1) return false;
      if (/^[a-f0-9]{8,16}\.[a-f0-9]{8,16}\.[a-z]{2,4}$/.test(h)) return true;
      if (/\/[a-f0-9]{32}\.js($|\?)/.test(p)) return true;
    } catch (_) {}
    return false;
  }
  function isCrossOrigin(u) {
    try {
      const th = new URL(String(u || ''), window.location.href).hostname.toLowerCase();
      const ch = (window.location.hostname || '').toLowerCase();
      if (!th || !ch) return false;
      return th !== ch && !th.endsWith('.' + ch) && !ch.endsWith('.' + th);
    } catch (_) { return false; }
  }
  function isEmbedOrVideoPage() {
    try {
      const h = (window.location.hostname || '').toLowerCase();
      if (h.indexOf('youtube.com') !== -1 || h.indexOf('youtu.be') !== -1 ||
          h.indexOf('github.com') !== -1 || h.indexOf('google.com') !== -1) return false;
      const p = (window.location.pathname || '').toLowerCase();
      return p.indexOf('/e/') === 0 || p.indexOf('/embed/') !== -1 ||
             p.indexOf('/v/') === 0 || !!document.querySelector('iframe[allowfullscreen]');
    } catch (_) { return false; }
  }
  function isBlocked(u) {
    if (!u || typeof u !== 'string') return false;
    const low = u.toLowerCase();
    for (let i = 0; i < blockedPatterns.length; i++) {
      if (low.indexOf(blockedPatterns[i]) !== -1) return true;
    }
    return isDgaAdUrl(u);
  }
  function isAffiliate(u) {
    const low = String(u || '').toLowerCase();
    for (let i = 0; i < affiliatePatterns.length; i++) {
      if (low.indexOf(affiliatePatterns[i]) !== -1) return true;
    }
    return false;
  }
  function notifyBlocked(u) {
    try {
      if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.adenixShields) {
        window.webkit.messageHandlers.adenixShields.postMessage(String(u));
      }
    } catch (_) {}
  }
  function createFakePopupWindow(u) {
    const noop = function() {};
    return {
      closed: false,
      opener: window,
      name: '',
      focus: noop,
      blur: noop,
      close: function() { this.closed = true; },
      postMessage: noop,
      stop: noop,
      print: noop,
      scrollTo: noop,
      scrollBy: noop,
      resizeTo: noop,
      moveTo: noop,
      addEventListener: noop,
      removeEventListener: noop,
      location: { href: String(u || 'about:blank'), replace: noop, assign: noop, reload: noop },
      document: { write: noop, writeln: noop, open: noop, close: noop, body: { appendChild: noop } }
    };
  }
  const origFetch = window.fetch;
  if (origFetch) {
    window.fetch = function(input, init) {
      const url = (typeof input === 'string') ? input : (input && input.url ? input.url : '');
      if (isBlocked(url)) {
        notifyBlocked(url);
        const surrogate = 'window.canRunAds=true;window.isAdBlockActive=false;window.adblockDetected=false;';
        return Promise.resolve(new Response(surrogate, {
          status: 200,
          headers: { 'Content-Type': 'application/javascript; charset=utf-8' }
        }));
      }
      return origFetch.apply(this, arguments);
    };
  }
  const origOpen = XMLHttpRequest.prototype.open;
  XMLHttpRequest.prototype.open = function(method, url) {
    if (isBlocked(String(url || ''))) {
      notifyBlocked(String(url));
      this.__adenixBlocked = true;
      return;
    }
    return origOpen.apply(this, arguments);
  };
  const origSend = XMLHttpRequest.prototype.send;
  XMLHttpRequest.prototype.send = function() {
    if (this.__adenixBlocked) return;
    return origSend.apply(this, arguments);
  };
  const origWinOpen = window.open;
  window.open = function(url, target, features) {
    const uStr = (url && typeof url === 'string') ? url : '';
    const uLow = uStr.toLowerCase();
    if (!isOAuthUrl(uLow)) {
      if (uLow && (isBlocked(uStr) || (isAffiliate(uStr) && isCrossOrigin(uStr)))) {
        notifyBlocked(uStr);
        return createFakePopupWindow(uStr);
      }
      if (isEmbedOrVideoPage() && (!uStr || uLow === 'about:blank' || isCrossOrigin(uStr))) {
        notifyBlocked(uStr || 'about:blank');
        return createFakePopupWindow(uStr);
      }
    }
    return origWinOpen.apply(this, arguments);
  };
  document.addEventListener('click', function(e) {
    try {
      const link = e.target && e.target.closest ? e.target.closest('a') : null;
      if (link && link.href && !link.hasAttribute('data-adenix-native-download')) {
        const h = String(link.href);
        if (!isOAuthUrl(h) && (isBlocked(h) || (isAffiliate(h) && isCrossOrigin(h)))) {
          e.preventDefault();
          e.stopPropagation();
          e.stopImmediatePropagation();
          notifyBlocked(h);
          link.remove();
          return false;
        }
      }
    } catch (_) {}
  }, true);
  const origAnchorClick = HTMLAnchorElement.prototype.click;
  HTMLAnchorElement.prototype.click = function() {
    try {
      if (!this.hasAttribute('data-adenix-native-download')) {
        const h = String(this.href || '');
        const isBlank = (this.target === '_blank');
        if (!isOAuthUrl(h) && (isBlocked(h) || (isAffiliate(h) && isCrossOrigin(h)) ||
            (isBlank && isEmbedOrVideoPage() && isCrossOrigin(h)))) {
          notifyBlocked(h);
          return;
        }
      }
    } catch (_) {}
    return origAnchorClick.apply(this, arguments);
  };
  function stripClickjackOverlays() {
    try {
      if (!isEmbedOrVideoPage()) return;
      const vw = window.innerWidth || document.documentElement.clientWidth || 0;
      const vh = window.innerHeight || document.documentElement.clientHeight || 0;
      if (vw < 200 || vh < 200) return;
      const nodes = document.querySelectorAll('div, a, section, ins');
      for (let i = 0; i < nodes.length; ++i) {
        const el = nodes[i];
        if (!el || el.id === 'vv-vpn' || el.id === 'player' || el.id === 'videq_iframe') continue;
        if (el.classList && (el.classList.contains('video-link') || el.classList.contains('video-content'))) continue;
        if (el.querySelector && el.querySelector('video, iframe[id="videq_iframe"], iframe.vv-player')) continue;
        const cs = getComputedStyle(el);
        if (cs.position !== 'fixed') continue;
        if (!(parseInt(cs.zIndex || '0', 10) >= 2147480000)) continue;
        const r = el.getBoundingClientRect();
        const coversWide = (r.width >= vw * 0.7 && r.height >= vh * 0.5);
        const isInvisible = (parseFloat(cs.opacity || '1') <= 0.05) ||
                            (cs.backgroundColor === 'rgba(0, 0, 0, 0)' || cs.backgroundColor === 'transparent');
        if (coversWide && isInvisible) {
          el.style.setProperty('display', 'none', 'important');
          el.style.setProperty('pointer-events', 'none', 'important');
          el.remove();
        }
      }
    } catch (_) {}
  }
  setInterval(stripClickjackOverlays, 600);
  const css = 'ins.adsbygoogle, [id^="google_ads_iframe"], .adsbygoogle, .ad-banner, .ad-container, iframe[src*="doubleclick.net"], iframe[src*="googlesyndication.com"] { display: none !important; }';
  function injectCss() {
    const parent = document.head || document.documentElement;
    if (!parent) return false;
    const style = document.createElement('style');
    style.textContent = css;
    parent.appendChild(style);
    return true;
  }
  if (!injectCss()) {
    document.addEventListener('DOMContentLoaded', injectCss, { once: true });
  }
})();
)JS";

std::string NormalizeDisplayUrl(const std::string& rawUri) {
    if (rawUri.rfind("adenix://", 0) == 0) {
        // Keep clean adenix://page without trailing slash
        std::string s = rawUri;
        while (s.size() > 9 && s.back() == '/') s.pop_back();
        return s;
    }
    return rawUri;
}

class WebKitBrowserView;
std::mutex g_viewMapMutex;
std::unordered_map<WebKitWebView*, WebKitBrowserView*> g_viewByWidget;
std::unordered_map<WebKitWebContext*, int> g_normalCacheViewsByContext;

WebKitCacheModel DesiredCacheModelLocked(WebKitWebContext* context) {
    if (!context) return WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER;
    auto it = g_normalCacheViewsByContext.find(context);
    int normalCount = (it != g_normalCacheViewsByContext.end()) ? it->second : 0;
    return normalCount > 0 ? WEBKIT_CACHE_MODEL_WEB_BROWSER : WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER;
}

void ApplyContextCacheModelUnlocked(WebKitWebContext* context, WebKitCacheModel desired) {
    if (!context) return;
    if (webkit_web_context_get_cache_model(context) != desired) {
        webkit_web_context_set_cache_model(context, desired);
    }
}

class WebKitBrowserView : public IBrowserView, public std::enable_shared_from_this<WebKitBrowserView> {
public:
    WebKitBrowserView(WebKitWebContext* context, bool isDarkTheme, WebKitWebView* relatedView = nullptr,
                      bool isTorContext = false, bool isPrivateContext = false)
        : context_(context), isDarkTheme_(isDarkTheme), isTorContext_(isTorContext), isPrivateContext_(isPrivateContext) {
        ucm_ = webkit_user_content_manager_new();

        webkit_user_content_manager_register_script_message_handler(ucm_, "adenixBridge");
        webkit_user_content_manager_register_script_message_handler(ucm_, "adenixShields");

        g_signal_connect(ucm_, "script-message-received::adenixBridge",
                         G_CALLBACK(OnBridgeMessageStatic), this);
        g_signal_connect(ucm_, "script-message-received::adenixShields",
                         G_CALLBACK(OnShieldsMessageStatic), this);

        if (relatedView) {
            webView_ = WEBKIT_WEB_VIEW(g_object_new(
                WEBKIT_TYPE_WEB_VIEW,
                "related-view", relatedView,
                "user-content-manager", ucm_,
                nullptr));
            context_ = webkit_web_view_get_context(webView_);
        } else {
            webView_ = WEBKIT_WEB_VIEW(g_object_new(
                WEBKIT_TYPE_WEB_VIEW,
                "web-context", context_,
                "user-content-manager", ucm_,
                nullptr));
        }
        g_object_ref_sink(webView_);

        WebKitSettings* settings = webkit_web_view_get_settings(webView_);
        webkit_settings_set_enable_developer_extras(settings, TRUE);
        webkit_settings_set_enable_javascript(settings, TRUE);
        webkit_settings_set_enable_smooth_scrolling(settings, TRUE);
        webkit_settings_set_enable_webgl(settings, TRUE);
        webkit_settings_set_enable_media_stream(settings, TRUE);
        webkit_settings_set_enable_mediasource(settings, TRUE);
        webkit_settings_set_enable_webrtc(settings, TRUE);
        webkit_settings_set_enable_html5_database(settings, TRUE);
        webkit_settings_set_enable_html5_local_storage(settings, TRUE);
        webkit_settings_set_enable_page_cache(settings, TRUE);
        webkit_settings_set_enable_back_forward_navigation_gestures(settings, TRUE);
        bool hwAccel = true;
        if (DatabaseManager::Instance().IsOpen()) {
            hwAccel = (DatabaseManager::Instance().GetSetting("hardware_acceleration", "true") != "false");
        }
        webkit_settings_set_hardware_acceleration_policy(
            settings,
            hwAccel ? WEBKIT_HARDWARE_ACCELERATION_POLICY_ON_DEMAND : WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
        defaultUserAgent_ = webkit_settings_get_user_agent(settings)
            ? webkit_settings_get_user_agent(settings)
            : "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Safari/605.1.15 Adenix/1.3.47";

        ApplyShieldsScript();
        ApplyThemeBackground();

        WebKitCacheModel desiredCacheModel = WEBKIT_CACHE_MODEL_WEB_BROWSER;
        bool updateCacheModel = false;
        {
            std::lock_guard<std::mutex> lock(g_viewMapMutex);
            g_viewByWidget[webView_] = this;
            if (context_) {
                g_normalCacheViewsByContext[context_] += 1;
                desiredCacheModel = DesiredCacheModelLocked(context_);
                updateCacheModel = true;
            }
        }
        if (updateCacheModel) {
            ApplyContextCacheModelUnlocked(context_, desiredCacheModel);
        }

        // Connect WebKitWebView signals
        g_signal_connect(webView_, "load-changed", G_CALLBACK(OnLoadChangedStatic), this);
        g_signal_connect(webView_, "load-failed", G_CALLBACK(OnLoadFailedStatic), this);
        g_signal_connect(webView_, "web-process-terminated", G_CALLBACK(OnWebProcessTerminatedStatic), this);
        g_signal_connect(webView_, "notify::title", G_CALLBACK(OnTitleChangedStatic), this);
        g_signal_connect(webView_, "notify::uri", G_CALLBACK(OnUriChangedStatic), this);
        g_signal_connect(webView_, "notify::favicon", G_CALLBACK(OnFaviconChangedStatic), this);
        g_signal_connect(webView_, "notify::is-playing-audio", G_CALLBACK(OnAudioChangedStatic), this);
        g_signal_connect(webView_, "enter-fullscreen", G_CALLBACK(OnEnterFullScreenStatic), this);
        g_signal_connect(webView_, "leave-fullscreen", G_CALLBACK(OnLeaveFullScreenStatic), this);
        g_signal_connect(webView_, "mouse-target-changed", G_CALLBACK(OnMouseTargetChangedStatic), this);
        g_signal_connect(webView_, "decide-policy", G_CALLBACK(OnDecidePolicyStatic), this);
        g_signal_connect(webView_, "create", G_CALLBACK(OnCreateWindowStatic), this);
        g_signal_connect(webView_, "permission-request", G_CALLBACK(OnPermissionRequestStatic), this);
        g_signal_connect(webView_, "authenticate", G_CALLBACK(OnAuthenticateStatic), this);
        g_signal_connect(webView_, "context-menu", G_CALLBACK(OnContextMenuStatic), this);
        g_signal_connect(webView_, "close", G_CALLBACK(OnCloseStatic), this);
    }

    ~WebKitBrowserView() override {
        Close();
    }

    void Navigate(const std::wstring& url) override {
        if (!webView_) return;
        suspended_ = false;
        currentUrl_ = url;
        std::string utf8 = platform::WideToUtf8(url);
        if (utf8.empty()) utf8 = "adenix://newtab";
        webkit_web_view_load_uri(webView_, utf8.c_str());
    }

    void GoBack() override {
        if (webView_ && webkit_web_view_can_go_back(webView_)) {
            webkit_web_view_go_back(webView_);
        }
    }

    void GoForward() override {
        if (webView_ && webkit_web_view_can_go_forward(webView_)) {
            webkit_web_view_go_forward(webView_);
        }
    }

    void Reload() override {
        if (!webView_) return;
        if (suspended_) { Resume(); return; }
        webkit_web_view_reload(webView_);
    }

    void ReloadBypassingCache() override {
        if (!webView_) return;
        if (suspended_) { Resume(); return; }
        webkit_web_view_reload_bypass_cache(webView_);
    }

    void Stop() override {
        if (webView_) webkit_web_view_stop_loading(webView_);
    }

    bool CanGoBack() const override {
        return webView_ && webkit_web_view_can_go_back(webView_);
    }

    bool CanGoForward() const override {
        return webView_ && webkit_web_view_can_go_forward(webView_);
    }

    bool Suspend() override {
        if (!webView_ || suspended_) return false;
        std::wstring cur = GetCurrentUrl();
        if (cur.empty() || cur == L"about:blank" || cur.rfind(L"adenix://", 0) == 0) {
            return false;
        }
        suspendedUrl_ = cur;
        suspendedTitle_ = GetCurrentTitle();
        suspended_ = true;
        webkit_web_view_stop_loading(webView_);
        webkit_web_view_load_html(webView_, "<!doctype html><html><body style='background:#0F172A;'></body></html>", "about:blank");
        return true;
    }

    bool Resume() override {
        if (!webView_ || !suspended_) return false;
        suspended_ = false;
        std::wstring target = (!suspendedUrl_.empty() && suspendedUrl_ != L"about:blank")
                                  ? suspendedUrl_
                                  : currentUrl_;
        if (!target.empty() && target != L"about:blank") {
            Navigate(target);
        } else {
            webkit_web_view_reload(webView_);
        }
        return true;
    }

    bool IsSuspended() const override { return suspended_; }

    void SetLowMemoryTarget(bool low) override {
        if (lowMemoryTarget_ == low) return;
        lowMemoryTarget_ = low;
        if (webView_) {
            if (WebKitSettings* settings = webkit_web_view_get_settings(webView_)) {
                webkit_settings_set_enable_page_cache(settings, low ? FALSE : TRUE);
            }
        }
        if (context_) {
            WebKitCacheModel desiredCacheModel = WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER;
            {
                std::lock_guard<std::mutex> lock(g_viewMapMutex);
                int& count = g_normalCacheViewsByContext[context_];
                if (low) {
                    if (count > 0) --count;
                } else {
                    ++count;
                }
                desiredCacheModel = DesiredCacheModelLocked(context_);
                if (count <= 0) {
                    g_normalCacheViewsByContext.erase(context_);
                }
            }
            ApplyContextCacheModelUnlocked(context_, desiredCacheModel);
        }
    }

    void SetMuted(bool muted) override {
        if (webView_) webkit_web_view_set_is_muted(webView_, muted ? TRUE : FALSE);
    }

    bool IsMuted() const override {
        return webView_ && webkit_web_view_get_is_muted(webView_);
    }

    void SetBounds(const RECT& bounds) override {
        if (!webView_) return;
        int w = static_cast<int>(bounds.right - bounds.left);
        int h = static_cast<int>(bounds.bottom - bounds.top);
        if (w > 0 && h > 0) {
            gtk_widget_set_size_request(GTK_WIDGET(webView_), w, h);
        }
    }

    void SetVisible(bool visible) override {
        if (!webView_) return;
        if (visible) gtk_widget_show(GTK_WIDGET(webView_));
        else gtk_widget_hide(GTK_WIDGET(webView_));
    }

    void ForceRepaint() override {
        if (!webView_ || suspended_) return;
        GtkWidget* w = GTK_WIDGET(webView_);
        gtk_widget_queue_draw(w);
        if (GdkWindow* win = gtk_widget_get_window(w)) {
            gdk_window_invalidate_rect(win, nullptr, TRUE);
        }
        // Trigger a 1-frame non-destructive WebKit compositor repaint commit on X11 SHM
        static const char* kRepaintKickJs =
            "(function(){try{var d=document.documentElement;if(d&&!d.__adxKick){"
            "d.__adxKick=1;var prev=d.style.opacity;d.style.opacity='0.999';"
            "requestAnimationFrame(function(){d.style.opacity=prev;d.__adxKick=0;});"
            "}}catch(_){}})();";
        webkit_web_view_evaluate_javascript(webView_, kRepaintKickJs, -1,
                                            nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void NotifyParentPositionChanged() override {}

    void Close() override {
        *alive_ = false;
        if (!webView_) return;
        WebKitCacheModel desiredCacheModel = WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER;
        bool updateCacheModel = false;
        {
            std::lock_guard<std::mutex> lock(g_viewMapMutex);
            g_viewByWidget.erase(webView_);
            if (context_ && !lowMemoryTarget_) {
                auto it = g_normalCacheViewsByContext.find(context_);
                if (it != g_normalCacheViewsByContext.end()) {
                    if (it->second > 0) --it->second;
                    desiredCacheModel = DesiredCacheModelLocked(context_);
                    updateCacheModel = true;
                    if (it->second <= 0) {
                        g_normalCacheViewsByContext.erase(it);
                    }
                }
            }
        }
        if (updateCacheModel) {
            ApplyContextCacheModelUnlocked(context_, desiredCacheModel);
        }
        lowMemoryTarget_ = true;
        g_signal_handlers_disconnect_by_data(webView_, this);
        if (ucm_) {
            g_signal_handlers_disconnect_by_data(ucm_, this);
            g_object_unref(ucm_);
            ucm_ = nullptr;
        }
        GtkWidget* parent = gtk_widget_get_parent(GTK_WIDGET(webView_));
        if (parent && GTK_IS_CONTAINER(parent)) {
            gtk_container_remove(GTK_CONTAINER(parent), GTK_WIDGET(webView_));
        }
        g_object_unref(webView_);
        webView_ = nullptr;
    }

    void SetShieldsEnabled(bool enabled) override {
        shieldsEnabled_ = enabled;
        ApplyShieldsScript();
    }

    bool IsShieldsEnabled() const override { return shieldsEnabled_; }

    void SetOnTrackerBlocked(std::function<void(const std::wstring&)> cb) override {
        onTrackerBlocked_ = std::move(cb);
    }

    void SetOnAcceleratorKey(std::function<bool(UINT, bool, bool, bool)> cb) override {
        onAcceleratorKey_ = std::move(cb);
    }

    void SetOnDownloadStarting(std::function<bool(const std::wstring&, const std::wstring&)> cb) override {
        onDownloadStarting_ = std::move(cb);
    }

    void SetOnDownloadStartingWithContext(
        std::function<bool(const std::wstring&, const std::wstring&, const std::wstring&,
                           const std::wstring&, const std::wstring&)> cb) override {
        onDownloadStartingWithContext_ = std::move(cb);
    }

    void SetOnDownloadUpdated(std::function<void(uint64_t, bool, bool)> cb) override {
        onDownloadUpdated_ = std::move(cb);
    }

    void SetOnWebMessageReceived(std::function<void(const std::wstring&)> cb) override {
        onWebMessageReceived_ = std::move(cb);
    }

    void PostWebMessageJson(const std::wstring& messageJson) override {
        if (!webView_) return;
        std::string utf8 = platform::WideToUtf8(messageJson);
        std::string js = "if (window.__adenixDispatchMessage) { window.__adenixDispatchMessage('" +
                         EscapeJsSingleQuote(utf8) + "'); }";
        webkit_web_view_evaluate_javascript(webView_, js.c_str(), static_cast<gssize>(js.size()),
                                            nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void AddExtension(const std::wstring& folderPath,
                      std::function<void(bool, const std::wstring&, const std::wstring&, const std::wstring&)> cb) override {
        EnsureBuiltinExtensionsLoaded();
        std::filesystem::path dir(folderPath);
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            if (cb) cb(false, L"", L"", L"Extension folder not found");
            return;
        }
        std::wstring extId, extName;
        {
            std::lock_guard<std::mutex> lock(g_extMutex);
            LoadExtensionFromFolderLocked(dir, L"", true);
            if (!g_extensions.empty()) {
                extId = g_extensions.back().id;
                extName = g_extensions.back().name;
            }
            SaveUserExtensionsRegistryLocked();
        }
        if (cb) cb(true, extId, extName, L"");
    }

    void GetExtensions(std::function<void(bool, const std::vector<BrowserExtensionItem>&)> cb) override {
        EnsureBuiltinExtensionsLoaded();
        std::vector<BrowserExtensionItem> items;
        {
            std::lock_guard<std::mutex> lock(g_extMutex);
            for (const auto& rec : g_extensions) {
                BrowserExtensionItem item;
                item.id = rec.id;
                item.name = rec.name;
                item.isEnabled = rec.isEnabled;
                if (!rec.popupRelPath.empty()) {
                    item.popupUrl = L"adenix-ext://" + rec.id + L"/" + rec.popupRelPath;
                }
                if (!rec.iconRelPath.empty()) {
                    item.iconUrl = L"adenix-ext://" + rec.id + L"/" + rec.iconRelPath;
                }
                items.push_back(std::move(item));
            }
        }
        if (cb) cb(true, items);
    }

    void SetExtensionEnabled(const std::wstring& extId, bool enabled, std::function<void(bool)> cb) override {
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(g_extMutex);
            for (auto& rec : g_extensions) {
                if (rec.id == extId) {
                    rec.isEnabled = enabled;
                    ok = true;
                    break;
                }
            }
            if (ok) SaveUserExtensionsRegistryLocked();
        }
        if (cb) cb(ok);
    }

    void RemoveExtension(const std::wstring& extId, std::function<void(bool)> cb) override {
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(g_extMutex);
            auto it = std::remove_if(g_extensions.begin(), g_extensions.end(),
                                     [&](const LinuxExtensionRecord& r) { return r.id == extId && !r.isBuiltin; });
            if (it != g_extensions.end()) {
                g_extensions.erase(it, g_extensions.end());
                ok = true;
                SaveUserExtensionsRegistryLocked();
            }
        }
        if (cb) cb(ok);
    }

    void Focus() override {
        if (webView_) gtk_widget_grab_focus(GTK_WIDGET(webView_));
    }

    void ZoomIn() override {
        SetZoomFactor(std::min(5.0, GetZoomFactor() + 0.1));
    }

    void ZoomOut() override {
        SetZoomFactor(std::max(0.25, GetZoomFactor() - 0.1));
    }

    void ResetZoom() override {
        SetZoomFactor(1.0);
    }

    void SetZoomFactor(double factor) override {
        if (!webView_) return;
        factor = std::clamp(factor, 0.25, 5.0);
        webkit_web_view_set_zoom_level(webView_, factor);
        if (onZoomChanged_) onZoomChanged_(factor);
    }

    double GetZoomFactor() const override {
        return webView_ ? webkit_web_view_get_zoom_level(webView_) : 1.0;
    }

    void SetOnZoomChanged(std::function<void(double)> cb) override {
        onZoomChanged_ = std::move(cb);
    }

    void OpenDevTools() override {
        if (!webView_) return;
        WebKitWebInspector* inspector = webkit_web_view_get_inspector(webView_);
        if (inspector) webkit_web_inspector_show(inspector);
    }

    void ShowPrintUI() override {
        if (!webView_) return;
        WebKitPrintOperation* op = webkit_print_operation_new(webView_);
        GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(webView_));
        GtkWindow* win = GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr;
        webkit_print_operation_run_dialog(op, win);
        g_object_unref(op);
    }

    void ShowSaveAsUI() override {
        if (!webView_) return;
        GtkWidget* top = gtk_widget_get_toplevel(GTK_WIDGET(webView_));
        GtkWindow* win = GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : nullptr;
        GtkWidget* dlg = gtk_file_chooser_dialog_new(
            "Save Page As", win, GTK_FILE_CHOOSER_ACTION_SAVE,
            "_Cancel", GTK_RESPONSE_CANCEL,
            "_Save", GTK_RESPONSE_ACCEPT, nullptr);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), "page.mht");
        if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
            char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
            if (fn) {
                GFile* file = g_file_new_for_path(fn);
                webkit_web_view_save_to_file(webView_, file, WEBKIT_SAVE_MODE_MHTML, nullptr, nullptr, nullptr);
                g_object_unref(file);
                g_free(fn);
            }
        }
        gtk_widget_destroy(dlg);
    }

    void ShowFindInPage() override {
        // Handled by MainWindow find bar
    }

    void FindInPage(const std::wstring& term, bool forward, bool matchCase) override {
        if (!webView_) return;
        WebKitFindController* fc = webkit_web_view_get_find_controller(webView_);
        if (!fc) return;
        std::string utf8 = platform::WideToUtf8(term);
        if (utf8.empty()) {
            webkit_find_controller_search_finish(fc);
            lastFindTerm_.clear();
            return;
        }
        guint32 opts = WEBKIT_FIND_OPTIONS_WRAP_AROUND;
        if (!matchCase) opts |= WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE;
        if (!forward) opts |= WEBKIT_FIND_OPTIONS_BACKWARDS;

        if (utf8 == lastFindTerm_) {
            if (forward) webkit_find_controller_search_next(fc);
            else webkit_find_controller_search_previous(fc);
        } else {
            lastFindTerm_ = utf8;
            webkit_find_controller_search(fc, utf8.c_str(), opts, G_MAXUINT);
        }
    }

    void StopFindInPage() override {
        if (!webView_) return;
        WebKitFindController* fc = webkit_web_view_get_find_controller(webView_);
        if (fc) webkit_find_controller_search_finish(fc);
        lastFindTerm_.clear();
    }

    void ExecuteScript(const std::wstring& script, std::function<void(const std::wstring&)> cb) override {
        if (!webView_) {
            if (cb) cb(L"null");
            return;
        }
        std::string utf8 = platform::WideToUtf8(script);

        struct ScriptCbCtx {
            std::function<void(const std::wstring&)> cb;
        };
        auto* ctx = cb ? new ScriptCbCtx{std::move(cb)} : nullptr;

        webkit_web_view_evaluate_javascript(
            webView_,
            utf8.c_str(),
            static_cast<gssize>(utf8.size()),
            nullptr, nullptr, nullptr,
            ctx ? +[](GObject* src, GAsyncResult* res, gpointer ud) {
                std::unique_ptr<ScriptCbCtx> c(reinterpret_cast<ScriptCbCtx*>(ud));
                GError* err = nullptr;
                JSCValue* val = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(src), res, &err);
                std::wstring out = L"null";
                if (val) {
                    if (!jsc_value_is_undefined(val) && !jsc_value_is_null(val)) {
                        char* j = jsc_value_to_json(val, 0);
                        if (j) {
                            out = platform::Utf8ToWide(j);
                            g_free(j);
                        } else if (jsc_value_is_string(val)) {
                            char* s = jsc_value_to_string(val);
                            if (s) {
                                out = platform::Utf8ToWide(s);
                                g_free(s);
                            }
                        }
                    }
                    g_object_unref(val);
                }
                if (err) g_error_free(err);
                if (c && c->cb) c->cb(out);
            } : nullptr,
            ctx);
    }

    void SetUserAgentOverride(const std::wstring& userAgent) override {
        userAgentOverride_ = userAgent;
        if (!webView_) return;
        WebKitSettings* settings = webkit_web_view_get_settings(webView_);
        if (userAgent.empty()) {
            webkit_settings_set_user_agent(settings, defaultUserAgent_.c_str());
        } else {
            std::string uaUtf8 = platform::WideToUtf8(userAgent);
            webkit_settings_set_user_agent(settings, uaUtf8.c_str());
        }
    }

    std::wstring GetUserAgentOverride() const override { return userAgentOverride_; }

    void SetDeviceMetricsOverride(int width, int height, double deviceScaleFactor,
                                  bool mobile, bool touch, int orientationAngle) override {
        deviceMetricsOverridden_ = true;
        emulatedWidth_ = width;
        emulatedHeight_ = height;
        emulatedDpr_ = deviceScaleFactor;
        emulatedMobile_ = mobile;
        (void)touch;
        (void)orientationAngle;
        if (!webView_) return;
        std::ostringstream js;
        js << "try { Object.defineProperty(window, 'devicePixelRatio', { configurable: true, get: () => "
           << deviceScaleFactor << " }); "
           << "if (" << (mobile ? "true" : "false") << ") { "
           << "let m = document.querySelector('meta[name=viewport]'); "
           << "if (!m) { m = document.createElement('meta'); m.name='viewport'; document.head && document.head.appendChild(m); } "
           << "if (m) m.content = 'width=" << width << ", initial-scale=1'; } } catch(e) {}";
        std::string s = js.str();
        webkit_web_view_evaluate_javascript(webView_, s.c_str(), static_cast<gssize>(s.size()),
                                            nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    void ClearDeviceMetricsOverride(std::function<void()> onCompleted) override {
        deviceMetricsOverridden_ = false;
        emulatedWidth_ = 0;
        emulatedHeight_ = 0;
        if (onCompleted) onCompleted();
    }

    bool IsDeviceMetricsOverridden() const override { return deviceMetricsOverridden_; }

    void SetTheme(bool isDark) override {
        isDarkTheme_ = isDark;
        ApplyThemeBackground();
        ApplyShieldsScript();
        std::string themeStr = isDark ? "dark" : "light";
        std::string curLang = LocalizationManager::Instance().GetCurrentLocale();
        if (curLang.empty()) curLang = "id-ID";
        std::string js =
            "(function(){ try { "
            "if (window.location.protocol === 'adenix:') { "
            "if (document.documentElement) document.documentElement.setAttribute('data-theme', '" + themeStr + "'); "
            "if (document.body) document.body.classList.toggle('light-theme', " + std::string(isDark ? "false" : "true") + "); "
            "if (window.AdenixShell && window.AdenixShell.setTheme) window.AdenixShell.setTheme('" + themeStr + "'); "
            "} "
            "if (window.__adenixDispatchMessage) { "
            "window.__adenixDispatchMessage(JSON.stringify({ type: 'languageStateResult', language: '" + EscapeJsSingleQuote(curLang) + "', theme: '" + themeStr + "' })); "
            "window.__adenixDispatchMessage(JSON.stringify({ type: 'themeChanged', theme: '" + themeStr + "' })); "
            "} } catch(e){} })();";
        if (webView_) {
            webkit_web_view_evaluate_javascript(webView_, js.c_str(), static_cast<gssize>(js.size()),
                                                nullptr, nullptr, nullptr, nullptr, nullptr);
        }
    }

    void SetNexaDownEnabled(bool enabled) override { nexaDownEnabled_ = enabled; }
    bool IsNexaDownEnabled() const override { return nexaDownEnabled_; }

    void SetWhatsAppBlurEnabled(bool enabled) override {
        waBlurEnabled_ = enabled;
        ApplyShieldsScript();
        if (webView_) {
            std::string js =
                "(function(){ try { "
                "window.__ADENIX_WABLUR_ENABLED__ = " + std::string(enabled ? "true" : "false") + "; "
                "if (document.documentElement) document.documentElement.dataset.wablurProfileEnabled = '" +
                std::string(enabled ? "true" : "false") + "'; "
                "window.dispatchEvent(new Event('adenix_wablur_changed')); "
                "} catch(_){} })();";
            webkit_web_view_evaluate_javascript(webView_, js.c_str(), static_cast<gssize>(js.size()),
                                                nullptr, nullptr, nullptr, nullptr, nullptr);
        }
    }
    bool IsWhatsAppBlurEnabled() const override { return waBlurEnabled_; }

    void SetHttpsOnlyEnabled(bool enabled) override { httpsOnlyEnabled_ = enabled; }
    void AllowHttpDowngradeHostOnce(const std::wstring& host) override {
        if (!host.empty()) allowedHttpDowngradeHosts_.insert(platform::WideToUtf8(host));
    }
    void SetDefaultFontSize(int px) override {
        if (!webView_) return;
        int clamped = std::clamp(px, 9, 36);
        WebKitSettings* st = webkit_web_view_get_settings(webView_);
        if (st) webkit_settings_set_default_font_size(st, static_cast<guint>(clamped));
    }

    void SetDefaultDownloadFolderPath(const std::wstring& folder) override {
        downloadFolder_ = folder;
    }

    void ClearDownloadHistory(std::function<void(bool)> cb) override {
        DownloadManager::Instance().ClearSessionHistory();
        if (cb) cb(true);
    }

    void ClearBrowsingData(uint32_t dataKindsMask, int64_t sinceUnixSeconds, std::function<void(bool)> cb) override {
        if (!context_) {
            if (cb) cb(false);
            return;
        }
        WebKitWebsiteDataManager* mgr = webkit_web_context_get_website_data_manager(context_);
        if (!mgr) {
            if (cb) cb(false);
            return;
        }
        guint types = 0;
        if (dataKindsMask & BrowsingDataKinds::Cookies) types |= WEBKIT_WEBSITE_DATA_COOKIES;
        if (dataKindsMask & BrowsingDataKinds::DiskCache) types |= WEBKIT_WEBSITE_DATA_DISK_CACHE | WEBKIT_WEBSITE_DATA_MEMORY_CACHE;
        if (dataKindsMask & BrowsingDataKinds::AllSite) {
            types |= WEBKIT_WEBSITE_DATA_LOCAL_STORAGE | WEBKIT_WEBSITE_DATA_SESSION_STORAGE |
                     WEBKIT_WEBSITE_DATA_INDEXEDDB_DATABASES | WEBKIT_WEBSITE_DATA_OFFLINE_APPLICATION_CACHE;
        }
        if (dataKindsMask & BrowsingDataKinds::AllProfile) {
            types = WEBKIT_WEBSITE_DATA_ALL;
        }
        if (types == 0) {
            if (cb) cb(true);
            return;
        }

        GTimeSpan span = 0;
        if (sinceUnixSeconds > 0) {
            auto now = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
            int64_t diff = std::max<int64_t>(0, now - sinceUnixSeconds);
            span = static_cast<GTimeSpan>(diff) * G_TIME_SPAN_SECOND;
        }

        struct ClearCtx { std::function<void(bool)> cb; };
        auto* ctx = cb ? new ClearCtx{std::move(cb)} : nullptr;
        webkit_website_data_manager_clear(
            mgr, static_cast<WebKitWebsiteDataTypes>(types), span, nullptr,
            ctx ? +[](GObject* src, GAsyncResult* res, gpointer ud) {
                std::unique_ptr<ClearCtx> c(reinterpret_cast<ClearCtx*>(ud));
                GError* err = nullptr;
                gboolean ok = webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(src), res, &err);
                if (err) g_error_free(err);
                if (c && c->cb) c->cb(ok != FALSE);
            } : nullptr,
            ctx);
    }

    void ClearCookiesForHost(const std::wstring& host, std::function<void(bool)> cb) override {
        if (!context_) {
            if (cb) cb(false);
            return;
        }
        WebKitWebsiteDataManager* mgr = webkit_web_context_get_website_data_manager(context_);
        if (!mgr) {
            if (cb) cb(false);
            return;
        }
        // Fetch website data for cookies/localStorage matching host and remove them
        struct HostClearCtx {
            WebKitWebsiteDataManager* mgr;
            std::string host;
            std::function<void(bool)> cb;
        };
        auto* ctx = new HostClearCtx{mgr, platform::WideToUtf8(host), std::move(cb)};
        webkit_website_data_manager_fetch(
            mgr,
            static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_COOKIES | WEBKIT_WEBSITE_DATA_LOCAL_STORAGE),
            nullptr,
            [](GObject* src, GAsyncResult* res, gpointer ud) {
                std::unique_ptr<HostClearCtx> c(reinterpret_cast<HostClearCtx*>(ud));
                GError* err = nullptr;
                GList* list = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(src), res, &err);
                if (err) g_error_free(err);
                GList* toRemove = nullptr;
                for (GList* it = list; it != nullptr; it = it->next) {
                    auto* data = static_cast<WebKitWebsiteData*>(it->data);
                    const char* name = webkit_website_data_get_name(data);
                    if (name && *name != '\0' && c->host.find(name) != std::string::npos) {
                        toRemove = g_list_prepend(toRemove, webkit_website_data_ref(data));
                    }
                }
                if (toRemove) {
                    webkit_website_data_manager_remove(
                        c->mgr,
                        static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_COOKIES | WEBKIT_WEBSITE_DATA_LOCAL_STORAGE),
                        toRemove, nullptr, nullptr, nullptr);
                    g_list_free_full(toRemove, reinterpret_cast<GDestroyNotify>(webkit_website_data_unref));
                }
                g_list_free_full(list, reinterpret_cast<GDestroyNotify>(webkit_website_data_unref));
                if (c->cb) c->cb(true);
            },
            ctx);
    }

    void CaptureScreenshot(std::function<void(bool, const std::string&)> cb) override {
        CaptureScreenshotClipEx(0, 0, 0, 0, false, std::move(cb));
    }

    void CaptureScreenshotViewport(std::function<void(bool, const std::string&)> cb) override {
        CaptureScreenshotClipEx(0, 0, 0, 0, false, std::move(cb));
    }

    void CaptureScreenshotClipEx(int x, int y, int w, int h, bool /*beyondViewport*/,
                                 std::function<void(bool, const std::string&)> cb) override {
        if (!webView_) {
            if (cb) cb(false, "");
            return;
        }
        int viewW = gtk_widget_get_allocated_width(GTK_WIDGET(webView_));
        int viewH = gtk_widget_get_allocated_height(GTK_WIDGET(webView_));
        struct SnapCtx {
            std::function<void(bool, const std::string&)> cb;
            int x, y, w, h, viewW, viewH;
        };
        auto* ctx = new SnapCtx{std::move(cb), x, y, w, h, viewW, viewH};
        webkit_web_view_get_snapshot(
            webView_,
            WEBKIT_SNAPSHOT_REGION_VISIBLE,
            WEBKIT_SNAPSHOT_OPTIONS_NONE,
            nullptr,
            [](GObject* src, GAsyncResult* res, gpointer ud) {
                std::unique_ptr<SnapCtx> c(reinterpret_cast<SnapCtx*>(ud));
                GError* err = nullptr;
                cairo_surface_t* surf = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(src), res, &err);
                if (err) g_error_free(err);
                if (!surf) {
                    if (c && c->cb) c->cb(false, "");
                    return;
                }
                std::vector<uint8_t> png;
                int surfW = cairo_image_surface_get_width(surf);
                int surfH = cairo_image_surface_get_height(surf);
                if (c->w > 0 && c->h > 0 && c->viewW > 0 && c->viewH > 0 && surfW > 0 && surfH > 0) {
                    double sx = static_cast<double>(surfW) / static_cast<double>(c->viewW);
                    double sy = static_cast<double>(surfH) / static_cast<double>(c->viewH);
                    int cx = std::clamp(static_cast<int>(std::lround(c->x * sx)), 0, std::max(0, surfW - 1));
                    int cy = std::clamp(static_cast<int>(std::lround(c->y * sy)), 0, std::max(0, surfH - 1));
                    int cw = std::clamp(static_cast<int>(std::lround(c->w * sx)), 1, std::max(1, surfW - cx));
                    int ch = std::clamp(static_cast<int>(std::lround(c->h * sy)), 1, std::max(1, surfH - cy));
                    cairo_surface_t* cropped = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cw, ch);
                    cairo_t* cr = cairo_create(cropped);
                    cairo_set_source_surface(cr, surf, -cx, -cy);
                    cairo_paint(cr);
                    cairo_destroy(cr);
                    cairo_surface_write_to_png_stream(cropped, CairoWritePngVec, &png);
                    cairo_surface_destroy(cropped);
                } else {
                    cairo_surface_write_to_png_stream(surf, CairoWritePngVec, &png);
                }
                cairo_surface_destroy(surf);
                if (png.empty()) {
                    if (c && c->cb) c->cb(false, "");
                } else {
                    if (c && c->cb) c->cb(true, Base64EncodeBytes(png.data(), png.size()));
                }
            },
            ctx);
    }

    void PrintToPdf(const std::wstring& outputPath, std::function<void(bool)> callback) override {
        if (!webView_ || outputPath.empty()) {
            if (callback) callback(false);
            return;
        }
        std::string outUtf8 = platform::WideToUtf8(outputPath);
        gchar* uri = g_filename_to_uri(outUtf8.c_str(), nullptr, nullptr);
        if (!uri) {
            if (callback) callback(false);
            return;
        }
        WebKitPrintOperation* op = webkit_print_operation_new(webView_);
        GtkPrintSettings* settings = gtk_print_settings_new();
        gtk_print_settings_set(settings, GTK_PRINT_SETTINGS_PRINTER, "Print to File");
        gtk_print_settings_set(settings, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
        gtk_print_settings_set(settings, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "pdf");
        webkit_print_operation_set_print_settings(op, settings);
        g_free(uri);
        g_object_unref(settings);

        struct PdfCtx {
            std::function<void(bool)> cb;
            bool done = false;
        };
        auto* ctx = new PdfCtx{std::move(callback), false};
        g_signal_connect(op, "finished", G_CALLBACK(+[](WebKitPrintOperation*, gpointer ud) {
            auto* c = reinterpret_cast<PdfCtx*>(ud);
            if (c->done) return;
            c->done = true;
            if (c->cb) c->cb(true);
        }), ctx);
        g_signal_connect(op, "failed", G_CALLBACK(+[](WebKitPrintOperation*, GError*, gpointer ud) {
            auto* c = reinterpret_cast<PdfCtx*>(ud);
            if (c->done) return;
            c->done = true;
            if (c->cb) c->cb(false);
        }), ctx);
        g_signal_connect_data(op, "finished", G_CALLBACK(+[](WebKitPrintOperation* o, gpointer ud) {
            delete reinterpret_cast<PdfCtx*>(ud);
            g_object_unref(o);
        }), ctx, nullptr, G_CONNECT_AFTER);
        webkit_print_operation_print(op);
    }

    void CallDevToolsMethod(const std::wstring&, const std::wstring&,
                            std::function<void(bool, const std::wstring&)> cb) override {
        if (cb) cb(false, L"{}");
    }

    void SetGeoEmulation(const std::string& timezoneId,
                         const std::string& locale,
                         const std::string& acceptLanguage,
                         double latitude, double longitude,
                         bool clear) override {
        if (clear) {
            geoEmulationJs_.clear();
            if (context_) {
                webkit_web_context_set_preferred_languages(context_, nullptr);
            }
            ApplyShieldsScript();
            return;
        }
        if (context_ && !locale.empty()) {
            const char* langs[2] = { locale.c_str(), nullptr };
            webkit_web_context_set_preferred_languages(context_, langs);
        }
        std::ostringstream js;
        js << "(function(){ try { "
           << "const lat=" << latitude << ", lng=" << longitude << "; "
           << "if (navigator.geolocation) { "
           << "navigator.geolocation.getCurrentPosition = function(ok){ ok({ coords:{ latitude:lat, longitude:lng, accuracy:25 }, timestamp:Date.now() }); }; "
           << "navigator.geolocation.watchPosition = function(ok){ ok({ coords:{ latitude:lat, longitude:lng, accuracy:25 }, timestamp:Date.now() }); return 1; }; "
           << "} "
           << "if ('" << EscapeJsSingleQuote(locale) << "') { "
           << "Object.defineProperty(navigator, 'language', { configurable:true, get:()=>'" << EscapeJsSingleQuote(locale) << "' }); "
           << "Object.defineProperty(navigator, 'languages', { configurable:true, get:()=>['" << EscapeJsSingleQuote(locale) << "'] }); "
           << "} "
           << "} catch(e){} })();";
        (void)timezoneId;
        (void)acceptLanguage;
        geoEmulationJs_ = js.str();
        ApplyShieldsScript();
        if (webView_) {
            webkit_web_view_evaluate_javascript(webView_, geoEmulationJs_.c_str(), static_cast<gssize>(geoEmulationJs_.size()),
                                                nullptr, nullptr, nullptr, nullptr, nullptr);
        }
    }

    void* GetNativeWebViewHandle() override { return webView_; }

    void SetOnCreatePopupTab(std::function<void(const std::wstring&, std::function<void(std::shared_ptr<IBrowserView>)>)> cb) override {
        onCreatePopupTab_ = std::move(cb);
    }
    void SetTrackingPreventionLevel(int level) override {
        trackingLevel_ = std::clamp(level, 0, 3);
        if (!context_) return;
        if (WebKitWebsiteDataManager* mgr = webkit_web_context_get_website_data_manager(context_)) {
            webkit_website_data_manager_set_itp_enabled(mgr, trackingLevel_ >= 1 ? TRUE : FALSE);
        }
        if (WebKitCookieManager* cm = webkit_web_context_get_cookie_manager(context_)) {
            WebKitCookieAcceptPolicy pol = (trackingLevel_ == 0)
                ? WEBKIT_COOKIE_POLICY_ACCEPT_ALWAYS
                : WEBKIT_COOKIE_POLICY_ACCEPT_NO_THIRD_PARTY;
            webkit_cookie_manager_set_accept_policy(cm, pol);
        }
    }
    void SetOnNewWindowRequested(std::function<void(const std::wstring&)> cb) override { onNewWindowRequested_ = std::move(cb); }
    void SetOnOpenLinkInNewTab(std::function<void(const std::wstring&)> cb) override { onOpenLinkInNewTab_ = std::move(cb); }
    void SetOnOpenLinkInNewWindow(std::function<void(const std::wstring&)> cb) override { onOpenLinkInNewWindow_ = std::move(cb); }
    void SetOnOpenLinkInNewPrivateWindow(std::function<void(const std::wstring&)> cb) override { onOpenLinkInNewPrivateWindow_ = std::move(cb); }
    void SetOnFullScreenChanged(std::function<void(bool)> cb) override { onFullScreenChanged_ = std::move(cb); }
    void SetOnAudioStateChanged(std::function<void(bool)> cb) override { onAudioStateChanged_ = std::move(cb); }
    void SetOnTranslatePage(std::function<void(const std::wstring&)> cb) override { onTranslatePage_ = std::move(cb); }
    void SetOnPermissionRequested(std::function<void(const std::wstring&, int, std::function<void(bool, bool)>)> cb) override {
        onPermissionRequested_ = std::move(cb);
    }
    void SetOnBasicAuthenticationRequested(std::function<void(const std::wstring&, const std::wstring&,
                                           std::function<void(const std::wstring&, const std::wstring&, bool)>)> cb) override {
        onBasicAuthRequested_ = std::move(cb);
    }
    void SetOnStatusBarTextChanged(std::function<void(const std::wstring&)> cb) override { onStatusBarTextChanged_ = std::move(cb); }
    void SetOnWindowCloseRequested(std::function<void()> cb) override { onWindowCloseRequested_ = std::move(cb); }

    void SetOnNavigationStarting(std::function<void(const std::wstring&)> cb) override { onNavigationStarting_ = std::move(cb); }
    void SetOnNavigationCompleted(std::function<void(bool, int)> cb) override { onNavigationCompleted_ = std::move(cb); }
    void SetOnTitleChanged(std::function<void(const std::wstring&)> cb) override { onTitleChanged_ = std::move(cb); }
    void SetOnSourceChanged(std::function<void(const std::wstring&)> cb) override { onSourceChanged_ = std::move(cb); }
    void SetOnLoadingChanged(std::function<void(bool)> cb) override { onLoadingChanged_ = std::move(cb); }
    void SetOnFaviconReceived(std::function<void(const std::wstring&, const std::vector<uint8_t>&)> cb) override {
        onFaviconReceived_ = std::move(cb);
    }

    std::vector<NavHistoryItem> GetBackForwardHistory(bool forward, int maxItems = 12) const override {
        std::vector<NavHistoryItem> out;
        if (!webView_) return out;
        WebKitBackForwardList* list = webkit_web_view_get_back_forward_list(webView_);
        if (!list) return out;
        GList* items = forward
            ? webkit_back_forward_list_get_forward_list_with_limit(list, static_cast<guint>(maxItems))
            : webkit_back_forward_list_get_back_list_with_limit(list, static_cast<guint>(maxItems));
        int idx = 1;
        for (GList* it = items; it != nullptr; it = it->next, ++idx) {
            auto* bf = WEBKIT_BACK_FORWARD_LIST_ITEM(it->data);
            const char* uri = webkit_back_forward_list_item_get_uri(bf);
            const char* title = webkit_back_forward_list_item_get_title(bf);
            NavHistoryItem hi;
            hi.offset = forward ? idx : -idx;
            hi.url = uri ? platform::Utf8ToWide(NormalizeDisplayUrl(uri)) : L"";
            hi.title = (title && *title) ? platform::Utf8ToWide(title) : hi.url;
            out.push_back(std::move(hi));
        }
        g_list_free(items);
        return out;
    }

    void GoToHistoryOffset(int offset) override {
        if (!webView_ || offset == 0) return;
        WebKitBackForwardList* list = webkit_web_view_get_back_forward_list(webView_);
        if (!list) return;
        WebKitBackForwardListItem* item = webkit_back_forward_list_get_nth_item(list, offset);
        if (item) {
            webkit_web_view_go_to_back_forward_list_item(webView_, item);
        }
    }

    void SetPasswordCaptureNonce(const std::wstring& nonce) override {
        passwordNonce_ = platform::WideToUtf8(nonce);
        ApplyShieldsScript();
    }

    void SetOnRelatedViewCreated(std::function<void(std::shared_ptr<IBrowserView>, const std::wstring&)> cb) override {
        onRelatedViewCreated_ = std::move(cb);
    }

    std::wstring GetCurrentUrl() const override {
        if (suspended_ && !suspendedUrl_.empty()) return suspendedUrl_;
        if (webView_) {
            const char* uri = webkit_web_view_get_uri(webView_);
            if (uri && *uri) return platform::Utf8ToWide(NormalizeDisplayUrl(uri));
        }
        return currentUrl_;
    }

    std::wstring GetCurrentTitle() const override {
        if (suspended_ && !suspendedTitle_.empty()) return suspendedTitle_;
        if (webView_) {
            const char* t = webkit_web_view_get_title(webView_);
            if (t && *t) return platform::Utf8ToWide(t);
        }
        return currentTitle_;
    }

    // Download handler entry point invoked from WebKitWebContext download-started
    void HandleDownloadStarted(WebKitDownload* download) {
        WebKitURIRequest* req = webkit_download_get_request(download);
        const char* uriC = req ? webkit_uri_request_get_uri(req) : "";
        std::wstring url = platform::Utf8ToWide(uriC ? uriC : "");
        std::wstring suggested = L"download";
        if (const char* uriTail = std::strrchr(uriC ? uriC : "", '/')) {
            if (*(uriTail + 1)) {
                std::string s(uriTail + 1);
                size_t q = s.find_first_of("?#");
                if (q != std::string::npos) s.resize(q);
                if (!s.empty()) suggested = platform::Utf8ToWide(s);
            }
        }

        // Try NexaFetch handoff if enabled and NOT in Private/Tor context (P0 privacy guard)
        bool handedOff = false;
        if (nexaDownEnabled_ && !isTorContext_ && !isPrivateContext_) {
            std::wstring ua = userAgentOverride_.empty() ? platform::Utf8ToWide(defaultUserAgent_) : userAgentOverride_;
            if (onDownloadStartingWithContext_) {
                handedOff = onDownloadStartingWithContext_(url, suggested, GetCurrentUrl(), L"", ua);
            } else if (onDownloadStarting_) {
                handedOff = onDownloadStarting_(url, suggested);
            }
        }
        if (handedOff) {
            webkit_download_cancel(download);
            return;
        }

        // Native / Built-in Accelerated download tracked in DownloadManager (safe lifetime across tab close & completion)
        auto dlAlive = std::make_shared<std::atomic<bool>>(true);
        auto viewAlive = alive_;
        g_object_ref(download);

        struct DlTrack {
            WebKitBrowserView* view;
            std::shared_ptr<std::atomic<bool>> viewAlive;
            std::shared_ptr<std::atomic<bool>> dlAlive;
            uint64_t dlId;
            WebKitDownload* dl;
            bool handedToAccelerator;
            std::wstring initialUrl;
            std::wstring initialSuggested;
        };
        auto* track = new DlTrack{this, viewAlive, dlAlive, 0, download, false, url, suggested};

        auto onDecideDest = +[](WebKitDownload* dl, const gchar* suggestedName, gpointer ud) -> gboolean {
            auto* t = reinterpret_cast<DlTrack*>(ud);
            auto& dmInst = DownloadManager::Instance();
            std::filesystem::path baseDir = dmInst.GetDefaultDownloadDir();
            if (*t->viewAlive && !t->view->downloadFolder_.empty()) {
                baseDir = std::filesystem::path(t->view->downloadFolder_);
            }
            std::wstring fname = (suggestedName && *suggestedName)
                                     ? platform::Utf8ToWide(suggestedName)
                                     : t->initialSuggested;

            WebKitURIResponse* resp = webkit_download_get_response(dl);
            WebKitURIRequest* dlReq = webkit_download_get_request(dl);
            const char* finalUriC = (resp && webkit_uri_response_get_uri(resp))
                                        ? webkit_uri_response_get_uri(resp)
                                        : (dlReq ? webkit_uri_request_get_uri(dlReq) : nullptr);
            std::string finalUri = finalUriC ? std::string(finalUriC) : platform::WideToUtf8(t->initialUrl);

            bool isHttp = (finalUri.rfind("http://", 0) == 0 || finalUri.rfind("https://", 0) == 0);
            bool isCookieOnlySite = (finalUri.find("web.whatsapp.com") != std::string::npos ||
                                     finalUri.find("mail.google.com") != std::string::npos);
            guint64 respLen = resp ? webkit_uri_response_get_content_length(resp) : 0;
            bool advertisesRanges = false;
            if (resp) {
                if (SoupMessageHeaders* rh = webkit_uri_response_get_http_headers(resp)) {
                    if (const char* ar = soup_message_headers_get_one(rh, "Accept-Ranges")) {
                        std::string arLower(ar);
                        std::transform(arLower.begin(), arLower.end(), arLower.begin(), ::tolower);
                        advertisesRanges = (arLower.find("bytes") != std::string::npos);
                    }
                }
            }
            // Only accelerate files >= 512 KB (or Range-capable unknown-length streams);
            // tiny files & non-Range dynamic/one-time-token responses finish instantly on
            // WebKitGTK's already-open cookie-authenticated stream without a second request.
            bool worthAccelerating = (respLen >= 512ULL * 1024ULL) || (respLen == 0 && advertisesRanges);
            bool bypassed = false;
            if (*t->viewAlive) {
                auto it = t->view->bypassAcceleratorUrls_.find(finalUri);
                if (it != t->view->bypassAcceleratorUrls_.end()) {
                    t->view->bypassAcceleratorUrls_.erase(it);
                    bypassed = true;
                }
            }

            // Hand off eligible HTTP/HTTPS downloads to built-in multi-segment IDM-Lite accelerator
            if (isHttp && worthAccelerating && !isCookieOnlySite && !bypassed && *t->viewAlive && !t->view->isTorContext_) {
                AcceleratedDownloadRequest accReq;
                accReq.url = platform::Utf8ToWide(finalUri);
                accReq.suggestedFilename = fname;
                accReq.targetDir = baseDir;
                accReq.referrer = t->view->GetCurrentUrl();
                accReq.userAgent = t->view->userAgentOverride_.empty()
                                       ? platform::Utf8ToWide(t->view->defaultUserAgent_)
                                       : t->view->userAgentOverride_;
                if (dlReq) {
                    if (SoupMessageHeaders* hdrs = webkit_uri_request_get_http_headers(dlReq)) {
                        if (const char* ck = soup_message_headers_get_one(hdrs, "Cookie")) {
                            accReq.cookies = platform::Utf8ToWide(ck);
                        }
                    }
                }
                accReq.maxSegments = 0; // adaptive 4 (<20MB), 6 (<100MB), 8 (>=100MB)

                WebKitBrowserView* rawView = t->view;
                auto vAlive = t->viewAlive;
                accReq.onUpdated = [rawView, vAlive](uint64_t dlId, bool isNew, bool isFinished) {
                    struct UiMsg {
                        WebKitBrowserView* view;
                        std::shared_ptr<std::atomic<bool>> alive;
                        uint64_t id;
                        bool isNew;
                        bool isFinished;
                    };
                    auto* m = new UiMsg{rawView, vAlive, dlId, isNew, isFinished};
                    g_idle_add(+[](gpointer data) -> gboolean {
                        auto* msg = reinterpret_cast<UiMsg*>(data);
                        if (*msg->alive && msg->view->onDownloadUpdated_) {
                            msg->view->onDownloadUpdated_(msg->id, msg->isNew, msg->isFinished);
                        }
                        delete msg;
                        return G_SOURCE_REMOVE;
                    }, m);
                };

                accReq.onAuthFallback = [rawView, vAlive](uint64_t /*abortedId*/, const std::wstring& origUrlW) {
                    struct FbMsg {
                        WebKitBrowserView* view;
                        std::shared_ptr<std::atomic<bool>> alive;
                        std::string url;
                    };
                    auto* m = new FbMsg{rawView, vAlive, platform::WideToUtf8(origUrlW)};
                    g_idle_add(+[](gpointer data) -> gboolean {
                        auto* msg = reinterpret_cast<FbMsg*>(data);
                        if (*msg->alive && msg->view->webView_) {
                            msg->view->bypassAcceleratorUrls_.insert(msg->url);
                            WebKitDownload* fallbackDl = webkit_web_view_download_uri(msg->view->webView_, msg->url.c_str());
                            if (fallbackDl) g_object_unref(fallbackDl);
                        }
                        delete msg;
                        return G_SOURCE_REMOVE;
                    }, m);
                };

                uint64_t accId = DownloadAcceleratorLinux::Instance().StartDownload(accReq);
                if (accId > 0) {
                    t->handedToAccelerator = true;
                    webkit_download_cancel(dl);
                    return TRUE;
                }
            }

            // Native WebKitGTK download (blob:, data:, Tor mode, or auth cookie fallback)
            t->dlId = dmInst.CreateDownload(platform::Utf8ToWide(finalUri), fname, 0);
            auto dAlive = t->dlAlive;
            dmInst.SetOperationControls(
                t->dlId,
                nullptr,
                nullptr,
                [dl, dAlive]() {
                    if (*dAlive) {
                        webkit_download_cancel(dl);
                    }
                },
                nullptr);
            std::error_code dirEc;
            std::filesystem::create_directories(baseDir, dirEc);
            std::filesystem::path dest = DownloadManager::SanitizeAndDeduplicate(baseDir, fname);
            dmInst.SetTargetPath(t->dlId, dest);
            webkit_download_set_allow_overwrite(dl, TRUE);
            char* uriDest = g_filename_to_uri(dest.c_str(), nullptr, nullptr);
            if (uriDest) {
                webkit_download_set_destination(dl, uriDest);
                g_free(uriDest);
            } else {
                webkit_download_set_destination(dl, dest.c_str());
            }
            if (*t->viewAlive && t->view->onDownloadUpdated_) t->view->onDownloadUpdated_(t->dlId, true, false);
            return TRUE;
        };
        g_signal_connect(download, "decide-destination", G_CALLBACK(onDecideDest), track);

        g_signal_connect(download, "received-data",
                         G_CALLBACK(+[](WebKitDownload* dl, guint64 /*dataLen*/, gpointer ud) {
                             auto* t = reinterpret_cast<DlTrack*>(ud);
                             if (t->handedToAccelerator || t->dlId == 0) return;
                             guint64 received = webkit_download_get_received_data_length(dl);
                             WebKitURIResponse* resp = webkit_download_get_response(dl);
                             guint64 total = resp ? webkit_uri_response_get_content_length(resp) : 0;
                             DownloadManager::Instance().UpdateProgress(t->dlId, static_cast<int64_t>(received), static_cast<int64_t>(total));
                             if (*t->viewAlive && t->view->onDownloadUpdated_) t->view->onDownloadUpdated_(t->dlId, false, false);
                         }),
                         track);

        g_signal_connect(download, "finished",
                         G_CALLBACK(+[](WebKitDownload* /*dl*/, gpointer ud) {
                             auto* t = reinterpret_cast<DlTrack*>(ud);
                             *t->dlAlive = false;
                             if (!t->handedToAccelerator && t->dlId != 0) {
                                 auto item = DownloadManager::Instance().GetDownload(t->dlId);
                                 if (item && item->state == DownloadState::InProgress) {
                                     DownloadManager::Instance().MarkCompleted(t->dlId);
                                 }
                                 if (*t->viewAlive && t->view->onDownloadUpdated_) t->view->onDownloadUpdated_(t->dlId, false, true);
                             }
                             g_object_unref(t->dl);
                             delete t;
                         }),
                         track);

        g_signal_connect(download, "failed",
                         G_CALLBACK(+[](WebKitDownload* /*dl*/, GError* err, gpointer ud) {
                             auto* t = reinterpret_cast<DlTrack*>(ud);
                             if (t->handedToAccelerator || t->dlId == 0) return;
                             if (err && err->code == WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER) {
                                 DownloadManager::Instance().CancelDownload(t->dlId);
                             } else {
                                 DownloadManager::Instance().MarkFailed(t->dlId);
                             }
                             if (*t->viewAlive && t->view->onDownloadUpdated_) t->view->onDownloadUpdated_(t->dlId, false, true);
                         }),
                         track);
    }

private:
    void ApplyThemeBackground() {
        if (!webView_) return;
        GdkRGBA bg = isDarkTheme_ ? GdkRGBA{0.059, 0.090, 0.165, 1.0} : GdkRGBA{0.973, 0.980, 0.988, 1.0};
        webkit_web_view_set_background_color(webView_, &bg);
    }

    void ApplyShieldsScript() {
        if (!ucm_) return;
        webkit_user_content_manager_remove_all_scripts(ucm_);
        webkit_user_content_manager_remove_all_style_sheets(ucm_);

        WebKitUserScript* bridgeScript = webkit_user_script_new(
            kWebViewBridgeShimJs,
            WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
            nullptr, nullptr);
        webkit_user_content_manager_add_script(ucm_, bridgeScript);
        webkit_user_script_unref(bridgeScript);

        std::string themeJs =
            "(function(){ if (window.location.protocol === 'adenix:') { "
            "var t = '" + std::string(isDarkTheme_ ? "dark" : "light") + "'; "
            "if (document.documentElement) document.documentElement.setAttribute('data-theme', t); "
            "document.addEventListener('DOMContentLoaded', function(){ document.documentElement.setAttribute('data-theme', t); }); "
            "} })();";
        WebKitUserScript* themeScript = webkit_user_script_new(
            themeJs.c_str(),
            WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
            nullptr, nullptr);
        webkit_user_content_manager_add_script(ucm_, themeScript);
        webkit_user_script_unref(themeScript);

        if (shieldsEnabled_) {
            WebKitUserScript* shieldsScript = webkit_user_script_new(
                kShieldsScriptJs,
                WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
                nullptr, nullptr);
            webkit_user_content_manager_add_script(ucm_, shieldsScript);
            webkit_user_script_unref(shieldsScript);
        }

        if (!geoEmulationJs_.empty()) {
            WebKitUserScript* geoScript = webkit_user_script_new(
                geoEmulationJs_.c_str(),
                WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
                nullptr, nullptr);
            webkit_user_content_manager_add_script(ucm_, geoScript);
            webkit_user_script_unref(geoScript);
        }

        if (!passwordNonce_.empty()) {
            std::string pwJs =
                "(function(){ if (window.__adenixPwHook) return; window.__adenixPwHook = true; "
                "if (location.protocol !== 'https:' && location.protocol !== 'http:') return; "
                "const NONCE = '" + EscapeJsSingleQuote(passwordNonce_) + "'; "
                "document.addEventListener('submit', function(e){ try { "
                "const form = e.target; if (!form || !form.querySelector) return; "
                "const pw = form.querySelector('input[type=\"password\"]'); "
                "if (!pw || !pw.value) return; "
                "let userEl = form.querySelector('input[type=\"email\"], input[autocomplete*=\"user\"], input[name*=\"user\" i], input[name*=\"email\" i], input[name*=\"login\" i], input[type=\"text\"]'); "
                "const userVal = userEl ? String(userEl.value || '').trim() : ''; "
                "if (window.chrome && window.chrome.webview) { "
                "window.chrome.webview.postMessage(JSON.stringify({ action: 'passwordFormSubmitted', nonce: NONCE, origin: location.origin, username: userVal, password: String(pw.value) })); "
                "} } catch(_){} }, true); })();";
            WebKitUserScript* pwScript = webkit_user_script_new(
                pwJs.c_str(),
                WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END,
                nullptr, nullptr);
            webkit_user_content_manager_add_script(ucm_, pwScript);
            webkit_user_script_unref(pwScript);
        }

        // Built-in WA Privacy Blur injection on web.whatsapp.com (§9)
        {
            std::filesystem::path waDir = platform::ResolveResourcesDir() / "extensions" / "whatsapp-blur";
            std::string waCss = ReadFileBytes(waDir / "blur.css");
            std::string waJs = ReadFileBytes(waDir / "content.js");
            if (!waCss.empty() && !waJs.empty()) {
                static const char* kWaAllow[] = {"https://web.whatsapp.com/*", nullptr};
                WebKitUserStyleSheet* sheet = webkit_user_style_sheet_new(
                    waCss.c_str(),
                    WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                    WEBKIT_USER_STYLE_LEVEL_USER,
                    kWaAllow, nullptr);
                webkit_user_content_manager_add_style_sheet(ucm_, sheet);
                webkit_user_style_sheet_unref(sheet);

                std::string bootstrap =
                    "window.__ADENIX_WABLUR_ENABLED__ = " + std::string(waBlurEnabled_ ? "true" : "false") + ";\n" + waJs;
                WebKitUserScript* waScript = webkit_user_script_new(
                    bootstrap.c_str(),
                    WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                    WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END,
                    kWaAllow, nullptr);
                webkit_user_content_manager_add_script(ucm_, waScript);
                webkit_user_script_unref(waScript);
            }
        }
    }

    static void OnBridgeMessageStatic(WebKitUserContentManager*, WebKitJavascriptResult* res, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !self->onWebMessageReceived_) return;
        JSCValue* val = webkit_javascript_result_get_js_value(res);
        if (!val) return;
        char* str = jsc_value_to_string(val);
        if (str) {
            self->onWebMessageReceived_(platform::Utf8ToWide(str));
            g_free(str);
        }
    }

    static void OnShieldsMessageStatic(WebKitUserContentManager*, WebKitJavascriptResult* res, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !self->onTrackerBlocked_) return;
        JSCValue* val = webkit_javascript_result_get_js_value(res);
        if (!val) return;
        char* str = jsc_value_to_string(val);
        if (str) {
            self->onTrackerBlocked_(platform::Utf8ToWide(str));
            g_free(str);
        }
    }

    static void OnLoadChangedStatic(WebKitWebView* wv, WebKitLoadEvent event, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || self->suspended_) return;
        const char* uri = webkit_web_view_get_uri(wv);
        std::wstring wUri = uri ? platform::Utf8ToWide(NormalizeDisplayUrl(uri)) : L"";
        if (!wUri.empty()) self->currentUrl_ = wUri;

        if (event == WEBKIT_LOAD_STARTED) {
            if (self->onLoadingChanged_) self->onLoadingChanged_(true);
            if (self->onNavigationStarting_ && !wUri.empty()) self->onNavigationStarting_(wUri);
        } else if (event == WEBKIT_LOAD_COMMITTED) {
            if (self->onSourceChanged_ && !wUri.empty()) self->onSourceChanged_(wUri);
        } else if (event == WEBKIT_LOAD_FINISHED) {
            if (self->onLoadingChanged_) self->onLoadingChanged_(false);
            if (self->onSourceChanged_ && !wUri.empty()) self->onSourceChanged_(wUri);
            if (self->onNavigationCompleted_) self->onNavigationCompleted_(true, 200);
            if (gtk_widget_get_mapped(GTK_WIDGET(wv))) {
                self->ForceRepaint();
            }
        }
    }

    static gboolean OnLoadFailedStatic(WebKitWebView* /*wv*/, WebKitLoadEvent, const gchar* failingUri, GError* error, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || self->suspended_) return FALSE;
        if (error) {
            // Ignore benign navigation cancellations (download handoff, new nav, plugin handoff)
            if ((error->domain == WEBKIT_NETWORK_ERROR && error->code == WEBKIT_NETWORK_ERROR_CANCELLED) ||
                (error->domain == WEBKIT_POLICY_ERROR && error->code == WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE) ||
                (error->domain == WEBKIT_PLUGIN_ERROR && error->code == WEBKIT_PLUGIN_ERROR_WILL_HANDLE_LOAD)) {
                if (self->onLoadingChanged_) self->onLoadingChanged_(false);
                return TRUE;
            }
        }
        if (self->onLoadingChanged_) self->onLoadingChanged_(false);
        if (self->onNavigationCompleted_) self->onNavigationCompleted_(false, 0);
        // Load Adenix friendly error page (HTML-escaped, theme- and language-aware)
        if (failingUri && std::strncmp(failingUri, "adenix://", 9) != 0) {
            bool isIndo = (LocalizationManager::Instance().GetCurrentLocale() != "en-US");
            bool isDark = self->isDarkTheme_;
            std::string safeUri = EscapeHtml(failingUri);
            std::string safeErr = EscapeHtml((error && error->message) ? error->message : (isIndo ? "Koneksi gagal" : "Connection failed"));
            std::string bg = isDark ? "#0F172A" : "#F8FAFC";
            std::string card = isDark ? "#1E293B" : "#FFFFFF";
            std::string bdr = isDark ? "#334155" : "#E2E8F0";
            std::string fg = isDark ? "#E2E8F0" : "#0F172A";
            std::string sub = isDark ? "#94A3B8" : "#475569";
            std::string html =
                "<!doctype html><html><head><meta charset='utf-8'><title>" +
                std::string(isIndo ? "Gagal Memuat Halaman" : "Page Load Error") + "</title>"
                "<style>body{font-family:system-ui,sans-serif;background:" + bg + ";color:" + fg + ";display:flex;align-items:center;justify-content:center;min-height:100vh;margin:0;}"
                ".card{max-width:520px;padding:32px;border-radius:16px;background:" + card + ";border:1px solid " + bdr + ";box-shadow:0 12px 32px rgba(0,0,0,0.18);}"
                "h1{margin:0 0 12px;font-size:20px;color:#00B4D8;}p{color:" + sub + ";line-height:1.5;word-break:break-all;}"
                "button{margin-top:16px;padding:10px 18px;border:none;border-radius:8px;background:#00D2FF;color:#0F172A;font-weight:700;cursor:pointer;}</style></head>"
                "<body><div class='card'><h1>" + std::string(isIndo ? "Tidak dapat memuat halaman" : "This site can't be reached") +
                "</h1><p>" + safeUri + "</p><p>" + safeErr + "</p><button onclick='location.reload()'>" +
                std::string(isIndo ? "Muat Ulang" : "Reload") + "</button></div></body></html>";
            webkit_web_view_load_alternate_html(self->webView_, html.c_str(), failingUri, failingUri);
            return TRUE;
        }
        return FALSE;
    }

    static void OnTitleChangedStatic(WebKitWebView* wv, GParamSpec*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || self->suspended_) return;
        const char* t = webkit_web_view_get_title(wv);
        self->currentTitle_ = t ? platform::Utf8ToWide(t) : L"";
        if (self->onTitleChanged_) self->onTitleChanged_(self->currentTitle_);
    }

    static void OnUriChangedStatic(WebKitWebView* wv, GParamSpec*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || self->suspended_) return;
        const char* uri = webkit_web_view_get_uri(wv);
        if (uri && *uri) {
            self->currentUrl_ = platform::Utf8ToWide(NormalizeDisplayUrl(uri));
            if (self->onSourceChanged_) self->onSourceChanged_(self->currentUrl_);
        }
    }

    static void OnFaviconChangedStatic(WebKitWebView* wv, GParamSpec*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || self->suspended_ || !self->onFaviconReceived_) return;
        cairo_surface_t* fav = webkit_web_view_get_favicon(wv);
        if (!fav) return;
        std::vector<uint8_t> png;
        if (cairo_surface_write_to_png_stream(fav, CairoWritePngVec, &png) == CAIRO_STATUS_SUCCESS && !png.empty()) {
            self->onFaviconReceived_(self->GetCurrentUrl(), png);
        }
    }

    static void OnAudioChangedStatic(WebKitWebView* wv, GParamSpec*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !self->onAudioStateChanged_) return;
        self->onAudioStateChanged_(webkit_web_view_is_playing_audio(wv) != FALSE);
    }

    static gboolean OnEnterFullScreenStatic(WebKitWebView*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (self && self->onFullScreenChanged_) self->onFullScreenChanged_(true);
        return FALSE;
    }

    static gboolean OnLeaveFullScreenStatic(WebKitWebView*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (self && self->onFullScreenChanged_) self->onFullScreenChanged_(false);
        return FALSE;
    }

    static void OnMouseTargetChangedStatic(WebKitWebView*, WebKitHitTestResult* hit, guint, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !self->onStatusBarTextChanged_) return;
        if (hit && webkit_hit_test_result_context_is_link(hit)) {
            const char* link = webkit_hit_test_result_get_link_uri(hit);
            self->onStatusBarTextChanged_(link ? platform::Utf8ToWide(link) : L"");
        } else {
            self->onStatusBarTextChanged_(L"");
        }
    }

    static gboolean OnDecidePolicyStatic(WebKitWebView*, WebKitPolicyDecision* decision,
                                         WebKitPolicyDecisionType type, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self) return FALSE;

        if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION ||
            type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
            WebKitNavigationPolicyDecision* navDec = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
            WebKitNavigationAction* action = webkit_navigation_policy_decision_get_navigation_action(navDec);
            WebKitURIRequest* req = webkit_navigation_action_get_request(action);
            const char* uri = req ? webkit_uri_request_get_uri(req) : nullptr;
            std::wstring wUri = uri ? platform::Utf8ToWide(uri) : L"";

            if (self->shieldsEnabled_ && !wUri.empty() && ShieldsEngine::ShouldBlock(wUri, true)) {
                webkit_policy_decision_ignore(decision);
                if (self->onTrackerBlocked_) self->onTrackerBlocked_(wUri);
                return TRUE;
            }

            // HTTPS-Only automatic upgrade on top-level navigation
            if (self->httpsOnlyEnabled_ && type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION &&
                wUri.rfind(L"http://", 0) == 0) {
                std::wstring host = NavigationController::ExtractHost(wUri);
                std::string hostUtf8 = platform::WideToUtf8(host);
                bool isLocal = (host == L"localhost" || host == L"127.0.0.1" || host == L"[::1]" ||
                                (host.size() >= 6 && host.compare(host.size() - 6, 6, L".onion") == 0));
                if (!isLocal && self->allowedHttpDowngradeHosts_.count(hostUtf8) == 0) {
                    webkit_policy_decision_ignore(decision);
                    self->Navigate(L"https://" + wUri.substr(7));
                    return TRUE;
                }
            }

            if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION && !wUri.empty()) {
                if (self->nexaDownEnabled_ && !self->isTorContext_ && !self->isPrivateContext_ &&
                    NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(wUri)) {
                    webkit_policy_decision_download(decision);
                    return TRUE;
                }
                webkit_policy_decision_ignore(decision);
                if (self->onNewWindowRequested_) self->onNewWindowRequested_(wUri);
                return TRUE;
            }

            // Middle-click or Ctrl+click on a link -> open in new background tab!
            guint btn = webkit_navigation_action_get_mouse_button(action);
            guint mods = webkit_navigation_action_get_modifiers(action);
            if (webkit_navigation_action_get_navigation_type(action) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED &&
                (btn == 2 || (mods & GDK_CONTROL_MASK)) && !wUri.empty()) {
                webkit_policy_decision_ignore(decision);
                if (self->onOpenLinkInNewTab_) self->onOpenLinkInNewTab_(wUri);
                else if (self->onNewWindowRequested_) self->onNewWindowRequested_(wUri);
                return TRUE;
            }
        } else if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
            WebKitResponsePolicyDecision* respDec = WEBKIT_RESPONSE_POLICY_DECISION(decision);
            if (!webkit_response_policy_decision_is_mime_type_supported(respDec)) {
                webkit_policy_decision_download(decision);
                return TRUE;
            }
        }
        return FALSE;
    }

    static GtkWidget* OnCreateWindowStatic(WebKitWebView* wv, WebKitNavigationAction* action, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !*self->alive_) return nullptr;
        WebKitURIRequest* req = webkit_navigation_action_get_request(action);
        const char* uri = req ? webkit_uri_request_get_uri(req) : nullptr;
        std::wstring wUri = (uri && *uri) ? platform::Utf8ToWide(uri) : L"";
        if (self->shieldsEnabled_) {
            std::wstring lowerTarget = wUri;
            std::transform(lowerTarget.begin(), lowerTarget.end(), lowerTarget.begin(), ::towlower);
            std::wstring lowerCurr = self->GetCurrentUrl();
            std::transform(lowerCurr.begin(), lowerCurr.end(), lowerCurr.begin(), ::towlower);
            std::wstring tHost = ShieldsEngine::ExtractHost(lowerTarget);
            std::wstring cHost = ShieldsEngine::ExtractHost(lowerCurr);
            bool isOAuth =
                (lowerTarget.find(L"accounts.google.") != std::wstring::npos ||
                 lowerTarget.find(L"login.microsoftonline.") != std::wstring::npos ||
                 lowerTarget.find(L"appleid.apple.com") != std::wstring::npos ||
                 lowerTarget.find(L"/oauth") != std::wstring::npos ||
                 lowerTarget.find(L"/auth/") != std::wstring::npos ||
                 lowerTarget.find(L"/signin") != std::wstring::npos ||
                 lowerTarget.find(L"meta.com") != std::wstring::npos);
            bool isCrossOrig =
                (!tHost.empty() && !cHost.empty() && tHost != cHost &&
                 !tHost.ends_with(L"." + cHost) && !cHost.ends_with(L"." + tHost));
            bool isAffRedirect =
                (lowerTarget.find(L"s.shopee.co.id") != std::wstring::npos ||
                 lowerTarget.find(L"spf.shopee.co.id") != std::wstring::npos ||
                 lowerTarget.find(L"shope.ee") != std::wstring::npos ||
                 lowerTarget.find(L"vt.tokopedia.com") != std::wstring::npos ||
                 lowerTarget.find(L"tokopedia.link") != std::wstring::npos ||
                 lowerTarget.find(L"c.lazada.co.id") != std::wstring::npos ||
                 lowerTarget.find(L"invol.co") != std::wstring::npos ||
                 lowerTarget.find(L"accesstrade") != std::wstring::npos);
            bool isTrustedWatchHost =
                (cHost == L"youtube.com" || cHost.ends_with(L".youtube.com") ||
                 cHost == L"youtu.be" || cHost == L"github.com" ||
                 cHost.ends_with(L".github.com"));
            bool isEmbedCtx =
                !isTrustedWatchHost &&
                (lowerCurr.find(L"/e/") != std::wstring::npos ||
                 lowerCurr.find(L"/embed/") != std::wstring::npos);
            bool isBlankPopup = (wUri.empty() || lowerTarget == L"about:blank");
            if (!isOAuth &&
                ((!wUri.empty() && ShieldsEngine::ShouldBlock(wUri, true)) ||
                 (isCrossOrig && (isAffRedirect || isEmbedCtx)) ||
                 (isEmbedCtx && isBlankPopup))) {
                if (self->onTrackerBlocked_) self->onTrackerBlocked_(wUri.empty() ? L"about:blank" : wUri);
                return nullptr;
            }
        }
        if (self->nexaDownEnabled_ && !self->isTorContext_ && !self->isPrivateContext_ &&
            !wUri.empty() && NexaFectIntegrationManager::ShouldTreatPopupAsDownloadStream(wUri)) {
            if (self->onDownloadStartingWithContext_) {
                std::wstring ua = self->userAgentOverride_.empty()
                    ? platform::Utf8ToWide(self->defaultUserAgent_)
                    : self->userAgentOverride_;
                self->onDownloadStartingWithContext_(wUri, L"", self->GetCurrentUrl(), L"", ua);
            }
            return nullptr;
        }
        // Preserve window.opener & postMessage (OAuth / Google / GitHub popups!) using related-view
        if (self->onRelatedViewCreated_) {
            auto popupView = std::make_shared<WebKitBrowserView>(self->context_, self->isDarkTheme_, wv,
                                                                 self->isTorContext_, self->isPrivateContext_);
            self->onRelatedViewCreated_(popupView, wUri);
            return GTK_WIDGET(popupView->GetNativeWebViewHandle());
        }
        if (!wUri.empty() && self->onNewWindowRequested_) {
            self->onNewWindowRequested_(wUri);
        }
        return nullptr;
    }

    static gboolean OnPermissionRequestStatic(WebKitWebView* wv, WebKitPermissionRequest* req, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !self->onPermissionRequested_) return FALSE;

        int kind = 0;
        if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(req)) {
            auto* mediaReq = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(req);
            if (webkit_user_media_permission_is_for_video_device(mediaReq)) kind = 2;
            else if (webkit_user_media_permission_is_for_audio_device(mediaReq)) kind = 1;
        } else if (WEBKIT_IS_GEOLOCATION_PERMISSION_REQUEST(req)) {
            kind = 3;
        } else if (WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(req)) {
            kind = 4;
        } else {
            return FALSE;
        }

        const char* uri = webkit_web_view_get_uri(wv);
        std::wstring origin = uri ? platform::Utf8ToWide(uri) : L"";
        g_object_ref(req);
        self->onPermissionRequested_(origin, kind, [req](bool allow, bool /*saveInProfile*/) {
            if (allow) webkit_permission_request_allow(req);
            else webkit_permission_request_deny(req);
            g_object_unref(req);
        });
        return TRUE;
    }

    static gboolean OnAuthenticateStatic(WebKitWebView*, WebKitAuthenticationRequest* req, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !self->onBasicAuthRequested_) return FALSE;
        const char* host = webkit_authentication_request_get_host(req);
        const char* realm = webkit_authentication_request_get_realm(req);
        g_object_ref(req);
        self->onBasicAuthRequested_(
            host ? platform::Utf8ToWide(host) : L"",
            realm ? platform::Utf8ToWide(realm) : L"",
            [req](const std::wstring& user, const std::wstring& pass, bool cancel) {
                if (cancel) {
                    webkit_authentication_request_cancel(req);
                } else {
                    std::string u = platform::WideToUtf8(user);
                    std::string p = platform::WideToUtf8(pass);
                    WebKitCredential* cred = webkit_credential_new(u.c_str(), p.c_str(), WEBKIT_CREDENTIAL_PERSISTENCE_FOR_SESSION);
                    webkit_authentication_request_authenticate(req, cred);
                    webkit_credential_free(cred);
                }
                g_object_unref(req);
            });
        return TRUE;
    }

    static gboolean OnContextMenuStatic(WebKitWebView*, WebKitContextMenu* menu, GdkEvent*,
                                        WebKitHitTestResult* hit, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !*self->alive_) return FALSE;
        bool isIndo = (LocalizationManager::Instance().GetCurrentLocale() != "en-US");

        if (hit && webkit_hit_test_result_context_is_link(hit)) {
            const char* link = webkit_hit_test_result_get_link_uri(hit);
            if (link && *link) {
                struct LinkCtx {
                    WebKitBrowserView* view;
                    std::shared_ptr<std::atomic<bool>> alive;
                    std::wstring url;
                    int mode;
                };
                std::wstring wLink = platform::Utf8ToWide(link);

                auto addLinkAction = [&](const char* actionName, const char* label, int mode) {
                    GSimpleAction* act = g_simple_action_new(actionName, nullptr);
                    auto* lc = new LinkCtx{self, self->alive_, wLink, mode};
                    g_signal_connect_data(
                        act, "activate",
                        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer data) {
                            auto* ctx = reinterpret_cast<LinkCtx*>(data);
                            if (!*ctx->alive) return;
                            if (ctx->mode == 0 && ctx->view->onOpenLinkInNewTab_) {
                                ctx->view->onOpenLinkInNewTab_(ctx->url);
                            } else if (ctx->mode == 1 && ctx->view->onOpenLinkInNewWindow_) {
                                ctx->view->onOpenLinkInNewWindow_(ctx->url);
                            } else if (ctx->mode == 2 && ctx->view->onOpenLinkInNewPrivateWindow_) {
                                ctx->view->onOpenLinkInNewPrivateWindow_(ctx->url);
                            }
                        }),
                        lc,
                        [](gpointer data, GClosure*) { delete reinterpret_cast<LinkCtx*>(data); },
                        static_cast<GConnectFlags>(0));
                    WebKitContextMenuItem* item = webkit_context_menu_item_new_from_gaction(G_ACTION(act), label, nullptr);
                    webkit_context_menu_prepend(menu, item);
                    g_object_unref(act);
                };

                addLinkAction("adenix-link-priv", isIndo ? "Buka Tautan di Jendela Privat" : "Open Link in Private Window", 2);
                addLinkAction("adenix-link-win", isIndo ? "Buka Tautan di Jendela Baru" : "Open Link in New Window", 1);
                addLinkAction("adenix-link-tab", isIndo ? "Buka Tautan di Tab Baru" : "Open Link in New Tab", 0);
            }
        }

        // Add "Translate Page" item (uses configured target language via empty string sentinel)
        struct TranslateCtx {
            WebKitBrowserView* view;
            std::shared_ptr<std::atomic<bool>> alive;
        };
        GSimpleAction* trAct = g_simple_action_new("adenix-translate", nullptr);
        auto* trCtx = new TranslateCtx{self, self->alive_};
        g_signal_connect_data(
            trAct, "activate",
            G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer data) {
                auto* ctx = reinterpret_cast<TranslateCtx*>(data);
                if (*ctx->alive && ctx->view->onTranslatePage_) ctx->view->onTranslatePage_(L"");
            }),
            trCtx,
            [](gpointer data, GClosure*) { delete reinterpret_cast<TranslateCtx*>(data); },
            static_cast<GConnectFlags>(0));
        webkit_context_menu_append(menu, webkit_context_menu_item_new_separator());
        webkit_context_menu_append(menu, webkit_context_menu_item_new_from_gaction(
            G_ACTION(trAct), isIndo ? "Terjemahkan Halaman (Adenix)" : "Translate Page (Adenix)", nullptr));
        g_object_unref(trAct);

        return FALSE;
    }

    static void OnWebProcessTerminatedStatic(WebKitWebView* wv, WebKitWebProcessTerminationReason reason, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (!self || !*self->alive_ || self->suspended_) return;
        if (self->onLoadingChanged_) self->onLoadingChanged_(false);
        bool isIndo = (LocalizationManager::Instance().GetCurrentLocale() != "en-US");
        bool isDark = self->isDarkTheme_;
        std::string reasonText;
        if (reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT) {
            reasonText = isIndo ? "Tab melebihi batas memori." : "Tab exceeded memory limit.";
        } else if (reason == WEBKIT_WEB_PROCESS_TERMINATED_BY_API) {
            return;
        } else {
            reasonText = isIndo ? "Proses renderer WebKit berhenti tak terduga." : "WebKit renderer process terminated unexpectedly.";
        }
        std::string bg = isDark ? "#0F172A" : "#F8FAFC";
        std::string card = isDark ? "#1E293B" : "#FFFFFF";
        std::string bdr = isDark ? "#334155" : "#E2E8F0";
        std::string fg = isDark ? "#E2E8F0" : "#0F172A";
        std::string sub = isDark ? "#94A3B8" : "#475569";
        std::string uri = platform::WideToUtf8(self->currentUrl_);
        std::string html =
            "<!doctype html><html><head><meta charset='utf-8'><title>" +
            std::string(isIndo ? "Tab Dihentikan" : "Tab Crashed") + "</title>"
            "<style>body{font-family:system-ui,sans-serif;background:" + bg + ";color:" + fg + ";display:flex;align-items:center;justify-content:center;min-height:100vh;margin:0;}"
            ".card{max-width:520px;padding:32px;border-radius:16px;background:" + card + ";border:1px solid " + bdr + ";}"
            "h1{margin:0 0 12px;font-size:20px;color:#F59E0B;}p{color:" + sub + ";line-height:1.5;word-break:break-all;}"
            "button{margin-top:16px;padding:10px 18px;border:none;border-radius:8px;background:#00D2FF;color:#0F172A;font-weight:700;cursor:pointer;}</style></head>"
            "<body><div class='card'><h1>" + std::string(isIndo ? "Halaman perlu dimuat ulang" : "Page needs a reload") +
            "</h1><p>" + EscapeHtml(uri) + "</p><p>" + EscapeHtml(reasonText) +
            "</p><button onclick='location.reload()'>" + std::string(isIndo ? "Muat Ulang Tab" : "Reload Tab") + "</button></div></body></html>";
        webkit_web_view_load_alternate_html(wv, html.c_str(), uri.empty() ? "about:blank" : uri.c_str(), uri.empty() ? nullptr : uri.c_str());
    }

    static void OnCloseStatic(WebKitWebView*, gpointer ud) {
        auto* self = reinterpret_cast<WebKitBrowserView*>(ud);
        if (self && self->onWindowCloseRequested_) self->onWindowCloseRequested_();
    }

    WebKitWebContext* context_ = nullptr;
    WebKitUserContentManager* ucm_ = nullptr;
    WebKitWebView* webView_ = nullptr;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::string geoEmulationJs_;
    std::string passwordNonce_;
    std::function<void(std::shared_ptr<IBrowserView>, const std::wstring&)> onRelatedViewCreated_;

    bool IsPrivateOrProxyContext() const override { return isTorContext_ || isPrivateContext_; }

    bool isDarkTheme_ = true;
    bool isTorContext_ = false;
    bool isPrivateContext_ = false;
    bool httpsOnlyEnabled_ = false;
    bool waBlurEnabled_ = false;
    std::unordered_set<std::string> allowedHttpDowngradeHosts_;
    std::unordered_set<std::string> bypassAcceleratorUrls_;
    bool shieldsEnabled_ = true;
    bool nexaDownEnabled_ = true;
    bool suspended_ = false;
    bool lowMemoryTarget_ = false;
    bool deviceMetricsOverridden_ = false;
    int emulatedWidth_ = 0;
    int emulatedHeight_ = 0;
    double emulatedDpr_ = 1.0;
    bool emulatedMobile_ = false;
    int trackingLevel_ = 1;

    std::string defaultUserAgent_;
    std::wstring userAgentOverride_;
    std::wstring currentUrl_;
    std::wstring currentTitle_;
    std::wstring suspendedUrl_;
    std::wstring suspendedTitle_;
    std::wstring downloadFolder_;
    std::string lastFindTerm_;

    std::function<void(const std::wstring&)> onTrackerBlocked_;
    std::function<bool(UINT, bool, bool, bool)> onAcceleratorKey_;
    std::function<bool(const std::wstring&, const std::wstring&)> onDownloadStarting_;
    std::function<bool(const std::wstring&, const std::wstring&, const std::wstring&, const std::wstring&, const std::wstring&)> onDownloadStartingWithContext_;
    std::function<void(uint64_t, bool, bool)> onDownloadUpdated_;
    std::function<void(const std::wstring&)> onWebMessageReceived_;
    std::function<void(double)> onZoomChanged_;
    std::function<void(const std::wstring&, std::function<void(std::shared_ptr<IBrowserView>)>)> onCreatePopupTab_;
    std::function<void(const std::wstring&)> onNewWindowRequested_;
    std::function<void(const std::wstring&)> onOpenLinkInNewTab_;
    std::function<void(const std::wstring&)> onOpenLinkInNewWindow_;
    std::function<void(const std::wstring&)> onOpenLinkInNewPrivateWindow_;
    std::function<void(bool)> onFullScreenChanged_;
    std::function<void(bool)> onAudioStateChanged_;
    std::function<void(const std::wstring&)> onTranslatePage_;
    std::function<void(const std::wstring&, int, std::function<void(bool, bool)>)> onPermissionRequested_;
    std::function<void(const std::wstring&, const std::wstring&, std::function<void(const std::wstring&, const std::wstring&, bool)>)> onBasicAuthRequested_;
    std::function<void(const std::wstring&)> onStatusBarTextChanged_;
    std::function<void()> onWindowCloseRequested_;
    std::function<void(const std::wstring&)> onNavigationStarting_;
    std::function<void(bool, int)> onNavigationCompleted_;
    std::function<void(const std::wstring&)> onTitleChanged_;
    std::function<void(const std::wstring&)> onSourceChanged_;
    std::function<void(bool)> onLoadingChanged_;
    std::function<void(const std::wstring&, const std::vector<uint8_t>&)> onFaviconReceived_;
};

class WebKitBrowserEngineAdapter : public IBrowserEngineAdapter {
public:
    WebKitBrowserEngineAdapter() = default;
    ~WebKitBrowserEngineAdapter() override { Shutdown(); }

    bool Initialize(const std::filesystem::path& userDataDir,
                    std::function<void(bool)> onInitComplete,
                    const std::wstring& extraBrowserArgs) override {
        userDataDir_ = userDataDir;
        extraBrowserArgs_ = extraBrowserArgs;

        // Parse optional SOCKS5 proxy from extraBrowserArgs (--proxy-server="socks5://127.0.0.1:9050")
        std::string argsUtf8 = platform::WideToUtf8(extraBrowserArgs);
        std::string proxyPrefix = "--proxy-server=";
        size_t pPos = argsUtf8.find(proxyPrefix);
        if (pPos != std::string::npos) {
            size_t start = pPos + proxyPrefix.size();
            if (start < argsUtf8.size() && argsUtf8[start] == '"') {
                ++start;
                size_t end = argsUtf8.find('"', start);
                if (end != std::string::npos) proxyUri_ = argsUtf8.substr(start, end - start);
            } else {
                size_t end = argsUtf8.find(' ', start);
                proxyUri_ = (end == std::string::npos) ? argsUtf8.substr(start) : argsUtf8.substr(start, end - start);
            }
        }

        std::error_code ec;
        std::filesystem::create_directories(userDataDir_ / "WebKitData", ec);
        std::filesystem::create_directories(userDataDir_ / "WebKitCache", ec);

        WebKitWebsiteDataManager* dataMgr = webkit_website_data_manager_new(
            "base-data-directory", (userDataDir_ / "WebKitData").c_str(),
            "base-cache-directory", (userDataDir_ / "WebKitCache").c_str(),
            nullptr);
        ApplyProxyIfNeeded(dataMgr);

        defaultContext_ = webkit_web_context_new_with_website_data_manager(dataMgr);
        g_object_unref(dataMgr);
        ConfigureContext(defaultContext_, userDataDir_ / "Favicons");

        initialized_ = true;
        if (onInitComplete) onInitComplete(true);
        return true;
    }

    bool IsInitialized() const override { return initialized_; }

    void CreateBrowserView(HWND /*parentWindow*/,
                           const std::filesystem::path& /*profileDir*/,
                           const std::wstring& initialUrl,
                           std::function<void(std::shared_ptr<IBrowserView>)> onViewCreated,
                           bool isPrivate,
                           bool isCleanIncognito,
                           const std::wstring& customProfileName) override {
        if (!initialized_) {
            if (onViewCreated) onViewCreated(nullptr);
            return;
        }

        WebKitWebContext* ctx = defaultContext_;
        if (customProfileName == L"__geo_tor__" && !torProxyUri_.empty()) {
            if (!torContext_) {
                torContext_ = webkit_web_context_new_ephemeral();
                ConfigureContext(torContext_, {});
            }
            ApplyExplicitProxy(webkit_web_context_get_website_data_manager(torContext_), torProxyUri_);
            ctx = torContext_;
        } else if (isPrivate || isCleanIncognito) {
            if (!ephemeralContext_) {
                ephemeralContext_ = webkit_web_context_new_ephemeral();
                WebKitWebsiteDataManager* ephemMgr = webkit_web_context_get_website_data_manager(ephemeralContext_);
                ApplyProxyIfNeeded(ephemMgr);
                ConfigureContext(ephemeralContext_, {});
            }
            ctx = ephemeralContext_;
        }

        bool isTorView = (customProfileName == L"__geo_tor__") || (proxyUri_.rfind("socks5://", 0) == 0);
        bool isPrivateView = isPrivate || isCleanIncognito;
        auto view = std::make_shared<WebKitBrowserView>(ctx, true, nullptr, isTorView, isPrivateView);
        if (onViewCreated) onViewCreated(view);
        if (!initialUrl.empty()) {
            view->Navigate(initialUrl);
        }
    }

    void Shutdown() override {
        if (torContext_) {
            g_object_unref(torContext_);
            torContext_ = nullptr;
        }
        if (ephemeralContext_) {
            g_object_unref(ephemeralContext_);
            ephemeralContext_ = nullptr;
        }
        if (defaultContext_) {
            g_object_unref(defaultContext_);
            defaultContext_ = nullptr;
        }
        initialized_ = false;
    }

    std::wstring GetEngineVersion() const override {
        std::ostringstream oss;
        oss << "WebKitGTK " << webkit_get_major_version() << "."
            << webkit_get_minor_version() << "." << webkit_get_micro_version();
        return platform::Utf8ToWide(oss.str());
    }

    void SetNetworkProxy(const std::string& proxyUri) override {
        proxyUri_ = proxyUri;
        if (defaultContext_) {
            ApplyProxyIfNeeded(webkit_web_context_get_website_data_manager(defaultContext_));
        }
        if (ephemeralContext_) {
            ApplyProxyIfNeeded(webkit_web_context_get_website_data_manager(ephemeralContext_));
        }
    }

    void SetTorProxyUri(const std::string& socksUri) override {
        torProxyUri_ = socksUri;
        if (torContext_) {
            ApplyExplicitProxy(webkit_web_context_get_website_data_manager(torContext_), torProxyUri_);
        }
    }

private:
    static void ApplyExplicitProxy(WebKitWebsiteDataManager* mgr, const std::string& uri) {
        if (!mgr) return;
        if (uri.empty()) {
            webkit_website_data_manager_set_network_proxy_settings(mgr, WEBKIT_NETWORK_PROXY_MODE_DEFAULT, nullptr);
            return;
        }
        const char* ignoreHosts[] = { "127.0.0.1", "localhost", "::1", "*.local", nullptr };
        WebKitNetworkProxySettings* proxySettings = webkit_network_proxy_settings_new(uri.c_str(), ignoreHosts);
        webkit_website_data_manager_set_network_proxy_settings(mgr, WEBKIT_NETWORK_PROXY_MODE_CUSTOM, proxySettings);
        webkit_network_proxy_settings_free(proxySettings);
    }

    void ApplyProxyIfNeeded(WebKitWebsiteDataManager* mgr) {
        ApplyExplicitProxy(mgr, proxyUri_);
    }

    void ConfigureContext(WebKitWebContext* ctx, const std::filesystem::path& faviconDir) {
        if (!ctx) return;
        webkit_web_context_set_cache_model(ctx, WEBKIT_CACHE_MODEL_WEB_BROWSER);

        if (!faviconDir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(faviconDir, ec);
            webkit_web_context_set_favicon_database_directory(ctx, faviconDir.c_str());
        }

        webkit_web_context_register_uri_scheme(ctx, "adenix", OnAdenixSchemeRequest, nullptr, nullptr);
        webkit_web_context_register_uri_scheme(ctx, "adenix-ext", OnAdenixExtSchemeRequest, nullptr, nullptr);

        WebKitSecurityManager* sec = webkit_web_context_get_security_manager(ctx);
        if (sec) {
            webkit_security_manager_register_uri_scheme_as_secure(sec, "adenix");
            webkit_security_manager_register_uri_scheme_as_cors_enabled(sec, "adenix");
            webkit_security_manager_register_uri_scheme_as_local(sec, "adenix");
            webkit_security_manager_register_uri_scheme_as_secure(sec, "adenix-ext");
            webkit_security_manager_register_uri_scheme_as_cors_enabled(sec, "adenix-ext");
        }

        g_signal_connect(ctx, "download-started", G_CALLBACK(OnDownloadStartedStatic), this);
    }

    static void OnDownloadStartedStatic(WebKitWebContext*, WebKitDownload* download, gpointer /*ud*/) {
        WebKitWebView* wv = webkit_download_get_web_view(download);
        WebKitBrowserView* view = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_viewMapMutex);
            auto it = g_viewByWidget.find(wv);
            if (it != g_viewByWidget.end()) view = it->second;
            else if (!g_viewByWidget.empty()) view = g_viewByWidget.begin()->second;
        }
        if (view) {
            view->HandleDownloadStarted(download);
        }
    }

    bool initialized_ = false;
    std::filesystem::path userDataDir_;
    std::wstring extraBrowserArgs_;
    std::string proxyUri_;
    std::string torProxyUri_;
    WebKitWebContext* defaultContext_ = nullptr;
    WebKitWebContext* ephemeralContext_ = nullptr;
    WebKitWebContext* torContext_ = nullptr;
};

} // namespace

std::unique_ptr<IBrowserEngineAdapter> CreateDefaultBrowserEngine() {
    return std::make_unique<WebKitBrowserEngineAdapter>();
}

} // namespace adenix

#endif // !_WIN32
