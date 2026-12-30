#ifndef _WIN32

#include "main_window_linux.h"

#include "../downloads/download_manager.h"
#include "../integrations/nexafect/nexafect_client.h"
#include "../localization/localization_manager.h"
#include "../network/secure_dns_proxy_linux.h"
#include "../navigation/navigation_controller.h"
#include "../profiles/profile_manager.h"
#include "../profiles/profile_shortcut.h"
#include "../sessions/session_manager.h"
#include "../shields/shields_engine.h"
#include "../storage/database_manager.h"
#include "../tor/tor_manager.h"
#include "../translate/page_translator.h"
#include "../utils/platform_utils.h"
#include "../utils/qr_generator.h"
#include "../vpn/vpn_manager.h"

#include <cairo/cairo.h>
#include <gdk/gdkkeysyms.h>
#include <gtk/gtk.h>
#include <netdb.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <webkit2/webkit2.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <thread>

namespace adenix {

namespace {

template <typename Fn>
inline GCallback AsGCallback(Fn fn) {
    return reinterpret_cast<GCallback>(fn);
}

static const char kB64Table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64EncodeVec(const std::vector<uint8_t>& bytes) {
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        uint32_t v = static_cast<uint32_t>(bytes[i]) << 16;
        if (i + 1 < bytes.size()) v |= static_cast<uint32_t>(bytes[i + 1]) << 8;
        if (i + 2 < bytes.size()) v |= static_cast<uint32_t>(bytes[i + 2]);
        out.push_back(kB64Table[(v >> 18) & 0x3F]);
        out.push_back(kB64Table[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < bytes.size()) ? kB64Table[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < bytes.size()) ? kB64Table[v & 0x3F] : '=');
    }
    return out;
}

bool Base64DecodeStr(const std::string& in, std::vector<uint8_t>& out) {
    out.clear();
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        if (c == '=') break;
        int d = -1;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else return false;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return !out.empty();
}

struct PngReadCursor {
    const std::vector<uint8_t>* bytes;
    size_t offset = 0;
};

cairo_status_t CairoReadPngVec(void* closure, unsigned char* data, unsigned int length) {
    auto* cur = reinterpret_cast<PngReadCursor*>(closure);
    if (!cur || !cur->bytes || cur->offset + length > cur->bytes->size()) {
        return CAIRO_STATUS_READ_ERROR;
    }
    std::memcpy(data, cur->bytes->data() + cur->offset, length);
    cur->offset += length;
    return CAIRO_STATUS_SUCCESS;
}

cairo_status_t CairoWritePngVec(void* closure, const unsigned char* data, unsigned int length) {
    auto* out = reinterpret_cast<std::vector<uint8_t>*>(closure);
    if (!out || !data) return CAIRO_STATUS_WRITE_ERROR;
    out->insert(out->end(), data, data + length);
    return CAIRO_STATUS_SUCCESS;
}

bool StitchPngSlicesVerticallyCairo(const std::vector<std::pair<int, std::vector<uint8_t>>>& slices,
                                    std::vector<uint8_t>& outPng) {
    outPng.clear();
    if (slices.empty()) return false;
    struct DecodedSlice {
        cairo_surface_t* surf = nullptr;
        int w = 0;
        int h = 0;
        int cropTop = 0;
    };
    std::vector<DecodedSlice> decoded;
    int maxW = 0;
    int totalH = 0;
    constexpr int kMaxStitchedHeight = 24000;

    for (const auto& s : slices) {
        if (s.second.empty()) continue;
        PngReadCursor cur{&s.second, 0};
        cairo_surface_t* surf = cairo_image_surface_create_from_png_stream(CairoReadPngVec, &cur);
        if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
            if (surf) cairo_surface_destroy(surf);
            continue;
        }
        int w = cairo_image_surface_get_width(surf);
        int h = cairo_image_surface_get_height(surf);
        int cropTop = std::clamp(s.first, 0, std::max(0, h - 1));
        int effH = std::max(0, h - cropTop);
        if (w > 0 && effH > 0 && totalH < kMaxStitchedHeight) {
            if (totalH + effH > kMaxStitchedHeight) effH = kMaxStitchedHeight - totalH;
            maxW = std::max(maxW, w);
            totalH += effH;
            decoded.push_back({surf, w, h, cropTop});
        } else {
            cairo_surface_destroy(surf);
        }
    }
    if (decoded.empty() || maxW <= 0 || totalH <= 0) {
        for (auto& d : decoded) cairo_surface_destroy(d.surf);
        return false;
    }

    cairo_surface_t* dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, maxW, totalH);
    cairo_t* cr = cairo_create(dst);
    int curY = 0;
    for (const auto& d : decoded) {
        int effH = std::min(d.h - d.cropTop, totalH - curY);
        if (effH > 0) {
            cairo_save(cr);
            cairo_rectangle(cr, 0, curY, d.w, effH);
            cairo_clip(cr);
            cairo_set_source_surface(cr, d.surf, 0, curY - d.cropTop);
            cairo_paint(cr);
            cairo_restore(cr);
            curY += effH;
        }
        cairo_surface_destroy(d.surf);
    }
    cairo_destroy(cr);
    cairo_surface_write_to_png_stream(dst, CairoWritePngVec, &outPng);
    cairo_surface_destroy(dst);
    return !outPng.empty();
}

const wchar_t* GetScrollCaptureMetricsJs() {
    return LR"JS((function(){
      var de = document.documentElement, b = document.body;
      var totalH = Math.max(de ? de.scrollHeight : 0, b ? b.scrollHeight : 0, window.innerHeight || 0);
      var viewH = Math.max(window.innerHeight || (de ? de.clientHeight : 0), 1);
      var scrollY = Math.max(window.scrollY || window.pageYOffset || (de ? de.scrollTop : 0) || 0, 0);
      var dpr = window.devicePixelRatio || 1;
      return JSON.stringify({totalHeight: totalH, viewHeight: viewH, scrollY: scrollY, dpr: dpr});
    })())JS";
}

double ExtractJsonDoubleField(const std::wstring& json, const std::wstring& key, double fallback = 0.0) {
    std::wstring pat = L"\"" + key + L"\":";
    size_t pos = json.find(pat);
    if (pos == std::wstring::npos) return fallback;
    pos += pat.size();
    while (pos < json.size() && (json[pos] == L' ' || json[pos] == L'\t')) ++pos;
    try { return std::stod(json.substr(pos)); } catch (...) { return fallback; }
}

std::string NormalizeSupportedLocaleCode(const std::string& raw) {
    if (raw == "en" || raw == "en_US" || raw == "en-US") return "en-US";
    if (raw == "id" || raw == "id_ID" || raw == "id-ID") return "id-ID";
    static const char* kSupported[] = {"id-ID", "en-US", "ms-MY", "es-ES", "pt-BR", "zh-CN", "ja-JP"};
    for (const char* code : kSupported) {
        if (raw == code) return code;
    }
    return "id-ID";
}

std::string RgbToHex(RgbColor c) {
    char buf[16];
    snprintf(buf, sizeof(buf), "#%02x%02x%02x", c.r, c.g, c.b);
    return buf;
}

std::string MakeNonceHex() {
    std::random_device rd;
    std::ostringstream oss;
    oss << std::hex;
    for (int i = 0; i < 4; ++i) oss << rd();
    return oss.str();
}

std::wstring GetSearchEngineTemplate() {
    std::string se = DatabaseManager::Instance().GetSetting("search_engine", "google");
    if (se == "duckduckgo" || se == "ddg") return L"https://duckduckgo.com/?q=%s";
    if (se == "bing") return L"https://www.bing.com/search?q=%s";
    if (se == "brave") return L"https://search.brave.com/search?q=%s";
    if (se == "startpage") return L"https://www.startpage.com/do/search?q=%s";
    return L"https://www.google.com/search?q=%s";
}

struct MathParser {
    const std::string& s;
    size_t pos = 0;
    bool ok = true;

    void SkipWs() { while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos; }
    double ParseExpr() {
        double v = ParseTerm();
        while (ok) {
            SkipWs();
            if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
                char op = s[pos++];
                double rhs = ParseTerm();
                v = (op == '+') ? (v + rhs) : (v - rhs);
            } else break;
        }
        return v;
    }
    double ParseTerm() {
        double v = ParsePower();
        while (ok) {
            SkipWs();
            if (pos < s.size() && (s[pos] == '*' || s[pos] == '/' || s[pos] == '%')) {
                char op = s[pos++];
                double rhs = ParsePower();
                if (op == '*') v *= rhs;
                else if (op == '/') { if (std::abs(rhs) < 1e-15) { ok = false; return 0; } v /= rhs; }
                else { if (std::abs(rhs) < 1e-15) { ok = false; return 0; } v = std::fmod(v, rhs); }
            } else break;
        }
        return v;
    }
    double ParsePower() {
        double v = ParseUnary();
        SkipWs();
        if (ok && pos < s.size() && s[pos] == '^') { ++pos; v = std::pow(v, ParsePower()); }
        return v;
    }
    double ParseUnary() {
        SkipWs();
        if (pos < s.size() && s[pos] == '+') { ++pos; return ParseUnary(); }
        if (pos < s.size() && s[pos] == '-') { ++pos; return -ParseUnary(); }
        return ParsePrimary();
    }
    double ParsePrimary() {
        SkipWs();
        if (pos >= s.size()) { ok = false; return 0; }
        if (s[pos] == '(') {
            ++pos; double v = ParseExpr(); SkipWs();
            if (pos >= s.size() || s[pos] != ')') { ok = false; return 0; }
            ++pos; return v;
        }
        if (std::isalpha(static_cast<unsigned char>(s[pos]))) {
            size_t start = pos;
            while (pos < s.size() && std::isalpha(static_cast<unsigned char>(s[pos]))) ++pos;
            std::string fn = s.substr(start, pos - start);
            for (char& c : fn) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (fn == "pi") return 3.14159265358979323846;
            if (fn == "e") return 2.71828182845904523536;
            SkipWs();
            if (pos >= s.size() || s[pos] != '(') { ok = false; return 0; }
            ++pos; double arg = ParseExpr(); SkipWs();
            if (pos >= s.size() || s[pos] != ')') { ok = false; return 0; }
            ++pos;
            if (fn == "sqrt") return arg >= 0 ? std::sqrt(arg) : (ok = false, 0.0);
            if (fn == "abs") return std::abs(arg);
            if (fn == "sin") return std::sin(arg);
            if (fn == "cos") return std::cos(arg);
            if (fn == "tan") return std::tan(arg);
            if (fn == "log") return arg > 0 ? std::log10(arg) : (ok = false, 0.0);
            if (fn == "ln") return arg > 0 ? std::log(arg) : (ok = false, 0.0);
            ok = false; return 0;
        }
        size_t start = pos; bool hasDigit = false, hasDot = false;
        while (pos < s.size() && (std::isdigit(static_cast<unsigned char>(s[pos])) || s[pos] == '.')) {
            if (s[pos] == '.') { if (hasDot) { ok = false; return 0; } hasDot = true; } else hasDigit = true;
            ++pos;
        }
        if (!hasDigit) { ok = false; return 0; }
        try { return std::stod(s.substr(start, pos - start)); } catch (...) { ok = false; return 0; }
    }
};

struct ViewportPresetDef {
    const char* name;
    int width;
    int height;
    double dpr;
    bool mobile;
    const char* ua;
};

static const ViewportPresetDef kViewportPresets[] = {
    {"Desktop (Normal)", 0, 0, 1.0, false, ""},
    {"Galaxy S25 Ultra", 412, 915, 3.0, true, "Mozilla/5.0 (Linux; Android 15; SM-S938B) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"},
    {"Google Pixel 8", 412, 915, 2.6, true, "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"},
    {"iPhone 15 / 14 Pro", 390, 844, 3.0, true, "Mozilla/5.0 (iPhone; CPU iPhone OS 17_4_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.4 Mobile/15E148 Safari/604.1"},
    {"iPhone 15 / 14 Pro Max", 430, 932, 3.0, true, "Mozilla/5.0 (iPhone; CPU iPhone OS 17_4_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.4 Mobile/15E148 Safari/604.1"},
    {"iPad Air", 820, 1180, 2.0, true, "Mozilla/5.0 (iPad; CPU OS 17_4 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.4 Mobile/15E148 Safari/604.1"},
    {"Desktop 1080p", 1920, 1080, 1.0, false, ""}
};

struct UaProfileDef {
    const char* label;
    const wchar_t* ua;
};

static const UaProfileDef kUaProfiles[] = {
    {"🖥️ Default (Adenix Linux)", L""},
    {"📱 iPhone 14 Pro (iOS 17 Safari)", L"Mozilla/5.0 (iPhone; CPU iPhone OS 17_4_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.4 Mobile/15E148 Safari/604.1"},
    {"🤖 Android Mobile (Pixel 8 Chrome)", L"Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36"},
    {"🍎 macOS Safari (MacBook Pro)", L"Mozilla/5.0 (Macintosh; Intel Mac OS X 14_5) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Safari/605.1.15"},
    {"🔍 Googlebot (Desktop Crawler)", L"Mozilla/5.0 (compatible; Googlebot/2.1; +http://www.google.com/bot.html)"},
    {"📱 Googlebot (Smartphone Crawler)", L"Mozilla/5.0 (Linux; Android 6.0.1; Nexus 5X Build/MMB29P) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36 (compatible; Googlebot/2.1; +http://www.google.com/bot.html)"}
};

GdkPixbuf* PixbufFromPngBytes(const std::vector<uint8_t>& png, int targetSize) {
    if (png.empty()) return nullptr;
    GInputStream* st = g_memory_input_stream_new_from_data(png.data(), static_cast<gssize>(png.size()), nullptr);
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_stream_at_scale(st, targetSize, targetSize, TRUE, nullptr, &err);
    if (err) g_error_free(err);
    g_object_unref(st);
    return pb;
}

void ClearContainerChildren(GtkWidget* container) {
    if (!container) return;
    GList* children = gtk_container_get_children(GTK_CONTAINER(container));
    for (GList* it = children; it != nullptr; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);
}

GdkRectangle ToGdkRect(const RECT* r, int fallbackX, int fallbackY) {
    if (r && r->right > r->left && r->bottom > r->top) {
        return {static_cast<int>(r->left), static_cast<int>(r->top),
                static_cast<int>(r->right - r->left), static_cast<int>(r->bottom - r->top)};
    }
    return {fallbackX, fallbackY, 32, 32};
}

void PopupMenuAtChromeRect(GtkWidget* menu, GtkWidget* canvas, const RECT* anchorRect, int fallbackX, int fallbackY, bool rightAlign = false) {
    gtk_widget_show_all(menu);
    if (canvas && gtk_widget_get_window(canvas)) {
        GdkRectangle rect = ToGdkRect(anchorRect, fallbackX, fallbackY);
        gtk_menu_popup_at_rect(
            GTK_MENU(menu),
            gtk_widget_get_window(canvas),
            &rect,
            rightAlign ? GDK_GRAVITY_SOUTH_EAST : GDK_GRAVITY_SOUTH_WEST,
            rightAlign ? GDK_GRAVITY_NORTH_EAST : GDK_GRAVITY_NORTH_WEST,
            nullptr);
    } else {
        gtk_menu_popup_at_pointer(GTK_MENU(menu), nullptr);
    }
}

void PopupPopoverAtChromeRect(GtkWidget* pop, const RECT* anchorRect, int fallbackX, int fallbackY) {
    GdkRectangle rect = ToGdkRect(anchorRect, fallbackX, fallbackY);
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
    gtk_widget_show_all(pop);
    gtk_popover_popup(GTK_POPOVER(pop));
}

bool DetectWindowResizeEdge(int x, int y, int w, int h, GdkWindowEdge& outEdge, GdkCursorType& outCursor) {
    const int b = 7;
    const int c = 16;
    bool left = (x < b), right = (x >= w - b), top = (y < b), bottom = (y >= h - b);
    if (!left && !right && !top && !bottom) return false;
    bool nearLeft = (x < c), nearRight = (x >= w - c), nearTop = (y < c), nearBottom = (y >= h - c);
    if ((top && nearLeft) || (left && nearTop))       { outEdge = GDK_WINDOW_EDGE_NORTH_WEST; outCursor = GDK_TOP_LEFT_CORNER; return true; }
    if ((top && nearRight) || (right && nearTop))     { outEdge = GDK_WINDOW_EDGE_NORTH_EAST; outCursor = GDK_TOP_RIGHT_CORNER; return true; }
    if ((bottom && nearLeft) || (left && nearBottom)) { outEdge = GDK_WINDOW_EDGE_SOUTH_WEST; outCursor = GDK_BOTTOM_LEFT_CORNER; return true; }
    if ((bottom && nearRight) || (right && nearBottom)){ outEdge = GDK_WINDOW_EDGE_SOUTH_EAST; outCursor = GDK_BOTTOM_RIGHT_CORNER; return true; }
    if (left)   { outEdge = GDK_WINDOW_EDGE_WEST;  outCursor = GDK_LEFT_SIDE;   return true; }
    if (right)  { outEdge = GDK_WINDOW_EDGE_EAST;  outCursor = GDK_RIGHT_SIDE;  return true; }
    if (top)    { outEdge = GDK_WINDOW_EDGE_NORTH; outCursor = GDK_TOP_SIDE;    return true; }
    if (bottom) { outEdge = GDK_WINDOW_EDGE_SOUTH; outCursor = GDK_BOTTOM_SIDE; return true; }
    return false;
}

std::string EscapeJsSingleQuoteStr(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\'': out += "\\'"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

bool FetchHttpsGetJson(const std::string& host, const std::string& path, std::string& outBody) {
    outBody.clear();
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), "443", &hints, &res) != 0 || !res) return false;

    int sock = -1;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        sock = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sock < 0) continue;
        timeval tv{5, 0};
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (::connect(sock, p->ai_addr, p->ai_addrlen) == 0) break;
        ::close(sock);
        sock = -1;
    }
    ::freeaddrinfo(res);
    if (sock < 0) return false;

    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) { ::close(sock); return false; }
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);

    SSL* ssl = SSL_new(ctx);
    SSL_set_fd(ssl, sock);
    SSL_set_tlsext_host_name(ssl, host.c_str());
    SSL_set1_host(ssl, host.c_str());
    if (SSL_connect(ssl) != 1 || SSL_get_verify_result(ssl) != X509_V_OK) {
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        ::close(sock);
        return false;
    }

    std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host +
                      "\r\nUser-Agent: AdenixBrowser/1.3.47 (Linux)\r\nAccept: application/json\r\nConnection: close\r\n\r\n";
    SSL_write(ssl, req.data(), static_cast<int>(req.size()));

    std::string raw;
    char buf[4096];
    while (raw.size() < 262144) {
        int n = SSL_read(ssl, buf, sizeof(buf));
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
    }
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ::close(sock);

    size_t hdrEnd = raw.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) return false;
    if (raw.find(" 200 ") == std::string::npos || raw.find(" 200 ") > hdrEnd) return false;
    outBody = raw.substr(hdrEnd + 4);
    return !outBody.empty();
}

std::string ExtractJsonStrField(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    size_t q1 = json.find('"', pos + 1);
    if (q1 == std::string::npos) return "";
    std::string out;
    for (size_t i = q1 + 1; i < json.size(); ++i) {
        if (json[i] == '"') break;
        if (json[i] == '\\' && i + 1 < json.size()) {
            char e = json[++i];
            if (e == 'n') out.push_back('\n');
            else if (e == 'r') {}
            else if (e == 't') out.push_back('\t');
            else out.push_back(e);
        } else {
            out.push_back(json[i]);
        }
    }
    return out;
}

bool IsSemVerNewer(const std::string& latest, const std::string& current) {
    auto parse = [](const std::string& v) {
        std::vector<int> nums;
        std::istringstream iss(v);
        std::string part;
        while (std::getline(iss, part, '.')) {
            try { nums.push_back(std::stoi(part)); } catch (...) { nums.push_back(0); }
        }
        while (nums.size() < 3) nums.push_back(0);
        return nums;
    };
    auto a = parse(latest);
    auto b = parse(current);
    for (size_t i = 0; i < 3; ++i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

} // namespace

MainWindow::MainWindow(void* /*instanceHandle*/) {
    tabManager_ = std::make_unique<TabManager>();
    memoryManager_ = std::make_unique<MemoryManager>();
    translateNonce_ = platform::Utf8ToWide(MakeNonceHex());
    passwordNonce_ = platform::Utf8ToWide(MakeNonceHex());
}

MainWindow::~MainWindow() {
    *aliveFlag_ = false;
    if (hoverAnimTimerId_ > 0) { g_source_remove(hoverAnimTimerId_); hoverAnimTimerId_ = 0; }
    if (memoryTimerId_ > 0) { g_source_remove(memoryTimerId_); memoryTimerId_ = 0; }
    if (sessionTimerId_ > 0) { g_source_remove(sessionTimerId_); sessionTimerId_ = 0; }
    if (omniboxDebounceTimerId_ > 0) { g_source_remove(omniboxDebounceTimerId_); omniboxDebounceTimerId_ = 0; }
    if (captureHudTimerId_ > 0) { g_source_remove(captureHudTimerId_); captureHudTimerId_ = 0; }
    if (downloadsAutoCloseTimerId_ > 0) { g_source_remove(downloadsAutoCloseTimerId_); downloadsAutoCloseTimerId_ = 0; }

    SaveCurrentSession();
    if (clearCookiesOnExit_ && tabManager_) {
        auto active = tabManager_->GetActiveTab();
        if (active && active->GetBrowserView()) {
            active->GetBrowserView()->ClearBrowsingData(BrowsingDataKinds::Cookies, 0, nullptr);
        }
    }
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView()) t->GetBrowserView()->Close();
        }
    }
    for (auto& kv : faviconPixbufCache_) {
        if (kv.second) g_object_unref(kv.second);
    }
    faviconPixbufCache_.clear();
    if (profileAvatarPixbuf_) {
        g_object_unref(profileAvatarPixbuf_);
        profileAvatarPixbuf_ = nullptr;
    }
    if (cssProvider_) {
        g_object_unref(cssProvider_);
        cssProvider_ = nullptr;
    }
    if (window_) {
        gtk_widget_destroy(window_);
        window_ = nullptr;
    }
}

void MainWindow::SetSharedEngineAdapter(std::shared_ptr<IBrowserEngineAdapter> adapter) {
    engineAdapter_ = std::move(adapter);
    usingSharedEngine_ = (engineAdapter_ != nullptr);
}

bool MainWindow::TryEvaluateMathExpression(const std::wstring& expr, std::wstring& outFormatted) {
    std::string s = platform::WideToUtf8(expr);
    bool hasOp = false;
    for (char c : s) {
        if (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '%' || c == '(') { hasOp = true; break; }
    }
    if (!hasOp) return false;
    MathParser p{s};
    double res = p.ParseExpr();
    p.SkipWs();
    if (!p.ok || p.pos != s.size() || !std::isfinite(res)) return false;

    std::ostringstream oss;
    if (std::abs(res - std::round(res)) < 1e-10 && std::abs(res) < 1e15) {
        oss << static_cast<long long>(std::llround(res));
    } else {
        oss << std::setprecision(10) << res;
    }
    outFormatted = platform::Utf8ToWide(oss.str());
    return true;
}

bool MainWindow::Create(int width, int height) {
    clientWidth_ = width;
    clientHeight_ = height;

    if (DatabaseManager::Instance().IsOpen()) {
        std::string theme = DatabaseManager::Instance().GetSetting("theme", "dark");
        currentTheme_ = (theme == "light") ? AppTheme::Light : AppTheme::Dark;
        currentLanguage_ = NormalizeSupportedLocaleCode(DatabaseManager::Instance().GetSetting("language", "id-ID"));
        uiStyle_ = StringToUiStyle(DatabaseManager::Instance().GetSetting("ui_style", "helium"));
        colorPreset_ = StringToColorPreset(DatabaseManager::Instance().GetSetting("color_preset", "midnight"));
        verticalTabsMode_ = !isAppMode_ && (DatabaseManager::Instance().GetSetting("vertical_tabs", "false") == "true");
        verticalTabsOnLeft_ = (DatabaseManager::Instance().GetSetting("vertical_tabs_side", "left") != "right");
        compactMode_ = (DatabaseManager::Instance().GetSetting("compact_mode", "false") == "true");
        {
            std::string tbPref = DatabaseManager::Instance().GetSetting("show_toolbar_badges", "auto");
            if (tbPref == "true" || tbPref == "1") toolbarBadgesPref_ = 1;
            else if (tbPref == "false" || tbPref == "0") toolbarBadgesPref_ = 0;
            else toolbarBadgesPref_ = -1;
        }
        httpsOnlyMode_ = (DatabaseManager::Instance().GetSetting("https_only", "false") == "true");
        try { pageFontSizePx_ = std::clamp(std::stoi(DatabaseManager::Instance().GetSetting("font_size", "16")), 9, 36); } catch (...) {}
        try {
            int dzPct = std::clamp(std::stoi(DatabaseManager::Instance().GetSetting("default_zoom", "100")), 50, 200);
            defaultZoomFactor_ = static_cast<double>(dzPct) / 100.0;
        } catch (...) {
            defaultZoomFactor_ = 1.0;
        }
        currentZoomFactor_ = defaultZoomFactor_;
        currentZoomPct_ = static_cast<int>(std::llround(defaultZoomFactor_ * 100.0));
        confirmCloseMultipleTabs_ = (DatabaseManager::Instance().GetSetting("confirm_close_multiple_tabs", "false") == "true");
        waBlurEnabled_ = (DatabaseManager::Instance().GetSetting("wa_blur_enabled", "false") == "true");
        bookmarksBarVisible_ = !isAppMode_ && (DatabaseManager::Instance().GetSetting("bookmarks_bar", "true") != "false");
        shieldsUp_ = (DatabaseManager::Instance().GetSetting("shields_enabled", "true") != "false");
        isNexaDownEnabled_ = (DatabaseManager::Instance().GetSetting("nexadown_enabled", "true") != "false");
        isTorEnabled_ = (DatabaseManager::Instance().GetSetting("tor_enabled", "false") == "true");
        secureDnsEnabled_ = (DatabaseManager::Instance().GetSetting("secure_dns_enabled", "true") != "false");
        autoTranslateEnabled_ = (DatabaseManager::Instance().GetSetting("translate_auto", "false") == "true");
        std::string tLang = DatabaseManager::Instance().GetSetting("translate_target_lang", "id");
        if (!tLang.empty()) currentTranslateTargetLang_ = platform::Utf8ToWide(tLang);
        clearCookiesOnExit_ = (DatabaseManager::Instance().GetSetting("clear_cookies_on_exit", "false") == "true");
        try { currentDnsProvider_ = std::stoi(DatabaseManager::Instance().GetSetting("dns_provider", "0")); } catch (...) {}
        try { trackingPreventionLevel_ = std::stoi(DatabaseManager::Instance().GetSetting("tracking_prevention", "1")); } catch (...) {}
        std::string memTarget = DatabaseManager::Instance().GetSetting("memory_target", "balanced");
        if (memTarget == "ultra" || memTarget == "ultralean") memoryManager_->SetMemoryTarget(MemoryTargetPreset::UltraLean);
        else if (memTarget == "performance") memoryManager_->SetMemoryTarget(MemoryTargetPreset::Performance);
        else memoryManager_->SetMemoryTarget(MemoryTargetPreset::Balanced);
        memoryManager_->SetSmartSleepEnabled(DatabaseManager::Instance().GetSetting("smart_sleep", "true") != "false");
        memoryManager_->SetAutoDiscardEnabled(DatabaseManager::Instance().GetSetting("auto_discard", "true") != "false");

        std::string delCsv = DatabaseManager::Instance().GetSetting("deleted_downloads", "");
        if (!delCsv.empty()) {
            std::istringstream diss(delCsv);
            std::string tok;
            while (std::getline(diss, tok, ',')) {
                if (!tok.empty()) deletedDownloadIds_.insert(platform::Utf8ToWide(tok));
            }
        }

        for (const auto& kv : DatabaseManager::Instance().GetAllFavicons()) {
            faviconBytesCache_[kv.first] = kv.second;
        }
        std::string pinnedCsv = DatabaseManager::Instance().GetSetting("pinned_extensions", "nexafetch");
        {
            std::istringstream piss(pinnedCsv);
            std::string tok;
            while (std::getline(piss, tok, ',')) {
                if (!tok.empty()) pinnedExtensionIds_.insert(platform::Utf8ToWide(tok));
            }
        }
        RebuildBookmarksBar();
    }
    UpdateChromeMetrics();

    LocalizationManager::Instance().SetLocale(currentLanguage_);
    memoryManager_->Initialize();

    if (!engineAdapter_) {
        engineAdapter_ = CreateDefaultBrowserEngine();
        std::filesystem::path dataDir = userDataDir_.empty()
            ? (platform::GetUserDataRootDir() / "Profiles" / activeProfileId_)
            : userDataDir_;
        std::wstring extraArgs;
        if (isTorMode_) {
            TorManager::Instance().Initialize(dataDir);
            TorManager::Instance().StartTorProcess();
            extraArgs = TorManager::Instance().GetTorProxyCommandLine();
        } else if (secureDnsEnabled_) {
            if (SecureDnsProxy::Instance().Start(currentDnsProvider_)) {
                extraArgs = L"--proxy-server=\"" + platform::Utf8ToWide(SecureDnsProxy::Instance().GetProxyUri()) + L"\"";
            }
        }
        engineAdapter_->Initialize(dataDir, nullptr, extraArgs);
    }
    ApplyNetworkRoutingState();

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    int initW = width;
    int initH = height;
    if (GdkDisplay* disp = gdk_display_get_default()) {
        GdkMonitor* mon = gdk_display_get_primary_monitor(disp);
        if (!mon) mon = gdk_display_get_monitor(disp, 0);
        if (mon) {
            GdkRectangle wa{};
            gdk_monitor_get_workarea(mon, &wa);
            if (wa.width > 640 && wa.height > 480) {
                initW = std::min(initW, std::max(800, wa.width - 80));
                initH = std::min(initH, std::max(540, wa.height - 60));
            }
        }
    }
    clientWidth_ = initW;
    clientHeight_ = initH;
    gtk_window_set_default_size(GTK_WINDOW(window_), initW, initH);
    gtk_window_set_resizable(GTK_WINDOW(window_), TRUE);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
    // FRAMELESS custom-drawn window — matches Windows Adenix Browser 1:1!
    // 5px outer resize rim when unmaximized so left/right/top/bottom & corner drags never get eaten by WebKitWebView.
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_container_set_border_width(GTK_CONTAINER(window_), 5);
    gtk_widget_set_app_paintable(window_, TRUE);
    gtk_widget_add_events(window_, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_BUTTON_PRESS_MASK);
    UpdateOsWindowTitle();

    std::filesystem::path logoPath = platform::ResolveResourcesDir() / "icons" / "adenix_logo.png";
    std::error_code ec;
    if (std::filesystem::exists(logoPath, ec)) {
        gtk_window_set_icon_from_file(GTK_WINDOW(window_), logoPath.c_str(), nullptr);
    }

    BuildUi();
    ApplyActiveThemePalette();

    g_signal_connect(window_, "destroy", AsGCallback(+[](GtkWidget*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->window_ = nullptr;
        if (gtk_main_level() > 0) gtk_main_quit();
    }), this);

    g_signal_connect(window_, "draw", AsGCallback(+[](GtkWidget* w, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        int ww = gtk_widget_get_allocated_width(w);
        int wh = gtk_widget_get_allocated_height(w);
        auto setRgb = [&](const RgbColor& c) {
            cairo_set_source_rgb(cr, c.r / 255.0, c.g / 255.0, c.b / 255.0);
        };
        setRgb(self->colors_.bgDark);
        cairo_rectangle(cr, 0, 0, ww, wh);
        cairo_fill(cr);
        if (!self->isMaximized_ && !self->isFullScreen_ && ww > 2 && wh > 2) {
            setRgb(self->colors_.border);
            cairo_set_line_width(cr, 1.0);
            cairo_rectangle(cr, 0.5, 0.5, ww - 1.0, wh - 1.0);
            cairo_stroke(cr);
        }
        return FALSE;
    }), this);

    g_signal_connect(window_, "window-state-event", AsGCallback(+[](GtkWidget* w, GdkEventWindowState* ev, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->isMaximized_ = (ev->new_window_state & GDK_WINDOW_STATE_MAXIMIZED) != 0;
        bool isFull = (ev->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
        guint wantBorder = (self->isMaximized_ || isFull || self->isFullScreen_) ? 0 : 5;
        if (gtk_container_get_border_width(GTK_CONTAINER(w)) != wantBorder) {
            gtk_container_set_border_width(GTK_CONTAINER(w), wantBorder);
        }
        if (wantBorder == 0) {
            if (GdkWindow* gwin = gtk_widget_get_window(w)) {
                gdk_window_set_cursor(gwin, nullptr);
            }
        }
        self->QueueChromeRedraw();
        return FALSE;
    }), this);

    g_signal_connect(window_, "focus-in-event", AsGCallback(+[](GtkWidget*, GdkEventFocus*, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (self && self->tabManager_) {
            if (auto t = self->tabManager_->GetActiveTab()) {
                if (t->GetBrowserView()) t->GetBrowserView()->ForceRepaint();
            }
        }
        return FALSE;
    }), this);

    g_signal_connect(window_, "size-allocate", AsGCallback(+[](GtkWidget* w, GtkAllocation* alloc, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        int border = static_cast<int>(gtk_container_get_border_width(GTK_CONTAINER(w)));
        int innerW = std::max(360, alloc->width - 2 * border);
        int innerH = std::max(240, alloc->height - 2 * border);
        if (innerW != self->clientWidth_ || innerH != self->clientHeight_) {
            self->clientWidth_ = innerW;
            self->clientHeight_ = innerH;
            self->LayoutTopChrome();
            self->QueueChromeRedraw();
        }
    }), this);

    // Frameless 8-edge resize support via outer 5px window rim (works on left, right, top, bottom & all 4 corners!)
    g_signal_connect(window_, "motion-notify-event", AsGCallback(+[](GtkWidget* w, GdkEventMotion* ev, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        GdkWindow* gwin = gtk_widget_get_window(w);
        if (!gwin) return FALSE;
        if (self->isMaximized_ || self->isFullScreen_) {
            gdk_window_set_cursor(gwin, nullptr);
            return FALSE;
        }
        int ww = gtk_widget_get_allocated_width(w);
        int wh = gtk_widget_get_allocated_height(w);
        GdkWindowEdge edge;
        GdkCursorType ctype;
        if (DetectWindowResizeEdge(static_cast<int>(ev->x), static_cast<int>(ev->y), ww, wh, edge, ctype)) {
            GdkCursor* cur = gdk_cursor_new_for_display(gdk_window_get_display(gwin), ctype);
            gdk_window_set_cursor(gwin, cur);
            if (cur) g_object_unref(cur);
        } else {
            gdk_window_set_cursor(gwin, nullptr);
        }
        return FALSE;
    }), this);

    g_signal_connect(window_, "leave-notify-event", AsGCallback(+[](GtkWidget* w, GdkEventCrossing*, gpointer) -> gboolean {
        if (GdkWindow* gwin = gtk_widget_get_window(w)) {
            gdk_window_set_cursor(gwin, nullptr);
        }
        return FALSE;
    }), this);

    g_signal_connect(window_, "button-press-event", AsGCallback(+[](GtkWidget* w, GdkEventButton* ev, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (ev->button != 1 || self->isMaximized_ || self->isFullScreen_) return FALSE;
        int ww = gtk_widget_get_allocated_width(w);
        int wh = gtk_widget_get_allocated_height(w);
        GdkWindowEdge edge;
        GdkCursorType ctype;
        if (DetectWindowResizeEdge(static_cast<int>(ev->x), static_cast<int>(ev->y), ww, wh, edge, ctype)) {
            gtk_window_begin_resize_drag(GTK_WINDOW(w), edge, static_cast<gint>(ev->button),
                                         static_cast<gint>(ev->x_root), static_cast<gint>(ev->y_root), ev->time);
            return TRUE;
        }
        return FALSE;
    }), this);

    g_signal_connect(window_, "key-press-event", AsGCallback(+[](GtkWidget*, GdkEventKey* ev, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
        bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
        bool alt = (ev->state & GDK_MOD1_MASK) != 0;
        guint kv = gdk_keyval_to_upper(ev->keyval);

        UINT mappedKey = 0;
        if (kv >= 'A' && kv <= 'Z') mappedKey = kv;
        else if (kv >= '0' && kv <= '9') mappedKey = kv;
        else if (ev->keyval == GDK_KEY_Tab || ev->keyval == GDK_KEY_ISO_Left_Tab) mappedKey = '\t';
        else if (ev->keyval == GDK_KEY_Page_Up || ev->keyval == GDK_KEY_KP_Page_Up) mappedKey = 0x21;
        else if (ev->keyval == GDK_KEY_Page_Down || ev->keyval == GDK_KEY_KP_Page_Down) mappedKey = 0x22;
        else if (ev->keyval == GDK_KEY_Home || ev->keyval == GDK_KEY_KP_Home) mappedKey = 0x24;
        else if (ev->keyval == GDK_KEY_F1) mappedKey = 0x70;
        else if (ev->keyval == GDK_KEY_F3) mappedKey = 0x72;
        else if (ev->keyval == GDK_KEY_F4) mappedKey = 0x73;
        else if (ev->keyval == GDK_KEY_F5) mappedKey = 0x74;
        else if (ev->keyval == GDK_KEY_F11) mappedKey = 0x7A;
        else if (ev->keyval == GDK_KEY_F12) mappedKey = 0x7B;
        else if (ev->keyval == GDK_KEY_Escape) mappedKey = 0x1B;
        else if (ev->keyval == GDK_KEY_plus || ev->keyval == GDK_KEY_equal || ev->keyval == GDK_KEY_KP_Add) mappedKey = 0xBB;
        else if (ev->keyval == GDK_KEY_minus || ev->keyval == GDK_KEY_KP_Subtract) mappedKey = 0xBD;
        else if (ev->keyval == GDK_KEY_Left) mappedKey = 0x25;
        else if (ev->keyval == GDK_KEY_Right) mappedKey = 0x27;
        else if (ev->keyval == GDK_KEY_Delete) mappedKey = 0x2E;

        if (mappedKey != 0 && self->HandleAcceleratorKey(mappedKey, ctrl, shift, alt)) return TRUE;
        return FALSE;
    }), this);

    memoryTimerId_ = g_timeout_add(15000, +[](gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (!self || !self->window_) return G_SOURCE_REMOVE;
        if (self->memoryManager_ && self->tabManager_) {
            auto tabs = self->tabManager_->GetTabs();
            self->memoryManager_->EvaluateMemoryPolicy(
                tabs,
                [self](std::shared_ptr<TabModel> t) {
                    if (t && t->GetBrowserView() && !t->IsKeepAwake() && !t->IsLoading()) {
                        std::wstring u = t->GetUrl();
                        if (!u.empty() && u != L"about:blank" && u.rfind(L"adenix://", 0) != 0) {
                            if (t->GetBrowserView()->Suspend()) {
                                t->SetLifecycleState(TabLifecycleState::Suspended);
                                self->QueueChromeRedraw();
                            }
                        }
                    }
                },
                [self](std::shared_ptr<TabModel> t) {
                    if (t && t->GetBrowserView() && !t->IsKeepAwake() && !t->HasActiveDownload()) {
                        auto v = t->GetBrowserView();
                        v->Close();
                        t->SetBrowserView(nullptr);
                        self->QueueChromeRedraw();
                    }
                });
        }
        return G_SOURCE_CONTINUE;
    }, this);

    sessionTimerId_ = g_timeout_add(30000, +[](gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (!self || !self->window_) return G_SOURCE_REMOVE;
        self->SaveCurrentSession();
        return G_SOURCE_CONTINUE;
    }, this);

    std::string startupMode = DatabaseManager::Instance().GetSetting("startup_mode", "newtab");
    if (!initialUrl_.empty()) {
        CreateNewTab(initialUrl_, true);
    } else if (isTorMode_) {
        CreateNewTab(L"adenix://tor", true);
    } else if (!isPrivateMode_ && !isCleanIncognitoMode_ &&
               (startupMode == "continue" || startupMode == "restore")) {
        bool wasClean = true;
        auto savedTabs = DatabaseManager::Instance().GetLastSessionTabs(&wasClean);
        if (!savedTabs.empty()) {
            for (size_t i = 0; i < savedTabs.size(); ++i) {
                CreateNewTab(savedTabs[i].url, savedTabs[i].wasActive || i == 0, savedTabs[i].title);
            }
        } else {
            CreateNewTab(L"adenix://newtab", true);
        }
    } else {
        CreateNewTab(L"adenix://newtab", true);
    }

    LayoutTopChrome();
    return true;
}

void MainWindow::Show(int /*nCmdShow*/) {
    if (!window_) return;
    gtk_widget_show_all(window_);
    if (!sidebarVisible_ && sidebarCanvas_) gtk_widget_hide(sidebarCanvas_);
    if (!verticalTabsMode_ && verticalTabsCanvas_) gtk_widget_hide(verticalTabsCanvas_);
    if (captureHudBox_) gtk_widget_hide(captureHudBox_);
    if (viewportStudioBar_) gtk_widget_hide(viewportStudioBar_);
    if (findBarBox_) gtk_widget_hide(findBarBox_);
    if (statusOverlayLabel_) gtk_widget_hide(statusOverlayLabel_);
    if (isAppMode_ && addressEntry_) gtk_widget_hide(addressEntry_);
    ApplyVerticalTabsPlacement();
    LayoutTopChrome();
    AttachViewForActiveTab();
    // Move initial focus to the web view rather than selecting "adenix://newtab" in the omnibox
    g_idle_add(+[](gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (!self || !self->window_) return G_SOURCE_REMOVE;
        if (self->addressEntry_) {
            gtk_editable_select_region(GTK_EDITABLE(self->addressEntry_), 0, 0);
        }
        if (auto tab = self->tabManager_ ? self->tabManager_->GetActiveTab() : nullptr) {
            if (tab->GetBrowserView()) tab->GetBrowserView()->Focus();
        }
        self->QueueChromeRedraw();
        return G_SOURCE_REMOVE;
    }, this);
}

void MainWindow::CloseWindow() {
    if (!window_) return;
    if (confirmCloseMultipleTabs_ && tabManager_ && tabManager_->GetTabCount() > 1) {
        std::string title = LocUtf8("confirm_close_title", "Close multiple tabs?");
        bool isIndo = (currentLanguage_ == "id-ID");
        GtkWidget* dlg = gtk_message_dialog_new(
            GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
            isIndo ? "Ada %zu tab yang masih terbuka.\nTutup semua tab dan keluar dari jendela ini?"
                   : "You have %zu open tabs.\nClose all tabs and exit this window?",
            tabManager_->GetTabCount());
        gtk_window_set_title(GTK_WINDOW(dlg), title.c_str());
        gtk_dialog_add_buttons(GTK_DIALOG(dlg),
                               isIndo ? "Batal" : "Cancel", GTK_RESPONSE_CANCEL,
                               isIndo ? "Tutup Semua" : "Close All", GTK_RESPONSE_ACCEPT, nullptr);
        int resp = gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        if (resp != GTK_RESPONSE_ACCEPT) return;
    }
    gtk_widget_destroy(window_);
}

void MainWindow::ToggleMaximize() {
    if (!window_) return;
    if (isFullScreen_) {
        SetFullScreen(false);
    }
    bool curMax = isMaximized_ || gtk_window_is_maximized(GTK_WINDOW(window_));
    if (curMax) {
        gtk_window_unmaximize(GTK_WINDOW(window_));
    } else {
        gtk_window_maximize(GTK_WINDOW(window_));
    }
}

void MainWindow::BuildUi() {
    rootVBox_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_name(rootVBox_, "adenix-root");
    gtk_container_add(GTK_CONTAINER(window_), rootVBox_);

    // 1. TOP CUSTOM CAIRO CHROME (GtkOverlay so chromeCanvas_ expands freely without locking min window width!)
    topChromeOverlay_ = gtk_overlay_new();
    gtk_widget_set_name(topChromeOverlay_, "adenix-top-chrome");
    gtk_widget_set_hexpand(topChromeOverlay_, TRUE);
    gtk_box_pack_start(GTK_BOX(rootVBox_), topChromeOverlay_, FALSE, FALSE, 0);

    chromeCanvas_ = gtk_drawing_area_new();
    gtk_widget_set_hexpand(chromeCanvas_, TRUE);
    gtk_widget_set_size_request(chromeCanvas_, 360, GetTopBarHeight());
    gtk_widget_add_events(chromeCanvas_,
                          GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK |
                          GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_SCROLL_MASK);
    gtk_container_add(GTK_CONTAINER(topChromeOverlay_), chromeCanvas_);

    g_signal_connect(topChromeOverlay_, "get-child-position", AsGCallback(+[](GtkOverlay*, GtkWidget* widget, GdkRectangle* alloc, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (!self || widget != self->addressEntry_) return FALSE;
        int omniWidth = self->GetOmniboxWidth();
        int rightReserve = (self->currentZoomPct_ != 100) ? (172 + 68) : 172;
        int addrW = std::max(80, omniWidth - rightReserve);
        int omniH = self->compactMode_ ? 34 : 40;
        int omniTop = self->tabStripHeight_ + std::max(2, (self->toolbarHeight_ - omniH) / 2);
        alloc->x = 168 + 38;
        alloc->y = omniTop + std::max(2, (omniH - 30) / 2);
        alloc->width = addrW;
        alloc->height = 30;
        return TRUE;
    }), this);

    g_signal_connect(chromeCanvas_, "draw", AsGCallback(+[](GtkWidget* w, cairo_t* cr, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->DrawChromeCanvas(cr, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
        return FALSE;
    }), this);

    g_signal_connect(chromeCanvas_, "motion-notify-event", AsGCallback(+[](GtkWidget*, GdkEventMotion* ev, gpointer ud) -> gboolean {
        reinterpret_cast<MainWindow*>(ud)->OnChromeMouseMove(static_cast<int>(ev->x), static_cast<int>(ev->y));
        return FALSE;
    }), this);

    g_signal_connect(chromeCanvas_, "leave-notify-event", AsGCallback(+[](GtkWidget*, GdkEventCrossing*, gpointer ud) -> gboolean {
        reinterpret_cast<MainWindow*>(ud)->OnChromeMouseLeave();
        return FALSE;
    }), this);

    g_signal_connect(chromeCanvas_, "button-press-event", AsGCallback(+[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        return reinterpret_cast<MainWindow*>(ud)->OnChromeButtonPress(
            static_cast<int>(ev->x), static_cast<int>(ev->y), ev->button, ev->type, ev->time, ev->x_root, ev->y_root) ? TRUE : FALSE;
    }), this);

    g_signal_connect(chromeCanvas_, "button-release-event", AsGCallback(+[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        return reinterpret_cast<MainWindow*>(ud)->OnChromeButtonRelease(
            static_cast<int>(ev->x), static_cast<int>(ev->y), ev->button) ? TRUE : FALSE;
    }), this);

    g_signal_connect(chromeCanvas_, "scroll-event", AsGCallback(+[](GtkWidget*, GdkEventScroll* ev, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (ev->y < self->tabStripHeight_) {
            auto layout = self->GetTabLayoutInfo(self->clientWidth_);
            if (layout.isOverflow) {
                int delta = (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) ? -80 : 80;
                self->tabScrollOffset_ = std::clamp(self->tabScrollOffset_ + delta, 0, layout.maxScrollOffset);
                self->QueueChromeRedraw();
                return TRUE;
            }
        }
        return FALSE;
    }), this);

    // Borderless transparent Omnibox GtkEntry overlaid inside the Cairo-drawn pill!
    addressEntry_ = gtk_entry_new();
    gtk_widget_set_name(addressEntry_, "adenix-address-entry");
    gtk_entry_set_has_frame(GTK_ENTRY(addressEntry_), FALSE);
    gtk_entry_set_width_chars(GTK_ENTRY(addressEntry_), 4);
    gtk_overlay_add_overlay(GTK_OVERLAY(topChromeOverlay_), addressEntry_);

    g_signal_connect(addressEntry_, "focus-in-event", AsGCallback(+[](GtkWidget*, GdkEventFocus*, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->StartHoverAnimation();
        self->QueueChromeRedraw();
        return FALSE;
    }), this);

    g_signal_connect(addressEntry_, "focus-out-event", AsGCallback(+[](GtkWidget*, GdkEventFocus*, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->StartHoverAnimation();
        self->QueueChromeRedraw();
        return FALSE;
    }), this);

    g_signal_connect(addressEntry_, "activate", AsGCallback(+[](GtkEntry* e, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (self->selectedSuggestionIdx_ >= 0 &&
            self->selectedSuggestionIdx_ < static_cast<int>(self->omniboxSuggestions_.size())) {
            int idx = self->selectedSuggestionIdx_;
            self->HideOmniboxSuggestions();
            self->ExecuteOmniboxSuggestion(idx);
            return;
        }
        self->HideOmniboxSuggestions();
        const char* txt = gtk_entry_get_text(e);
        if (txt) self->NavigateCurrentTab(platform::Utf8ToWide(txt));
    }), this);

    g_signal_connect(addressEntry_, "changed", AsGCallback(+[](GtkEditable* ed, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (self->programmaticUrlChange_) return;
        const char* txt = gtk_entry_get_text(GTK_ENTRY(ed));
        if (self->omniboxDebounceTimerId_ > 0) {
            g_source_remove(self->omniboxDebounceTimerId_);
            self->omniboxDebounceTimerId_ = 0;
        }
        if (txt && *txt) {
            self->pendingOmniboxQuery_ = platform::Utf8ToWide(txt);
            self->omniboxDebounceTimerId_ = g_timeout_add(80, +[](gpointer d) -> gboolean {
                auto* s = reinterpret_cast<MainWindow*>(d);
                s->omniboxDebounceTimerId_ = 0;
                if (!s->pendingOmniboxQuery_.empty()) {
                    s->UpdateOmniboxSuggestions(s->pendingOmniboxQuery_);
                }
                return G_SOURCE_REMOVE;
            }, self);
        } else {
            self->pendingOmniboxQuery_.clear();
            self->HideOmniboxSuggestions();
        }
    }), this);

    g_signal_connect(addressEntry_, "key-press-event", AsGCallback(+[](GtkWidget*, GdkEventKey* ev, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (ev->keyval == GDK_KEY_Down && !self->omniboxSuggestions_.empty()) {
            self->selectedSuggestionIdx_ = (self->selectedSuggestionIdx_ + 1) % static_cast<int>(self->omniboxSuggestions_.size());
            if (self->suggestionsListBox_) {
                if (auto* row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(self->suggestionsListBox_), self->selectedSuggestionIdx_)) {
                    gtk_list_box_select_row(GTK_LIST_BOX(self->suggestionsListBox_), row);
                }
            }
            return TRUE;
        }
        if (ev->keyval == GDK_KEY_Up && !self->omniboxSuggestions_.empty()) {
            int n = static_cast<int>(self->omniboxSuggestions_.size());
            self->selectedSuggestionIdx_ = (self->selectedSuggestionIdx_ <= 0) ? (n - 1) : (self->selectedSuggestionIdx_ - 1);
            if (self->suggestionsListBox_) {
                if (auto* row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(self->suggestionsListBox_), self->selectedSuggestionIdx_)) {
                    gtk_list_box_select_row(GTK_LIST_BOX(self->suggestionsListBox_), row);
                }
            }
            return TRUE;
        }
        if (ev->keyval == GDK_KEY_Escape) {
            self->HideOmniboxSuggestions();
            return TRUE;
        }
        return FALSE;
    }), this);

    // Omnibox Suggestions Popover
    suggestionsPopover_ = gtk_popover_new(addressEntry_);
    gtk_popover_set_modal(GTK_POPOVER(suggestionsPopover_), FALSE);
    gtk_popover_set_position(GTK_POPOVER(suggestionsPopover_), GTK_POS_BOTTOM);
    suggestionsListBox_ = gtk_list_box_new();
    gtk_widget_set_size_request(suggestionsListBox_, 540, -1);
    gtk_container_add(GTK_CONTAINER(suggestionsPopover_), suggestionsListBox_);
    g_signal_connect(suggestionsListBox_, "row-activated", AsGCallback(+[](GtkListBox*, GtkListBoxRow* row, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        int idx = gtk_list_box_row_get_index(row);
        self->HideOmniboxSuggestions();
        self->ExecuteOmniboxSuggestion(idx);
    }), this);

    // 2. VIEWPORT STUDIO BAR (shown only when device emulation active)
    viewportStudioBar_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(viewportStudioBar_, "adenix-studio-bar");
    viewportStudioLabel_ = gtk_label_new("📱 Viewport Studio");
    gtk_box_pack_start(GTK_BOX(viewportStudioBar_), viewportStudioLabel_, FALSE, FALSE, 8);
    auto makeStudioBtn = [&](const char* lbl, GCallback cb) {
        GtkWidget* b = gtk_button_new_with_label(lbl);
        gtk_widget_set_name(b, "adenix-studio-btn");
        g_signal_connect(b, "clicked", cb, this);
        return b;
    };
    studioDeviceBtn_ = makeStudioBtn("Perangkat ▾", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->ShowViewportMenu();
    }));
    gtk_box_pack_start(GTK_BOX(viewportStudioBar_), studioDeviceBtn_, FALSE, FALSE, 0);
    studioRotateBtn_ = makeStudioBtn("⟳ Putar", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->RotateViewport();
    }));
    gtk_box_pack_start(GTK_BOX(viewportStudioBar_), studioRotateBtn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(viewportStudioBar_), makeStudioBtn("📸 Screenshot", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->CaptureFullPageScreenshot();
    })), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(viewportStudioBar_), makeStudioBtn("UA ▾", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->ShowUserAgentMenu();
    })), FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(viewportStudioBar_), makeStudioBtn("✕ Desktop", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->ResetViewport();
    })), FALSE, FALSE, 8);
    gtk_box_pack_start(GTK_BOX(rootVBox_), viewportStudioBar_, FALSE, FALSE, 0);

    // 3. FIND IN PAGE BAR
    findBarBox_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_name(findBarBox_, "adenix-find-bar");
    findEntry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(findEntry_), "Cari di halaman...");
    gtk_widget_set_size_request(findEntry_, 260, -1);
    findMatchCaseCheck_ = gtk_check_button_new_with_label("Match Case");
    GtkWidget* findPrevBtn = makeStudioBtn("▲", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        auto t = self->tabManager_->GetActiveTab();
        if (t && t->GetBrowserView()) {
            t->GetBrowserView()->FindInPage(platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(self->findEntry_))), false,
                                            gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->findMatchCaseCheck_)) != FALSE);
        }
    }));
    GtkWidget* findNextBtn = makeStudioBtn("▼", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        auto t = self->tabManager_->GetActiveTab();
        if (t && t->GetBrowserView()) {
            t->GetBrowserView()->FindInPage(platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(self->findEntry_))), true,
                                            gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->findMatchCaseCheck_)) != FALSE);
        }
    }));
    GtkWidget* findCloseBtn = makeStudioBtn("✕", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->HideFindBar();
    }));
    g_signal_connect(findEntry_, "changed", AsGCallback(+[](GtkEditable* ed, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        auto t = self->tabManager_->GetActiveTab();
        if (t && t->GetBrowserView()) {
            t->GetBrowserView()->FindInPage(platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(ed))), true,
                                            gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->findMatchCaseCheck_)) != FALSE);
        }
    }), this);
    g_signal_connect(findEntry_, "activate", AsGCallback(+[](GtkEntry* e, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        auto t = self->tabManager_->GetActiveTab();
        if (t && t->GetBrowserView()) {
            t->GetBrowserView()->FindInPage(platform::Utf8ToWide(gtk_entry_get_text(e)), true,
                                            gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->findMatchCaseCheck_)) != FALSE);
        }
    }), this);
    findLabel_ = gtk_label_new("Cari:");
    gtk_box_pack_start(GTK_BOX(findBarBox_), findLabel_, FALSE, FALSE, 8);
    gtk_box_pack_start(GTK_BOX(findBarBox_), findEntry_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(findBarBox_), findPrevBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(findBarBox_), findNextBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(findBarBox_), findMatchCaseCheck_, FALSE, FALSE, 4);
    gtk_box_pack_end(GTK_BOX(findBarBox_), findCloseBtn, FALSE, FALSE, 8);
    gtk_box_pack_start(GTK_BOX(rootVBox_), findBarBox_, FALSE, FALSE, 0);

    ApplyLocalizedChromeTexts();

    // 4. MAIN BODY (WebView Overlay + Right Custom-Drawn Sidebar matching Windows!)
    bodyHBox_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(rootVBox_), bodyHBox_, TRUE, TRUE, 0);

    contentOverlay_ = gtk_overlay_new();
    webViewHost_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(webViewHost_, TRUE);
    gtk_widget_set_vexpand(webViewHost_, TRUE);
    gtk_container_add(GTK_CONTAINER(contentOverlay_), webViewHost_);

    // Persistent GtkNotebook (hidden tabs/border) — same container as GNOME Web/Epiphany.
    // Pre-allocates background WebKitWebViews and never unrealizes surfaces on tab switch.
    tabNotebook_ = gtk_notebook_new();
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(tabNotebook_), FALSE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(tabNotebook_), FALSE);
    gtk_widget_set_hexpand(tabNotebook_, TRUE);
    gtk_widget_set_vexpand(tabNotebook_, TRUE);
    gtk_box_pack_start(GTK_BOX(webViewHost_), tabNotebook_, TRUE, TRUE, 0);

    statusOverlayLabel_ = gtk_label_new("");
    gtk_widget_set_name(statusOverlayLabel_, "adenix-status-pill");
    gtk_widget_set_halign(statusOverlayLabel_, GTK_ALIGN_START);
    gtk_widget_set_valign(statusOverlayLabel_, GTK_ALIGN_END);
    gtk_overlay_add_overlay(GTK_OVERLAY(contentOverlay_), statusOverlayLabel_);

    // Floating Screen Capture Bar HUD (Ctrl+Shift+S, matches Windows §7)
    captureHudBox_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(captureHudBox_, "adenix-capture-hud");
    gtk_widget_set_halign(captureHudBox_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(captureHudBox_, GTK_ALIGN_START);
    gtk_widget_set_margin_top(captureHudBox_, 12);
    captureHudLabel_ = gtk_label_new("📸 Scroll: 0 / 0 px");
    gtk_box_pack_start(GTK_BOX(captureHudBox_), captureHudLabel_, FALSE, FALSE, 4);
    auto makeCapBtn = [&](const std::string& lbl, const char* cssId, GCallback cb) {
        GtkWidget* b = gtk_button_new_with_label(lbl.c_str());
        gtk_widget_set_name(b, cssId);
        g_signal_connect(b, "clicked", cb, this);
        gtk_box_pack_start(GTK_BOX(captureHudBox_), b, FALSE, FALSE, 0);
        return b;
    };
    makeCapBtn(LocUtf8("cap_btn_full", "Full Page"), "adenix-capture-btn", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->HideFloatingCaptureBar();
        self->CaptureFullPageScreenshot();
    }));
    makeCapBtn(LocUtf8("cap_btn_scroll", "Until Scroll"), "adenix-capture-btn", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->HideFloatingCaptureBar();
        self->CaptureUntilCurrentScrollScreenshot();
    }));
    makeCapBtn(LocUtf8("cap_btn_visible", "Visible"), "adenix-capture-btn", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->HideFloatingCaptureBar();
        self->CaptureVisibleViewportScreenshot();
    }));
    makeCapBtn("✕", "adenix-capture-close", AsGCallback(+[](GtkButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->HideFloatingCaptureBar();
    }));
    gtk_overlay_add_overlay(GTK_OVERLAY(contentOverlay_), captureHudBox_);

    // Optional Vertical Tabs Pane (228px, Left or Right of contentOverlay_)
    verticalTabsCanvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(verticalTabsCanvas_, verticalTabsWidth_, -1);
    gtk_widget_add_events(verticalTabsCanvas_, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK |
                                               GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK);
    g_signal_connect(verticalTabsCanvas_, "draw", AsGCallback(+[](GtkWidget* w, cairo_t* cr, gpointer ud) -> gboolean {
        reinterpret_cast<MainWindow*>(ud)->RenderVerticalTabsCairo(cr, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
        return FALSE;
    }), this);
    g_signal_connect(verticalTabsCanvas_, "motion-notify-event", AsGCallback(+[](GtkWidget*, GdkEventMotion* ev, gpointer ud) -> gboolean {
        reinterpret_cast<MainWindow*>(ud)->OnVerticalTabsMouseMove(static_cast<int>(ev->x), static_cast<int>(ev->y));
        return FALSE;
    }), this);
    g_signal_connect(verticalTabsCanvas_, "leave-notify-event", AsGCallback(+[](GtkWidget*, GdkEventCrossing*, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->hoveredVerticalTab_ = -1;
        self->hoveredVerticalTabClose_ = false;
        self->QueueChromeRedraw();
        return FALSE;
    }), this);
    g_signal_connect(verticalTabsCanvas_, "button-press-event", AsGCallback(+[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        if (ev->type == GDK_BUTTON_PRESS) {
            reinterpret_cast<MainWindow*>(ud)->OnVerticalTabsClick(static_cast<int>(ev->x), static_cast<int>(ev->y), ev->button);
        }
        return TRUE;
    }), this);
    g_signal_connect(verticalTabsCanvas_, "scroll-event", AsGCallback(+[](GtkWidget*, GdkEventScroll* ev, gpointer ud) -> gboolean {
        double dy = (ev->direction == GDK_SCROLL_UP) ? -1.0 : ((ev->direction == GDK_SCROLL_DOWN) ? 1.0 : ev->delta_y);
        reinterpret_cast<MainWindow*>(ud)->OnVerticalTabsScroll(dy);
        return TRUE;
    }), this);

    gtk_box_pack_start(GTK_BOX(bodyHBox_), verticalTabsCanvas_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bodyHBox_), contentOverlay_, TRUE, TRUE, 0);

    // Right Custom-Drawn Sidebar (48px wide, exact Windows match!)
    sidebarCanvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(sidebarCanvas_, sidebarWidth_, -1);
    gtk_widget_add_events(sidebarCanvas_, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_BUTTON_PRESS_MASK);
    g_signal_connect(sidebarCanvas_, "draw", AsGCallback(+[](GtkWidget* w, cairo_t* cr, gpointer ud) -> gboolean {
        reinterpret_cast<MainWindow*>(ud)->RenderSidebarCairo(cr, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
        return FALSE;
    }), this);
    g_signal_connect(sidebarCanvas_, "motion-notify-event", AsGCallback(+[](GtkWidget*, GdkEventMotion* ev, gpointer ud) -> gboolean {
        reinterpret_cast<MainWindow*>(ud)->OnSidebarMouseMove(static_cast<int>(ev->x), static_cast<int>(ev->y));
        return FALSE;
    }), this);
    g_signal_connect(sidebarCanvas_, "leave-notify-event", AsGCallback(+[](GtkWidget*, GdkEventCrossing*, gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->hoveredSidebarBtn_ = 0;
        self->QueueChromeRedraw();
        return FALSE;
    }), this);
    g_signal_connect(sidebarCanvas_, "button-press-event", AsGCallback(+[](GtkWidget*, GdkEventButton* ev, gpointer ud) -> gboolean {
        if (ev->button == 1) reinterpret_cast<MainWindow*>(ud)->OnSidebarClick(static_cast<int>(ev->x), static_cast<int>(ev->y));
        return TRUE;
    }), this);
    gtk_box_pack_end(GTK_BOX(bodyHBox_), sidebarCanvas_, FALSE, FALSE, 0);
}

void MainWindow::LayoutTopChrome() {
    if (!topChromeOverlay_ || !chromeCanvas_) return;
    int topH = isFullScreen_ ? 0 : GetTopBarHeight();
    int omniWidth = GetOmniboxWidth();
    int rightReserve = (currentZoomPct_ != 100) ? (172 + 68) : 172;
    int addrW = std::max(80, omniWidth - rightReserve);

    if (lastLayoutW_ == clientWidth_ && lastLayoutH_ == topH &&
        lastLayoutAddrW_ == addrW && lastLayoutAppMode_ == isAppMode_ &&
        lastLayoutFullScreen_ == isFullScreen_) {
        return;
    }
    lastLayoutW_ = clientWidth_;
    lastLayoutH_ = topH;
    lastLayoutAddrW_ = addrW;
    lastLayoutAppMode_ = isAppMode_;
    lastLayoutFullScreen_ = isFullScreen_;

    if (isFullScreen_) {
        gtk_widget_hide(topChromeOverlay_);
        return;
    }
    gtk_widget_show(topChromeOverlay_);
    // Keep min width small (360px) so maximizing NEVER locks window minimum width & unmaximize works cleanly!
    gtk_widget_set_size_request(chromeCanvas_, 360, topH);

    if (addressEntry_) {
        if (isAppMode_) {
            gtk_widget_hide(addressEntry_);
        } else {
            gtk_widget_show(addressEntry_);
        }
    }
    gtk_widget_queue_allocate(topChromeOverlay_);
}

void MainWindow::ApplyThemeCss() {
    std::string bgDark = RgbToHex(colors_.bgDark);
    std::string bgToolbar = RgbToHex(colors_.bgToolbar);
    std::string bgOmnibox = RgbToHex(colors_.bgOmnibox);
    std::string bgHover = RgbToHex(colors_.bgHover);
    std::string textMain = RgbToHex(colors_.textMain);
    std::string textSub = RgbToHex(colors_.textSub);
    std::string accent = RgbToHex(colors_.accent);
    std::string border = RgbToHex(colors_.border);

    std::ostringstream css;
    css << "#adenix-root, window { background-color: " << bgDark << "; color: " << textMain << "; }\n"
        << "#adenix-address-entry { background: transparent; background-image: none; color: " << textMain
        << "; caret-color: " << accent << "; border: none; box-shadow: none; outline: none; font-size: 13px; padding: 0 4px; min-height: 26px; }\n"
        << "#adenix-address-entry selection { background-color: " << accent << "; color: #ffffff; }\n"
        << "#adenix-studio-bar { background-color: " << bgToolbar << "; color: " << textMain << "; padding: 5px 10px; border-bottom: 1px solid " << border << "; }\n"
        << "#adenix-find-bar { background-color: " << bgToolbar << "; color: " << textMain << "; padding: 6px 10px; border-bottom: 1px solid " << accent << "; }\n"
        << "#adenix-studio-btn { background-color: " << bgHover << "; color: " << textMain << "; border: 1px solid " << border << "; border-radius: 8px; padding: 3px 10px; font-size: 12px; }\n"
        << "#adenix-studio-btn:hover { border-color: " << accent << "; color: " << accent << "; }\n"
        << "#adenix-status-pill { background-color: " << bgToolbar << "; color: " << textSub << "; border: 1px solid " << border << "; border-radius: 0 8px 0 0; padding: 3px 10px; font-size: 11px; }\n"
        << "#adenix-capture-hud { background-color: " << bgToolbar << "; color: " << textMain << "; border: 1.5px solid " << accent << "; border-radius: 14px; padding: 6px 12px; box-shadow: 0 8px 24px rgba(0,0,0,0.45); }\n"
        << "#adenix-capture-btn { background-color: " << accent << "; color: #ffffff; border: none; border-radius: 8px; padding: 4px 10px; font-weight: bold; font-size: 12px; }\n"
        << "#adenix-capture-btn:hover { opacity: 0.9; }\n"
        << "#adenix-capture-close { background-color: transparent; color: " << textSub << "; border: none; border-radius: 8px; padding: 4px 8px; font-size: 12px; }\n"
        << "#adenix-capture-close:hover { background-color: " << bgHover << "; color: " << textMain << "; }\n"
        // Modern Windows-matching menus & popovers (replaces ugly default GTK styling!)
        << "menu { background-color: " << bgToolbar << "; color: " << textMain << "; border: 1px solid " << border << "; border-radius: 12px; padding: 6px; }\n"
        << "menu menuitem { color: " << textMain << "; border-radius: 8px; padding: 7px 14px; font-size: 12.5px; }\n"
        << "menu menuitem:hover { background-color: " << bgHover << "; color: " << accent << "; }\n"
        << "menu separator { background-color: " << border << "; margin: 5px 8px; min-height: 1px; }\n"
        << "popover, popover.background { background-color: " << bgToolbar << "; color: " << textMain << "; border: 1px solid " << border << "; border-radius: 12px; box-shadow: 0 8px 28px rgba(0,0,0,0.42); }\n"
        << "popover list, popover row { background-color: transparent; color: " << textMain << "; border-radius: 8px; }\n"
        << "popover row:hover, popover row:selected { background-color: " << bgHover << "; color: " << accent << "; }\n"
        << "dialog, messagedialog { background-color: " << bgToolbar << "; color: " << textMain << "; }\n"
        << "dialog entry, popover entry { background-color: " << bgOmnibox << "; color: " << textMain << "; border: 1px solid " << border << "; border-radius: 8px; padding: 6px 10px; }\n"
        << "dialog entry:focus, popover entry:focus { border-color: " << accent << "; }\n"
        << "dialog button, popover button { background-color: " << bgHover << "; color: " << textMain << "; border: 1px solid " << border << "; border-radius: 8px; padding: 6px 12px; }\n"
        << "dialog button:hover, popover button:hover { border-color: " << accent << "; color: " << accent << "; }\n";

    if (!cssProvider_) {
        cssProvider_ = gtk_css_provider_new();
        if (GdkScreen* screen = gdk_screen_get_default()) {
            gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(cssProvider_),
                                                      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        }
    }
    std::string cssStr = css.str();
    gtk_css_provider_load_from_data(cssProvider_, cssStr.c_str(), static_cast<gssize>(cssStr.size()), nullptr);
}

void MainWindow::SetTheme(AppTheme theme) {
    currentTheme_ = theme;
    DatabaseManager::Instance().SetSetting("theme", theme == AppTheme::Light ? "light" : "dark");
    ApplyActiveThemePalette();
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_);
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView()) t->GetBrowserView()->SetTheme(isDark);
        }
    }
}

void MainWindow::ToggleTheme() {
    SetTheme(currentTheme_ == AppTheme::Dark ? AppTheme::Light : AppTheme::Dark);
}

std::string MainWindow::UiStyleToString(UiStyle s) {
    switch (s) {
        case UiStyle::Chrome: return "chrome";
        case UiStyle::Firefox: return "firefox";
        case UiStyle::Edge: return "edge";
        case UiStyle::Safari: return "aqua";
        case UiStyle::Adenix: return "adenix";
        case UiStyle::Helium:
        default: return "helium";
    }
}

UiStyle MainWindow::StringToUiStyle(const std::string& str) {
    if (str == "chrome") return UiStyle::Chrome;
    if (str == "firefox") return UiStyle::Firefox;
    if (str == "edge") return UiStyle::Edge;
    if (str == "aqua" || str == "safari") return UiStyle::Safari;
    if (str == "adenix") return UiStyle::Adenix;
    return UiStyle::Helium;
}

std::string MainWindow::ColorPresetToString(ColorPreset p) {
    switch (p) {
        case ColorPreset::Slate: return "slate";
        case ColorPreset::Ocean: return "ocean";
        case ColorPreset::Emerald: return "emerald";
        case ColorPreset::Rose: return "rose";
        case ColorPreset::Amber: return "amber";
        case ColorPreset::Midnight:
        default: return "midnight";
    }
}

ColorPreset MainWindow::StringToColorPreset(const std::string& str) {
    if (str == "slate") return ColorPreset::Slate;
    if (str == "ocean") return ColorPreset::Ocean;
    if (str == "emerald") return ColorPreset::Emerald;
    if (str == "rose") return ColorPreset::Rose;
    if (str == "amber") return ColorPreset::Amber;
    return ColorPreset::Midnight;
}

bool MainWindow::ShouldShowToolbarBadges() const {
    if (toolbarBadgesPref_ == 1) return true;
    if (toolbarBadgesPref_ == 0) return false;
    return clientWidth_ >= 980;
}

void MainWindow::UpdateChromeMetrics() {
    if (verticalTabsMode_) tabStripHeight_ = 34;
    else tabStripHeight_ = compactMode_ ? 36 : 44;
    toolbarHeight_ = compactMode_ ? 44 : 52;
    bookmarksBarHeight_ = compactMode_ ? 28 : 34;
}

void MainWindow::ApplyVerticalTabsPlacement() {
    if (!bodyHBox_ || !verticalTabsCanvas_) return;
    if (!verticalTabsMode_ || isAppMode_ || isFullScreen_) {
        gtk_widget_hide(verticalTabsCanvas_);
        return;
    }
    if (verticalTabsOnLeft_) {
        gtk_box_reorder_child(GTK_BOX(bodyHBox_), verticalTabsCanvas_, 0);
        if (contentOverlay_) gtk_box_reorder_child(GTK_BOX(bodyHBox_), contentOverlay_, 1);
    } else {
        if (contentOverlay_) gtk_box_reorder_child(GTK_BOX(bodyHBox_), contentOverlay_, 0);
        gtk_box_reorder_child(GTK_BOX(bodyHBox_), verticalTabsCanvas_, 1);
    }
    gtk_widget_show(verticalTabsCanvas_);
    gtk_widget_queue_draw(verticalTabsCanvas_);
}

std::string MainWindow::LocUtf8(const std::string& key, const std::string& fallback) const {
    std::string val = LocalizationManager::Instance().GetStringUtf8(key);
    return val.empty() ? fallback : val;
}

void MainWindow::SetUiStyle(UiStyle style, bool persist) {
    uiStyle_ = style;
    std::string styleStr = UiStyleToString(style);
    if (persist) DatabaseManager::Instance().SetSetting("ui_style", styleStr);
    ApplyActiveThemePalette();
    UpdateChromeMetrics();
    LayoutTopChrome();
    QueueChromeRedraw();
    if (tabManager_) {
        std::wstring js = L"if (window.AdenixShell && window.AdenixShell.onAppearanceChanged) "
                          L"window.AdenixShell.onAppearanceChanged({uiStyle:'" + platform::Utf8ToWide(styleStr) + L"'});";
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView() && t->GetUrl().rfind(L"adenix://", 0) == 0) {
                t->GetBrowserView()->ExecuteScript(js, nullptr);
            }
        }
    }
}

void MainWindow::SetColorPreset(ColorPreset preset, bool persist) {
    colorPreset_ = preset;
    std::string presetStr = ColorPresetToString(preset);
    if (persist) DatabaseManager::Instance().SetSetting("color_preset", presetStr);
    ApplyActiveThemePalette();
    QueueChromeRedraw();
    if (tabManager_) {
        std::wstring js = L"if (window.AdenixShell && window.AdenixShell.onAppearanceChanged) "
                          L"window.AdenixShell.onAppearanceChanged({colorPreset:'" + platform::Utf8ToWide(presetStr) + L"'});";
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView() && t->GetUrl().rfind(L"adenix://", 0) == 0) {
                t->GetBrowserView()->ExecuteScript(js, nullptr);
            }
        }
    }
}

void MainWindow::ToggleVerticalTabsPane() {
    verticalTabsMode_ = !verticalTabsMode_;
    DatabaseManager::Instance().SetSetting("vertical_tabs", verticalTabsMode_ ? "true" : "false");
    UpdateChromeMetrics();
    ApplyVerticalTabsPlacement();
    LayoutTopChrome();
    QueueChromeRedraw();
}

void MainWindow::SetVerticalTabsOnLeft(bool onLeft, bool persist) {
    verticalTabsOnLeft_ = onLeft;
    if (persist) DatabaseManager::Instance().SetSetting("vertical_tabs_side", onLeft ? "left" : "right");
    ApplyVerticalTabsPlacement();
    QueueChromeRedraw();
}

void MainWindow::SetCompactMode(bool compact, bool persist) {
    compactMode_ = compact;
    if (persist) DatabaseManager::Instance().SetSetting("compact_mode", compact ? "true" : "false");
    UpdateChromeMetrics();
    LayoutTopChrome();
    QueueChromeRedraw();
}

void MainWindow::ToggleWaBlur(bool enable) {
    waBlurEnabled_ = enable;
    DatabaseManager::Instance().SetSetting("wa_blur_enabled", enable ? "true" : "false");
    RefreshWaBlurOnAllTabs();
}

void MainWindow::RefreshWaBlurOnAllTabs() {
    if (!tabManager_) return;
    std::wstring msgJson = L"{\"type\":\"waBlurStateResult\",\"enabled\":" +
        std::wstring(waBlurEnabled_ ? L"true" : L"false") + L"}";
    for (const auto& t : tabManager_->GetTabs()) {
        if (t && t->GetBrowserView()) {
            t->GetBrowserView()->SetWhatsAppBlurEnabled(waBlurEnabled_);
            if (t->GetUrl().rfind(L"adenix://", 0) == 0) {
                t->GetBrowserView()->PostWebMessageJson(msgJson);
            }
        }
    }
}

void MainWindow::ApplyLocalizedChromeTexts() {
    if (addressEntry_) {
        std::string ph = LocUtf8("address_placeholder", "Search or enter address...");
        gtk_entry_set_placeholder_text(GTK_ENTRY(addressEntry_), ph.c_str());
    }
    bool isIndo = (currentLanguage_ == "id-ID");
    if (findLabel_) gtk_label_set_text(GTK_LABEL(findLabel_), isIndo ? "Cari:" : "Find:");
    if (findEntry_) gtk_entry_set_placeholder_text(GTK_ENTRY(findEntry_), isIndo ? "Cari di halaman..." : "Find in page...");
    if (studioDeviceBtn_) gtk_button_set_label(GTK_BUTTON(studioDeviceBtn_), isIndo ? "Perangkat ▾" : "Device ▾");
    if (studioRotateBtn_) gtk_button_set_label(GTK_BUTTON(studioRotateBtn_), isIndo ? "⟳ Putar" : "⟳ Rotate");
}

void MainWindow::SetLanguage(const std::string& lang) {
    currentLanguage_ = NormalizeSupportedLocaleCode(lang);
    LocalizationManager::Instance().SetLocale(currentLanguage_);
    DatabaseManager::Instance().SetSetting("language", currentLanguage_);

    ApplyLocalizedChromeTexts();
    UpdateOsWindowTitle();
    QueueChromeRedraw();

    if (tabManager_) {
        std::wstring wlang = platform::Utf8ToWide(currentLanguage_);
        std::wstring script =
            L"(function(){ try { "
            L"if (window.__adenix_set_language) window.__adenix_set_language('" + wlang + L"'); "
            L"if (window.AdenixShell && window.AdenixShell.setLang) window.AdenixShell.setLang('" + wlang + L"'); "
            L"window.dispatchEvent(new CustomEvent('adenix_language_changed', {detail: {language: '" + wlang + L"'}})); "
            L"} catch(e){} })();";
        std::wstring msgJson = L"{\"type\":\"languageStateResult\",\"language\":\"" + wlang +
            L"\",\"theme\":\"" + (currentTheme_ == AppTheme::Light ? L"light" : L"dark") + L"\"}";
        for (const auto& tab : tabManager_->GetTabs()) {
            if (!tab || !tab->GetBrowserView()) continue;
            tab->GetBrowserView()->ExecuteScript(script, nullptr);
            tab->GetBrowserView()->PostWebMessageJson(msgJson);
            std::wstring tabUrl = tab->GetUrl();
            if (tabUrl.rfind(L"adenix://", 0) == 0) {
                tab->GetBrowserView()->Reload();
            }
        }
    }
}

void MainWindow::UpdateOsWindowTitle() {
    if (!window_) return;
    std::string title = "Adenix Browser";
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (tab && !tab->GetTitle().empty()) {
        title = platform::WideToUtf8(tab->GetTitle()) + " - Adenix Browser";
    }
    if (isTorMode_) title += " [Tor]";
    else if (isCleanIncognitoMode_) title += " [Clean Incognito]";
    else if (isPrivateMode_) title += (currentLanguage_ == "en-US" ? " [Private]" : " [Privat]");
    gtk_window_set_title(GTK_WINDOW(window_), title.c_str());
}

void MainWindow::SetAddressBarText(const std::wstring& text) {
    if (!addressEntry_) return;
    programmaticUrlChange_ = true;
    gtk_entry_set_text(GTK_ENTRY(addressEntry_), platform::WideToUtf8(text).c_str());
    programmaticUrlChange_ = false;
}

void MainWindow::UpdateMemoryBadge() { QueueChromeRedraw(); }
void MainWindow::RebuildTabStrip() { QueueChromeRedraw(); }

void MainWindow::UpdateToolbarState() {
    currentZoomPct_ = GetCurrentZoomPercent();
    LayoutTopChrome();
    if (viewportStudioBar_) {
        auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
        if (tab && tab->IsViewportEmulationActive()) {
            const auto& vp = tab->GetViewportState();
            std::string info = "📱 " + platform::WideToUtf8(vp.name) + " (" +
                               std::to_string(vp.width) + "×" + std::to_string(vp.height) + ")";
            gtk_label_set_text(GTK_LABEL(viewportStudioLabel_), info.c_str());
            gtk_widget_show_all(viewportStudioBar_);
        } else {
            gtk_widget_hide(viewportStudioBar_);
        }
    }
    QueueChromeRedraw();
}

void MainWindow::RebuildBookmarksBar() {
    bookmarkBarItems_.clear();
    bookmarkedUrlsCache_.clear();
    if (DatabaseManager::Instance().IsOpen()) {
        for (const auto& item : DatabaseManager::Instance().GetBookmarks(0)) {
            BookmarkBarItem bi;
            bi.id = item.id;
            bi.title = item.title;
            bi.url = item.url;
            bi.isFolder = item.url.empty();
            bookmarkBarItems_.push_back(std::move(bi));
        }
        for (const auto& bm : DatabaseManager::Instance().GetAllBookmarks()) {
            if (!bm.url.empty()) bookmarkedUrlsCache_.insert(bm.url);
        }
    }
    QueueChromeRedraw();
}

void MainWindow::EnsureTabViewMounted(std::shared_ptr<TabModel> tab) {
    if (!tabNotebook_ || !tab || !tab->GetBrowserView()) return;
    GtkWidget* wv = GTK_WIDGET(tab->GetBrowserView()->GetNativeWebViewHandle());
    if (!wv) return;
    GtkWidget* curParent = gtk_widget_get_parent(wv);
    if (curParent == tabNotebook_) {
        gtk_widget_show(wv);
        return;
    }
    if (curParent && GTK_IS_CONTAINER(curParent)) {
        gtk_container_remove(GTK_CONTAINER(curParent), wv);
    }
    gtk_widget_set_size_request(wv, -1, -1);
    gtk_widget_set_hexpand(wv, TRUE);
    gtk_widget_set_vexpand(wv, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(tabNotebook_), wv, nullptr);
    gtk_widget_show(wv);
}

void MainWindow::AttachViewForActiveTab() {
    if (!webViewHost_ || !tabNotebook_ || !tabManager_) return;
    auto active = tabManager_->GetActiveTab();
    if (!active) return;
    activeGeoCountry_ = active->GetGeoCountryCode().empty() ? "direct" : active->GetGeoCountryCode();

    auto splitTab = GetActiveSplitTab();
    bool needSpecialLayout = (splitTab && splitTab->GetId() != active->GetId() && splitTab->GetBrowserView()) ||
                             active->IsViewportEmulationActive();

    // Rescue any tab WebView out of temporary split/viewport wrappers and remove wrappers (never touch tabNotebook_)
    auto clearTemporaryWrappers = [&]() {
        GList* children = gtk_container_get_children(GTK_CONTAINER(webViewHost_));
        bool hasTemp = false;
        for (GList* it = children; it != nullptr; it = it->next) {
            if (GTK_WIDGET(it->data) != tabNotebook_) { hasTemp = true; break; }
        }
        if (hasTemp) {
            for (const auto& t : tabManager_->GetTabs()) {
                EnsureTabViewMounted(t);
            }
            for (GList* it = children; it != nullptr; it = it->next) {
                GtkWidget* child = GTK_WIDGET(it->data);
                if (child != tabNotebook_) {
                    gtk_widget_destroy(child);
                }
            }
        }
        g_list_free(children);
    };

    if (!needSpecialLayout) {
        // Persistent GtkNotebook mode: never unparent/unrealize WebKitWebViews on tab switch!
        clearTemporaryWrappers();
        EnsureTabViewMounted(active);
        gtk_widget_show(tabNotebook_);
        if (active->GetBrowserView()) {
            GtkWidget* wv = GTK_WIDGET(active->GetBrowserView()->GetNativeWebViewHandle());
            if (wv && gtk_widget_get_parent(wv) == tabNotebook_) {
                gtk_widget_show(wv);
                gint pageNum = gtk_notebook_page_num(GTK_NOTEBOOK(tabNotebook_), wv);
                if (pageNum >= 0) {
                    gtk_notebook_set_current_page(GTK_NOTEBOOK(tabNotebook_), pageNum);
                }
            }
        }
    } else {
        clearTemporaryWrappers();
        gtk_widget_hide(tabNotebook_);
        auto packWebView = [](GtkWidget* container, std::shared_ptr<TabModel> tab) {
            if (!tab || !tab->GetBrowserView()) return;
            GtkWidget* wv = GTK_WIDGET(tab->GetBrowserView()->GetNativeWebViewHandle());
            if (!wv) return;
            GtkWidget* curParent = gtk_widget_get_parent(wv);
            if (curParent && GTK_IS_CONTAINER(curParent)) {
                gtk_container_remove(GTK_CONTAINER(curParent), wv);
            }
            if (tab->IsViewportEmulationActive()) {
                const auto& vp = tab->GetViewportState();
                GtkWidget* align = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
                gtk_widget_set_halign(align, GTK_ALIGN_CENTER);
                gtk_widget_set_valign(align, GTK_ALIGN_CENTER);
                gtk_widget_set_size_request(wv, vp.width > 0 ? vp.width : 390, vp.height > 0 ? vp.height : 844);
                gtk_box_pack_start(GTK_BOX(align), wv, FALSE, FALSE, 0);
                GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
                gtk_container_add(GTK_CONTAINER(scroll), align);
                gtk_box_pack_start(GTK_BOX(container), scroll, TRUE, TRUE, 0);
            } else {
                gtk_widget_set_size_request(wv, -1, -1);
                gtk_box_pack_start(GTK_BOX(container), wv, TRUE, TRUE, 0);
            }
        };

        GtkWidget* wrapper = nullptr;
        if (splitTab && splitTab->GetId() != active->GetId() && splitTab->GetBrowserView()) {
            GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
            GtkWidget* leftBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            GtkWidget* rightBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            packWebView(leftBox, active);
            packWebView(rightBox, splitTab);
            gtk_paned_pack1(GTK_PANED(paned), leftBox, TRUE, TRUE);
            gtk_paned_pack2(GTK_PANED(paned), rightBox, TRUE, TRUE);
            gtk_box_pack_start(GTK_BOX(webViewHost_), paned, TRUE, TRUE, 0);
            wrapper = paned;
        } else {
            GtkWidget* vpBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            packWebView(vpBox, active);
            gtk_box_pack_start(GTK_BOX(webViewHost_), vpBox, TRUE, TRUE, 0);
            wrapper = vpBox;
        }
        if (wrapper) gtk_widget_show_all(wrapper);
    }

    if (active->GetBrowserView()) {
        if (active->GetLifecycleState() == TabLifecycleState::Suspended || active->GetBrowserView()->IsSuspended()) {
            active->GetBrowserView()->Resume();
            active->SetLifecycleState(TabLifecycleState::Active);
            std::wstring viewUrl = active->GetBrowserView()->GetCurrentUrl();
            std::wstring tabUrl = active->GetUrl();
            if ((viewUrl.empty() || viewUrl == L"about:blank") && !tabUrl.empty() && tabUrl != L"about:blank") {
                active->GetBrowserView()->Navigate(tabUrl);
            }
        } else {
            active->GetBrowserView()->ForceRepaint();
        }
    }

    SetAddressBarText(active->GetUrl());
    EnsureActiveTabVisible();
    UpdateToolbarState();
    UpdateOsWindowTitle();
}

void MainWindow::WireViewCallbacks(std::shared_ptr<TabModel> tab, std::shared_ptr<IBrowserView> view) {
    if (!tab || !view) return;
    std::weak_ptr<TabModel> wTab = tab;
    std::weak_ptr<IBrowserView> wView = view;
    auto alive = aliveFlag_;

    view->SetShieldsEnabled(shieldsUp_);
    view->SetNexaDownEnabled(isNexaDownEnabled_);
    view->SetTrackingPreventionLevel(trackingPreventionLevel_);
    view->SetHttpsOnlyEnabled(httpsOnlyMode_);
    view->SetDefaultFontSize(pageFontSizePx_);
    if (std::abs(defaultZoomFactor_ - 1.0) > 0.001) {
        view->SetZoomFactor(defaultZoomFactor_);
    }
    view->SetWhatsAppBlurEnabled(waBlurEnabled_);
    view->SetTheme(currentTheme_ == AppTheme::Dark || isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_);
    view->SetDefaultDownloadFolderPath(GetDefaultDownloadFolderPath());
    if (!isPrivateMode_ && !isCleanIncognitoMode_ && !isTorMode_) {
        view->SetPasswordCaptureNonce(passwordNonce_);
    }
    view->SetOnRelatedViewCreated([this, alive](std::shared_ptr<IBrowserView> popupView, const std::wstring& url) {
        if (*alive) CreateRelatedPopupTab(std::move(popupView), url);
    });

    view->SetOnTitleChanged([this, alive, wTab](const std::wstring& title) {
        if (!*alive) return;
        if (auto t = wTab.lock()) {
            t->SetTitle(title);
            QueueChromeRedraw();
            if (tabManager_->GetActiveTab() == t) UpdateOsWindowTitle();
        }
    });

    view->SetOnSourceChanged([this, alive, wTab](const std::wstring& url) {
        if (!*alive) return;
        if (auto t = wTab.lock()) {
            t->SetUrl(url);
            if (!isPrivateMode_ && !isCleanIncognitoMode_ && !isTorMode_ &&
                !url.empty() && url != lastRecordedHistoryUrl_ &&
                url.rfind(L"adenix://", 0) != 0 && url != L"about:blank") {
                lastRecordedHistoryUrl_ = url;
                DatabaseManager::Instance().RecordVisit(url, t->GetTitle().empty() ? url : t->GetTitle());
            }
            if (tabManager_->GetActiveTab() == t) {
                SetAddressBarText(url);
                UpdateToolbarState();
            }
        }
    });

    view->SetOnLoadingChanged([this, alive, wTab](bool loading) {
        if (!*alive) return;
        if (auto t = wTab.lock()) {
            t->SetLoading(loading);
            QueueChromeRedraw();
        }
    });

    view->SetOnNavigationCompleted([this, alive, wTab](bool success, int) {
        if (!*alive || !success) return;
        if (auto t = wTab.lock()) {
            if (!t->GetUrl().empty() && t->GetUrl().rfind(L"http", 0) == 0) {
                if (autoTranslateEnabled_) {
                    TranslateTab(t, currentTranslateTargetLang_);
                }
                if (!isPrivateMode_ && !isCleanIncognitoMode_ && !isTorMode_) {
                    TryAutofillSavedPassword(t->GetBrowserView(), t->GetUrl());
                }
                std::wstring host = GetOriginKeyFromUrl(t->GetUrl());
                std::string savedGeo = LookupGeoSiteRule(host);
                if (!savedGeo.empty() && savedGeo != t->GetGeoCountryCode()) {
                    SwitchTabGeoCountry(t, savedGeo);
                }
            }
            if (tabManager_->GetActiveTab() == t) UpdateToolbarState();
        }
    });

    view->SetOnFaviconReceived([this, alive](const std::wstring& pageUrl, const std::vector<uint8_t>& png) {
        if (!*alive) return;
        OnFaviconReceived(pageUrl, png);
    });

    view->SetOnTrackerBlocked([this, alive](const std::wstring&) {
        if (!*alive) return;
        blockedTrackersCount_++;
        QueueChromeRedraw();
    });

    view->SetOnAudioStateChanged([this, alive, wTab](bool playing) {
        if (!*alive) return;
        if (auto t = wTab.lock()) { t->SetPlayingAudio(playing); QueueChromeRedraw(); }
    });

    view->SetOnFullScreenChanged([this, alive](bool full) {
        if (!*alive) return;
        SetFullScreen(full);
    });

    view->SetOnStatusBarTextChanged([this, alive](const std::wstring& text) {
        if (!*alive || !statusOverlayLabel_) return;
        if (text.empty()) gtk_widget_hide(statusOverlayLabel_);
        else {
            gtk_label_set_text(GTK_LABEL(statusOverlayLabel_), platform::WideToUtf8(text).c_str());
            gtk_widget_show(statusOverlayLabel_);
        }
    });

    view->SetOnZoomChanged([this, alive](double factor) {
        if (!*alive) return;
        currentZoomFactor_ = factor;
        UpdateToolbarState();
    });

    view->SetOnNewWindowRequested([this, alive](const std::wstring& url) { if (*alive) CreateNewTab(url, true); });
    view->SetOnOpenLinkInNewTab([this, alive](const std::wstring& url) { if (*alive) CreateNewTab(url, false); });
    view->SetOnOpenLinkInNewWindow([this, alive](const std::wstring& url) { if (*alive) LaunchNewWindow(false, false, false, url, activeProfileId_); });
    view->SetOnOpenLinkInNewPrivateWindow([this, alive](const std::wstring& url) { if (*alive) LaunchNewWindow(true, false, false, url, activeProfileId_); });
    view->SetOnTranslatePage([this, alive](const std::wstring& lang) {
        if (*alive) TranslateCurrentPage(lang.empty() ? currentTranslateTargetLang_ : lang);
    });
    view->SetOnPermissionRequested([this, alive](const std::wstring& origin, int kind, std::function<void(bool, bool)> respond) {
        if (*alive) HandlePermissionRequested(origin, kind, std::move(respond));
    });
    view->SetOnBasicAuthenticationRequested([this, alive](const std::wstring& uri, const std::wstring& challenge,
                                                          std::function<void(const std::wstring&, const std::wstring&, bool)> respond) {
        if (*alive) ShowAuthDialog(uri, challenge, std::move(respond));
    });
    view->SetOnDownloadStartingWithContext([this, alive](const std::wstring& url, const std::wstring& suggested,
                                                         const std::wstring& ref, const std::wstring& cookies,
                                                         const std::wstring& ua) -> bool {
        return *alive ? HandleDownloadStarting(url, suggested, ref, cookies, ua) : false;
    });
    view->SetOnDownloadUpdated([this, alive](uint64_t dlId, bool isNew, bool isCompleted) {
        if (*alive) OnDownloadUpdated(dlId, isNew, isCompleted);
    });
    view->SetOnWebMessageReceived([this, alive, wView](const std::wstring& msg) {
        if (*alive) { if (auto v = wView.lock()) HandleWebMessage(msg, v); }
    });
    view->SetOnWindowCloseRequested([this, alive, wTab]() {
        if (!*alive) return;
        if (auto t = wTab.lock()) {
            const auto& tabs = tabManager_->GetTabs();
            for (size_t i = 0; i < tabs.size(); ++i) {
                if (tabs[i] == t) { CloseTabByIndex(static_cast<int>(i)); break; }
            }
        }
    });
}

void MainWindow::CreateNewTab(const std::wstring& url, bool activate, const std::wstring& title) {
    if (!tabManager_ || !engineAdapter_) return;
    std::wstring target = url.empty() ? L"adenix://newtab" : url;
    auto tab = tabManager_->CreateTab(target, title.empty() ? L"New Tab" : title, activate, true);
    if (!tab) return;

    std::filesystem::path profDir = userDataDir_.empty()
        ? (platform::GetUserDataRootDir() / "Profiles" / activeProfileId_) : userDataDir_;

    engineAdapter_->CreateBrowserView(
        window_, profDir, target,
        [this, tab, activate](std::shared_ptr<IBrowserView> view) {
            if (!view) return;
            tab->SetBrowserView(view);
            WireViewCallbacks(tab, view);
            EnsureTabViewMounted(tab);
            if (activate || tabManager_->GetActiveTab() == tab) AttachViewForActiveTab();
            else QueueChromeRedraw();
        },
        isPrivateMode_, isCleanIncognitoMode_, L"");
}

void MainWindow::CreateRelatedPopupTab(std::shared_ptr<IBrowserView> popupView, const std::wstring& url) {
    if (!tabManager_ || !popupView) return;
    std::wstring target = url.empty() ? L"about:blank" : url;
    auto tab = tabManager_->CreateTab(target, L"Loading...", true, true);
    if (!tab) return;
    tab->SetBrowserView(popupView);
    WireViewCallbacks(tab, popupView);
    AttachViewForActiveTab();
}

void MainWindow::TryAutofillSavedPassword(std::shared_ptr<IBrowserView> view, const std::wstring& pageUrl) {
    if (!view || pageUrl.empty() || !DatabaseManager::Instance().IsOpen()) return;
    size_t schemeEnd = pageUrl.find(L"://");
    if (schemeEnd == std::wstring::npos) return;
    size_t pathStart = pageUrl.find(L'/', schemeEnd + 3);
    std::wstring origin = (pathStart == std::wstring::npos) ? pageUrl : pageUrl.substr(0, pathStart);
    auto items = DatabaseManager::Instance().GetSavedPasswords(origin, false);
    if (items.empty()) return;
    // Match exact origin first
    int64_t matchId = 0;
    std::wstring matchUser;
    for (const auto& it : items) {
        if (it.origin == origin) {
            matchId = it.id;
            matchUser = it.username;
            break;
        }
    }
    if (matchId == 0) return;
    std::wstring plainPw = DatabaseManager::Instance().RevealPassword(matchId);
    if (plainPw.empty()) return;

    std::string uEsc = EscapeJsSingleQuoteStr(platform::WideToUtf8(matchUser));
    std::string pEsc = EscapeJsSingleQuoteStr(platform::WideToUtf8(plainPw));
    std::string js =
        "(function(){ try { "
        "const pw = document.querySelector('input[type=\"password\"]'); "
        "if (!pw || pw.value) return; "
        "const form = pw.form || document; "
        "const u = form.querySelector('input[type=\"email\"], input[autocomplete*=\"user\"], input[name*=\"user\" i], input[name*=\"email\" i], input[name*=\"login\" i], input[type=\"text\"]'); "
        "const setVal = (el, v) => { if (!el || !v) return; const d = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value'); if (d && d.set) d.set.call(el, v); else el.value = v; el.dispatchEvent(new Event('input', {bubbles:true})); el.dispatchEvent(new Event('change', {bubbles:true})); }; "
        "if (u && !u.value) setVal(u, '" + uEsc + "'); "
        "setVal(pw, '" + pEsc + "'); "
        "} catch(_){} })();";
    view->ExecuteScript(platform::Utf8ToWide(js), nullptr);
}

void MainWindow::NavigateCurrentTab(const std::wstring& input) {
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!tab) { CreateNewTab(input, true); return; }
    std::wstring normalized = NavigationController::NormalizeToUrl(input, GetSearchEngineTemplate());
    if (NavigationController::IsOnionUrl(normalized) && !isTorMode_) {
        LaunchNewWindow(false, false, true, normalized, activeProfileId_);
        return;
    }
    tab->SetUrl(normalized);
    SetAddressBarText(normalized);
    if (auto view = tab->GetBrowserView()) { view->Navigate(normalized); view->Focus(); }
}

void MainWindow::CloseCurrentTab() {
    if (!tabManager_) return;
    auto active = tabManager_->GetActiveTab();
    if (!active) return;
    activeGeoCountry_ = active->GetGeoCountryCode().empty() ? "direct" : active->GetGeoCountryCode();
    const auto& tabs = tabManager_->GetTabs();
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i] == active) { CloseTabByIndex(static_cast<int>(i)); return; }
    }
}

void MainWindow::CloseTabByIndex(int index) {
    if (!tabManager_) return;
    const auto& tabs = tabManager_->GetTabs();
    if (index < 0 || index >= static_cast<int>(tabs.size())) return;
    auto tab = tabs[static_cast<size_t>(index)];
    if (tab->GetId() == splitTabId_) splitTabId_ = 0;
    if (tab->GetBrowserView()) tab->GetBrowserView()->Close();
    tabManager_->CloseTab(tab->GetId());
    if (tabManager_->GetTabCount() == 0) { CloseWindow(); return; }
    AttachViewForActiveTab();
}

void MainWindow::NextTab() {
    if (!tabManager_ || tabManager_->GetTabCount() <= 1) return;
    const auto& tabs = tabManager_->GetTabs();
    auto active = tabManager_->GetActiveTab();
    size_t idx = 0;
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i] == active) { idx = (i + 1) % tabs.size(); break; }
    }
    tabManager_->SelectTab(tabs[idx]->GetId());
    AttachViewForActiveTab();
}

void MainWindow::PreviousTab() {
    if (!tabManager_ || tabManager_->GetTabCount() <= 1) return;
    const auto& tabs = tabManager_->GetTabs();
    auto active = tabManager_->GetActiveTab();
    size_t idx = 0;
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i] == active) { idx = (i == 0) ? (tabs.size() - 1) : (i - 1); break; }
    }
    tabManager_->SelectTab(tabs[idx]->GetId());
    AttachViewForActiveTab();
}

void MainWindow::FocusAddressBar() {
    if (!addressEntry_) return;
    gtk_widget_grab_focus(addressEntry_);
    gtk_editable_select_region(GTK_EDITABLE(addressEntry_), 0, -1);
}

void MainWindow::ReloadCurrentTab(bool bypassCache) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    if (bypassCache) t->GetBrowserView()->ReloadBypassingCache();
    else t->GetBrowserView()->Reload();
}

void MainWindow::RestoreRecentlyClosedTab() {
    if (!tabManager_) return;
    auto restored = tabManager_->ReopenLastClosedTab();
    if (!restored) return;
    std::wstring url = restored->GetUrl();
    std::wstring title = restored->GetTitle();
    tabManager_->CloseTab(restored->GetId());
    CreateNewTab(url, true, title);
}

void MainWindow::HibernateTab(size_t tabIndex) {
    if (!tabManager_) return;
    const auto& tabs = tabManager_->GetTabs();
    if (tabIndex >= tabs.size()) return;
    auto tab = tabs[tabIndex];
    if (tab == tabManager_->GetActiveTab()) return;
    if (tab->GetBrowserView()) {
        tab->GetBrowserView()->Suspend();
        tab->SetLifecycleState(TabLifecycleState::Suspended);
        QueueChromeRedraw();
    }
}

void MainWindow::CloseOtherTabs(size_t keepTabIndex) {
    if (!tabManager_) return;
    auto tabs = tabManager_->GetTabs();
    if (keepTabIndex >= tabs.size()) return;
    uint32_t keepId = tabs[keepTabIndex]->GetId();
    for (const auto& t : tabs) {
        if (t->GetId() != keepId && !t->IsPinned()) {
            if (t->GetBrowserView()) t->GetBrowserView()->Close();
            tabManager_->CloseTab(t->GetId());
        }
    }
    tabManager_->SelectTab(keepId);
    AttachViewForActiveTab();
}

void MainWindow::CloseTabsToRight(size_t fromTabIndex) {
    if (!tabManager_) return;
    auto tabs = tabManager_->GetTabs();
    for (size_t i = fromTabIndex + 1; i < tabs.size(); ++i) {
        if (!tabs[i]->IsPinned()) {
            if (tabs[i]->GetBrowserView()) tabs[i]->GetBrowserView()->Close();
            tabManager_->CloseTab(tabs[i]->GetId());
        }
    }
    AttachViewForActiveTab();
}

void MainWindow::ToggleMuteTab(size_t tabIndex) {
    if (!tabManager_) return;
    const auto& tabs = tabManager_->GetTabs();
    if (tabIndex >= tabs.size()) return;
    auto t = tabs[tabIndex];
    bool muted = !t->IsMuted();
    t->SetMuted(muted);
    if (t->GetBrowserView()) t->GetBrowserView()->SetMuted(muted);
    QueueChromeRedraw();
}

void MainWindow::ToggleSplitViewWithTab(uint32_t tabId) {
    splitTabId_ = (splitTabId_ == tabId) ? 0 : tabId;
    AttachViewForActiveTab();
}

bool MainWindow::IsSplitViewActive() const { return splitTabId_ != 0 && GetActiveSplitTab() != nullptr; }
std::shared_ptr<TabModel> MainWindow::GetActiveSplitTab() const {
    return (splitTabId_ != 0 && tabManager_) ? tabManager_->GetTabById(splitTabId_) : nullptr;
}

void MainWindow::ToggleShields() {
    shieldsUp_ = !shieldsUp_;
    DatabaseManager::Instance().SetSetting("shields_enabled", shieldsUp_ ? "true" : "false");
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView()) t->GetBrowserView()->SetShieldsEnabled(shieldsUp_);
        }
    }
    QueueChromeRedraw();
}

void MainWindow::ToggleSidebar() {
    sidebarVisible_ = !sidebarVisible_;
    if (sidebarCanvas_) {
        if (sidebarVisible_) gtk_widget_show(sidebarCanvas_);
        else gtk_widget_hide(sidebarCanvas_);
    }
    QueueChromeRedraw();
}

void MainWindow::TogglePrivateMode() { LaunchNewWindow(!isPrivateMode_, false, false, L"", activeProfileId_); }
void MainWindow::SetPrivateMode(bool privateMode) {
    isPrivateMode_ = privateMode;
    if (privateMode) DatabaseManager::Instance().SetHistoryRecordingEnabled(false);
}
void MainWindow::SetCleanIncognitoMode(bool cleanMode) {
    isCleanIncognitoMode_ = cleanMode;
    if (cleanMode) { isPrivateMode_ = true; DatabaseManager::Instance().SetHistoryRecordingEnabled(false); }
}
void MainWindow::SetActiveProfileId(const std::string& profileId) {
    activeProfileId_ = ProfileManager::SanitizeProfileId(profileId);
    cachedProfileAvatarKey_.clear();
}
void MainWindow::SetTorMode(bool torMode) {
    isTorMode_ = torMode;
    if (torMode) DatabaseManager::Instance().SetHistoryRecordingEnabled(false);
}
void MainWindow::SetTorEnabled(bool enabled) {
    isTorEnabled_ = enabled;
    DatabaseManager::Instance().SetSetting("tor_enabled", enabled ? "true" : "false");
}

void MainWindow::ToggleBookmarksBar() { SetBookmarksBarVisible(!bookmarksBarVisible_); }
void MainWindow::SetBookmarksBarVisible(bool visible) {
    bookmarksBarVisible_ = visible;
    DatabaseManager::Instance().SetSetting("bookmarks_bar", visible ? "true" : "false");
    if (visible) RebuildBookmarksBar();
    LayoutTopChrome();
    QueueChromeRedraw();
    if (tabManager_) {
        std::wstring js = visible
            ? L"if (window.onBookmarksBarStateChanged) window.onBookmarksBarStateChanged(true);"
            : L"if (window.onBookmarksBarStateChanged) window.onBookmarksBarStateChanged(false);";
        std::wstring msg = visible
            ? L"{\"type\":\"bookmarksBarStateResult\",\"enabled\":true}"
            : L"{\"type\":\"bookmarksBarStateResult\",\"enabled\":false}";
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView() && t->GetUrl().rfind(L"adenix://settings", 0) == 0) {
                t->GetBrowserView()->ExecuteScript(js, nullptr);
                t->GetBrowserView()->PostWebMessageJson(msg);
            }
        }
    }
}

void MainWindow::ToggleBookmarkActiveTab() {
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!tab || tab->GetUrl().empty()) return;
    std::wstring url = tab->GetUrl();
    if (DatabaseManager::Instance().IsBookmarked(url)) {
        for (const auto& bm : DatabaseManager::Instance().GetAllBookmarks()) {
            if (bm.url == url) DatabaseManager::Instance().DeleteBookmark(bm.id);
        }
    } else {
        DatabaseManager::Instance().AddBookmark(tab->GetTitle().empty() ? url : tab->GetTitle(), url, 0);
    }
    RebuildBookmarksBar();
}

void MainWindow::ZoomIn() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (t && t->GetBrowserView()) { t->GetBrowserView()->ZoomIn(); currentZoomFactor_ = t->GetBrowserView()->GetZoomFactor(); UpdateToolbarState(); }
}
void MainWindow::ZoomOut() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (t && t->GetBrowserView()) { t->GetBrowserView()->ZoomOut(); currentZoomFactor_ = t->GetBrowserView()->GetZoomFactor(); UpdateToolbarState(); }
}
void MainWindow::ResetZoom() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (t && t->GetBrowserView()) {
        t->GetBrowserView()->SetZoomFactor(defaultZoomFactor_);
        currentZoomFactor_ = defaultZoomFactor_;
        UpdateToolbarState();
    }
}
int MainWindow::GetCurrentZoomPercent() const {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    double f = (t && t->GetBrowserView()) ? t->GetBrowserView()->GetZoomFactor() : currentZoomFactor_;
    return static_cast<int>(std::llround(f * 100.0));
}

void MainWindow::SetFullScreen(bool isFull) {
    if (!window_) return;
    isFullScreen_ = isFull;
    if (isFull) {
        gtk_container_set_border_width(GTK_CONTAINER(window_), 0);
        gtk_window_fullscreen(GTK_WINDOW(window_));
        if (sidebarCanvas_) gtk_widget_hide(sidebarCanvas_);
    } else {
        gtk_window_unfullscreen(GTK_WINDOW(window_));
        gtk_container_set_border_width(GTK_CONTAINER(window_), isMaximized_ ? 0 : 5);
        if (sidebarVisible_ && sidebarCanvas_) gtk_widget_show(sidebarCanvas_);
    }
    LayoutTopChrome();
    QueueChromeRedraw();
}
void MainWindow::ToggleFullScreen() { SetFullScreen(!isFullScreen_); }

void MainWindow::ShowFindBar() {
    if (!findBarBox_ || !findEntry_) return;
    gtk_widget_show_all(findBarBox_);
    gtk_widget_grab_focus(findEntry_);
    gtk_editable_select_region(GTK_EDITABLE(findEntry_), 0, -1);
}
void MainWindow::HideFindBar() {
    if (findBarBox_) gtk_widget_hide(findBarBox_);
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (t && t->GetBrowserView()) t->GetBrowserView()->StopFindInPage();
}

void MainWindow::ToggleReaderMode() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    std::ifstream ifs(platform::ResolveResourcesDir() / "scripts" / "reader_mode.js", std::ios::binary);
    if (!ifs.is_open()) return;
    std::string js((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    t->GetBrowserView()->ExecuteScript(platform::Utf8ToWide(js), nullptr);
}

void MainWindow::TogglePictureInPicture() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    t->GetBrowserView()->ExecuteScript(
        L"(async function(){ try { if (document.pictureInPictureElement) await document.exitPictureInPicture(); "
        L"else { const v = document.querySelector('video'); if (v && v.requestPictureInPicture) await v.requestPictureInPicture(); } } catch(e){} })();",
        nullptr);
}

void MainWindow::ViewCurrentPageSource() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    auto alive = aliveFlag_;
    t->GetBrowserView()->ExecuteScript(
        L"(function(){ return document.documentElement ? document.documentElement.outerHTML : ''; })()",
        [this, alive](const std::wstring& jsonResult) {
            if (!*alive || !window_) return;
            bool isIndo = (currentLanguage_ != "en-US");
            GtkWidget* dlg = gtk_dialog_new_with_buttons(
                isIndo ? "Kode Sumber Halaman - Adenix Browser" : "View Page Source - Adenix Browser",
                GTK_WINDOW(window_),
                GTK_DIALOG_DESTROY_WITH_PARENT, isIndo ? "_Tutup" : "_Close", GTK_RESPONSE_CLOSE, nullptr);
            gtk_window_set_default_size(GTK_WINDOW(dlg), 820, 600);
            GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
            GtkWidget* tv = gtk_text_view_new();
            gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
            gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE);
            std::string utf8 = platform::WideToUtf8(jsonResult);
            gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), utf8.c_str(), static_cast<gint>(utf8.size()));
            gtk_container_add(GTK_CONTAINER(scroll), tv);
            gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), scroll, TRUE, TRUE, 0);
            gtk_widget_show_all(dlg);
            g_signal_connect(dlg, "response", AsGCallback(gtk_widget_destroy), nullptr);
        });
}

void MainWindow::PromptOpenLocalFile() {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        isIndo ? "Buka File Lokal" : "Open Local File", GTK_WINDOW(window_), GTK_FILE_CHOOSER_ACTION_OPEN,
        isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL, isIndo ? "_Buka" : "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        if (char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg))) {
            NavigateCurrentTab(platform::Utf8ToWide(std::string("file://") + fn));
            g_free(fn);
        }
    }
    gtk_widget_destroy(dlg);
}

void MainWindow::ApplyViewportPreset(int presetIdx) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    if (presetIdx <= 0 || presetIdx >= static_cast<int>(sizeof(kViewportPresets) / sizeof(kViewportPresets[0]))) {
        ResetViewport(); return;
    }
    const auto& p = kViewportPresets[presetIdx];
    auto& vp = t->MutableViewportState();
    vp.active = true; vp.width = p.width; vp.height = p.height; vp.dpr = p.dpr; vp.mobile = p.mobile;
    vp.name = platform::Utf8ToWide(p.name);
    t->GetBrowserView()->SetDeviceMetricsOverride(p.width, p.height, p.dpr, p.mobile, p.mobile, 0);
    if (p.ua && *p.ua) t->GetBrowserView()->SetUserAgentOverride(platform::Utf8ToWide(p.ua));
    AttachViewForActiveTab();
}

void MainWindow::RotateViewport() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->IsViewportEmulationActive() || !t->GetBrowserView()) return;
    auto& vp = t->MutableViewportState();
    std::swap(vp.width, vp.height);
    t->GetBrowserView()->SetDeviceMetricsOverride(vp.width, vp.height, vp.dpr, vp.mobile, vp.mobile, 90);
    AttachViewForActiveTab();
}

void MainWindow::ResetViewport() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    t->ResetViewportState();
    t->GetBrowserView()->ClearDeviceMetricsOverride(nullptr);
    t->GetBrowserView()->SetUserAgentOverride(L"");
    AttachViewForActiveTab();
}

std::wstring MainWindow::GetDefaultScreenshotFolderPath() const {
    std::string custom = DatabaseManager::Instance().GetSetting("custom_screenshot_folder", "");
    if (!custom.empty()) return platform::Utf8ToWide(custom);
    const char* xdgPic = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    if (xdgPic && *xdgPic) {
        return (std::filesystem::path(xdgPic) / "Adenix Screenshots").wstring();
    }
    return (DownloadManager::Instance().GetDefaultDownloadDir() / "Screenshots").wstring();
}

void MainWindow::SetScreenshotFolderPath(const std::wstring& folder) {
    DatabaseManager::Instance().SetSetting("custom_screenshot_folder", platform::WideToUtf8(folder));
}

void MainWindow::SaveCapturedPngResult(const std::vector<uint8_t>& pngBytes, const std::string& suffix) {
    if (pngBytes.empty() || !window_) return;
    // Copy PNG image directly into GTK clipboard
    if (GInputStream* is = g_memory_input_stream_new_from_data(pngBytes.data(), static_cast<gssize>(pngBytes.size()), nullptr)) {
        GError* err = nullptr;
        if (GdkPixbuf* pb = gdk_pixbuf_new_from_stream(is, nullptr, &err)) {
            gtk_clipboard_set_image(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), pb);
            g_object_unref(pb);
        }
        if (err) g_error_free(err);
        g_object_unref(is);
    }

    auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::filesystem::path outDir(GetDefaultScreenshotFolderPath());
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    std::filesystem::path outPath = outDir / ("adenix-" + suffix + "-" + std::to_string(now) + ".png");
    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(pngBytes.data()), static_cast<std::streamsize>(pngBytes.size()));
    ofs.close();

    bool isIndo = (currentLanguage_ == "id-ID");
    GtkWidget* msg = gtk_message_dialog_new(
        GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
        isIndo ? "Tangkapan layar disimpan & disalin ke clipboard:\n%s"
               : "Screenshot saved & copied to clipboard:\n%s",
        outPath.c_str());
    gtk_dialog_run(GTK_DIALOG(msg));
    gtk_widget_destroy(msg);
}

void MainWindow::CaptureVisibleViewportScreenshot() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    auto alive = aliveFlag_;
    t->GetBrowserView()->CaptureScreenshotViewport([this, alive](bool ok, const std::string& b64Png) {
        if (!*alive || !window_ || !ok || b64Png.empty()) return;
        std::vector<uint8_t> bytes;
        if (Base64DecodeStr(b64Png, bytes)) SaveCapturedPngResult(bytes, "visible");
    });
}

void MainWindow::CaptureUntilCurrentScrollScreenshot() {
    CaptureStitchedScrollRange(false);
}

void MainWindow::CaptureFullPageScreenshot() {
    CaptureStitchedScrollRange(true);
}

void MainWindow::CaptureStitchedScrollRange(bool fullDocument) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView() || captureInProgress_.exchange(true)) return;
    auto view = t->GetBrowserView();
    auto alive = aliveFlag_;

    struct StitchSession {
        MainWindow* self;
        std::shared_ptr<std::atomic<bool>> alive;
        std::shared_ptr<IBrowserView> view;
        double origScrollY = 0;
        double totalH = 0;
        double viewH = 0;
        double dpr = 1.0;
        double targetMaxY = 0;
        double curY = 0;
        bool fullDocument = true;
        int sliceIndex = 0;
        std::vector<std::pair<int, std::vector<uint8_t>>> slices;
    };

    view->ExecuteScript(GetScrollCaptureMetricsJs(), [this, alive, view, fullDocument](const std::wstring& res) {
        if (!*alive) { captureInProgress_ = false; return; }
        double totalH = ExtractJsonDoubleField(res, L"totalHeight", 800.0);
        double viewH = std::max(100.0, ExtractJsonDoubleField(res, L"viewHeight", 600.0));
        double origScroll = ExtractJsonDoubleField(res, L"scrollY", 0.0);
        double dpr = std::max(0.5, ExtractJsonDoubleField(res, L"dpr", 1.0));
        double targetMax = fullDocument ? totalH : std::min(totalH, origScroll + viewH);

        auto st = std::make_shared<StitchSession>();
        st->self = this;
        st->alive = alive;
        st->view = view;
        st->origScrollY = origScroll;
        st->totalH = totalH;
        st->viewH = viewH;
        st->dpr = dpr;
        st->targetMaxY = targetMax;
        st->fullDocument = fullDocument;
        st->curY = 0.0;

        auto stepFn = std::make_shared<std::function<void()>>();
        *stepFn = [st, stepFn]() {
            if (!*st->alive || !st->self->window_) { st->self->captureInProgress_ = false; return; }
            double yPos = st->curY;
            bool hideFixed = (st->sliceIndex > 0);
            std::wstring scrollJs =
                L"(function(){ " +
                std::wstring(hideFixed
                    ? L"if (!document.getElementById('__adenix_cap_fix')){ "
                      L"var s=document.createElement('style'); s.id='__adenix_cap_fix'; "
                      L"s.textContent='*{scroll-behavior:auto!important;} header,nav,[style*=\"fixed\"],[style*=\"sticky\"]{opacity:0!important;}'; "
                      L"document.head.appendChild(s); } "
                    : L"var old=document.getElementById('__adenix_cap_fix'); if(old) old.remove(); ") +
                L"window.scrollTo(0, " + std::to_wstring(static_cast<int>(std::llround(yPos))) + L"); })()";
            st->view->ExecuteScript(scrollJs, [st, stepFn, yPos](const std::wstring&) {
                if (!*st->alive) { st->self->captureInProgress_ = false; return; }
                struct WaitCtx {
                    std::shared_ptr<StitchSession> st;
                    std::shared_ptr<std::function<void()>> stepFn;
                    double reqY;
                };
                auto* wc = new WaitCtx{st, stepFn, yPos};
                g_timeout_add(120, +[](gpointer ud) -> gboolean {
                    std::unique_ptr<WaitCtx> w(reinterpret_cast<WaitCtx*>(ud));
                    if (!*w->st->alive || !w->st->self->window_) {
                        w->st->self->captureInProgress_ = false;
                        return G_SOURCE_REMOVE;
                    }
                    auto s = w->st;
                    auto nextFn = w->stepFn;
                    double reqY = w->reqY;
                    s->view->CaptureScreenshotViewport([s, nextFn, reqY](bool ok, const std::string& b64) {
                        if (!*s->alive) { s->self->captureInProgress_ = false; return; }
                        std::vector<uint8_t> bytes;
                        if (ok && !b64.empty() && Base64DecodeStr(b64, bytes)) {
                            int cropTop = 0;
                            double maxPossibleTop = std::max(0.0, s->totalH - s->viewH);
                            double actualTop = std::min(reqY, maxPossibleTop);
                            if (s->sliceIndex > 0 && reqY > actualTop) {
                                cropTop = static_cast<int>(std::llround((reqY - actualTop) * s->dpr));
                            }
                            s->slices.push_back({cropTop, std::move(bytes)});
                        }
                        s->sliceIndex++;
                        s->curY += s->viewH;
                        if (s->curY < s->targetMaxY - 2.0 && s->sliceIndex < 24) {
                            (*nextFn)();
                        } else {
                            std::wstring restoreJs =
                                L"(function(){ var s=document.getElementById('__adenix_cap_fix'); if(s) s.remove(); "
                                L"window.scrollTo(0, " + std::to_wstring(static_cast<int>(std::llround(s->origScrollY))) + L"); })()";
                            s->view->ExecuteScript(restoreJs, nullptr);
                            std::vector<uint8_t> merged;
                            bool stitchOk = StitchPngSlicesVerticallyCairo(s->slices, merged);
                            s->self->captureInProgress_ = false;
                            if (stitchOk && !merged.empty()) {
                                s->self->SaveCapturedPngResult(merged, s->fullDocument ? "fullpage" : "scroll");
                            }
                        }
                    });
                    return G_SOURCE_REMOVE;
                }, wc);
            });
        };
        (*stepFn)();
    });
}

void MainWindow::ShowFloatingCaptureBar() {
    if (!captureHudBox_) return;
    gtk_widget_show_all(captureHudBox_);
    if (captureHudTimerId_ > 0) {
        g_source_remove(captureHudTimerId_);
        captureHudTimerId_ = 0;
    }
    auto updateMetrics = [this]() {
        auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
        if (!t || !t->GetBrowserView() || !captureHudLabel_) return;
        auto alive = aliveFlag_;
        t->GetBrowserView()->ExecuteScript(GetScrollCaptureMetricsJs(), [this, alive](const std::wstring& res) {
            if (!*alive || !captureHudLabel_) return;
            int sy = static_cast<int>(std::llround(ExtractJsonDoubleField(res, L"scrollY", 0.0)));
            int vh = static_cast<int>(std::llround(ExtractJsonDoubleField(res, L"viewHeight", 600.0)));
            int th = static_cast<int>(std::llround(ExtractJsonDoubleField(res, L"totalHeight", 800.0)));
            int curBottom = std::min(th, sy + vh);
            int pct = (th > 0) ? std::clamp((curBottom * 100) / th, 0, 100) : 100;
            std::string lbl = "📸 " + std::to_string(curBottom) + " / " + std::to_string(th) + " px (" + std::to_string(pct) + "%)";
            gtk_label_set_text(GTK_LABEL(captureHudLabel_), lbl.c_str());
        });
    };
    updateMetrics();
    captureHudTimerId_ = g_timeout_add(300, +[](gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (!self || !self->window_ || !self->captureHudBox_ || !gtk_widget_get_visible(self->captureHudBox_)) {
            if (self) self->captureHudTimerId_ = 0;
            return G_SOURCE_REMOVE;
        }
        if (auto t = self->tabManager_ ? self->tabManager_->GetActiveTab() : nullptr) {
            if (t->GetBrowserView()) {
                auto alive = self->aliveFlag_;
                t->GetBrowserView()->ExecuteScript(GetScrollCaptureMetricsJs(), [self, alive](const std::wstring& res) {
                    if (!*alive || !self->captureHudLabel_) return;
                    int sy = static_cast<int>(std::llround(ExtractJsonDoubleField(res, L"scrollY", 0.0)));
                    int vh = static_cast<int>(std::llround(ExtractJsonDoubleField(res, L"viewHeight", 600.0)));
                    int th = static_cast<int>(std::llround(ExtractJsonDoubleField(res, L"totalHeight", 800.0)));
                    int curBottom = std::min(th, sy + vh);
                    int pct = (th > 0) ? std::clamp((curBottom * 100) / th, 0, 100) : 100;
                    std::string lbl = "📸 " + std::to_string(curBottom) + " / " + std::to_string(th) + " px (" + std::to_string(pct) + "%)";
                    gtk_label_set_text(GTK_LABEL(self->captureHudLabel_), lbl.c_str());
                });
            }
        }
        return G_SOURCE_CONTINUE;
    }, this);
}

void MainWindow::HideFloatingCaptureBar() {
    if (captureHudTimerId_ > 0) {
        g_source_remove(captureHudTimerId_);
        captureHudTimerId_ = 0;
    }
    if (captureHudBox_) gtk_widget_hide(captureHudBox_);
}

void MainWindow::ExportCurrentPageToPdf() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView() || !window_) return;
    bool isIndo = (currentLanguage_ == "id-ID");
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        isIndo ? "Simpan Halaman Sebagai PDF" : "Save Page as PDF", GTK_WINDOW(window_),
        GTK_FILE_CHOOSER_ACTION_SAVE,
        isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL,
        isIndo ? "_Simpan PDF" : "_Save PDF", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), "adenix-page.pdf");
    std::wstring dst;
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        if (char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg))) {
            dst = platform::Utf8ToWide(fn);
            g_free(fn);
        }
    }
    gtk_widget_destroy(dlg);
    if (dst.empty()) return;
    auto alive = aliveFlag_;
    t->GetBrowserView()->PrintToPdf(dst, [this, alive, dst](bool ok) {
        if (!*alive || !window_) return;
        bool indo = (currentLanguage_ == "id-ID");
        GtkWidget* msg = gtk_message_dialog_new(
            GTK_WINDOW(window_), GTK_DIALOG_MODAL,
            ok ? GTK_MESSAGE_INFO : GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
            ok ? (indo ? "PDF disimpan ke:\n%s" : "PDF saved to:\n%s")
               : (indo ? "Gagal mengekspor halaman ke PDF." : "Failed to export page to PDF."),
            platform::WideToUtf8(dst).c_str());
        gtk_dialog_run(GTK_DIALOG(msg));
        gtk_widget_destroy(msg);
    });
}

void MainWindow::SetUserAgentProfile(int profileIdx) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || !t->GetBrowserView()) return;
    if (profileIdx < 0 || profileIdx >= static_cast<int>(sizeof(kUaProfiles) / sizeof(kUaProfiles[0]))) return;
    t->SetUaProfileIndex(profileIdx);
    t->GetBrowserView()->SetUserAgentOverride(kUaProfiles[profileIdx].ua);
    t->GetBrowserView()->Reload();
    QueueChromeRedraw();
}

void MainWindow::TranslateTab(std::shared_ptr<TabModel> tab, const std::wstring& targetLang) {
    if (!tab || !tab->GetBrowserView()) return;
    auto view = tab->GetBrowserView();
    uint64_t gen = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    std::wstring script = translate::BuildExtractAndBannerScript(gen, targetLang, translateNonce_, currentLanguage_ == "id-ID");
    std::weak_ptr<TabModel> wTab = tab;
    std::weak_ptr<IBrowserView> wView = view;
    auto alive = aliveFlag_;
    view->ExecuteScript(script, [this, alive, wTab, wView, targetLang](const std::wstring& resJson) {
        if (!*alive) return;
        uint64_t outGen = 0; std::wstring pageLang; std::vector<std::wstring> texts;
        if (translate::ParseExtractResponse(resJson, outGen, pageLang, texts) && !texts.empty()) {
            RunTranslateWorker(wTab, wView, outGen, targetLang, std::move(texts), 0, false);
        }
    });
}

void MainWindow::TranslateCurrentPage(const std::wstring& targetLang) {
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!tab) return;
    currentTranslateTargetLang_ = targetLang;
    isCurrentPageTranslated_ = true;
    QueueChromeRedraw();
    TranslateTab(tab, targetLang);
}

void MainWindow::RestoreOriginalPage() {
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!tab || !tab->GetBrowserView()) return;
    isCurrentPageTranslated_ = false;
    QueueChromeRedraw();
    tab->GetBrowserView()->ExecuteScript(translate::BuildRestoreScript(translateNonce_), nullptr);
}

void MainWindow::RunTranslateWorker(std::weak_ptr<TabModel> weakTab, std::weak_ptr<IBrowserView> weakView,
                                    uint64_t gen, const std::wstring& targetLang,
                                    std::vector<std::wstring> texts, int startIdx, bool isDynamic) {
    auto alive = aliveFlag_;
    bool isIndo = (currentLanguage_ == "id-ID");
    std::wstring nonce = translateNonce_;
    std::thread([alive, weakView, gen, targetLang, texts = std::move(texts), startIdx, isDynamic, isIndo, nonce]() {
        std::vector<translate::TranslateSegment> segs;
        for (size_t i = 0; i < texts.size(); ++i) segs.push_back({startIdx + static_cast<int>(i), texts[i]});
        bool anyOk = false;
        for (const auto& batch : translate::CreateBatches(segs, 20, 1500)) {
            if (!*alive) return;
            auto res = translate::TranslateBatchViaWinHttp(batch, targetLang);
            if (res.success && !res.items.empty()) {
                anyOk = true;
                auto* payload = new std::pair<std::weak_ptr<IBrowserView>, std::wstring>(weakView, translate::BuildApplyBatchScript(gen, res.items));
                g_idle_add(+[](gpointer ud) -> gboolean {
                    std::unique_ptr<std::pair<std::weak_ptr<IBrowserView>, std::wstring>> p(reinterpret_cast<std::pair<std::weak_ptr<IBrowserView>, std::wstring>*>(ud));
                    if (auto v = p->first.lock()) v->ExecuteScript(p->second, nullptr);
                    return G_SOURCE_REMOVE;
                }, payload);
            }
        }
        if (!isDynamic && *alive) {
            auto* payload = new std::pair<std::weak_ptr<IBrowserView>, std::wstring>(weakView, translate::BuildFinishBannerScript(gen, targetLang, nonce, anyOk, isIndo));
            g_idle_add(+[](gpointer ud) -> gboolean {
                std::unique_ptr<std::pair<std::weak_ptr<IBrowserView>, std::wstring>> p(reinterpret_cast<std::pair<std::weak_ptr<IBrowserView>, std::wstring>*>(ud));
                if (auto v = p->first.lock()) v->ExecuteScript(p->second, nullptr);
                return G_SOURCE_REMOVE;
            }, payload);
        }
    }).detach();
}

void MainWindow::SaveGeoSiteRule(const std::wstring& host, const std::string& countryCode) {
    if (host.empty() || !DatabaseManager::Instance().IsOpen()) return;
    DatabaseManager::Instance().SetSetting("geo_site_rule:" + platform::WideToUtf8(host), countryCode);
}

std::string MainWindow::LookupGeoSiteRule(const std::wstring& host) const {
    if (host.empty() || !DatabaseManager::Instance().IsOpen()) return "";
    return DatabaseManager::Instance().GetSetting("geo_site_rule:" + platform::WideToUtf8(host), "");
}

void MainWindow::RemoveGeoSiteRule(const std::wstring& host) {
    if (host.empty() || !DatabaseManager::Instance().IsOpen()) return;
    DatabaseManager::Instance().SetSetting("geo_site_rule:" + platform::WideToUtf8(host), "");
}

void MainWindow::ApplyNetworkRoutingState() {
    if (!engineAdapter_) return;

    // Priority 1: Dedicated Tor Window
    if (isTorMode_) {
        int port = TorManager::Instance().GetTorSocksPort();
        if (port <= 0) port = 9050;
        std::string socks = "socks5://127.0.0.1:" + std::to_string(port);
        engineAdapter_->SetTorProxyUri(socks);
        engineAdapter_->SetNetworkProxy(socks);
        return;
    }

    // Configure per-tab Tor context if Tor is running (keeps other tabs fast on Direct/DoH!)
    if (TorManager::Instance().IsTorServiceAvailable()) {
        int port = TorManager::Instance().GetTorSocksPort();
        if (port > 0) {
            engineAdapter_->SetTorProxyUri("socks5://127.0.0.1:" + std::to_string(port));
        }
    }

    // Priority 2: Built-in Encrypted Secure DNS (DoH + SNI Protection) Local Proxy for default context
    if (secureDnsEnabled_) {
        SecureDnsProxy::Instance().SetProvider(currentDnsProvider_);
        if (SecureDnsProxy::Instance().Start(currentDnsProvider_)) {
            engineAdapter_->SetNetworkProxy(SecureDnsProxy::Instance().GetProxyUri());
            return;
        }
    }

    // Priority 3: Direct OS Networking
    engineAdapter_->SetNetworkProxy("");
}

void MainWindow::SwitchTabGeoCountry(std::shared_ptr<TabModel> tab, const std::string& countryCode) {
    activeGeoCountry_ = countryCode;
    const auto& prof = TorManager::Instance().GetGeoProfile(countryCode);
    TorManager::Instance().SetExitCountry(countryCode);
    bool useTorForTab = false;
    if (countryCode != "direct") {
        if (TorManager::Instance().IsTorServiceAvailable() || TorManager::Instance().StartTorProcess()) {
            useTorForTab = true;
        }
    }
    ApplyNetworkRoutingState();

    if (tab) {
        std::string prevGeo = tab->GetGeoCountryCode();
        tab->SetGeoCountryCode(countryCode);
        bool wasTorTab = (!prevGeo.empty() && prevGeo != "direct");
        std::wstring curUrl = tab->GetUrl();

        // Swap to/from per-tab isolated Tor WebKitWebContext when toggling Tor tunneling!
        if (engineAdapter_ && !isTorMode_ && (useTorForTab != wasTorTab)) {
            std::filesystem::path profDir = userDataDir_.empty()
                ? (platform::GetUserDataRootDir() / "Profiles" / activeProfileId_) : userDataDir_;
            auto oldView = tab->GetBrowserView();
            engineAdapter_->CreateBrowserView(
                window_, profDir, curUrl.empty() ? L"adenix://newtab" : curUrl,
                [this, tab, prof, countryCode, oldView](std::shared_ptr<IBrowserView> newView) {
                    if (!newView) return;
                    if (oldView) oldView->Close();
                    tab->SetBrowserView(newView);
                    WireViewCallbacks(tab, newView);
                    EnsureTabViewMounted(tab);
                    newView->SetGeoEmulation(prof.timezoneId, prof.locale, prof.acceptLanguage,
                                             prof.latitude, prof.longitude, countryCode == "direct");
                    if (tabManager_ && tabManager_->GetActiveTab() == tab) AttachViewForActiveTab();
                    else QueueChromeRedraw();
                },
                isPrivateMode_, isCleanIncognitoMode_, useTorForTab ? L"__geo_tor__" : L"");
        } else if (tab->GetBrowserView()) {
            tab->GetBrowserView()->SetGeoEmulation(prof.timezoneId, prof.locale, prof.acceptLanguage,
                                                   prof.latitude, prof.longitude, countryCode == "direct");
            if (!curUrl.empty() && curUrl.rfind(L"adenix://", 0) != 0) {
                tab->GetBrowserView()->Reload();
            }
        }
    }
    QueueChromeRedraw();
}

void MainWindow::OpenHelpPage() {
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetUrl() == L"adenix://help") {
                tabManager_->SelectTab(t->GetId());
                AttachViewForActiveTab();
                return;
            }
        }
    }
    CreateNewTab(L"adenix://help", true);
}

bool MainWindow::HandleAcceleratorKey(UINT key, bool isCtrl, bool isShift, bool isAlt) {
    if (key == 0x70 && !isCtrl && !isShift && !isAlt) { OpenHelpPage(); return true; }
    if (key == 0x72 && !isCtrl && !isAlt) {
        if (findBarBox_ && gtk_widget_get_visible(findBarBox_) && findEntry_) {
            auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
            if (t && t->GetBrowserView()) {
                t->GetBrowserView()->FindInPage(
                    platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(findEntry_))), !isShift,
                    findMatchCaseCheck_ && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(findMatchCaseCheck_)) != FALSE);
            }
        } else {
            ShowFindBar();
        }
        return true;
    }
    if (key == 0x7A && !isCtrl && !isShift && !isAlt) { ToggleFullScreen(); return true; }
    if (key == 0x7B && !isCtrl && !isAlt) {
        auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
        if (t && t->GetBrowserView()) t->GetBrowserView()->OpenDevTools();
        return true;
    }
    if (key == 0x74 && !isAlt) { ReloadCurrentTab(isCtrl || isShift); return true; }
    if (key == 0x1B) {
        if (isShift) { ShowTaskManagerDialog(); return true; }
        if (captureHudBox_ && gtk_widget_get_visible(captureHudBox_)) { HideFloatingCaptureBar(); return true; }
        if (findBarBox_ && gtk_widget_get_visible(findBarBox_)) { HideFindBar(); return true; }
        if (isFullScreen_) { SetFullScreen(false); return true; }
        if (suggestionsPopover_ && gtk_widget_get_visible(suggestionsPopover_)) { HideOmniboxSuggestions(); return true; }
        return false;
    }
    if (isAlt && !isCtrl && !isShift) {
        if (key == 'D') { FocusAddressBar(); return true; }
        if (key == 'T') { ShowTranslatePopup(); return true; }
        if (key == 'X') { ToggleWaBlur(!waBlurEnabled_); return true; }
        if (key == 0x24) {
            std::string hp = DatabaseManager::Instance().GetSetting("homepage_url", "");
            NavigateCurrentTab(hp.empty() ? L"adenix://newtab" : platform::Utf8ToWide(hp));
            return true;
        }
        if (key == 0x25) { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->GoBack(); return true; }
        if (key == 0x27) { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->GoForward(); return true; }
    }
    if (isAlt && isShift && !isCtrl && (key == 'T' || (key == 'N' && isTorEnabled_))) {
        LaunchNewWindow(false, false, true, L"", activeProfileId_);
        return true;
    }
    if (isCtrl && isAlt && !isShift) {
        if (key == 'R') { ToggleReaderMode(); return true; }
        if (key == 'S' && tabManager_) {
            auto active = tabManager_->GetActiveTab();
            if (IsSplitViewActive()) {
                ToggleSplitViewWithTab(splitTabId_);
            } else if (active && tabManager_->GetTabCount() > 1) {
                for (const auto& cand : tabManager_->GetTabs()) {
                    if (cand && cand->GetId() != active->GetId()) {
                        ToggleSplitViewWithTab(cand->GetId());
                        break;
                    }
                }
            }
            return true;
        }
    }
    if (!isCtrl) return false;

    if (isShift) {
        switch (key) {
            case 'T': RestoreRecentlyClosedTab(); return true;
            case 'N': LaunchNewWindow(true, false, false, L"", activeProfileId_); return true;
            case 'P': LaunchNewWindow(true, false, false, L"", activeProfileId_); return true;
            case 'W': CloseWindow(); return true;
            case 'B': ToggleBookmarksBar(); return true;
            case 'L': ToggleTheme(); return true;
            case 'O': CreateNewTab(L"adenix://bookmarks", true); return true;
            case 'Y': ShowReadingListDialog(); return true;
            case 'S': ShowFloatingCaptureBar(); return true;
            case 'M': TogglePictureInPicture(); return true;
            case 'R': ReloadCurrentTab(true); return true;
            case 'I': case 'J': case 'C': {
                auto t = tabManager_->GetActiveTab();
                if (t && t->GetBrowserView()) t->GetBrowserView()->OpenDevTools();
                return true;
            }
            case 'A': ShowTabSearchDialog(); return true;
            case 'G': {
                if (findBarBox_ && findEntry_) {
                    auto t = tabManager_->GetActiveTab();
                    if (t && t->GetBrowserView()) {
                        t->GetBrowserView()->FindInPage(platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(findEntry_))), false, false);
                    }
                }
                return true;
            }
            case '\t': case 0x21: PreviousTab(); return true;
            case 0x2E: CreateNewTab(L"adenix://history", true); return true;
            default: return false;
        }
    }

    switch (key) {
        case 'T': CreateNewTab(L"adenix://newtab", true); return true;
        case 'W': case 0x73: CloseCurrentTab(); return true;
        case 'N': LaunchNewWindow(false, false, false, L"", activeProfileId_); return true;
        case 'L': FocusAddressBar(); return true;
        case 'K': case 'E': FocusAddressBar(); if (addressEntry_) { gtk_entry_set_text(GTK_ENTRY(addressEntry_), "? "); gtk_editable_set_position(GTK_EDITABLE(addressEntry_), 2); } return true;
        case 'R': ReloadCurrentTab(false); return true;
        case 'F': ShowFindBar(); return true;
        case 'G': {
            if (findBarBox_ && gtk_widget_get_visible(findBarBox_) && findEntry_) {
                auto t = tabManager_->GetActiveTab();
                if (t && t->GetBrowserView()) t->GetBrowserView()->FindInPage(platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(findEntry_))), true, false);
            } else {
                ShowFindBar();
            }
            return true;
        }
        case 'H': CreateNewTab(L"adenix://history", true); return true;
        case 'J': CreateNewTab(L"adenix://downloads", true); return true;
        case 'D': ShowBookmarkPromptPopup(); return true;
        case 'O': PromptOpenLocalFile(); return true;
        case 'U': ViewCurrentPageSource(); return true;
        case 'P': { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->ShowPrintUI(); return true; }
        case 'S': { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->ShowSaveAsUI(); return true; }
        case 'Q': CloseWindow(); return true;
        case '\t': case 0x22: NextTab(); return true;
        case 0x21: PreviousTab(); return true;
        case 0xBB: ZoomIn(); return true;
        case 0xBD: ZoomOut(); return true;
        case '0': ResetZoom(); return true;
        case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9': {
            size_t idx = (key == '9') ? (tabManager_->GetTabCount() - 1) : static_cast<size_t>(key - '1');
            const auto& tabs = tabManager_->GetTabs();
            if (idx < tabs.size()) { tabManager_->SelectTab(tabs[idx]->GetId()); AttachViewForActiveTab(); }
            return true;
        }
        default: return false;
    }
}

bool MainWindow::HandleDownloadStarting(const std::wstring& url, const std::wstring& suggestedFilename,
                                        const std::wstring& viewReferrer, const std::wstring& cookies,
                                        const std::wstring& userAgent) {
    // P0 privacy/security rule: never leak Private, Clean Incognito, or Tor downloads to external NexaFetch
    if (!isNexaDownEnabled_ || isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_) return false;
    std::string routingCtx = (isPrivateMode_ || isCleanIncognitoMode_)
        ? "private"
        : (isTorMode_ ? "onion"
                      : (VpnManager::Instance().GetState() == VpnConnectionState::Connected ? "vpn" : "normal"));
    if (routingCtx != "normal" && routingCtx != "vpn") return false;
    std::string taskId;
    return NexaFectIntegrationManager::Instance().TryHandoffDownload(url, suggestedFilename, viewReferrer, routingCtx, &taskId, cookies, userAgent);
}

void MainWindow::OnDownloadUpdated(uint64_t, bool isNewDownload, bool isCompleted) {
    if (isCompleted) hasUnseenCompletedDownload_ = true;
    StartHoverAnimation();
    QueueChromeRedraw();
    BroadcastDownloadsUpdateThrottled(isNewDownload || isCompleted);
    if ((isNewDownload || isCompleted) && !isAppMode_ && window_) {
        if (!activeDownloadsPopover_ || !gtk_widget_get_visible(activeDownloadsPopover_)) {
            downloadsPopupInteracted_ = false;
            ShowDownloadsPopup();
            if (downloadsAutoCloseTimerId_ > 0) g_source_remove(downloadsAutoCloseTimerId_);
            downloadsAutoCloseTimerId_ = g_timeout_add(5500, +[](gpointer ud) -> gboolean {
                auto* self = reinterpret_cast<MainWindow*>(ud);
                if (!self) return G_SOURCE_REMOVE;
                self->downloadsAutoCloseTimerId_ = 0;
                if (!self->downloadsPopupInteracted_ && self->activeDownloadsPopover_ &&
                    gtk_widget_get_visible(self->activeDownloadsPopover_)) {
                    gtk_popover_popdown(GTK_POPOVER(self->activeDownloadsPopover_));
                }
                return G_SOURCE_REMOVE;
            }, this);
        }
    }
}

void MainWindow::UpdateOmniboxSuggestions(const std::wstring& query) {
    if (!suggestionsPopover_ || !suggestionsListBox_) return;
    omniboxSuggestions_.clear();
    selectedSuggestionIdx_ = -1;
    ClearContainerChildren(suggestionsListBox_);

    std::wstring calcRes;
    if (TryEvaluateMathExpression(query, calcRes)) {
        omniboxSuggestions_.push_back({OmniboxSuggestion::Type::Calculator, L"= " + calcRes, calcRes, 0});
    }
    std::wstring lowQ = query;
    std::transform(lowQ.begin(), lowQ.end(), lowQ.begin(), ::towlower);
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            std::wstring lt = t->GetTitle(), lu = t->GetUrl();
            std::transform(lt.begin(), lt.end(), lt.begin(), ::towlower);
            std::transform(lu.begin(), lu.end(), lu.begin(), ::towlower);
            if (lt.find(lowQ) != std::wstring::npos || lu.find(lowQ) != std::wstring::npos) {
                omniboxSuggestions_.push_back({OmniboxSuggestion::Type::Tab, L"⇄ " + t->GetTitle(), t->GetUrl(), t->GetId()});
                if (omniboxSuggestions_.size() >= 3) break;
            }
        }
    }
    for (const auto& bm : bookmarkBarItems_) {
        if (bm.url.empty() || bm.isFolder) continue;
        std::wstring lt = bm.title, lu = bm.url;
        std::transform(lt.begin(), lt.end(), lt.begin(), ::towlower);
        std::transform(lu.begin(), lu.end(), lu.begin(), ::towlower);
        if (lt.find(lowQ) != std::wstring::npos || lu.find(lowQ) != std::wstring::npos) {
            omniboxSuggestions_.push_back({OmniboxSuggestion::Type::Bookmark, L"★ " + bm.title, bm.url, 0});
            if (omniboxSuggestions_.size() >= 6) break;
        }
    }
    if (!isPrivateMode_ && !isTorMode_) {
        for (const auto& h : DatabaseManager::Instance().SearchHistory(query, 5)) {
            omniboxSuggestions_.push_back({OmniboxSuggestion::Type::History, L"🕒 " + h.title, h.url, 0});
            if (omniboxSuggestions_.size() >= 9) break;
        }
    }
    bool isIndo = (currentLanguage_ != "en-US");
    omniboxSuggestions_.push_back({OmniboxSuggestion::Type::Search,
        (isIndo ? L"🔍 Cari \"" : L"🔍 Search \"") + query + L"\"", query, 0});

    for (const auto& sug : omniboxSuggestions_) {
        GtkWidget* rowBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(rowBox, 10); gtk_widget_set_margin_end(rowBox, 10);
        gtk_widget_set_margin_top(rowBox, 6);    gtk_widget_set_margin_bottom(rowBox, 6);
        GtkWidget* titleLbl = gtk_label_new(platform::WideToUtf8(sug.title).c_str());
        gtk_label_set_ellipsize(GTK_LABEL(titleLbl), PANGO_ELLIPSIZE_END);
        gtk_widget_set_halign(titleLbl, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(rowBox), titleLbl, TRUE, TRUE, 0);
        if (sug.type != OmniboxSuggestion::Type::Calculator && sug.type != OmniboxSuggestion::Type::Search) {
            GtkWidget* urlLbl = gtk_label_new(platform::WideToUtf8(sug.url).c_str());
            gtk_label_set_ellipsize(GTK_LABEL(urlLbl), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(urlLbl), 36);
            gtk_widget_set_opacity(urlLbl, 0.65);
            gtk_box_pack_end(GTK_BOX(rowBox), urlLbl, FALSE, FALSE, 0);
        }
        gtk_list_box_insert(GTK_LIST_BOX(suggestionsListBox_), rowBox, -1);
    }
    gtk_widget_show_all(suggestionsListBox_);
    if (!gtk_widget_get_visible(suggestionsPopover_)) {
        gtk_popover_popup(GTK_POPOVER(suggestionsPopover_));
    }
}

void MainWindow::HideOmniboxSuggestions() {
    if (suggestionsPopover_) gtk_popover_popdown(GTK_POPOVER(suggestionsPopover_));
    selectedSuggestionIdx_ = -1;
}

void MainWindow::ExecuteOmniboxSuggestion(int index) {
    if (index < 0 || index >= static_cast<int>(omniboxSuggestions_.size())) return;
    const auto& sug = omniboxSuggestions_[static_cast<size_t>(index)];
    if (sug.type == OmniboxSuggestion::Type::Calculator) {
        std::string val = platform::WideToUtf8(sug.url);
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), val.c_str(), static_cast<gint>(val.size()));
        SetAddressBarText(sug.url);
        return;
    }
    if (sug.type == OmniboxSuggestion::Type::Tab && sug.tabId != 0) {
        tabManager_->SelectTab(sug.tabId);
        AttachViewForActiveTab();
        return;
    }
    NavigateCurrentTab(sug.url);
}

// ---------- POPUPS & MENUS ----------

void MainWindow::ShowTabContextMenu(size_t tabIndex, const RECT& anchorRect) {
    if (!tabManager_) return;
    const auto& tabs = tabManager_->GetTabs();
    if (tabIndex >= tabs.size()) return;
    auto tab = tabs[tabIndex];

    GtkWidget* menu = gtk_menu_new();
    auto add = [&](const char* label, std::function<void()> fn) {
        GtkWidget* mi = gtk_menu_item_new_with_label(label);
        auto* fp = new std::function<void()>(std::move(fn));
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            (*reinterpret_cast<std::function<void()>*>(ud))();
        }), fp, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::function<void()>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    };

    bool isIndo = (currentLanguage_ != "en-US");
    add(isIndo ? "Tab Baru" : "New Tab", [this]() { CreateNewTab(L"adenix://newtab", true); });
    add(isIndo ? "Muat Ulang Tab" : "Reload Tab", [tab]() { if (tab->GetBrowserView()) tab->GetBrowserView()->Reload(); });
    add(isIndo ? "Duplikasi Tab" : "Duplicate Tab", [this, tab]() { CreateNewTab(tab->GetUrl(), true, tab->GetTitle()); });
    add(tab->IsPinned() ? (isIndo ? "Lepas Sematan Tab" : "Unpin Tab") : (isIndo ? "Sematkan Tab" : "Pin Tab"),
        [this, tab]() { tabManager_->PinTab(tab->GetId(), !tab->IsPinned()); QueueChromeRedraw(); });
    add(tab->IsMuted() ? (isIndo ? "Bunyikan Tab" : "Unmute Tab") : (isIndo ? "Bisukan Tab" : "Mute Tab"),
        [this, tabIndex]() { ToggleMuteTab(tabIndex); });
    add(tab->IsKeepAwake() ? (isIndo ? "Nonaktifkan Mode Realtime" : "Disable Realtime Mode")
                           : (isIndo ? "Aktifkan Mode Realtime" : "Enable Realtime Mode"), [this, tab]() {
        bool next = !tab->IsKeepAwake(); tab->SetKeepAwake(next);
        std::wstring host = GetOriginKeyFromUrl(tab->GetUrl());
        if (!host.empty()) DatabaseManager::Instance().SetRealtimeSite(host, next);
        QueueChromeRedraw();
    });
    add(isIndo ? "Tidurkan Tab (Hemat RAM)" : "Hibernate Tab (Save RAM)", [this, tabIndex]() { HibernateTab(tabIndex); });
    add(splitTabId_ == tab->GetId() ? (isIndo ? "Tutup Split View" : "Close Split View")
                                    : (isIndo ? "Buka di Split View" : "Open in Split View"),
        [this, tab]() { ToggleSplitViewWithTab(tab->GetId()); });
    add(isIndo ? "Tambahkan ke Grup Tab Baru..." : "Add to New Tab Group...", [this, tab, isIndo]() {
        std::wstring gTitle = isIndo ? L"Grup Baru" : L"New Group"; uint32_t gColor = 0x6C9AEF;
        if (ShowTabGroupDialog(gTitle, gColor)) { tabManager_->CreateTabGroup({tab->GetId()}, gTitle, gColor); QueueChromeRedraw(); }
    });
    if (tab->GetGroupId() != 0) {
        uint32_t gid = tab->GetGroupId();
        add(isIndo ? "Ubah Nama & Warna Grup..." : "Edit Group Name & Color...", [this, gid]() {
            const TabGroup* cur = tabManager_->GetGroup(gid);
            std::wstring gTitle = cur ? cur->title : L"Group";
            uint32_t gColor = cur ? cur->colorRgb : 0x6C9AEF;
            if (ShowTabGroupDialog(gTitle, gColor)) {
                tabManager_->UpdateTabGroup(gid, gTitle, gColor);
                QueueChromeRedraw();
            }
        });
        add(isIndo ? "Keluarkan dari Grup Tab" : "Remove from Tab Group",
            [this, tab]() { tabManager_->RemoveTabFromGroup(tab->GetId()); QueueChromeRedraw(); });
        add(isIndo ? "Bubarkan Semua Tab di Grup Ini" : "Ungroup All Tabs in Group", [this, gid]() {
            for (const auto& gt : tabManager_->GetTabsInGroup(gid)) {
                if (gt) tabManager_->RemoveTabFromGroup(gt->GetId());
            }
            QueueChromeRedraw();
        });
        add(isIndo ? "Tutup Semua Tab di Grup Ini" : "Close All Tabs in Group", [this, gid]() {
            for (const auto& gt : tabManager_->GetTabsInGroup(gid)) {
                if (gt) {
                    if (gt->GetBrowserView()) gt->GetBrowserView()->Close();
                    tabManager_->CloseTab(gt->GetId());
                }
            }
            if (tabManager_->GetTabCount() == 0) CloseWindow();
            else AttachViewForActiveTab();
        });
    }
    add(isIndo ? "Simpan ke Daftar Bacaan" : "Save to Reading List",
        [this, tab]() { AddActiveTabToReadingList(tab->GetTitle(), tab->GetUrl()); });
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add(isIndo ? "Tutup Tab" : "Close Tab", [this, tabIndex]() { CloseTabByIndex(static_cast<int>(tabIndex)); });
    add(isIndo ? "Tutup Tab Lainnya" : "Close Other Tabs", [this, tabIndex]() { CloseOtherTabs(tabIndex); });
    add(isIndo ? "Tutup Tab di Kanan" : "Close Tabs to the Right", [this, tabIndex]() { CloseTabsToRight(tabIndex); });

    PopupMenuAtChromeRect(menu, chromeCanvas_, &anchorRect, anchorRect.left, anchorRect.bottom, false);
}

void MainWindow::ShowEmptyTabStripContextMenu(int x, int y) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* menu = gtk_menu_new();
    auto add = [&](const char* label, std::function<void()> fn) {
        GtkWidget* mi = gtk_menu_item_new_with_label(label);
        auto* fp = new std::function<void()>(std::move(fn));
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            (*reinterpret_cast<std::function<void()>*>(ud))();
        }), fp, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::function<void()>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    };
    add(isIndo ? "Tab Baru\t\tCtrl+T" : "New Tab\t\tCtrl+T", [this]() { CreateNewTab(L"adenix://newtab", true); });
    add(isIndo ? "Buka Kembali Tab Tertutup\tCtrl+Shift+T" : "Reopen Closed Tab\tCtrl+Shift+T", [this]() { RestoreRecentlyClosedTab(); });
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    add(bookmarksBarVisible_
            ? (isIndo ? "✓ Tampilkan Bilah Markah" : "✓ Show Bookmarks Bar")
            : (isIndo ? "Tampilkan Bilah Markah" : "Show Bookmarks Bar"),
        [this]() { ToggleBookmarksBar(); });
    add(isIndo ? "📊 Task Manager\tShift+Esc" : "📊 Task Manager\tShift+Esc", [this]() { ShowTaskManagerDialog(); });
    RECT r = {x, y, x + 2, y + 2};
    PopupMenuAtChromeRect(menu, chromeCanvas_, &r, x, y, false);
}

void MainWindow::ShowBackHistoryMenu(const RECT& anchorRect) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    auto view = t ? t->GetBrowserView() : nullptr;
    if (!view) return;
    auto items = view->GetBackForwardHistory(false, 12);
    if (items.empty()) return;
    GtkWidget* menu = gtk_menu_new();
    for (const auto& hi : items) {
        std::string lbl = platform::WideToUtf8(hi.title.empty() ? hi.url : hi.title);
        if (lbl.size() > 64) lbl = lbl.substr(0, 61) + "...";
        GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
        auto* ctx = new std::pair<std::weak_ptr<IBrowserView>, int>(view, hi.offset);
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<std::weak_ptr<IBrowserView>, int>*>(ud);
            if (auto v = p->first.lock()) v->GoToHistoryOffset(p->second);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<std::weak_ptr<IBrowserView>, int>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    PopupMenuAtChromeRect(menu, chromeCanvas_, &anchorRect, anchorRect.left, anchorRect.bottom, false);
}

void MainWindow::ShowForwardHistoryMenu(const RECT& anchorRect) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    auto view = t ? t->GetBrowserView() : nullptr;
    if (!view) return;
    auto items = view->GetBackForwardHistory(true, 12);
    if (items.empty()) return;
    GtkWidget* menu = gtk_menu_new();
    for (const auto& hi : items) {
        std::string lbl = platform::WideToUtf8(hi.title.empty() ? hi.url : hi.title);
        if (lbl.size() > 64) lbl = lbl.substr(0, 61) + "...";
        GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
        auto* ctx = new std::pair<std::weak_ptr<IBrowserView>, int>(view, hi.offset);
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<std::weak_ptr<IBrowserView>, int>*>(ud);
            if (auto v = p->first.lock()) v->GoToHistoryOffset(p->second);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<std::weak_ptr<IBrowserView>, int>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    PopupMenuAtChromeRect(menu, chromeCanvas_, &anchorRect, anchorRect.left, anchorRect.bottom, false);
}

void MainWindow::ShowBookmarkPromptPopup(const RECT* anchorRect) {
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!tab || tab->GetUrl().empty() || tab->GetUrl().rfind(L"adenix://", 0) == 0) return;

    bool isIndo = (currentLanguage_ != "en-US");
    std::wstring url = tab->GetUrl();
    std::wstring curTitle = tab->GetTitle().empty() ? url : tab->GetTitle();
    int64_t existingId = 0;
    int64_t existingParent = 0;
    for (const auto& bm : DatabaseManager::Instance().GetAllBookmarks()) {
        if (bm.url == url) {
            existingId = bm.id;
            existingParent = bm.parentId;
            if (!bm.title.empty()) curTitle = bm.title;
            break;
        }
    }
    if (existingId == 0) {
        DatabaseManager::Instance().AddBookmark(curTitle, url, 0);
        RebuildBookmarksBar();
        for (const auto& bm : DatabaseManager::Instance().GetAllBookmarks()) {
            if (bm.url == url) { existingId = bm.id; existingParent = bm.parentId; break; }
        }
    }

    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_size_request(box, 310, -1);

    GtkWidget* hdr = gtk_label_new(isIndo ? "★ Markah Ditambahkan" : "★ Bookmark Added");
    gtk_widget_set_halign(hdr, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);

    GtkWidget* nameEntry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(nameEntry), platform::WideToUtf8(curTitle).c_str());
    gtk_widget_set_hexpand(nameEntry, TRUE);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(isIndo ? "Nama:" : "Name:"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), nameEntry, 1, 0, 1, 1);

    GtkWidget* folderCombo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(folderCombo), "0", isIndo ? "Bilah Markah" : "Bookmarks Bar");
    int activeIdx = 0;
    int idxCounter = 1;
    for (const auto& bm : DatabaseManager::Instance().GetAllBookmarks()) {
        if (bm.url.empty()) {
            std::string idStr = std::to_string(bm.id);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(folderCombo), idStr.c_str(), platform::WideToUtf8(bm.title).c_str());
            if (bm.id == existingParent) activeIdx = idxCounter;
            ++idxCounter;
        }
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(folderCombo), activeIdx);
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new("Folder:"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), folderCombo, 1, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 2);

    GtkWidget* btnRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* removeBtn = gtk_button_new_with_label(isIndo ? "Hapus" : "Remove");
    GtkWidget* doneBtn = gtk_button_new_with_label(isIndo ? "Selesai" : "Done");

    struct BmPopCtx {
        MainWindow* self;
        int64_t bmId;
        std::wstring url;
        GtkWidget* nameEntry;
        GtkWidget* folderCombo;
        GtkWidget* pop;
    };
    auto* ctx = new BmPopCtx{this, existingId, url, nameEntry, folderCombo, pop};
    g_signal_connect(doneBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<BmPopCtx*>(ud);
        std::wstring newTitle = platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(c->nameEntry)));
        const char* fId = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c->folderCombo));
        int64_t parentId = fId ? std::stoll(fId) : 0;
        if (c->bmId > 0) {
            DatabaseManager::Instance().DeleteBookmark(c->bmId);
        }
        DatabaseManager::Instance().AddBookmark(newTitle.empty() ? c->url : newTitle, c->url, parentId);
        c->self->RebuildBookmarksBar();
        gtk_popover_popdown(GTK_POPOVER(c->pop));
    }), ctx);
    g_signal_connect(removeBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<BmPopCtx*>(ud);
        if (c->bmId > 0) DatabaseManager::Instance().DeleteBookmark(c->bmId);
        c->self->RebuildBookmarksBar();
        gtk_popover_popdown(GTK_POPOVER(c->pop));
    }), ctx);
    g_signal_connect_swapped(pop, "destroy", AsGCallback(+[](gpointer ud) {
        delete reinterpret_cast<BmPopCtx*>(ud);
    }), ctx);

    gtk_box_pack_start(GTK_BOX(btnRow), removeBtn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(btnRow), doneBtn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), btnRow, FALSE, FALSE, 2);
    gtk_container_add(GTK_CONTAINER(pop), box);
    PopupPopoverAtChromeRect(pop, anchorRect, GetOmniboxRight() - 82, tabStripHeight_ + 46);
}

void MainWindow::ShowSavePasswordPrompt(const std::wstring& origin, const std::wstring& username, const std::wstring& password) {
    if (origin.empty() || password.empty() || !window_) return;
    // Skip if site is in Never Save list
    for (const auto& nv : DatabaseManager::Instance().GetNeverSaveSites()) {
        if (nv == origin) return;
    }
    // Skip if identical credential already saved
    for (const auto& item : DatabaseManager::Instance().GetSavedPasswords(origin, false)) {
        if (item.origin == origin && item.username == username) {
            if (DatabaseManager::Instance().RevealPassword(item.id) == password) return;
        }
    }

    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_size_request(box, 320, -1);

    GtkWidget* hdr = gtk_label_new(isIndo ? "🔑 Simpan kata sandi ini?" : "🔑 Save this password?");
    gtk_widget_set_halign(hdr, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);

    std::string subStr = platform::WideToUtf8(origin);
    if (!username.empty()) subStr += "\n" + platform::WideToUtf8(username);
    GtkWidget* sub = gtk_label_new(subStr.c_str());
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_widget_set_opacity(sub, 0.78);
    gtk_box_pack_start(GTK_BOX(box), sub, FALSE, FALSE, 0);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* saveBtn = gtk_button_new_with_label(isIndo ? "Simpan" : "Save");
    GtkWidget* neverBtn = gtk_button_new_with_label(isIndo ? "Jangan Pernah" : "Never");
    GtkWidget* closeBtn = gtk_button_new_with_label(isIndo ? "Nanti" : "Not now");

    struct PwPopCtx {
        std::wstring origin;
        std::wstring username;
        std::wstring password;
        GtkWidget* pop;
    };
    auto* ctx = new PwPopCtx{origin, username, password, pop};
    g_signal_connect(saveBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<PwPopCtx*>(ud);
        DatabaseManager::Instance().SavePassword(c->origin, c->username, c->password);
        gtk_popover_popdown(GTK_POPOVER(c->pop));
    }), ctx);
    g_signal_connect(neverBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<PwPopCtx*>(ud);
        DatabaseManager::Instance().AddNeverSaveSite(c->origin);
        gtk_popover_popdown(GTK_POPOVER(c->pop));
    }), ctx);
    g_signal_connect(closeBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        gtk_popover_popdown(GTK_POPOVER(reinterpret_cast<PwPopCtx*>(ud)->pop));
    }), ctx);
    g_signal_connect_swapped(pop, "destroy", AsGCallback(+[](gpointer ud) {
        delete reinterpret_cast<PwPopCtx*>(ud);
    }), ctx);

    gtk_box_pack_start(GTK_BOX(row), saveBtn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), neverBtn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), closeBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 2);
    gtk_container_add(GTK_CONTAINER(pop), box);
    PopupPopoverAtChromeRect(pop, nullptr, GetOmniboxRight() - 90, tabStripHeight_ + 46);
}

void MainWindow::ShowAppMenu(const RECT* anchorRect) {
    GtkWidget* menu = gtk_menu_new();
    auto add = [&](const char* label, std::function<void()> fn) {
        GtkWidget* mi = gtk_menu_item_new_with_label(label);
        auto* fp = new std::function<void()>(std::move(fn));
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            (*reinterpret_cast<std::function<void()>*>(ud))();
        }), fp, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::function<void()>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    };
    auto sep = [&]() { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); };

    bool isIndo = (currentLanguage_ == "id-ID");
    add(LocUtf8("menu_new_tab", isIndo ? "Tab Baru\t\t\tCtrl+T" : "New Tab\t\t\tCtrl+T").c_str(), [this]() { CreateNewTab(L"adenix://newtab", true); });
    add(LocUtf8("menu_new_window", isIndo ? "Jendela Baru\t\tCtrl+N" : "New Window\t\tCtrl+N").c_str(), [this]() { LaunchNewWindow(false, false, false, L"", activeProfileId_); });
    add(LocUtf8("menu_clean_incognito", "Clean Incognito Window\tCtrl+Shift+N").c_str(), [this]() { LaunchNewWindow(true, true, false, L"", activeProfileId_); });
    add(LocUtf8("menu_private_window", "Private Window\t\tCtrl+Shift+P").c_str(), [this]() { LaunchNewWindow(true, false, false, L"", activeProfileId_); });
    add(LocUtf8("menu_tor_window", "New Tor Window\t\tAlt+Shift+N").c_str(), [this]() { LaunchNewWindow(false, false, true, L"", activeProfileId_); });
    sep();
    add("✨ Adenix AI", [this]() { CreateNewTab(L"adenix://ai", true); });
    add(LocUtf8("menu_reader_mode", "📖 Reader Mode\tCtrl+Alt+R").c_str(), [this]() { ToggleReaderMode(); });
    add(LocUtf8("menu_pip_video", "📺 Picture-in-Picture\tCtrl+Shift+M").c_str(), [this]() { TogglePictureInPicture(); });
    add(LocUtf8("menu_qr", "📱 QR Code for This Page").c_str(), [this]() { ShowQrCodeDialog(); });
    add(isIndo ? "📚 Daftar Bacaan\tCtrl+Shift+Y" : "📚 Reading List\tCtrl+Shift+Y", [this]() { ShowReadingListDialog(); });
    add(LocUtf8("cap_menu_bar", "📸 Screen Capture Options...\tCtrl+Shift+S").c_str(), [this]() { ShowFloatingCaptureBar(); });
    add(LocUtf8("cap_menu_full_direct", "📜 Capture Full Page").c_str(), [this]() { CaptureFullPageScreenshot(); });
    add(isIndo ? "📄 Ekspor Halaman ke PDF..." : "📄 Save Page as PDF...", [this]() { ExportCurrentPageToPdf(); });
    add(isIndo ? "📲 Install Situs Sebagai Aplikasi" : "📲 Install Site as App", [this]() { InstallCurrentSiteAsApp(); });
    sep();
    {
        GtkWidget* styleParent = gtk_menu_item_new_with_label(LocUtf8("menu_ui_style", "🎨 UI Layout Style").c_str());
        GtkWidget* styleSub = gtk_menu_new();
        auto addStyle = [&](const char* lbl, UiStyle st) {
            std::string prefix = (uiStyle_ == st) ? "✓ " : "   ";
            GtkWidget* mi = gtk_menu_item_new_with_label((prefix + lbl).c_str());
            auto* ctx = new std::pair<MainWindow*, UiStyle>(this, st);
            g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                auto* p = reinterpret_cast<std::pair<MainWindow*, UiStyle>*>(ud);
                p->first->SetUiStyle(p->second, true);
            }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, UiStyle>*>(ud); },
            static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(styleSub), mi);
        };
        addStyle("Helium Minimal (Default)", UiStyle::Helium);
        addStyle("Chrome Material", UiStyle::Chrome);
        addStyle("Firefox Proton", UiStyle::Firefox);
        addStyle("Edge Fluent", UiStyle::Edge);
        addStyle("Aqua Glass", UiStyle::Safari);
        addStyle("Adenix Signature", UiStyle::Adenix);
        gtk_menu_shell_append(GTK_MENU_SHELL(styleSub), gtk_separator_menu_item_new());
        auto addSubOpt = [&](const char* lbl, std::function<void()> fn) {
            GtkWidget* mi = gtk_menu_item_new_with_label(lbl);
            auto* fp = new std::function<void()>(std::move(fn));
            g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                (*reinterpret_cast<std::function<void()>*>(ud))();
            }), fp, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::function<void()>*>(ud); }, static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(styleSub), mi);
        };
        addSubOpt(((verticalTabsMode_ ? "✓ " : "   ") + LocUtf8("menu_vertical_tabs", "Vertical Tabs")).c_str(), [this]() { ToggleVerticalTabsPane(); });
        addSubOpt(((verticalTabsOnLeft_ ? "✓ " : "   ") + LocUtf8("menu_vertical_tabs_left", "Vertical Tabs on Left")).c_str(), [this]() { SetVerticalTabsOnLeft(!verticalTabsOnLeft_, true); });
        addSubOpt(((compactMode_ ? "✓ " : "   ") + LocUtf8("menu_compact_mode", "Compact Mode")).c_str(), [this]() { SetCompactMode(!compactMode_, true); });
        addSubOpt(((ShouldShowToolbarBadges() ? "✓ " : "   ") + LocUtf8("menu_toolbar_badges", "Quick Toolbar Badges")).c_str(), [this]() {
            toolbarBadgesPref_ = ShouldShowToolbarBadges() ? 0 : 1;
            DatabaseManager::Instance().SetSetting("show_toolbar_badges", toolbarBadgesPref_ == 1 ? "true" : "false");
            LayoutTopChrome();
            QueueChromeRedraw();
        });
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(styleParent), styleSub);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), styleParent);
    }
    sep();
    add(LocUtf8("menu_show_all_history", "🕒 History\t\tCtrl+H").c_str(), [this]() { CreateNewTab(L"adenix://history", true); });
    add(LocUtf8("menu_downloads", "⬇ Downloads\t\tCtrl+J").c_str(), [this]() { CreateNewTab(L"adenix://downloads", true); });
    add(LocUtf8("menu_bookmark_manager", "★ Bookmarks\t\tCtrl+Shift+O").c_str(), [this]() { CreateNewTab(L"adenix://bookmarks", true); });
    add(((bookmarksBarVisible_ ? "✓ " : "   ") + LocUtf8("menu_show_bookmarks_bar", "Bookmarks Bar\tCtrl+Shift+B")).c_str(), [this]() { ToggleBookmarksBar(); });
    add(LocUtf8("menu_passwords", "🔑 Passwords & Autofill").c_str(), [this]() { CreateNewTab(L"adenix://passwords", true); });
    add(LocUtf8("menu_extensions", "🧩 Extensions").c_str(), [this]() { CreateNewTab(L"adenix://extensions", true); });
    add(LocUtf8("menu_manage_profiles", "👤 Manage Profiles").c_str(), [this]() { CreateNewTab(L"adenix://profiles", true); });
    sep();
    add(LocUtf8("menu_find", "🔍 Find in Page\t\tCtrl+F").c_str(), [this]() { ShowFindBar(); });
    add(LocUtf8("menu_print", "🖨 Print\t\t\tCtrl+P").c_str(), [this]() { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->ShowPrintUI(); });
    add(LocUtf8("menu_save_as", "💾 Save Page As...\tCtrl+S").c_str(), [this]() { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->ShowSaveAsUI(); });
    add(LocUtf8("menu_open_file", "📂 Open Local File\tCtrl+O").c_str(), [this]() { PromptOpenLocalFile(); });
    add(LocUtf8("menu_view_source", "</> View Page Source\tCtrl+U").c_str(), [this]() { ViewCurrentPageSource(); });
    sep();
    add(LocUtf8("menu_devtools", "🛠 DevTools Inspector\tF12").c_str(), [this]() { auto t = tabManager_->GetActiveTab(); if (t && t->GetBrowserView()) t->GetBrowserView()->OpenDevTools(); });
    add(LocUtf8("menu_task_manager", "📊 Task Manager\tShift+Esc").c_str(), [this]() { ShowTaskManagerDialog(); });
    add(LocUtf8("menu_launch_nexafetch", "⚡ Open NexaFetch").c_str(), [this]() { LaunchNexaFetchApp(); });
    sep();
    add(currentTheme_ == AppTheme::Dark ? LocUtf8("menu_light_mode", "☀ Light Mode").c_str() : LocUtf8("menu_dark_mode", "🌙 Dark Mode").c_str(),
        [this]() { ToggleTheme(); });
    {
        GtkWidget* langParent = gtk_menu_item_new_with_label("🌐 Language / Bahasa");
        GtkWidget* langSub = gtk_menu_new();
        auto addSub = [&](const char* lbl, const std::string& code) {
            std::string fullLbl = (currentLanguage_ == code ? "✓ " : "   ") + std::string(lbl);
            GtkWidget* mi = gtk_menu_item_new_with_label(fullLbl.c_str());
            auto* ctx = new std::pair<MainWindow*, std::string>(this, code);
            g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                auto* p = reinterpret_cast<std::pair<MainWindow*, std::string>*>(ud);
                p->first->SetLanguage(p->second);
            }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, std::string>*>(ud); },
            static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(langSub), mi);
        };
        addSub("Bahasa Indonesia (id-ID)", "id-ID");
        addSub("English (en-US)", "en-US");
        addSub("Bahasa Melayu (ms-MY)", "ms-MY");
        addSub("Español (es-ES)", "es-ES");
        addSub("Português (pt-BR)", "pt-BR");
        addSub("简体中文 (zh-CN)", "zh-CN");
        addSub("日本語 (ja-JP)", "ja-JP");
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(langParent), langSub);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), langParent);
    }
    add(LocUtf8("settings", "⚙ Settings").c_str(), [this]() { CreateNewTab(L"adenix://settings", true); });
    add(("📖 " + LocUtf8("menu_help_docs", "Help & Keyboard Shortcuts\tF1")).c_str(), [this]() { OpenHelpPage(); });
    add(LocUtf8("menu_check_updates", "🔄 Check for Updates").c_str(), [this]() { CheckForUpdates(true); });
    add(LocUtf8("menu_about", "ℹ About Adenix Browser").c_str(), [this]() { ShowAboutDialog(); });
    sep();
    add(LocUtf8("menu_exit", "🚪 Exit\t\t\tCtrl+Q").c_str(), [this]() { CloseWindow(); });

    PopupMenuAtChromeRect(menu, chromeCanvas_, anchorRect, clientWidth_ - 42, tabStripHeight_ + toolbarHeight_, true);
}

void MainWindow::ShowSiteInfoPopup(const RECT* anchorRect) {
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    std::wstring url = tab ? tab->GetUrl() : L"";
    std::wstring host = GetHostFromUrl(url);

    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_size_request(box, 290, -1);

    bool isIndo = (currentLanguage_ != "en-US");
    bool secure = (url.rfind(L"https://", 0) == 0 || url.rfind(L"adenix://", 0) == 0);
    GtkWidget* hdr = gtk_label_new(secure
        ? (isIndo ? "🔒 Koneksi Aman" : "🔒 Connection is Secure")
        : (isIndo ? "⚠ Koneksi Tidak Terenkripsi" : "⚠ Connection Not Encrypted"));
    gtk_widget_set_halign(hdr, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);

    GtkWidget* hostLbl = gtk_label_new(platform::WideToUtf8(host.empty() ? url : host).c_str());
    gtk_widget_set_halign(hostLbl, GTK_ALIGN_START);
    gtk_widget_set_opacity(hostLbl, 0.72);
    gtk_box_pack_start(GTK_BOX(box), hostLbl, FALSE, FALSE, 0);

    GtkWidget* shieldToggle = gtk_check_button_new_with_label(isIndo ? "Adenix Shields Aktif" : "Adenix Shields Active");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(shieldToggle), shieldsUp_);
    g_signal_connect(shieldToggle, "toggled", AsGCallback(+[](GtkToggleButton*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->ToggleShields();
    }), this);
    gtk_box_pack_start(GTK_BOX(box), shieldToggle, FALSE, FALSE, 0);

    if (!host.empty()) {
        GtkWidget* clearBtn = gtk_button_new_with_label(isIndo ? "🍪 Bersihkan Cookie & Data Situs Ini" : "🍪 Clear Cookies & Site Data");
        auto* ctx = new std::tuple<MainWindow*, std::wstring, GtkWidget*>(this, host, pop);
        g_signal_connect_data(clearBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
            auto* c = reinterpret_cast<std::tuple<MainWindow*, std::wstring, GtkWidget*>*>(ud);
            auto t = std::get<0>(*c)->tabManager_->GetActiveTab();
            if (t && t->GetBrowserView()) {
                t->GetBrowserView()->ClearCookiesForHost(std::get<1>(*c), nullptr);
                t->GetBrowserView()->Reload();
            }
            gtk_popover_popdown(GTK_POPOVER(std::get<2>(*c)));
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, std::wstring, GtkWidget*>*>(ud); },
        static_cast<GConnectFlags>(0));
        gtk_box_pack_start(GTK_BOX(box), clearBtn, FALSE, FALSE, 0);
    }

    gtk_container_add(GTK_CONTAINER(pop), box);
    PopupPopoverAtChromeRect(pop, anchorRect, 180, tabStripHeight_ + 46);
}

void MainWindow::ShowZoomPopup(const RECT* anchorRect) {
    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 10);   gtk_widget_set_margin_bottom(box, 10);

    GtkWidget* minusBtn = gtk_button_new_with_label(" − ");
    GtkWidget* pctLbl = gtk_label_new((std::to_string(GetCurrentZoomPercent()) + "%").c_str());
    GtkWidget* plusBtn = gtk_button_new_with_label(" + ");
    GtkWidget* resetBtn = gtk_button_new_with_label("Reset");

    auto* zCtx = new std::pair<MainWindow*, GtkWidget*>(this, pctLbl);
    g_signal_connect(minusBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* p = reinterpret_cast<std::pair<MainWindow*, GtkWidget*>*>(ud);
        p->first->ZoomOut();
        gtk_label_set_text(GTK_LABEL(p->second), (std::to_string(p->first->GetCurrentZoomPercent()) + "%").c_str());
    }), zCtx);
    g_signal_connect(plusBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* p = reinterpret_cast<std::pair<MainWindow*, GtkWidget*>*>(ud);
        p->first->ZoomIn();
        gtk_label_set_text(GTK_LABEL(p->second), (std::to_string(p->first->GetCurrentZoomPercent()) + "%").c_str());
    }), zCtx);
    g_signal_connect(resetBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* p = reinterpret_cast<std::pair<MainWindow*, GtkWidget*>*>(ud);
        p->first->ResetZoom();
        gtk_label_set_text(GTK_LABEL(p->second), "100%");
    }), zCtx);
    g_signal_connect_swapped(pop, "destroy", AsGCallback(+[](gpointer ud) {
        delete reinterpret_cast<std::pair<MainWindow*, GtkWidget*>*>(ud);
    }), zCtx);

    gtk_box_pack_start(GTK_BOX(box), minusBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), pctLbl, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), plusBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), resetBtn, FALSE, FALSE, 4);
    gtk_container_add(GTK_CONTAINER(pop), box);
    PopupPopoverAtChromeRect(pop, anchorRect, GetOmniboxRight() - 160, tabStripHeight_ + 46);
}

void MainWindow::ShowTranslatePopup(const RECT* anchorRect) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_size_request(box, 260, -1);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(isIndo ? "🌐 Adenix Terjemahan Halaman" : "🌐 Adenix Page Translate"), FALSE, FALSE, 0);

    GtkWidget* combo = gtk_combo_box_text_new();
    const std::pair<const char*, const char*> langs[] = {
        {"id", "Bahasa Indonesia"}, {"en", "English"}, {"ja", "日本語"}, {"ko", "한국어"},
        {"zh-CN", "中文"}, {"ar", "العربية"}, {"es", "Español"}, {"fr", "Français"}, {"de", "Deutsch"}, {"ru", "Русский"}
    };
    std::string curLang = platform::WideToUtf8(currentTranslateTargetLang_);
    int activeIdx = 0;
    for (int i = 0; i < 10; ++i) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), langs[i].first, langs[i].second);
        if (curLang == langs[i].first) activeIdx = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), activeIdx);
    gtk_box_pack_start(GTK_BOX(box), combo, FALSE, FALSE, 0);

    GtkWidget* autoChk = gtk_check_button_new_with_label(isIndo ? "Terjemahkan otomatis" : "Always translate");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(autoChk), autoTranslateEnabled_);
    g_signal_connect(autoChk, "toggled", AsGCallback(+[](GtkToggleButton* tb, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        self->autoTranslateEnabled_ = gtk_toggle_button_get_active(tb) != FALSE;
        DatabaseManager::Instance().SetSetting("translate_auto", self->autoTranslateEnabled_ ? "true" : "false");
    }), this);
    gtk_box_pack_start(GTK_BOX(box), autoChk, FALSE, FALSE, 0);

    GtkWidget* btnRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* trBtn = gtk_button_new_with_label(isIndo ? "Terjemahkan" : "Translate");
    GtkWidget* origBtn = gtk_button_new_with_label(isIndo ? "Asli" : "Original");
    auto* ctx = new std::tuple<MainWindow*, GtkWidget*, GtkWidget*>(this, combo, pop);
    g_signal_connect(trBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<std::tuple<MainWindow*, GtkWidget*, GtkWidget*>*>(ud);
        const char* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(std::get<1>(*c)));
        DatabaseManager::Instance().SetSetting("translate_target_lang", id ? id : "id");
        std::get<0>(*c)->TranslateCurrentPage(id ? platform::Utf8ToWide(id) : L"id");
        gtk_popover_popdown(GTK_POPOVER(std::get<2>(*c)));
    }), ctx);
    g_signal_connect(origBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<std::tuple<MainWindow*, GtkWidget*, GtkWidget*>*>(ud);
        std::get<0>(*c)->RestoreOriginalPage();
        gtk_popover_popdown(GTK_POPOVER(std::get<2>(*c)));
    }), ctx);
    g_signal_connect_swapped(pop, "destroy", AsGCallback(+[](gpointer ud) {
        delete reinterpret_cast<std::tuple<MainWindow*, GtkWidget*, GtkWidget*>*>(ud);
    }), ctx);
    gtk_box_pack_start(GTK_BOX(btnRow), trBtn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(btnRow), origBtn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), btnRow, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(pop), box);
    PopupPopoverAtChromeRect(pop, anchorRect, GetOmniboxRight() - 115, tabStripHeight_ + 46);
}

void MainWindow::ShowDownloadsPopup(const RECT* anchorRect) {
    hasUnseenCompletedDownload_ = false;
    QueueChromeRedraw();

    // Use the exact same sleek HTML/CSS downloads_popup.html as Windows inside a rounded GtkPopover!
    if (engineAdapter_) {
        GtkWidget* pop = gtk_popover_new(chromeCanvas_);
        GtkWidget* container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_size_request(container, 390, 420);
        gtk_container_add(GTK_CONTAINER(pop), container);

        bool hasAnchor = (anchorRect != nullptr);
        RECT anchorCopy = hasAnchor ? *anchorRect : RECT{0, 0, 0, 0};
        auto alive = aliveFlag_;

        bool isDarkPop = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_);
        std::wstring popUrl = L"adenix://downloads_popup?dark=" + std::wstring(isDarkPop ? L"true" : L"false") +
                                L"&lang=" + platform::Utf8ToWide(currentLanguage_);
        engineAdapter_->CreateBrowserView(
            window_, userDataDir_, popUrl,
            [this, alive, container, pop, hasAnchor, anchorCopy](std::shared_ptr<IBrowserView> view) {
                if (!*alive || !view) return;
                activeDownloadsPopupView_ = view;
                activeDownloadsPopover_ = pop;
                view->SetTheme(currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_);
                view->SetOnWebMessageReceived([this, alive, view, pop](const std::wstring& msg) {
                    if (!*alive) return;
                    if (msg.find(L"\"closeDownloadsPopup\"") != std::wstring::npos) {
                        gtk_popover_popdown(GTK_POPOVER(pop));
                        return;
                    }
                    HandleWebMessage(msg, view);
                });
                GtkWidget* wv = GTK_WIDGET(view->GetNativeWebViewHandle());
                gtk_box_pack_start(GTK_BOX(container), wv, TRUE, TRUE, 0);
                PopupPopoverAtChromeRect(pop, hasAnchor ? &anchorCopy : nullptr, clientWidth_ - 170, tabStripHeight_ + 44);
                struct PopCleanup {
                    MainWindow* self;
                    std::shared_ptr<std::atomic<bool>> alive;
                    std::shared_ptr<IBrowserView> view;
                };
                auto* holder = new PopCleanup{this, alive, view};
                g_signal_connect_data(pop, "closed", AsGCallback(+[](GtkPopover*, gpointer ud) {
                    auto* h = reinterpret_cast<PopCleanup*>(ud);
                    if (*h->alive) {
                        h->self->activeDownloadsPopupView_.reset();
                        h->self->activeDownloadsPopover_ = nullptr;
                        if (h->self->downloadsAutoCloseTimerId_ > 0) {
                            g_source_remove(h->self->downloadsAutoCloseTimerId_);
                            h->self->downloadsAutoCloseTimerId_ = 0;
                        }
                    }
                    if (h->view) h->view->Close();
                }), holder, [](gpointer ud, GClosure*) { delete reinterpret_cast<PopCleanup*>(ud); },
                static_cast<GConnectFlags>(0));
            }, false, false, L"");
        return;
    }
}

void MainWindow::ShowExtensionsMenu(const RECT* anchorRect) {
    if (!engineAdapter_) return;
    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(container, 340, 440);
    gtk_container_add(GTK_CONTAINER(pop), container);

    bool hasAnchor = (anchorRect != nullptr);
    RECT anchorCopy = hasAnchor ? *anchorRect : RECT{0, 0, 0, 0};
    auto alive = aliveFlag_;

    engineAdapter_->CreateBrowserView(
        window_, userDataDir_, L"adenix://extensions_menu",
        [this, alive, container, pop, hasAnchor, anchorCopy](std::shared_ptr<IBrowserView> view) {
            if (!*alive || !view) return;
            view->SetTheme(currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_);
            view->SetOnWebMessageReceived([this, alive, view, pop](const std::wstring& msg) {
                if (!*alive) return;
                if (msg.find(L"\"closeExtensionsMenu\"") != std::wstring::npos ||
                    msg.find(L"\"openExtensionsPage\"") != std::wstring::npos ||
                    msg.find(L"\"openWebStore\"") != std::wstring::npos ||
                    msg.find(L"\"launchExtensionAction\"") != std::wstring::npos) {
                    gtk_popover_popdown(GTK_POPOVER(pop));
                }
                HandleWebMessage(msg, view);
            });
            GtkWidget* wv = GTK_WIDGET(view->GetNativeWebViewHandle());
            gtk_box_pack_start(GTK_BOX(container), wv, TRUE, TRUE, 0);
            PopupPopoverAtChromeRect(pop, hasAnchor ? &anchorCopy : nullptr, clientWidth_ - 206, tabStripHeight_ + 44);
            auto* holder = new std::shared_ptr<IBrowserView>(view);
            g_signal_connect_data(pop, "closed", AsGCallback(+[](GtkPopover*, gpointer ud) {
                auto* h = reinterpret_cast<std::shared_ptr<IBrowserView>*>(ud);
                if (*h) (*h)->Close();
            }), holder, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::shared_ptr<IBrowserView>*>(ud); },
            static_cast<GConnectFlags>(0));
        }, false, false, L"");
}

void MainWindow::ShowExtensionPopup(const std::wstring&, const std::wstring& popupUrl, const RECT* anchorRect) {
    if (popupUrl.empty() || !engineAdapter_) return;
    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(container, 360, 420);
    gtk_container_add(GTK_CONTAINER(pop), container);

    bool hasAnchor = (anchorRect != nullptr);
    RECT anchorCopy = hasAnchor ? *anchorRect : RECT{0, 0, 0, 0};
    auto alive = aliveFlag_;

    engineAdapter_->CreateBrowserView(
        window_, userDataDir_, popupUrl,
        [this, alive, container, pop, hasAnchor, anchorCopy](std::shared_ptr<IBrowserView> view) {
            if (!*alive || !view) return;
            view->SetOnWebMessageReceived([this, alive, view](const std::wstring& msg) {
                if (*alive) HandleWebMessage(msg, view);
            });
            GtkWidget* wv = GTK_WIDGET(view->GetNativeWebViewHandle());
            gtk_box_pack_start(GTK_BOX(container), wv, TRUE, TRUE, 0);
            PopupPopoverAtChromeRect(pop, hasAnchor ? &anchorCopy : nullptr, clientWidth_ - 206, tabStripHeight_ + 44);
            auto* holder = new std::shared_ptr<IBrowserView>(view);
            g_signal_connect_data(pop, "closed", AsGCallback(+[](GtkPopover*, gpointer ud) {
                auto* h = reinterpret_cast<std::shared_ptr<IBrowserView>*>(ud);
                if (*h) (*h)->Close();
            }), holder, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::shared_ptr<IBrowserView>*>(ud); },
            static_cast<GConnectFlags>(0));
        }, false, false, L"");
}

void MainWindow::ShowDnsVpnPopup(const RECT* anchorRect) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* pop = gtk_popover_new(chromeCanvas_);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_size_request(box, 330, -1);

    GtkWidget* titleLbl = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(titleLbl),
        isIndo ? "<b>🛡️ Adenix Secure DNS</b>\n<small>Protokol Enkripsi DoH &amp; Anti-DPI SNI</small>"
               : "<b>🛡️ Adenix Secure DNS</b>\n<small>Encrypted DoH &amp; Anti-DPI SNI Protocol</small>");
    gtk_widget_set_halign(titleLbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), titleLbl, FALSE, FALSE, 0);

    GtkWidget* statusRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* statusLbl = gtk_label_new(nullptr);
    auto refreshStatusText = [&](GtkWidget* lbl, bool on) {
        gtk_label_set_markup(GTK_LABEL(lbl),
            on ? (isIndo ? "<span foreground='#34d399'><b>● DoH &amp; Anti-DPI Aktif</b></span>\n<small>DNS terenkripsi, anti blokir ISP.</small>"
                         : "<span foreground='#34d399'><b>● DoH &amp; Anti-DPI Active</b></span>\n<small>Encrypted DNS, bypasses ISP DNS blocks.</small>")
               : (isIndo ? "<span foreground='#f87171'><b>○ DNS Standar (Nonaktif)</b></span>\n<small>Menggunakan DNS bawaan sistem.</small>"
                         : "<span foreground='#f87171'><b>○ Standard DNS (Off)</b></span>\n<small>Using system default DNS.</small>"));
    };
    refreshStatusText(statusLbl, secureDnsEnabled_);
    gtk_widget_set_halign(statusLbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(statusRow), statusLbl, TRUE, TRUE, 0);

    GtkWidget* toggleBtn = gtk_button_new_with_label(
        secureDnsEnabled_ ? (isIndo ? "Matikan" : "Turn Off") : (isIndo ? "Aktifkan" : "Turn On"));
    auto* tCtx = new std::tuple<MainWindow*, GtkWidget*, GtkWidget*, bool>(this, statusLbl, toggleBtn, isIndo);
    g_signal_connect_data(toggleBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* c = reinterpret_cast<std::tuple<MainWindow*, GtkWidget*, GtkWidget*, bool>*>(ud);
        MainWindow* self = std::get<0>(*c);
        bool indo = std::get<3>(*c);
        self->secureDnsEnabled_ = !self->secureDnsEnabled_;
        DatabaseManager::Instance().SetSetting("secure_dns_enabled", self->secureDnsEnabled_ ? "true" : "false");
        self->ApplyNetworkRoutingState();
        self->QueueChromeRedraw();
        gtk_button_set_label(GTK_BUTTON(std::get<2>(*c)),
            self->secureDnsEnabled_ ? (indo ? "Matikan" : "Turn Off") : (indo ? "Aktifkan" : "Turn On"));
        gtk_label_set_markup(GTK_LABEL(std::get<1>(*c)),
            self->secureDnsEnabled_
                ? (indo ? "<span foreground='#34d399'><b>● DoH &amp; Anti-DPI Aktif</b></span>\n<small>DNS terenkripsi, anti blokir ISP.</small>"
                        : "<span foreground='#34d399'><b>● DoH &amp; Anti-DPI Active</b></span>\n<small>Encrypted DNS, bypasses ISP DNS blocks.</small>")
                : (indo ? "<span foreground='#f87171'><b>○ DNS Standar (Nonaktif)</b></span>\n<small>Menggunakan DNS bawaan sistem.</small>"
                        : "<span foreground='#f87171'><b>○ Standard DNS (Off)</b></span>\n<small>Using system default DNS.</small>"));
    }), tCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, GtkWidget*, GtkWidget*, bool>*>(ud); },
    static_cast<GConnectFlags>(0));
    gtk_box_pack_end(GTK_BOX(statusRow), toggleBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), statusRow, FALSE, FALSE, 2);

    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
    GtkWidget* secLbl = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(secLbl), isIndo ? "<small><b>PILIH RESOLVER ENCRYPTED (DOH)</b></small>" : "<small><b>SELECT ENCRYPTED RESOLVER (DOH)</b></small>");
    gtk_widget_set_halign(secLbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), secLbl, FALSE, FALSE, 0);

    struct ProviderMeta { const char* name; const char* meta; };
    const ProviderMeta providers[4] = {
        {"Cloudflare DNS (1.1.1.1)", isIndo ? "⚡ 11ms · Privasi Maksimal & Tanpa Log" : "⚡ 11ms · Max Privacy & No Logs"},
        {"Google Public DNS (8.8.8.8)", isIndo ? "⚡ 14ms · Anycast Global Ultra Stabil" : "⚡ 14ms · Global Ultra-Stable Anycast"},
        {"AdGuard DNS (94.140.14.14)", isIndo ? "🛡️ Filter · Blokir Iklan & Tracker" : "🛡️ Filter · Built-in Ad & Tracker Blocking"},
        {"Quad9 Security (9.9.9.9)", isIndo ? "🔒 Aman · Blokir Phishing & Malware" : "🔒 Secure · Blocks Phishing & Malware"}
    };
    int curProv = std::clamp(currentDnsProvider_, 0, 3);
    for (int i = 0; i < 4; ++i) {
        std::string lbl = std::string(i == curProv ? "✓ " : "   ") + providers[i].name + "\n   " + providers[i].meta;
        GtkWidget* pBtn = gtk_button_new_with_label(lbl.c_str());
        if (GtkWidget* child = gtk_bin_get_child(GTK_BIN(pBtn))) {
            gtk_widget_set_halign(child, GTK_ALIGN_START);
        }
        auto* pCtx = new std::tuple<MainWindow*, int, GtkWidget*>(this, i, pop);
        g_signal_connect_data(pBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
            auto* c = reinterpret_cast<std::tuple<MainWindow*, int, GtkWidget*>*>(ud);
            MainWindow* self = std::get<0>(*c);
            self->currentDnsProvider_ = std::get<1>(*c);
            self->secureDnsEnabled_ = true;
            DatabaseManager::Instance().SetSetting("dns_provider", std::to_string(self->currentDnsProvider_));
            DatabaseManager::Instance().SetSetting("secure_dns_enabled", "true");
            self->ApplyNetworkRoutingState();
            self->QueueChromeRedraw();
            gtk_popover_popdown(GTK_POPOVER(std::get<2>(*c)));
        }), pCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, int, GtkWidget*>*>(ud); },
        static_cast<GConnectFlags>(0));
        gtk_box_pack_start(GTK_BOX(box), pBtn, FALSE, FALSE, 0);
    }

    GtkWidget* badgeLbl = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(badgeLbl), "<small><span foreground='#38bdf8'>🔒 DoH 443</span>   <span foreground='#a855f7'>⚡ Anti-DPI SNI</span></small>");
    gtk_widget_set_halign(badgeLbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), badgeLbl, FALSE, FALSE, 2);

    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
    bool vpnConn = (VpnManager::Instance().GetState() == VpnConnectionState::Connected);
    GtkWidget* vpnToggleBtn = gtk_button_new_with_label(
        vpnConn ? (isIndo ? "Putuskan Adenix VPN" : "Disconnect Adenix VPN")
                : (isIndo ? "Hubungkan Adenix VPN (SG-01)" : "Connect Adenix VPN (SG-01)"));
    auto* vCtx = new std::pair<MainWindow*, GtkWidget*>(this, pop);
    g_signal_connect_data(vpnToggleBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
        auto* p = reinterpret_cast<std::pair<MainWindow*, GtkWidget*>*>(ud);
        auto& vm = VpnManager::Instance();
        if (vm.GetState() == VpnConnectionState::Connected) vm.Disconnect();
        else vm.Connect("sg-01");
        p->first->QueueChromeRedraw();
        gtk_popover_popdown(GTK_POPOVER(p->second));
    }), vCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, GtkWidget*>*>(ud); },
    static_cast<GConnectFlags>(0));
    gtk_box_pack_start(GTK_BOX(box), vpnToggleBtn, FALSE, FALSE, 2);

    gtk_container_add(GTK_CONTAINER(pop), box);
    PopupPopoverAtChromeRect(pop, anchorRect, clientWidth_ - 380, tabStripHeight_ + 44);
}

void MainWindow::ShowLocationMenu(const RECT* anchorRect) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* menu = gtk_menu_new();
    for (const auto& gp : TorManager::GetGeoProfiles()) {
        std::string label = (gp.code == activeGeoCountry_ ? "✓ " : "   ") + platform::WideToUtf8(gp.displayName);
        GtkWidget* mi = gtk_menu_item_new_with_label(label.c_str());
        auto* ctx = new std::pair<MainWindow*, std::string>(this, gp.code);
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<MainWindow*, std::string>*>(ud);
            p->first->SwitchTabGeoCountry(p->first->tabManager_->GetActiveTab(), p->second);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, std::string>*>(ud); },
        static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }

    auto activeTab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    std::wstring host = activeTab ? GetOriginKeyFromUrl(activeTab->GetUrl()) : L"";
    if (!host.empty()) {
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        std::string existingRule = LookupGeoSiteRule(host);
        std::string hostUtf8 = platform::WideToUtf8(host);
        if (activeGeoCountry_ != "direct") {
            std::string saveLbl = (isIndo ? "📌 Ingat lokasi ini untuk " : "📌 Remember for ") + hostUtf8;
            GtkWidget* saveMi = gtk_menu_item_new_with_label(saveLbl.c_str());
            auto* sCtx = new std::tuple<MainWindow*, std::wstring, std::string>(this, host, activeGeoCountry_);
            g_signal_connect_data(saveMi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                auto* c = reinterpret_cast<std::tuple<MainWindow*, std::wstring, std::string>*>(ud);
                std::get<0>(*c)->SaveGeoSiteRule(std::get<1>(*c), std::get<2>(*c));
            }), sCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, std::wstring, std::string>*>(ud); },
            static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), saveMi);
        }
        if (!existingRule.empty()) {
            std::string clrLbl = (isIndo ? "✕ Hapus aturan lokasi " : "✕ Clear location rule for ") + hostUtf8;
            GtkWidget* clrMi = gtk_menu_item_new_with_label(clrLbl.c_str());
            auto* cCtx = new std::pair<MainWindow*, std::wstring>(this, host);
            g_signal_connect_data(clrMi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                auto* p = reinterpret_cast<std::pair<MainWindow*, std::wstring>*>(ud);
                p->first->RemoveGeoSiteRule(p->second);
            }), cCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, std::wstring>*>(ud); },
            static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), clrMi);
        }
    }
    PopupMenuAtChromeRect(menu, chromeCanvas_, anchorRect, clientWidth_ - 470, tabStripHeight_ + 44, true);
}

void MainWindow::ShowViewportMenu(const RECT* anchorRect) {
    GtkWidget* menu = gtk_menu_new();
    for (int i = 0; i < static_cast<int>(sizeof(kViewportPresets) / sizeof(kViewportPresets[0])); ++i) {
        std::string lbl = kViewportPresets[i].name;
        if (kViewportPresets[i].width > 0) lbl += " (" + std::to_string(kViewportPresets[i].width) + "×" + std::to_string(kViewportPresets[i].height) + ")";
        GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
        auto* ctx = new std::pair<MainWindow*, int>(this, i);
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<MainWindow*, int>*>(ud);
            p->first->ApplyViewportPreset(p->second);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, int>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* shotMi = gtk_menu_item_new_with_label(isIndo ? "📸 Ambil Screenshot PNG" : "📸 Capture PNG Screenshot");
    g_signal_connect(shotMi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->CaptureFullPageScreenshot();
    }), this);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), shotMi);
    PopupMenuAtChromeRect(menu, chromeCanvas_, anchorRect, clientWidth_ - 278, tabStripHeight_ + 44, true);
}

void MainWindow::ShowUserAgentMenu(const RECT* anchorRect) {
    GtkWidget* menu = gtk_menu_new();
    auto active = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    int curIdx = active ? active->GetUaProfileIndex() : 0;
    for (int i = 0; i < static_cast<int>(sizeof(kUaProfiles) / sizeof(kUaProfiles[0])); ++i) {
        std::string lbl = (i == curIdx ? "✓ " : "   ") + std::string(kUaProfiles[i].label);
        GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
        auto* ctx = new std::pair<MainWindow*, int>(this, i);
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<MainWindow*, int>*>(ud);
            p->first->SetUserAgentProfile(p->second);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, int>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    PopupMenuAtChromeRect(menu, chromeCanvas_, anchorRect, clientWidth_ - 314, tabStripHeight_ + 44, true);
}

void MainWindow::ShowProfileMenu(const RECT* anchorRect) {
    GtkWidget* menu = gtk_menu_new();
    if (ProfileManager::Instance().IsInitialized()) {
        for (const auto& p : ProfileManager::Instance().GetProfiles()) {
            std::string lbl = (p.id == activeProfileId_ ? "✓ " : "   ") + platform::WideToUtf8(p.name) + (p.isLocked ? " 🔒" : "");
            GtkWidget* mi = gtk_menu_item_new_with_label(lbl.c_str());
            auto* ctx = new std::pair<MainWindow*, std::string>(this, p.id);
            g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                auto* d = reinterpret_cast<std::pair<MainWindow*, std::string>*>(ud);
                d->first->LaunchProfileWindow(d->second);
            }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, std::string>*>(ud); }, static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
        }
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* scMi = gtk_menu_item_new_with_label(isIndo ? "🖥 Buat Shortcut Desktop untuk Profil Ini" : "🖥 Create Desktop Shortcut for This Profile");
    g_signal_connect(scMi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        bool indo = (self->currentLanguage_ != "en-US");
        std::filesystem::path out;
        if (self->CreateDesktopShortcutForProfile(self->activeProfileId_, &out)) {
            GtkWidget* msg = gtk_message_dialog_new(GTK_WINDOW(self->window_), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
                                                    GTK_BUTTONS_OK, indo ? "Shortcut desktop dibuat:\n%s" : "Desktop shortcut created:\n%s", out.c_str());
            gtk_dialog_run(GTK_DIALOG(msg));
            gtk_widget_destroy(msg);
        }
    }), this);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), scMi);
    GtkWidget* manageMi = gtk_menu_item_new_with_label(isIndo ? "⚙ Kelola Semua Profil" : "⚙ Manage All Profiles");
    g_signal_connect(manageMi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
        reinterpret_cast<MainWindow*>(ud)->CreateNewTab(L"adenix://profiles", true);
    }), this);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), manageMi);
    PopupMenuAtChromeRect(menu, chromeCanvas_, anchorRect, clientWidth_ - 62, tabStripHeight_ + 44, true);
}

void MainWindow::ShowBookmarkFolderMenu(int64_t folderId, const RECT& anchorRect) {
    GtkWidget* menu = gtk_menu_new();
    auto items = DatabaseManager::Instance().GetBookmarks(folderId);
    if (items.empty()) {
        bool isIndo = (currentLanguage_ != "en-US");
        GtkWidget* mi = gtk_menu_item_new_with_label(isIndo ? "(Folder kosong)" : "(Empty folder)");
        gtk_widget_set_sensitive(mi, FALSE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    } else {
        for (const auto& item : items) {
            GtkWidget* mi = gtk_menu_item_new_with_label(platform::WideToUtf8(item.title).c_str());
            auto* ctx = new std::pair<MainWindow*, std::wstring>(this, item.url);
            g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
                auto* p = reinterpret_cast<std::pair<MainWindow*, std::wstring>*>(ud);
                if (!p->second.empty()) p->first->NavigateCurrentTab(p->second);
            }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, std::wstring>*>(ud); }, static_cast<GConnectFlags>(0));
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
        }
    }
    PopupMenuAtChromeRect(menu, chromeCanvas_, &anchorRect, anchorRect.left, anchorRect.bottom, false);
}

void MainWindow::ShowBookmarkOverflowMenu(const RECT& anchorRect) {
    if (!hasBookmarkOverflow_ || firstBookmarkOverflowIndex_ < 0) return;
    GtkWidget* menu = gtk_menu_new();
    for (size_t i = static_cast<size_t>(firstBookmarkOverflowIndex_); i < bookmarkBarItems_.size(); ++i) {
        const auto& item = bookmarkBarItems_[i];
        GtkWidget* mi = gtk_menu_item_new_with_label(platform::WideToUtf8(item.title).c_str());
        auto* ctx = new std::pair<MainWindow*, std::wstring>(this, item.url);
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<MainWindow*, std::wstring>*>(ud);
            if (!p->second.empty()) p->first->NavigateCurrentTab(p->second);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, std::wstring>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    PopupMenuAtChromeRect(menu, chromeCanvas_, &anchorRect, anchorRect.right, anchorRect.bottom, true);
}

void MainWindow::ShowBookmarkItemContextMenu(int64_t bmId, const std::wstring& title, const std::wstring& url,
                                             bool isFolder, const RECT& anchorRect) {
    GtkWidget* menu = gtk_menu_new();
    auto add = [&](const char* label, std::function<void()> fn) {
        GtkWidget* mi = gtk_menu_item_new_with_label(label);
        auto* fp = new std::function<void()>(std::move(fn));
        g_signal_connect_data(mi, "activate", AsGCallback(+[](GtkMenuItem*, gpointer ud) {
            (*reinterpret_cast<std::function<void()>*>(ud))();
        }), fp, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::function<void()>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    };
    bool isIndo = (currentLanguage_ != "en-US");
    if (bmId > 0) {
        if (!isFolder) add(isIndo ? "Buka di Tab Baru" : "Open in New Tab", [this, url, title]() { CreateNewTab(url, false, title); });
        add("Edit...", [this, bmId, title, url, isFolder]() {
            std::wstring t = title, u = url;
            if (ShowBookmarkEditDialog(isFolder, true, t, u)) {
                DatabaseManager::Instance().UpdateBookmark(bmId, t, isFolder ? L"" : u);
                RebuildBookmarksBar();
            }
        });
        add(isIndo ? "Hapus" : "Delete", [this, bmId]() { DatabaseManager::Instance().DeleteBookmark(bmId); RebuildBookmarksBar(); });
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    }
    add(isIndo ? "Tambah Folder Baru..." : "Add New Folder...", [this, isIndo]() {
        std::wstring t = isIndo ? L"Folder Baru" : L"New Folder", u;
        if (ShowBookmarkEditDialog(true, false, t, u)) { DatabaseManager::Instance().AddBookmark(t, L"", 0); RebuildBookmarksBar(); }
    });
    add(isIndo ? "Sembunyikan Bilah Markah" : "Hide Bookmarks Bar", [this]() { SetBookmarksBarVisible(false); });
    PopupMenuAtChromeRect(menu, chromeCanvas_, &anchorRect, anchorRect.left, anchorRect.bottom, false);
}

// ---------- DIALOGS ----------

bool MainWindow::ShowBookmarkEditDialog(bool isFolder, bool isEdit, std::wstring& ioTitle, std::wstring& ioUrl) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        isEdit ? (isIndo ? "Edit Markah" : "Edit Bookmark")
               : (isFolder ? (isIndo ? "Folder Baru" : "New Folder") : (isIndo ? "Tambah Markah" : "Add Bookmark")),
        GTK_WINDOW(window_), GTK_DIALOG_MODAL,
        isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL, isIndo ? "_Simpan" : "_Save", GTK_RESPONSE_OK, nullptr);
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8); gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_margin_start(grid, 14); gtk_widget_set_margin_end(grid, 14);
    gtk_widget_set_margin_top(grid, 12);   gtk_widget_set_margin_bottom(grid, 12);
    GtkWidget* titleEntry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(titleEntry), platform::WideToUtf8(ioTitle).c_str());
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(isIndo ? "Nama:" : "Name:"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), titleEntry, 1, 0, 1, 1);
    GtkWidget* urlEntry = nullptr;
    if (!isFolder) {
        urlEntry = gtk_entry_new();
        gtk_entry_set_text(GTK_ENTRY(urlEntry), platform::WideToUtf8(ioUrl).c_str());
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new("URL:"), 0, 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), urlEntry, 1, 1, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);
    gtk_widget_show_all(dlg);
    bool ok = (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK);
    if (ok) {
        ioTitle = platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(titleEntry)));
        if (urlEntry) ioUrl = platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(urlEntry)));
    }
    gtk_widget_destroy(dlg);
    return ok;
}

bool MainWindow::ShowTabGroupDialog(std::wstring& ioTitle, uint32_t& ioColorRgb) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons(isIndo ? "Grup Tab" : "Tab Group", GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL,
                                                 isIndo ? "_Simpan" : "_Save", GTK_RESPONSE_OK, nullptr);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), platform::WideToUtf8(ioTitle).c_str());
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(isIndo ? "Nama Grup:" : "Group Name:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    GtkWidget* colorCombo = gtk_combo_box_text_new();
    const std::pair<const char*, uint32_t> swatches[] = {
        {"Periwinkle Sky (#6C9AEF)", 0x6C9AEF}, {"Violet (#8B78E0)", 0x8B78E0},
        {"Sage Emerald (#68BA92)", 0x68BA92}, {"Amber (#F59E0B)", 0xF59E0B},
        {"Rose (#F43F5E)", 0xF43F5E}, {"Cyan (#00D2FF)", 0x00D2FF}
    };
    for (const auto& sw : swatches) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(colorCombo), sw.first);
    gtk_combo_box_set_active(GTK_COMBO_BOX(colorCombo), 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(isIndo ? "Warna:" : "Color:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), colorCombo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    gtk_widget_show_all(dlg);
    bool ok = (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK);
    if (ok) {
        ioTitle = platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(entry)));
        ioColorRgb = swatches[std::clamp(gtk_combo_box_get_active(GTK_COMBO_BOX(colorCombo)), 0, 5)].second;
    }
    gtk_widget_destroy(dlg);
    return ok;
}

void MainWindow::ShowTabSearchDialog() {
    if (!tabManager_) return;
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons(isIndo ? "Cari Tab (Ctrl+Shift+A)" : "Search Tabs (Ctrl+Shift+A)",
                                                 GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Tutup" : "_Close", GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 460, 420);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), isIndo ? "Ketik judul atau URL tab..." : "Type tab title or URL...");
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    GtkWidget* list = gtk_list_box_new();
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 6);

    auto populate = [this, list, dlg](const std::string& filter) {
        ClearContainerChildren(list);
        std::string lowF = filter;
        std::transform(lowF.begin(), lowF.end(), lowF.begin(), ::tolower);
        for (const auto& t : tabManager_->GetTabs()) {
            std::string title = platform::WideToUtf8(t->GetTitle()), url = platform::WideToUtf8(t->GetUrl());
            std::string lt = title, lu = url;
            std::transform(lt.begin(), lt.end(), lt.begin(), ::tolower);
            std::transform(lu.begin(), lu.end(), lu.begin(), ::tolower);
            if (!lowF.empty() && lt.find(lowF) == std::string::npos && lu.find(lowF) == std::string::npos) continue;
            GtkWidget* btn = gtk_button_new_with_label((title + "\n" + url).c_str());
            auto* ctx = new std::tuple<MainWindow*, uint32_t, GtkWidget*>(this, t->GetId(), dlg);
            g_signal_connect_data(btn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
                auto* c = reinterpret_cast<std::tuple<MainWindow*, uint32_t, GtkWidget*>*>(ud);
                std::get<0>(*c)->tabManager_->SelectTab(std::get<1>(*c));
                std::get<0>(*c)->AttachViewForActiveTab();
                gtk_dialog_response(GTK_DIALOG(std::get<2>(*c)), GTK_RESPONSE_CLOSE);
            }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, uint32_t, GtkWidget*>*>(ud); },
            static_cast<GConnectFlags>(0));
            gtk_list_box_insert(GTK_LIST_BOX(list), btn, -1);
        }
        // Include recently closed tabs (§3 Tab Search parity)
        const auto& closedTabs = tabManager_->GetClosedTabsHistory();
        for (auto it = closedTabs.rbegin(); it != closedTabs.rend(); ++it) {
            std::string title = platform::WideToUtf8(it->second.empty() ? it->first : it->second);
            std::string url = platform::WideToUtf8(it->first);
            std::string lt = title, lu = url;
            std::transform(lt.begin(), lt.end(), lt.begin(), ::tolower);
            std::transform(lu.begin(), lu.end(), lu.begin(), ::tolower);
            if (!lowF.empty() && lt.find(lowF) == std::string::npos && lu.find(lowF) == std::string::npos) continue;
            GtkWidget* btn = gtk_button_new_with_label(("↺ [Closed] " + title + "\n" + url).c_str());
            auto* ctx = new std::tuple<MainWindow*, std::wstring, std::wstring, GtkWidget*>(this, it->first, it->second, dlg);
            g_signal_connect_data(btn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
                auto* c = reinterpret_cast<std::tuple<MainWindow*, std::wstring, std::wstring, GtkWidget*>*>(ud);
                std::get<0>(*c)->CreateNewTab(std::get<1>(*c), true, std::get<2>(*c));
                gtk_dialog_response(GTK_DIALOG(std::get<3>(*c)), GTK_RESPONSE_CLOSE);
            }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, std::wstring, std::wstring, GtkWidget*>*>(ud); },
            static_cast<GConnectFlags>(0));
            gtk_list_box_insert(GTK_LIST_BOX(list), btn, -1);
        }
        gtk_widget_show_all(list);
    };
    populate("");
    auto* popFn = new std::function<void(const std::string&)>(populate);
    g_signal_connect_data(entry, "changed", AsGCallback(+[](GtkEditable* ed, gpointer ud) {
        (*reinterpret_cast<std::function<void(const std::string&)>*>(ud))(gtk_entry_get_text(GTK_ENTRY(ed)));
    }), popFn, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::function<void(const std::string&)>*>(ud); },
    static_cast<GConnectFlags>(0));
    gtk_widget_show_all(dlg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

void MainWindow::ShowTaskManagerDialog() {
    if (!tabManager_) return;
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons("Adenix Task Manager (Shift+Esc)", GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Optimasi RAM" : "_Optimize RAM", GTK_RESPONSE_APPLY,
                                                 isIndo ? "_Tutup" : "_Close", GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 620, 420);
    GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    auto metrics = memoryManager_ ? memoryManager_->GetCurrentMetrics() : MemoryMetrics{};
    std::string summary = "Total Browser RAM: " + platform::WideToUtf8(MemoryManager::FormatBytes(metrics.processTreeWorkingSetBytes)) +
                          "  |  Private: " + platform::WideToUtf8(MemoryManager::FormatBytes(metrics.processTreePrivateWorkingSetBytes)) +
                          (isIndo ? "  |  Tab: " : "  |  Tabs: ") + std::to_string(tabManager_->GetTabCount());
    gtk_box_pack_start(GTK_BOX(area), gtk_label_new(summary.c_str()), FALSE, FALSE, 8);
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    GtkWidget* list = gtk_list_box_new();
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 6);

    const auto& tabs = tabManager_->GetTabs();
    for (size_t i = 0; i < tabs.size(); ++i) {
        const auto& t = tabs[i];
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        std::string st = (t->GetLifecycleState() == TabLifecycleState::Suspended)
            ? (isIndo ? "[Tidur 💤]" : "[Sleeping 💤]")
            : (isIndo ? "[Aktif]" : "[Active]");
        GtkWidget* lbl = gtk_label_new((st + " " + platform::WideToUtf8(t->GetTitle()) + " — " + platform::WideToUtf8(t->GetUrl())).c_str());
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 6);
        GtkWidget* sleepBtn = gtk_button_new_with_label(isIndo ? "Tidurkan" : "Hibernate");
        auto* sCtx = new std::pair<MainWindow*, size_t>(this, i);
        g_signal_connect_data(sleepBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<MainWindow*, size_t>*>(ud);
            p->first->HibernateTab(p->second);
        }), sCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<MainWindow*, size_t>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_box_pack_end(GTK_BOX(row), sleepBtn, FALSE, FALSE, 2);
        GtkWidget* endBtn = gtk_button_new_with_label(isIndo ? "Tutup" : "Close");
        auto* eCtx = new std::tuple<MainWindow*, int, GtkWidget*>(this, static_cast<int>(i), dlg);
        g_signal_connect_data(endBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
            auto* c = reinterpret_cast<std::tuple<MainWindow*, int, GtkWidget*>*>(ud);
            std::get<0>(*c)->CloseTabByIndex(std::get<1>(*c));
            gtk_dialog_response(GTK_DIALOG(std::get<2>(*c)), GTK_RESPONSE_CLOSE);
        }), eCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, int, GtkWidget*>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_box_pack_end(GTK_BOX(row), endBtn, FALSE, FALSE, 4);
        gtk_list_box_insert(GTK_LIST_BOX(list), row, -1);
    }
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_APPLY && memoryManager_) {
        memoryManager_->TrimWorkingSet();
    }
    gtk_widget_destroy(dlg);
}

void MainWindow::ShowQrCodeDialog(const std::wstring& url) {
    bool isIndo = (currentLanguage_ != "en-US");
    auto tab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    std::string utf8Url = platform::WideToUtf8(url.empty() ? (tab ? tab->GetUrl() : L"https://adenix.biz.id") : url);
    auto qr = std::make_shared<QrMatrix>(EncodeQrCodeUtf8(utf8Url));
    GtkWidget* dlg = gtk_dialog_new_with_buttons("QR Code - Adenix Browser", GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Simpan PNG" : "_Save PNG", GTK_RESPONSE_ACCEPT,
                                                 isIndo ? "_Tutup" : "_Close", GTK_RESPONSE_CLOSE, nullptr);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 18); gtk_widget_set_margin_end(box, 18);
    gtk_widget_set_margin_top(box, 14);   gtk_widget_set_margin_bottom(box, 14);
    GtkWidget* da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, 260, 260);
    auto* qrHolder = new std::shared_ptr<QrMatrix>(qr);
    g_signal_connect_data(da, "draw", AsGCallback(+[](GtkWidget*, cairo_t* cr, gpointer ud) -> gboolean {
        auto m = *reinterpret_cast<std::shared_ptr<QrMatrix>*>(ud);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
        if (m && m->size > 0) {
            int quiet = 4; double cell = 260.0 / (m->size + quiet * 2);
            cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
            for (int y = 0; y < m->size; ++y)
                for (int x = 0; x < m->size; ++x)
                    if (m->At(x, y)) { cairo_rectangle(cr, (x + quiet) * cell, (y + quiet) * cell, cell + 0.3, cell + 0.3); cairo_fill(cr); }
        }
        return FALSE;
    }), qrHolder, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::shared_ptr<QrMatrix>*>(ud); }, static_cast<GConnectFlags>(0));
    GtkWidget* urlLbl = gtk_label_new(utf8Url.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(urlLbl), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(urlLbl), 38);
    gtk_box_pack_start(GTK_BOX(box), da, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), urlLbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT && qr->size > 0) {
        cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 320, 320);
        cairo_t* cr = cairo_create(surf);
        cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
        int quiet = 4; double cell = 320.0 / (qr->size + quiet * 2);
        cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
        for (int y = 0; y < qr->size; ++y)
            for (int x = 0; x < qr->size; ++x)
                if (qr->At(x, y)) { cairo_rectangle(cr, (x + quiet) * cell, (y + quiet) * cell, cell + 0.3, cell + 0.3); cairo_fill(cr); }
        cairo_destroy(cr);
        cairo_surface_write_to_png(surf, (DownloadManager::Instance().GetDefaultDownloadDir() / "adenix-qrcode.png").c_str());
        cairo_surface_destroy(surf);
    }
    gtk_widget_destroy(dlg);
}

void MainWindow::AddActiveTabToReadingList(const std::wstring& customTitle, const std::wstring& customUrl) {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    std::wstring url = customUrl.empty() ? (t ? t->GetUrl() : L"") : customUrl;
    std::wstring title = customTitle.empty() ? (t ? t->GetTitle() : url) : customTitle;
    if (!url.empty()) DatabaseManager::Instance().AddReadingListItem(title, url);
}

void MainWindow::ShowReadingListDialog() {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons(isIndo ? "Daftar Bacaan (Reading List)" : "Reading List",
                                                 GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Simpan Tab Ini" : "_Save Current Tab", GTK_RESPONSE_ACCEPT,
                                                 isIndo ? "_Tutup" : "_Close", GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 500, 420);
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    GtkWidget* list = gtk_list_box_new();
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), scroll, TRUE, TRUE, 6);
    for (const auto& item : DatabaseManager::Instance().GetReadingList(true)) {
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* openBtn = gtk_button_new_with_label(((item.isRead ? "✓ " : "• ") + platform::WideToUtf8(item.title)).c_str());
        auto* ctx = new std::tuple<MainWindow*, int64_t, std::wstring, GtkWidget*>(this, item.id, item.url, dlg);
        g_signal_connect_data(openBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
            auto* c = reinterpret_cast<std::tuple<MainWindow*, int64_t, std::wstring, GtkWidget*>*>(ud);
            DatabaseManager::Instance().SetReadingListRead(std::get<1>(*c), true);
            std::get<0>(*c)->CreateNewTab(std::get<2>(*c), true);
            gtk_dialog_response(GTK_DIALOG(std::get<3>(*c)), GTK_RESPONSE_CLOSE);
        }), ctx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::tuple<MainWindow*, int64_t, std::wstring, GtkWidget*>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_box_pack_start(GTK_BOX(row), openBtn, TRUE, TRUE, 4);
        GtkWidget* delBtn = gtk_button_new_with_label("🗑");
        auto* dCtx = new std::pair<int64_t, GtkWidget*>(item.id, row);
        g_signal_connect_data(delBtn, "clicked", AsGCallback(+[](GtkButton*, gpointer ud) {
            auto* p = reinterpret_cast<std::pair<int64_t, GtkWidget*>*>(ud);
            DatabaseManager::Instance().DeleteReadingListItem(p->first);
            gtk_widget_hide(p->second);
        }), dCtx, [](gpointer ud, GClosure*) { delete reinterpret_cast<std::pair<int64_t, GtkWidget*>*>(ud); }, static_cast<GConnectFlags>(0));
        gtk_box_pack_end(GTK_BOX(row), delBtn, FALSE, FALSE, 4);
        gtk_list_box_insert(GTK_LIST_BOX(list), row, -1);
    }
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) AddActiveTabToReadingList();
    gtk_widget_destroy(dlg);
}

void MainWindow::InstallCurrentSiteAsApp() {
    auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    if (!t || t->GetUrl().empty() || t->GetUrl().rfind(L"http", 0) != 0) return;
    std::string name = platform::WideToUtf8(t->GetTitle().empty() ? GetHostFromUrl(t->GetUrl()) : t->GetTitle());
    std::string url = platform::WideToUtf8(t->GetUrl());
    std::string safeName;
    for (char c : name) { if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') safeName.push_back(c); else if (c == ' ') safeName.push_back('_'); }
    if (safeName.empty()) safeName = "AdenixApp";
    std::filesystem::path file = platform::GetDesktopDir() / ("AdenixApp-" + safeName + ".desktop");
    std::ofstream ofs(file, std::ios::trunc);
    if (ofs.is_open()) {
        ofs << "[Desktop Entry]\nType=Application\nName=" << name << "\nExec=\"" << platform::GetExecutablePath().string()
            << "\" --app \"" << url << "\"\nIcon=" << (platform::ResolveResourcesDir() / "icons" / "adenix_logo.png").string()
            << "\nTerminal=false\nCategories=Network;WebBrowser;\n";
        ofs.close();
        ::chmod(file.c_str(), 0755);
        bool isIndo = (currentLanguage_ != "en-US");
        GtkWidget* msg = gtk_message_dialog_new(GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                                                isIndo ? "Aplikasi web diinstall di Desktop:\n%s" : "Web app installed on Desktop:\n%s", file.c_str());
        gtk_dialog_run(GTK_DIALOG(msg));
        gtk_widget_destroy(msg);
    }
}

void MainWindow::HandlePermissionRequested(const std::wstring& origin, int permissionKind,
                                           std::function<void(bool allow, bool saveInProfile)> respond) {
    std::wstring permKey = (permissionKind == 1) ? L"microphone" : (permissionKind == 2) ? L"camera" : (permissionKind == 3) ? L"geolocation" : L"notifications";
    std::wstring host = GetHostFromUrl(origin);
    std::wstring saved = DatabaseManager::Instance().GetSitePermission(host, permKey);
    if (saved == L"ALLOW") { respond(true, false); return; }
    if (saved == L"DENY") { respond(false, false); return; }

    if (engineAdapter_ && chromeCanvas_) {
        GtkWidget* pop = gtk_popover_new(chromeCanvas_);
        GtkWidget* container = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        int popH = (permissionKind == 2) ? 380 : (permissionKind == 1) ? 300 : 250;
        gtk_widget_set_size_request(container, 355, popH);
        gtk_container_add(GTK_CONTAINER(pop), container);

        auto answered = std::make_shared<bool>(false);
        auto respondFn = std::make_shared<std::function<void(bool, bool)>>(std::move(respond));
        auto alive = aliveFlag_;
        bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_);
        bool isIndo = (currentLanguage_ != "en-US");
        std::wstring displayHost = host.empty() ? origin : host;

        engineAdapter_->CreateBrowserView(
            window_, userDataDir_, L"adenix://permission_prompt",
            [this, alive, container, pop, answered, respondFn, displayHost, host, permKey, permissionKind, isDark, isIndo](std::shared_ptr<IBrowserView> view) {
                if (!*alive || !view) {
                    if (!*answered) { *answered = true; (*respondFn)(false, false); }
                    return;
                }
                view->SetTheme(isDark);
                view->SetOnWebMessageReceived([this, alive, view, pop, answered, respondFn, displayHost, host, permKey, permissionKind, isDark, isIndo](const std::wstring& msg) {
                    if (!*alive) return;
                    if (msg.find(L"\"permissionPromptReady\"") != std::wstring::npos) {
                        std::string hEsc = EscapeJsSingleQuoteStr(platform::WideToUtf8(displayHost));
                        std::string js = "if (window.initPrompt) window.initPrompt({origin:'" + hEsc +
                                         "',permissionKind:" + std::to_string(permissionKind) +
                                         ",isDark:" + std::string(isDark ? "true" : "false") +
                                         ",isIndo:" + std::string(isIndo ? "true" : "false") + "});";
                        view->ExecuteScript(platform::Utf8ToWide(js), nullptr);
                        return;
                    }
                    if (msg.find(L"\"permissionResponse\"") != std::wstring::npos) {
                        bool allow = (msg.find(L"\"allow\":true") != std::wstring::npos);
                        bool forever = (msg.find(L"\"forever\"") != std::wstring::npos);
                        if (!*answered) {
                            *answered = true;
                            if (forever && !host.empty()) {
                                DatabaseManager::Instance().SetSitePermission(host, permKey, allow ? L"ALLOW" : L"DENY");
                            }
                            (*respondFn)(allow, forever);
                        }
                        gtk_popover_popdown(GTK_POPOVER(pop));
                        return;
                    }
                    if (msg.find(L"\"openSiteSettings\"") != std::wstring::npos) {
                        if (!*answered) { *answered = true; (*respondFn)(false, false); }
                        gtk_popover_popdown(GTK_POPOVER(pop));
                        CreateNewTab(L"adenix://settings#shields", true);
                        return;
                    }
                    if (msg.find(L"\"close\"") != std::wstring::npos) {
                        if (!*answered) { *answered = true; (*respondFn)(false, false); }
                        gtk_popover_popdown(GTK_POPOVER(pop));
                        return;
                    }
                });
                GtkWidget* wv = GTK_WIDGET(view->GetNativeWebViewHandle());
                gtk_box_pack_start(GTK_BOX(container), wv, TRUE, TRUE, 0);
                PopupPopoverAtChromeRect(pop, nullptr, 190, tabStripHeight_ + 46);
                struct PermClose {
                    std::shared_ptr<IBrowserView> view;
                    std::shared_ptr<bool> answered;
                    std::shared_ptr<std::function<void(bool, bool)>> respondFn;
                };
                auto* holder = new PermClose{view, answered, respondFn};
                g_signal_connect_data(pop, "closed", AsGCallback(+[](GtkPopover*, gpointer ud) {
                    auto* h = reinterpret_cast<PermClose*>(ud);
                    if (!*h->answered) {
                        *h->answered = true;
                        (*h->respondFn)(false, false);
                    }
                    if (h->view) h->view->Close();
                }), holder, [](gpointer ud, GClosure*) { delete reinterpret_cast<PermClose*>(ud); },
                static_cast<GConnectFlags>(0));
            }, false, false, L"");
        return;
    }

    respond(false, false);
}

void MainWindow::ShowAuthDialog(const std::wstring& uri, const std::wstring& challenge,
                                std::function<void(const std::wstring&, const std::wstring&, bool)> respond) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons(isIndo ? "Autentikasi Diperlukan" : "Authentication Required",
                                                 GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL,
                                                 isIndo ? "_Masuk" : "_Sign In", GTK_RESPONSE_OK, nullptr);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new((platform::WideToUtf8(uri) + "\n" + platform::WideToUtf8(challenge)).c_str()), FALSE, FALSE, 0);
    GtkWidget* uE = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(uE), "Username");
    GtkWidget* pE = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(pE), "Password"); gtk_entry_set_visibility(GTK_ENTRY(pE), FALSE);
    gtk_box_pack_start(GTK_BOX(box), uE, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), pE, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK)
        respond(platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(uE))), platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(pE))), false);
    else respond(L"", L"", true);
    gtk_widget_destroy(dlg);
}

std::wstring MainWindow::ShowPasswordPromptDialog(const std::wstring& title, const std::wstring& message, bool* outAccepted) {
    bool isIndo = (currentLanguage_ != "en-US");
    GtkWidget* dlg = gtk_dialog_new_with_buttons(platform::WideToUtf8(title).c_str(), GTK_WINDOW(window_), GTK_DIALOG_MODAL,
                                                 isIndo ? "_Batal" : "_Cancel", GTK_RESPONSE_CANCEL, "_OK", GTK_RESPONSE_OK, nullptr);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);   gtk_widget_set_margin_bottom(box, 12);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(platform::WideToUtf8(message).c_str()), FALSE, FALSE, 0);
    GtkWidget* entry = gtk_entry_new(); gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    gtk_widget_show_all(dlg);
    bool ok = (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK);
    std::wstring res = ok ? platform::Utf8ToWide(gtk_entry_get_text(GTK_ENTRY(entry))) : L"";
    gtk_widget_destroy(dlg);
    if (outAccepted) *outAccepted = ok;
    return res;
}

void MainWindow::CheckForUpdates(bool isManual) {
    if (!isManual) return;
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView() && t->GetUrl().rfind(L"adenix://settings", 0) == 0) {
                t->GetBrowserView()->ExecuteScript(L"if (window.onUpdateChecking) window.onUpdateChecking();", nullptr);
            }
        }
    }

    auto alive = aliveFlag_;
    std::thread([this, alive]() {
        std::string body;
        bool ok = FetchHttpsGetJson("adenix.biz.id", "/update/version_linux.json", body);
        if (!ok) ok = FetchHttpsGetJson("adenix.biz.id", "/version_linux.json", body);
        if (!ok) ok = FetchHttpsGetJson("adenix.biz.id", "/update/version.json", body);
        if (!ok) ok = FetchHttpsGetJson("adenix.biz.id", "/version.json", body);

        struct UpdateUiResult {
            MainWindow* self;
            std::shared_ptr<std::atomic<bool>> alive;
            bool ok;
            bool hasUpdate;
            std::string latestVersion;
            std::string downloadUrl;
            std::string notes;
        };

        std::string latest = "1.3.47";
        std::string dlUrl = "https://adenix.biz.id";
        std::string notes;
        bool hasUpd = false;
        if (ok) {
            std::string scopeBody = body;
            size_t linuxPos = body.find("\"linux\"");
            if (linuxPos != std::string::npos) scopeBody = body.substr(linuxPos);
            std::string v = ExtractJsonStrField(scopeBody, "version");
            if (v.empty()) v = ExtractJsonStrField(body, "version");
            if (!v.empty()) {
                latest = v;
                hasUpd = IsSemVerNewer(latest, "1.3.47");
            }
            std::string u = ExtractJsonStrField(scopeBody, "downloadUrl");
            if (u.empty()) u = ExtractJsonStrField(body, "downloadUrl");
            if (!u.empty()) dlUrl = u;
            notes = ExtractJsonStrField(scopeBody, "notes");
            if (notes.empty()) notes = ExtractJsonStrField(body, "notes");
        }

        auto* res = new UpdateUiResult{this, alive, ok, hasUpd, latest, dlUrl, notes};
        g_idle_add(+[](gpointer ud) -> gboolean {
            std::unique_ptr<UpdateUiResult> r(reinterpret_cast<UpdateUiResult*>(ud));
            if (!*r->alive || !r->self->window_) return G_SOURCE_REMOVE;
            MainWindow* self = r->self;
            bool notifiedSettings = false;
            if (self->tabManager_) {
                std::string js = "if (window.onUpdateCheckResult) window.onUpdateCheckResult({success:" +
                                 std::string(r->ok ? "true" : "false") + ",hasUpdate:" +
                                 std::string(r->hasUpdate ? "true" : "false") +
                                 ",currentVersion:'1.3.47',latestVersion:'" +
                                 EscapeJsSingleQuoteStr(r->latestVersion) + "'});";
                std::wstring wjs = platform::Utf8ToWide(js);
                for (const auto& t : self->tabManager_->GetTabs()) {
                    if (t && t->GetBrowserView() && t->GetUrl().rfind(L"adenix://settings", 0) == 0) {
                        t->GetBrowserView()->ExecuteScript(wjs, nullptr);
                        if (t == self->tabManager_->GetActiveTab()) notifiedSettings = true;
                    }
                }
            }
            if (!notifiedSettings || r->hasUpdate) {
                bool isIndo = (self->currentLanguage_ != "en-US");
                if (r->ok && r->hasUpdate) {
                    GtkWidget* dlg = gtk_dialog_new_with_buttons(
                        isIndo ? "Pembaruan Adenix Browser" : "Adenix Browser Update",
                        GTK_WINDOW(self->window_), GTK_DIALOG_MODAL,
                        isIndo ? "Nanti" : "Later", GTK_RESPONSE_CANCEL,
                        isIndo ? "Buka Halaman Unduh" : "Open Download Page", GTK_RESPONSE_ACCEPT, nullptr);
                    gtk_window_set_default_size(GTK_WINDOW(dlg), 500, 380);
                    GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
                    gtk_container_set_border_width(GTK_CONTAINER(content), 14);
                    gtk_box_set_spacing(GTK_BOX(content), 10);

                    std::string hdr = isIndo
                        ? ("<b>Versi baru Adenix Browser v" + r->latestVersion + " tersedia!</b>\nSaat ini: v1.3.47")
                        : ("<b>New Adenix Browser v" + r->latestVersion + " is available!</b>\nCurrent: v1.3.47");
                    GtkWidget* lblHdr = gtk_label_new(nullptr);
                    gtk_label_set_markup(GTK_LABEL(lblHdr), hdr.c_str());
                    gtk_label_set_xalign(GTK_LABEL(lblHdr), 0.0f);
                    gtk_box_pack_start(GTK_BOX(content), lblHdr, FALSE, FALSE, 0);

                    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
                    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
                    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_IN);
                    gtk_widget_set_size_request(scroll, 460, 220);

                    GtkWidget* txt = gtk_text_view_new();
                    gtk_text_view_set_editable(GTK_TEXT_VIEW(txt), FALSE);
                    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(txt), FALSE);
                    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(txt), GTK_WRAP_WORD_CHAR);
                    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(txt), 10);
                    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(txt), 10);
                    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(txt), 8);
                    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(txt), 8);
                    GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(txt));
                    gtk_text_buffer_set_text(buf, r->notes.c_str(), -1);
                    gtk_container_add(GTK_CONTAINER(scroll), txt);
                    gtk_box_pack_start(GTK_BOX(content), scroll, TRUE, TRUE, 0);

                    gtk_widget_show_all(dlg);
                    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
                        self->CreateNewTab(platform::Utf8ToWide(r->downloadUrl), true);
                    }
                    gtk_widget_destroy(dlg);
                } else if (!notifiedSettings) {
                    GtkWidget* msg = gtk_message_dialog_new(
                        GTK_WINDOW(self->window_), GTK_DIALOG_MODAL,
                        r->ok ? GTK_MESSAGE_INFO : GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
                        r->ok
                            ? (isIndo ? "Adenix Browser untuk Linux v1.3.47\nAnda sudah menggunakan versi terbaru."
                                      : "Adenix Browser for Linux v1.3.47\nYou are already using the latest version.")
                            : (isIndo ? "Tidak dapat terhubung ke server pembaruan (adenix.biz.id)."
                                      : "Could not reach the update server (adenix.biz.id)."));
                    gtk_dialog_run(GTK_DIALOG(msg));
                    gtk_widget_destroy(msg);
                }
            }
            return G_SOURCE_REMOVE;
        }, res);
    }).detach();
}

void MainWindow::ShowAboutDialog() {
    std::string eng = engineAdapter_ ? platform::WideToUtf8(engineAdapter_->GetEngineVersion()) : "WebKitGTK";
    GtkWidget* msg = gtk_message_dialog_new(GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                                            "Adenix Browser v1.3.47 (Linux Native x64)\n\nEngine: %s\nUI: Custom Cairo Frameless Shell (Windows-Parity)\nPublisher: Adenix\nhttps://adenix.biz.id",
                                            eng.c_str());
    gtk_dialog_run(GTK_DIALOG(msg));
    gtk_widget_destroy(msg);
}

// ---------- PROFILES, FAVICONS, SESSION HELPERS ----------

GdkPixbuf* MainWindow::GetFaviconPixbufForUrl(const std::wstring& url) {
    std::wstring host = GetHostFromUrl(url);
    if (host.empty()) return nullptr;
    auto pbIt = faviconPixbufCache_.find(host);
    if (pbIt != faviconPixbufCache_.end()) return pbIt->second;
    auto bIt = faviconBytesCache_.find(host);
    if (bIt == faviconBytesCache_.end() || bIt->second.empty()) return nullptr;
    GdkPixbuf* pb = PixbufFromPngBytes(bIt->second, 16);
    if (pb) faviconPixbufCache_[host] = pb;
    return pb;
}

GdkPixbuf* MainWindow::EnsureProfileAvatarPixbuf() {
    BrowserProfile prof;
    if (ProfileManager::Instance().IsInitialized()) {
        ProfileManager::Instance().GetProfile(activeProfileId_, &prof);
    } else {
        prof.id = activeProfileId_; prof.name = L"Default"; prof.colorHex = "#00D2FF";
    }
    std::string key = prof.id + "|" + platform::WideToUtf8(prof.name) + "|" + prof.colorHex + "|" + prof.avatarImage;
    if (profileAvatarPixbuf_ && cachedProfileAvatarKey_ == key) return profileAvatarPixbuf_;

    std::filesystem::path profDir = ProfileManager::Instance().IsInitialized()
        ? ProfileManager::Instance().GetProfileDirectory(activeProfileId_) : std::filesystem::path();
    std::vector<uint8_t> png;
    if (RenderProfileAvatarPngBytes(prof, profDir, 48, png) && !png.empty()) {
        if (GdkPixbuf* pb = PixbufFromPngBytes(png, 26)) {
            if (profileAvatarPixbuf_) g_object_unref(profileAvatarPixbuf_);
            profileAvatarPixbuf_ = pb;
            cachedProfileAvatarKey_ = key;
        }
    }
    return profileAvatarPixbuf_;
}

bool MainWindow::CreateDesktopShortcutForProfile(const std::string& profileId, std::filesystem::path* outPath) {
    if (!ProfileManager::Instance().IsInitialized()) return false;
    BrowserProfile prof;
    if (!ProfileManager::Instance().GetProfile(profileId, &prof)) return false;
    std::filesystem::path profDir = ProfileManager::Instance().GetProfileDirectory(prof.id);
    std::filesystem::path iconPath = profDir / "profile_icon.png";
    GenerateProfileShortcutIcon(prof, platform::ResolveResourcesDir() / "icons" / "adenix_logo.png", iconPath, profDir);

    std::filesystem::path desktopFile = platform::GetDesktopDir() / ("AdenixBrowser-" + prof.id + ".desktop");
    std::ofstream ofs(desktopFile, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << "[Desktop Entry]\nType=Application\nName=Adenix Browser (" << platform::WideToUtf8(prof.name)
        << ")\nExec=\"" << platform::GetExecutablePath().string() << "\" --profile=" << prof.id
        << "\nIcon=" << iconPath.string() << "\nTerminal=false\nCategories=Network;WebBrowser;\n";
    ofs.close();
    ::chmod(desktopFile.c_str(), 0755);
    if (outPath) *outPath = desktopFile;
    return true;
}

void MainWindow::LaunchProfileWindow(const std::string& profileId, const std::wstring& initialUrl) {
    BrowserProfile targetProf;
    if (!ProfileManager::Instance().GetProfile(profileId, &targetProf)) return;
    if (targetProf.isLocked) {
        bool isIndo = (currentLanguage_ != "en-US");
        bool accepted = false;
        std::wstring pass = ShowPasswordPromptDialog(
            isIndo ? L"Profil Terkunci" : L"Locked Profile",
            (isIndo ? L"Masukkan sandi untuk profil " : L"Enter password for profile ") + targetProf.name + L":",
            &accepted);
        if (!accepted || !ProfileManager::Instance().VerifyProfilePassword(profileId, pass)) return;
    }
    ProfileManager::Instance().SetActiveProfileId(profileId);
    LaunchNewWindow(false, false, false, initialUrl, profileId);
}

void MainWindow::LaunchNewWindow(bool isPrivate, bool isCleanIncognito, bool isTor,
                                 const std::wstring& targetUrl, const std::string& targetProfileId) {
    std::vector<std::string> args = {platform::GetExecutablePath().string()};
    if (isTor) args.push_back("--tor");
    else if (isCleanIncognito) args.push_back("--clean-incognito");
    else if (isPrivate) args.push_back("--private");
    if (!targetProfileId.empty()) args.push_back("--profile=" + targetProfileId);
    if (!targetUrl.empty()) args.push_back(platform::WideToUtf8(targetUrl));
    LaunchAdenixProcess(args);
}

void MainWindow::LaunchAdenixProcess(const std::vector<std::string>& args) { platform::SpawnDetached(args); }

void MainWindow::LaunchNexaFetchApp() {
    std::wstring path = GetNexaFetchExePath();
    if (!path.empty()) {
        platform::SpawnDetached({platform::WideToUtf8(path)});
    } else {
        // On Linux without external NexaFetch, open the built-in multi-segment accelerated Downloads manager
        CreateNewTab(L"adenix://downloads", true);
    }
}

std::wstring MainWindow::GetNexaFetchExePath() {
    std::string custom = DatabaseManager::Instance().GetSetting("nexafetch_custom_path", "");
    std::error_code ec;
    if (!custom.empty() && std::filesystem::exists(custom, ec)) return platform::Utf8ToWide(custom);

    std::filesystem::path exeDir = platform::GetExecutablePath().parent_path();
    for (const char* name : {"nexafetch", "NexaFetch"}) {
        std::filesystem::path sib = exeDir / name;
        if (std::filesystem::exists(sib, ec)) return sib.wstring();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        std::filesystem::path localBin = std::filesystem::path(home) / ".local" / "bin" / "nexafetch";
        if (std::filesystem::exists(localBin, ec)) return localBin.wstring();
    }
    if (const char* envPath = std::getenv("PATH"); envPath && *envPath) {
        std::istringstream pss(envPath);
        std::string dir;
        while (std::getline(pss, dir, ':')) {
            if (dir.empty()) continue;
            std::filesystem::path cand = std::filesystem::path(dir) / "nexafetch";
            if (std::filesystem::exists(cand, ec)) return cand.wstring();
        }
    }
    for (const char* c : {"/usr/bin/nexafetch", "/usr/local/bin/nexafetch", "/opt/nexafetch/nexafetch"}) {
        if (std::filesystem::exists(c, ec)) return platform::Utf8ToWide(c);
    }
    return L"";
}

std::wstring MainWindow::GetDefaultDownloadFolderPath() {
    std::string custom = DatabaseManager::Instance().GetSetting("custom_download_folder", "");
    return !custom.empty() ? platform::Utf8ToWide(custom) : DownloadManager::Instance().GetDefaultDownloadDir().wstring();
}

void MainWindow::SetDownloadFolderPath(const std::wstring& folder) {
    DatabaseManager::Instance().SetSetting("custom_download_folder", platform::WideToUtf8(folder));
    std::filesystem::path resolved = folder.empty() ? platform::GetUserDownloadsDir() : std::filesystem::path(folder);
    DownloadManager::Instance().SetDefaultDownloadDir(resolved);
    if (tabManager_) {
        for (const auto& t : tabManager_->GetTabs()) {
            if (t && t->GetBrowserView()) t->GetBrowserView()->SetDefaultDownloadFolderPath(resolved.wstring());
        }
    }
}

void MainWindow::OnFaviconReceived(const std::wstring& pageUrl, const std::vector<uint8_t>& pngBytes) {
    std::wstring host = GetHostFromUrl(pageUrl);
    if (host.empty() || pngBytes.empty()) return;
    auto prevIt = faviconBytesCache_.find(host);
    if (prevIt != faviconBytesCache_.end() && prevIt->second == pngBytes) return;
    faviconBytesCache_[host] = pngBytes;
    auto oldIt = faviconPixbufCache_.find(host);
    if (oldIt != faviconPixbufCache_.end()) {
        if (oldIt->second) g_object_unref(oldIt->second);
        faviconPixbufCache_.erase(oldIt);
    }
    if (!isPrivateMode_ && !isTorMode_) DatabaseManager::Instance().SaveFavicon(host, pngBytes);
    QueueChromeRedraw();
}

std::wstring MainWindow::GetFaviconDataUriForUrl(const std::wstring& url) {
    auto it = faviconBytesCache_.find(GetHostFromUrl(url));
    if (it == faviconBytesCache_.end() || it->second.empty()) return L"";
    return platform::Utf8ToWide("data:image/png;base64," + Base64EncodeVec(it->second));
}

std::wstring MainWindow::GetHostFromUrl(const std::wstring& url) { return NavigationController::ExtractHost(url); }
std::wstring MainWindow::GetOriginKeyFromUrl(const std::wstring& url) {
    std::wstring h = NavigationController::ExtractHost(url);
    if (h.rfind(L"www.", 0) == 0) h = h.substr(4);
    return h;
}

void MainWindow::SaveCurrentSession() {
    if (isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_ || !tabManager_ || !DatabaseManager::Instance().IsOpen()) return;
    int64_t sid = DatabaseManager::Instance().CreateSession();
    if (sid <= 0) return;
    std::vector<SavedSessionTab> tabsToSave;
    auto active = tabManager_->GetActiveTab();
    int pos = 0;
    for (const auto& t : tabManager_->GetTabs()) {
        if (!t) continue;
        tabsToSave.push_back({0, sid, t->GetUrl(), t->GetTitle(), pos++, t->IsPinned(), t == active});
    }
    DatabaseManager::Instance().SaveSessionTabs(sid, tabsToSave);
    DatabaseManager::Instance().MarkCleanShutdown(sid);
    DatabaseManager::Instance().PruneOldSessions(3);
}

} // namespace adenix

#endif // !_WIN32
