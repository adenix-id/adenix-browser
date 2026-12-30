#include "profile_shortcut.h"

#include <windows.h>
#include <objbase.h>
#include <unknwn.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <memory>
#include <vector>

namespace adenix {

namespace {

class GdiplusSessionGuard {
public:
    GdiplusSessionGuard() {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token_, &input, nullptr) == Gdiplus::Ok) {
            started_ = true;
        }
    }
    ~GdiplusSessionGuard() {
        if (started_) {
            Gdiplus::GdiplusShutdown(token_);
        }
    }
    bool IsOk() const { return started_; }

private:
    ULONG_PTR token_ = 0;
    bool started_ = false;
};

class ComInitGuard {
public:
    ComInitGuard() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        shouldUninit_ = SUCCEEDED(hr);
    }
    ~ComInitGuard() {
        if (shouldUninit_) {
            CoUninitialize();
        }
    }

private:
    bool shouldUninit_ = false;
};

std::wstring Utf8ToWideLocal(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 1) return std::wstring(s.begin(), s.end());
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
    return out;
}

std::wstring SanitizeShortcutFileComponent(const std::wstring& raw) {
    std::wstring clean;
    clean.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (ch < 32 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' ||
            ch == L'/' || ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*') {
            continue;
        }
        clean.push_back(ch);
    }
    while (!clean.empty() && (clean.front() == L' ' || clean.front() == L'.')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) clean.pop_back();
    if (clean.empty()) return L"Profile";
    if (clean.size() > 40) clean.resize(40);
    return clean;
}

std::filesystem::path GetDesktopDirectory() {
    ComInitGuard com;
    PWSTR desktopPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopPath)) && desktopPath) {
        std::filesystem::path p(desktopPath);
        CoTaskMemFree(desktopPath);
        return p;
    }
    return {};
}

bool ContainsProfileArgumentCaseInsensitive(const std::wstring& args, const std::string& profileId) {
    std::wstring cleanId = Utf8ToWideLocal(ProfileManager::SanitizeProfileId(profileId));
    std::wstring lowerArgs = args;
    for (wchar_t& c : lowerArgs) c = static_cast<wchar_t>(std::towlower(c));
    std::wstring lowerId = cleanId;
    for (wchar_t& c : lowerId) c = static_cast<wchar_t>(std::towlower(c));

    const std::wstring needle1 = L"--profile=\"" + lowerId + L"\"";
    const std::wstring needle2 = L"--profile=" + lowerId;
    if (lowerArgs.find(needle1) != std::wstring::npos) return true;
    size_t pos = lowerArgs.find(needle2);
    if (pos != std::wstring::npos) {
        size_t endPos = pos + needle2.size();
        if (endPos >= lowerArgs.size() || std::iswspace(lowerArgs[endPos]) || lowerArgs[endPos] == L'"') {
            return true;
        }
    }
    return false;
}

bool DecodeBase64(const std::string& b64, std::vector<uint8_t>& outBytes) {
    static const int kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    outBytes.clear();
    outBytes.reserve((b64.size() * 3) / 4);
    int val = 0;
    int valb = -8;
    for (unsigned char c : b64) {
        if (std::isspace(c) || c == '=') continue;
        int d = kDec[c];
        if (d == -1) return false;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            outBytes.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return !outBytes.empty();
}

std::string EncodeBase64(const uint8_t* data, size_t len) {
    static const char* kTbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTbl[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kTbl[v & 0x3F] : '=');
    }
    return out;
}

bool EncodeBitmapToPngBytes(Gdiplus::Bitmap& bmp, std::vector<uint8_t>& outBytes) {
    static const CLSID kPngClsid = {0x557CF406, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || !stream) {
        return false;
    }
    bool ok = false;
    if (bmp.Save(stream, &kPngClsid, nullptr) == Gdiplus::Ok) {
        STATSTG st{};
        if (SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0 && st.cbSize.QuadPart <= 16 * 1024 * 1024) {
            LARGE_INTEGER zero{};
            stream->Seek(zero, STREAM_SEEK_SET, nullptr);
            outBytes.resize(static_cast<size_t>(st.cbSize.QuadPart));
            ULONG readBytes = 0;
            if (SUCCEEDED(stream->Read(outBytes.data(), static_cast<ULONG>(outBytes.size()), &readBytes)) &&
                readBytes == outBytes.size()) {
                ok = true;
            }
        }
    }
    stream->Release();
    return ok;
}

bool EncodeBitmapToDib32Bytes(Gdiplus::Bitmap& bmp, int size, std::vector<uint8_t>& outBytes) {
    Gdiplus::BitmapData data{};
    Gdiplus::Rect rect(0, 0, size, size);
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) != Gdiplus::Ok) {
        return false;
    }

    const uint32_t xorRowBytes = static_cast<uint32_t>(size) * 4u;
    const uint32_t xorSize = xorRowBytes * static_cast<uint32_t>(size);
    const uint32_t andRowBytes = ((static_cast<uint32_t>(size) + 31u) / 32u) * 4u;
    const uint32_t andSize = andRowBytes * static_cast<uint32_t>(size);

    outBytes.assign(sizeof(BITMAPINFOHEADER) + xorSize + andSize, 0);
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = size;
    bih.biHeight = size * 2;
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = xorSize;
    std::memcpy(outBytes.data(), &bih, sizeof(bih));

    uint8_t* xorDst = outBytes.data() + sizeof(BITMAPINFOHEADER);
    uint8_t* andDst = xorDst + xorSize;
    const uint8_t* srcBase = static_cast<const uint8_t*>(data.Scan0);

    for (int y = 0; y < size; ++y) {
        int srcY = size - 1 - y;
        const uint8_t* srcRow = srcBase + static_cast<size_t>(srcY) * static_cast<size_t>(data.Stride);
        uint8_t* dstRow = xorDst + static_cast<size_t>(y) * xorRowBytes;
        std::memcpy(dstRow, srcRow, xorRowBytes);

        uint8_t* andRow = andDst + static_cast<size_t>(y) * andRowBytes;
        for (int x = 0; x < size; ++x) {
            uint8_t alpha = srcRow[x * 4 + 3];
            if (alpha < 16) {
                andRow[x / 8] |= static_cast<uint8_t>(1u << (7 - (x % 8)));
            }
        }
    }

    bmp.UnlockBits(&data);
    return true;
}

void TintLogoTowardColor(Gdiplus::Bitmap& bmp, uint8_t targetR, uint8_t targetG, uint8_t targetB) {
    if (targetR == 0x00 && targetG == 0xD2 && targetB == 0xFF) {
        return;
    }

    const int w = static_cast<int>(bmp.GetWidth());
    const int h = static_cast<int>(bmp.GetHeight());
    Gdiplus::Rect rect(0, 0, w, h);
    Gdiplus::BitmapData data{};
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeRead | Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &data) != Gdiplus::Ok) {
        return;
    }

    const double tr = targetR / 255.0;
    const double tg = targetG / 255.0;
    const double tb = targetB / 255.0;
    const double tLum = std::max(0.22, 0.299 * tr + 0.587 * tg + 0.114 * tb);

    uint8_t* base = static_cast<uint8_t*>(data.Scan0);
    for (int y = 0; y < h; ++y) {
        uint8_t* row = base + static_cast<size_t>(y) * static_cast<size_t>(data.Stride);
        for (int x = 0; x < w; ++x) {
            uint8_t* px = row + x * 4;
            if (px[3] < 8) continue;

            double b = px[0] / 255.0;
            double g = px[1] / 255.0;
            double r = px[2] / 255.0;

            double lum = 0.299 * r + 0.587 * g + 0.114 * b;
            double scale = lum / tLum;
            double tintedR = std::clamp(tr * scale, 0.0, 1.0);
            double tintedG = std::clamp(tg * scale, 0.0, 1.0);
            double tintedB = std::clamp(tb * scale, 0.0, 1.0);
            if (lum > 0.72) {
                double hi = (lum - 0.72) / 0.28;
                tintedR = tintedR + (1.0 - tintedR) * (hi * 0.55);
                tintedG = tintedG + (1.0 - tintedG) * (hi * 0.55);
                tintedB = tintedB + (1.0 - tintedB) * (hi * 0.55);
            }

            const double blend = 0.85;
            px[2] = static_cast<uint8_t>(std::clamp((r * (1.0 - blend) + tintedR * blend) * 255.0, 0.0, 255.0));
            px[1] = static_cast<uint8_t>(std::clamp((g * (1.0 - blend) + tintedG * blend) * 255.0, 0.0, 255.0));
            px[0] = static_cast<uint8_t>(std::clamp((b * (1.0 - blend) + tintedB * blend) * 255.0, 0.0, 255.0));
        }
    }

    bmp.UnlockBits(&data);
}

void DrawPresetAvatarArt(Gdiplus::Graphics& g, Gdiplus::REAL cx, Gdiplus::REAL cy, Gdiplus::REAL r, const std::string& preset) {
    const Gdiplus::REAL d = r * 2.0f;
    const Gdiplus::REAL x0 = cx - r;
    const Gdiplus::REAL y0 = cy - r;

    if (preset == "hills") {
        // Sunny sky + emerald rolling hills (Chrome classic landscape vibe)
        Gdiplus::LinearGradientBrush sky(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0, y0 + d),
                                         Gdiplus::Color(255, 56, 189, 248), Gdiplus::Color(255, 186, 230, 253));
        g.FillEllipse(&sky, x0, y0, d, d);
        Gdiplus::SolidBrush sun(Gdiplus::Color(255, 253, 224, 71));
        g.FillEllipse(&sun, cx + r * 0.15f, cy - r * 0.62f, r * 0.45f, r * 0.45f);
        Gdiplus::SolidBrush hillBack(Gdiplus::Color(255, 16, 185, 129));
        g.FillEllipse(&hillBack, x0 - r * 0.25f, cy + r * 0.05f, d * 0.9f, d * 0.95f);
        Gdiplus::SolidBrush hillFront(Gdiplus::Color(255, 5, 150, 105));
        g.FillEllipse(&hillFront, cx - r * 0.35f, cy + r * 0.22f, d * 0.95f, d * 0.95f);
    } else if (preset == "space") {
        Gdiplus::LinearGradientBrush cosmos(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                            Gdiplus::Color(255, 15, 23, 42), Gdiplus::Color(255, 67, 56, 202));
        g.FillEllipse(&cosmos, x0, y0, d, d);
        Gdiplus::SolidBrush star(Gdiplus::Color(230, 255, 255, 255));
        g.FillEllipse(&star, cx - r * 0.55f, cy - r * 0.48f, r * 0.14f, r * 0.14f);
        g.FillEllipse(&star, cx + r * 0.45f, cy - r * 0.52f, r * 0.12f, r * 0.12f);
        g.FillEllipse(&star, cx - r * 0.42f, cy + r * 0.42f, r * 0.10f, r * 0.10f);
        Gdiplus::SolidBrush planet(Gdiplus::Color(255, 56, 189, 248));
        g.FillEllipse(&planet, cx - r * 0.38f, cy - r * 0.38f, r * 0.76f, r * 0.76f);
        Gdiplus::Pen ring(Gdiplus::Color(230, 253, 224, 71), std::max(2.0f, r * 0.10f));
        g.DrawArc(&ring, cx - r * 0.68f, cy - r * 0.18f, r * 1.36f, r * 0.38f, -20.0f, 220.0f);
    } else if (preset == "sunset") {
        Gdiplus::LinearGradientBrush sky(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0, y0 + d),
                                         Gdiplus::Color(255, 244, 63, 94), Gdiplus::Color(255, 251, 146, 60));
        g.FillEllipse(&sky, x0, y0, d, d);
        Gdiplus::SolidBrush sun(Gdiplus::Color(255, 254, 240, 138));
        g.FillEllipse(&sun, cx - r * 0.42f, cy - r * 0.32f, r * 0.84f, r * 0.84f);
        Gdiplus::SolidBrush sea(Gdiplus::Color(255, 30, 41, 59));
        g.FillRectangle(&sea, x0, cy + r * 0.18f, d, r);
        Gdiplus::SolidBrush glint(Gdiplus::Color(200, 253, 186, 116));
        g.FillRectangle(&glint, cx - r * 0.35f, cy + r * 0.30f, r * 0.70f, r * 0.10f);
    } else if (preset == "forest") {
        Gdiplus::LinearGradientBrush night(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0, y0 + d),
                                           Gdiplus::Color(255, 6, 78, 59), Gdiplus::Color(255, 16, 185, 129));
        g.FillEllipse(&night, x0, y0, d, d);
        Gdiplus::SolidBrush moon(Gdiplus::Color(255, 236, 253, 245));
        g.FillEllipse(&moon, cx + r * 0.18f, cy - r * 0.62f, r * 0.42f, r * 0.42f);
        Gdiplus::PointF t1[3] = {{cx - r * 0.25f, cy - r * 0.45f}, {cx - r * 0.75f, cy + r * 0.85f}, {cx + r * 0.25f, cy + r * 0.85f}};
        Gdiplus::PointF t2[3] = {{cx + r * 0.30f, cy - r * 0.20f}, {cx - r * 0.20f, cy + r * 0.90f}, {cx + r * 0.80f, cy + r * 0.90f}};
        Gdiplus::SolidBrush pine1(Gdiplus::Color(255, 4, 47, 46));
        Gdiplus::SolidBrush pine2(Gdiplus::Color(255, 6, 95, 70));
        g.FillPolygon(&pine2, t2, 3);
        g.FillPolygon(&pine1, t1, 3);
    } else if (preset == "cyber") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 30, 27, 75), Gdiplus::Color(255, 124, 58, 237));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::Pen neon(Gdiplus::Color(255, 34, 211, 238), std::max(2.0f, r * 0.11f));
        Gdiplus::PointF dia[4] = {{cx, cy - r * 0.62f}, {cx + r * 0.56f, cy}, {cx, cy + r * 0.62f}, {cx - r * 0.56f, cy}};
        Gdiplus::SolidBrush pink(Gdiplus::Color(200, 236, 72, 153));
        g.FillPolygon(&pink, dia, 4);
        g.DrawPolygon(&neon, dia, 4);
    } else if (preset == "flower") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 253, 242, 248));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush petal(Gdiplus::Color(235, 244, 114, 182));
        for (int k = 0; k < 6; ++k) {
            double ang = k * 3.14159265 / 3.0;
            Gdiplus::REAL px = cx + static_cast<Gdiplus::REAL>(std::cos(ang)) * r * 0.40f;
            Gdiplus::REAL py = cy + static_cast<Gdiplus::REAL>(std::sin(ang)) * r * 0.40f;
            g.FillEllipse(&petal, px - r * 0.30f, py - r * 0.30f, r * 0.60f, r * 0.60f);
        }
        Gdiplus::SolidBrush core(Gdiplus::Color(255, 250, 204, 21));
        g.FillEllipse(&core, cx - r * 0.24f, cy - r * 0.24f, r * 0.48f, r * 0.48f);
    } else if (preset == "panda") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 209, 250, 229));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush dark(Gdiplus::Color(255, 30, 41, 59));
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        g.FillEllipse(&dark, cx - r * 0.64f, cy - r * 0.64f, r * 0.44f, r * 0.44f);
        g.FillEllipse(&dark, cx + r * 0.20f, cy - r * 0.64f, r * 0.44f, r * 0.44f);
        g.FillEllipse(&white, cx - r * 0.56f, cy - r * 0.46f, r * 1.12f, r * 1.02f);
        g.FillEllipse(&dark, cx - r * 0.36f, cy - r * 0.12f, r * 0.26f, r * 0.32f);
        g.FillEllipse(&dark, cx + r * 0.10f, cy - r * 0.12f, r * 0.26f, r * 0.32f);
        g.FillEllipse(&white, cx - r * 0.27f, cy - r * 0.03f, r * 0.09f, r * 0.09f);
        g.FillEllipse(&white, cx + r * 0.19f, cy - r * 0.03f, r * 0.09f, r * 0.09f);
        g.FillEllipse(&dark, cx - r * 0.11f, cy + r * 0.22f, r * 0.22f, r * 0.14f);
    } else if (preset == "aurora") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 15, 23, 42), Gdiplus::Color(255, 67, 56, 202));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::Pen rib1(Gdiplus::Color(200, 52, 211, 153), std::max(2.5f, r * 0.22f));
        rib1.SetStartCap(Gdiplus::LineCapRound);
        rib1.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&rib1, cx - r * 0.85f, cy - r * 0.65f, r * 1.7f, r * 0.8f, 195.0f, 150.0f);
        Gdiplus::Pen rib2(Gdiplus::Color(180, 129, 140, 248), std::max(2.0f, r * 0.14f));
        g.DrawArc(&rib2, cx - r * 0.75f, cy - r * 0.35f, r * 1.5f, r * 0.7f, 190.0f, 160.0f);
        Gdiplus::SolidBrush mt(Gdiplus::Color(255, 9, 13, 22));
        Gdiplus::PointF p[3] = {{cx - r * 0.25f, cy + r * 0.10f}, {cx - r * 0.95f, y0 + d}, {cx + r * 0.45f, y0 + d}};
        g.FillPolygon(&mt, p, 3);
    } else if (preset == "ocean") {
        Gdiplus::LinearGradientBrush sky(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0, y0 + d),
                                         Gdiplus::Color(255, 14, 165, 233), Gdiplus::Color(255, 3, 105, 161));
        g.FillEllipse(&sky, x0, y0, d, d);
        Gdiplus::SolidBrush sun(Gdiplus::Color(255, 254, 240, 138));
        g.FillEllipse(&sun, cx + r * 0.22f, cy - r * 0.62f, r * 0.36f, r * 0.36f);
        Gdiplus::SolidBrush w1(Gdiplus::Color(255, 34, 211, 238));
        g.FillEllipse(&w1, x0 - r * 0.3f, cy + r * 0.05f, d * 1.1f, r * 1.2f);
        Gdiplus::SolidBrush w2(Gdiplus::Color(255, 2, 132, 199));
        g.FillEllipse(&w2, cx - r * 0.5f, cy + r * 0.28f, d * 1.0f, r * 1.1f);
    } else if (preset == "sakura") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 59, 7, 100), Gdiplus::Color(255, 131, 24, 67));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush petal(Gdiplus::Color(240, 251, 207, 232));
        for (int k = 0; k < 5; ++k) {
            double ang = k * 2.0 * 3.14159265 / 5.0 - 3.14159265 / 2.0;
            Gdiplus::REAL px = cx + static_cast<Gdiplus::REAL>(std::cos(ang)) * r * 0.42f;
            Gdiplus::REAL py = cy + static_cast<Gdiplus::REAL>(std::sin(ang)) * r * 0.42f;
            g.FillEllipse(&petal, px - r * 0.25f, py - r * 0.25f, r * 0.50f, r * 0.50f);
        }
        Gdiplus::SolidBrush core(Gdiplus::Color(255, 253, 224, 71));
        g.FillEllipse(&core, cx - r * 0.19f, cy - r * 0.19f, r * 0.38f, r * 0.38f);
    } else if (preset == "fox") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 30, 41, 59));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush fur(Gdiplus::Color(255, 249, 115, 22));
        Gdiplus::SolidBrush ear(Gdiplus::Color(255, 234, 88, 12));
        Gdiplus::SolidBrush cream(Gdiplus::Color(255, 255, 237, 213));
        Gdiplus::SolidBrush ink(Gdiplus::Color(255, 15, 23, 42));
        Gdiplus::PointF eL[3] = {{cx - r * 0.52f, cy - r * 0.56f}, {cx - r * 0.16f, cy - r * 0.18f}, {cx - r * 0.52f, cy + r * 0.10f}};
        Gdiplus::PointF eR[3] = {{cx + r * 0.52f, cy - r * 0.56f}, {cx + r * 0.16f, cy - r * 0.18f}, {cx + r * 0.52f, cy + r * 0.10f}};
        g.FillPolygon(&ear, eL, 3);
        g.FillPolygon(&ear, eR, 3);
        Gdiplus::PointF head[6] = {{cx - r * 0.52f, cy - r * 0.06f}, {cx, cy - r * 0.30f}, {cx + r * 0.52f, cy - r * 0.06f}, {cx + r * 0.34f, cy + r * 0.52f}, {cx, cy + r * 0.65f}, {cx - r * 0.34f, cy + r * 0.52f}};
        g.FillPolygon(&fur, head, 6);
        Gdiplus::PointF snout[3] = {{cx - r * 0.34f, cy + r * 0.25f}, {cx + r * 0.34f, cy + r * 0.25f}, {cx, cy + r * 0.65f}};
        g.FillPolygon(&cream, snout, 3);
        g.FillEllipse(&ink, cx - r * 0.26f, cy + r * 0.04f, r * 0.14f, r * 0.14f);
        g.FillEllipse(&ink, cx + r * 0.12f, cy + r * 0.04f, r * 0.14f, r * 0.14f);
        g.FillEllipse(&ink, cx - r * 0.09f, cy + r * 0.46f, r * 0.18f, r * 0.14f);
    } else if (preset == "cat") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 30, 27, 75), Gdiplus::Color(255, 76, 29, 149));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush black(Gdiplus::Color(255, 15, 23, 42));
        Gdiplus::SolidBrush eye(Gdiplus::Color(255, 253, 224, 71));
        Gdiplus::PointF eL[3] = {{cx - r * 0.48f, cy - r * 0.52f}, {cx - r * 0.15f, cy - r * 0.18f}, {cx - r * 0.50f, cy}};
        Gdiplus::PointF eR[3] = {{cx + r * 0.48f, cy - r * 0.52f}, {cx + r * 0.15f, cy - r * 0.18f}, {cx + r * 0.50f, cy}};
        g.FillPolygon(&black, eL, 3);
        g.FillPolygon(&black, eR, 3);
        g.FillEllipse(&black, cx - r * 0.52f, cy - r * 0.28f, r * 1.04f, r * 0.86f);
        g.FillEllipse(&eye, cx - r * 0.30f, cy - r * 0.02f, r * 0.20f, r * 0.20f);
        g.FillEllipse(&eye, cx + r * 0.10f, cy - r * 0.02f, r * 0.20f, r * 0.20f);
    } else if (preset == "owl") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 49, 46, 129));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush body(Gdiplus::Color(255, 99, 102, 241));
        g.FillEllipse(&body, cx - r * 0.55f, cy - r * 0.42f, r * 1.10f, r * 1.14f);
        Gdiplus::SolidBrush ring(Gdiplus::Color(255, 254, 249, 195));
        g.FillEllipse(&ring, cx - r * 0.48f, cy - r * 0.30f, r * 0.46f, r * 0.46f);
        g.FillEllipse(&ring, cx + r * 0.02f, cy - r * 0.30f, r * 0.46f, r * 0.46f);
        Gdiplus::SolidBrush pupil(Gdiplus::Color(255, 15, 23, 42));
        g.FillEllipse(&pupil, cx - r * 0.35f, cy - r * 0.17f, r * 0.20f, r * 0.20f);
        g.FillEllipse(&pupil, cx + r * 0.15f, cy - r * 0.17f, r * 0.20f, r * 0.20f);
        Gdiplus::SolidBrush beak(Gdiplus::Color(255, 245, 158, 11));
        Gdiplus::PointF bk[3] = {{cx - r * 0.10f, cy + r * 0.10f}, {cx + r * 0.10f, cy + r * 0.10f}, {cx, cy + r * 0.30f}};
        g.FillPolygon(&beak, bk, 3);
    } else if (preset == "wolf") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 15, 23, 42));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush moon(Gdiplus::Color(225, 226, 232, 240));
        g.FillEllipse(&moon, cx - r * 0.58f, cy - r * 0.70f, r * 1.16f, r * 1.16f);
        Gdiplus::SolidBrush slate(Gdiplus::Color(255, 71, 85, 105));
        Gdiplus::PointF head[6] = {{cx - r * 0.38f, cy - r * 0.06f}, {cx, cy - r * 0.26f}, {cx + r * 0.38f, cy - r * 0.06f}, {cx + r * 0.22f, cy + r * 0.54f}, {cx, cy + r * 0.66f}, {cx - r * 0.22f, cy + r * 0.54f}};
        g.FillPolygon(&slate, head, 6);
        Gdiplus::SolidBrush eye(Gdiplus::Color(255, 56, 189, 248));
        g.FillEllipse(&eye, cx - r * 0.22f, cy + r * 0.04f, r * 0.12f, r * 0.12f);
        g.FillEllipse(&eye, cx + r * 0.10f, cy + r * 0.04f, r * 0.12f, r * 0.12f);
    } else if (preset == "astronaut") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 9, 13, 22));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush helm(Gdiplus::Color(255, 241, 245, 249));
        g.FillEllipse(&helm, cx - r * 0.56f, cy - r * 0.54f, r * 1.12f, r * 1.08f);
        Gdiplus::SolidBrush visor(Gdiplus::Color(255, 30, 41, 59));
        g.FillEllipse(&visor, cx - r * 0.38f, cy - r * 0.30f, r * 0.76f, r * 0.50f);
        Gdiplus::SolidBrush glint(Gdiplus::Color(215, 245, 158, 11));
        g.FillEllipse(&glint, cx - r * 0.26f, cy - r * 0.20f, r * 0.34f, r * 0.16f);
    } else if (preset == "robot") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 15, 118, 110), Gdiplus::Color(255, 29, 78, 216));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush head(Gdiplus::Color(255, 226, 232, 240));
        g.FillRectangle(&head, cx - r * 0.48f, cy - r * 0.40f, r * 0.96f, r * 0.80f);
        Gdiplus::SolidBrush visor(Gdiplus::Color(255, 15, 23, 42));
        g.FillRectangle(&visor, cx - r * 0.36f, cy - r * 0.22f, r * 0.72f, r * 0.36f);
        Gdiplus::SolidBrush eye(Gdiplus::Color(255, 56, 189, 248));
        g.FillEllipse(&eye, cx - r * 0.24f, cy - r * 0.12f, r * 0.16f, r * 0.16f);
        g.FillEllipse(&eye, cx + r * 0.08f, cy - r * 0.12f, r * 0.16f, r * 0.16f);
    } else if (preset == "ninja") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 30, 27, 75));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush cowl(Gdiplus::Color(255, 15, 23, 42));
        g.FillEllipse(&cowl, cx - r * 0.56f, cy - r * 0.52f, r * 1.12f, r * 1.12f);
        Gdiplus::SolidBrush band(Gdiplus::Color(255, 220, 38, 38));
        g.FillRectangle(&band, cx - r * 0.56f, cy - r * 0.26f, r * 1.12f, r * 0.22f);
        Gdiplus::SolidBrush skin(Gdiplus::Color(255, 254, 215, 170));
        g.FillRectangle(&skin, cx - r * 0.38f, cy - r * 0.04f, r * 0.76f, r * 0.24f);
        g.FillEllipse(&cowl, cx - r * 0.24f, cy + r * 0.02f, r * 0.14f, r * 0.14f);
        g.FillEllipse(&cowl, cx + r * 0.10f, cy + r * 0.02f, r * 0.14f, r * 0.14f);
    } else if (preset == "dragon") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 127, 29, 29), Gdiplus::Color(255, 185, 28, 28));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush gold(Gdiplus::Color(255, 245, 158, 11));
        Gdiplus::PointF cr[6] = {{cx - r * 0.32f, cy - r * 0.18f}, {cx, cy - r * 0.40f}, {cx + r * 0.32f, cy - r * 0.18f}, {cx + r * 0.16f, cy + r * 0.44f}, {cx, cy + r * 0.56f}, {cx - r * 0.16f, cy + r * 0.44f}};
        g.FillPolygon(&gold, cr, 6);
    } else if (preset == "crown") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 30, 58, 138), Gdiplus::Color(255, 79, 70, 229));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush gold(Gdiplus::Color(255, 251, 191, 36));
        Gdiplus::PointF cr[7] = {{cx - r * 0.52f, cy + r * 0.34f}, {cx - r * 0.42f, cy - r * 0.32f}, {cx - r * 0.16f, cy - r * 0.03f}, {cx, cy - r * 0.44f}, {cx + r * 0.16f, cy - r * 0.03f}, {cx + r * 0.42f, cy - r * 0.32f}, {cx + r * 0.52f, cy + r * 0.34f}};
        g.FillPolygon(&gold, cr, 7);
    } else if (preset == "gamepad") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 59, 7, 100), Gdiplus::Color(255, 37, 99, 235));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush pad(Gdiplus::Color(255, 248, 250, 252));
        g.FillEllipse(&pad, cx - r * 0.52f, cy - r * 0.30f, r * 1.04f, r * 0.60f);
        Gdiplus::SolidBrush btn1(Gdiplus::Color(255, 236, 72, 153));
        Gdiplus::SolidBrush btn2(Gdiplus::Color(255, 34, 211, 238));
        g.FillEllipse(&btn1, cx + r * 0.16f, cy - r * 0.12f, r * 0.14f, r * 0.14f);
        g.FillEllipse(&btn2, cx + r * 0.28f, cy, r * 0.14f, r * 0.14f);
    } else if (preset == "music") {
        Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                        Gdiplus::Color(255, 88, 28, 135), Gdiplus::Color(255, 15, 118, 110));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush vinyl(Gdiplus::Color(255, 15, 23, 42));
        g.FillEllipse(&vinyl, cx - r * 0.56f, cy - r * 0.56f, r * 1.12f, r * 1.12f);
        Gdiplus::SolidBrush lbl(Gdiplus::Color(255, 244, 63, 94));
        g.FillEllipse(&lbl, cx - r * 0.20f, cy - r * 0.20f, r * 0.40f, r * 0.40f);
    } else if (preset == "coffee") {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 69, 26, 3));
        g.FillEllipse(&bg, x0, y0, d, d);
        Gdiplus::SolidBrush cup(Gdiplus::Color(255, 254, 243, 199));
        g.FillRectangle(&cup, cx - r * 0.38f, cy - r * 0.22f, r * 0.72f, r * 0.58f);
        Gdiplus::SolidBrush saucer(Gdiplus::Color(255, 217, 119, 6));
        g.FillRectangle(&saucer, cx - r * 0.52f, cy + r * 0.38f, r * 1.00f, r * 0.12f);
    } else if (preset == "mountain") {
        Gdiplus::LinearGradientBrush sky(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0, y0 + d),
                                         Gdiplus::Color(255, 29, 78, 216), Gdiplus::Color(255, 96, 165, 250));
        g.FillEllipse(&sky, x0, y0, d, d);
        Gdiplus::SolidBrush sun(Gdiplus::Color(255, 253, 224, 71));
        g.FillEllipse(&sun, cx + r * 0.24f, cy - r * 0.62f, r * 0.36f, r * 0.36f);
        Gdiplus::SolidBrush m1(Gdiplus::Color(255, 51, 65, 85));
        Gdiplus::PointF pk1[3] = {{cx - r * 0.18f, cy - r * 0.26f}, {cx - r * 0.90f, y0 + d}, {cx + r * 0.52f, y0 + d}};
        g.FillPolygon(&m1, pk1, 3);
        Gdiplus::SolidBrush snow(Gdiplus::Color(255, 248, 250, 252));
        Gdiplus::PointF sn[3] = {{cx - r * 0.18f, cy - r * 0.26f}, {cx - r * 0.36f, cy + r * 0.08f}, {cx, cy + r * 0.08f}};
        g.FillPolygon(&snow, sn, 3);
    } else {
        // Default preset fallback ("phoenix" / golden crest)
        Gdiplus::LinearGradientBrush fire(Gdiplus::PointF(x0, y0), Gdiplus::PointF(x0 + d, y0 + d),
                                          Gdiplus::Color(255, 225, 29, 72), Gdiplus::Color(255, 245, 158, 11));
        g.FillEllipse(&fire, x0, y0, d, d);
        Gdiplus::SolidBrush gold(Gdiplus::Color(240, 254, 240, 138));
        Gdiplus::PointF crest[4] = {{cx, cy - r * 0.68f}, {cx + r * 0.52f, cy + r * 0.22f}, {cx, cy + r * 0.52f}, {cx - r * 0.52f, cy + r * 0.22f}};
        g.FillPolygon(&gold, crest, 4);
    }
}

void DrawCircularAvatarContent(Gdiplus::Graphics& g,
                               Gdiplus::REAL cx,
                               Gdiplus::REAL cy,
                               Gdiplus::REAL innerR,
                               const BrowserProfile& profile,
                               const std::filesystem::path& profileDir) {
    unsigned char accentR = 0, accentG = 0xD2, accentB = 0xFF;
    ParseProfileHexColor(profile.colorHex, accentR, accentG, accentB);

    Gdiplus::GraphicsPath clipPath;
    clipPath.AddEllipse(cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);
    Gdiplus::GraphicsState saved = g.Save();
    g.SetClip(&clipPath);

    bool rendered = false;
    if (profile.avatarImage == "custom:avatar_custom.png" && !profileDir.empty()) {
        std::filesystem::path imgPath = profileDir / L"avatar_custom.png";
        std::error_code ec;
        if (std::filesystem::exists(imgPath, ec) && !std::filesystem::is_symlink(imgPath, ec)) {
            std::unique_ptr<Gdiplus::Bitmap> photo(Gdiplus::Bitmap::FromFile(imgPath.c_str(), FALSE));
            if (photo && photo->GetLastStatus() == Gdiplus::Ok &&
                photo->GetWidth() > 0 && photo->GetHeight() > 0 &&
                photo->GetWidth() <= 4096 && photo->GetHeight() <= 4096) {
                int pw = static_cast<int>(photo->GetWidth());
                int ph = static_cast<int>(photo->GetHeight());
                int side = std::min(pw, ph);
                int sx = (pw - side) / 2;
                int sy = (ph - side) / 2;
                g.DrawImage(photo.get(),
                            Gdiplus::RectF(cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f),
                            static_cast<Gdiplus::REAL>(sx), static_cast<Gdiplus::REAL>(sy),
                            static_cast<Gdiplus::REAL>(side), static_cast<Gdiplus::REAL>(side),
                            Gdiplus::UnitPixel);
                rendered = true;
            }
        }
    } else if (profile.avatarImage.rfind("preset:", 0) == 0) {
        std::string presetKey = profile.avatarImage.substr(7);
        DrawPresetAvatarArt(g, cx, cy, innerR, presetKey);
        rendered = true;
    }

    if (!rendered) {
        if (profile.id == "default") {
            // Clean Chrome-style person silhouette icon for Default profile
            Gdiplus::SolidBrush fill(Gdiplus::Color(255, 30, 41, 59));
            g.FillEllipse(&fill, cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);
            Gdiplus::SolidBrush person(Gdiplus::Color(255, 226, 232, 240));
            Gdiplus::REAL headR = innerR * 0.34f;
            g.FillEllipse(&person, cx - headR, cy - innerR * 0.44f - headR * 0.35f, headR * 2.0f, headR * 2.0f);
            Gdiplus::REAL bodyW = innerR * 1.25f;
            Gdiplus::REAL bodyH = innerR * 0.95f;
            g.FillEllipse(&person, cx - bodyW * 0.5f, cy + innerR * 0.14f, bodyW, bodyH);
        } else {
            // Solid profile accent color fill + bold contrasting 1-2 letter initials
            Gdiplus::SolidBrush badgeFill(Gdiplus::Color(255, accentR, accentG, accentB));
            g.FillEllipse(&badgeFill, cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);

            std::wstring initials = ExtractProfileInitials(profile.name);
            const double badgeLum = 0.299 * accentR + 0.587 * accentG + 0.114 * accentB;
            Gdiplus::Color textColor = (badgeLum > 170.0)
                ? Gdiplus::Color(255, 15, 23, 42)
                : Gdiplus::Color(255, 255, 255, 255);
            Gdiplus::SolidBrush textBrush(textColor);

            const Gdiplus::REAL fontPx = (initials.size() >= 2) ? (innerR * 0.88f) : (innerR * 1.12f);
            Gdiplus::FontFamily fontFamily(L"Segoe UI");
            Gdiplus::Font font(&fontFamily, fontPx, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::StringFormat fmt;
            fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::RectF textRect(cx - innerR, cy - innerR + innerR * 0.04f, innerR * 2.0f, innerR * 2.0f);
            g.DrawString(initials.c_str(), static_cast<INT>(initials.size()), &font, textRect, &fmt, &textBrush);
        }
    }

    g.Restore(saved);
}

#pragma pack(push, 1)
struct IcoDirHeader {
    uint16_t reserved = 0;
    uint16_t type = 1;
    uint16_t count = 0;
};
struct IcoDirEntry {
    uint8_t width = 0;
    uint8_t height = 0;
    uint8_t colorCount = 0;
    uint8_t reserved = 0;
    uint16_t planes = 1;
    uint16_t bitCount = 32;
    uint32_t bytesInRes = 0;
    uint32_t imageOffset = 0;
};
#pragma pack(pop)

} // namespace

std::wstring ExtractProfileInitials(const std::wstring& profileName) {
    std::wstring initials;
    bool inWord = false;
    for (wchar_t ch : profileName) {
        if (std::iswalnum(ch)) {
            if (!inWord) {
                initials.push_back(static_cast<wchar_t>(std::towupper(ch)));
                if (initials.size() >= 2) break;
                inWord = true;
            }
        } else {
            inWord = false;
        }
    }
    if (initials.empty()) return L"A";
    return initials;
}

void ParseProfileHexColor(const std::string& hex,
                          unsigned char& outR,
                          unsigned char& outG,
                          unsigned char& outB) {
    outR = 0x00;
    outG = 0xD2;
    outB = 0xFF;

    std::string clean = hex;
    if (!clean.empty() && clean[0] == '#') {
        clean.erase(clean.begin());
    }
    if (clean.size() != 6) return;

    auto hexVal = [](char c, int& v) -> bool {
        if (c >= '0' && c <= '9') { v = c - '0'; return true; }
        if (c >= 'a' && c <= 'f') { v = 10 + (c - 'a'); return true; }
        if (c >= 'A' && c <= 'F') { v = 10 + (c - 'A'); return true; }
        return false;
    };

    int r1, r2, g1, g2, b1, b2;
    if (hexVal(clean[0], r1) && hexVal(clean[1], r2) &&
        hexVal(clean[2], g1) && hexVal(clean[3], g2) &&
        hexVal(clean[4], b1) && hexVal(clean[5], b2)) {
        outR = static_cast<unsigned char>((r1 << 4) | r2);
        outG = static_cast<unsigned char>((g1 << 4) | g2);
        outB = static_cast<unsigned char>((b1 << 4) | b2);
    }
}

std::wstring BuildProfileAppUserModelId(const std::string& profileId) {
    std::string clean = ProfileManager::SanitizeProfileId(profileId);
    if (clean.empty() || clean == "default") {
        return L"Adenix.Browser.App.1.0";
    }
    return L"Adenix.Browser.Profile." + Utf8ToWideLocal(clean);
}

uintptr_t ComputeProfileWindowHash(const std::string& profileId) {
    std::string clean = ProfileManager::SanitizeProfileId(profileId);
    if (clean.empty()) clean = "default";
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : clean) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    uintptr_t res = static_cast<uintptr_t>(hash);
    return (res == 0) ? 1 : res;
}

std::filesystem::path GetDefaultProfileShortcutPath(const BrowserProfile& profile) {
    std::filesystem::path desktop = GetDesktopDirectory();
    if (desktop.empty()) return {};
    std::wstring label = L"Adenix - " + SanitizeShortcutFileComponent(profile.name) + L".lnk";
    return desktop / label;
}

bool FindExistingProfileDesktopShortcut(const std::string& profileId,
                                        std::filesystem::path* outPath) {
    std::filesystem::path desktop = GetDesktopDirectory();
    if (desktop.empty()) return false;

    ComInitGuard com;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(desktop, ec)) {
        if (ec || !entry.is_regular_file()) continue;
        std::wstring ext = entry.path().extension().wstring();
        if (_wcsicmp(ext.c_str(), L".lnk") != 0) continue;

        IShellLinkW* psl = nullptr;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&psl))) || !psl) {
            continue;
        }
        IPersistFile* ppf = nullptr;
        bool matched = false;
        if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
            if (SUCCEEDED(ppf->Load(entry.path().c_str(), STGM_READ))) {
                // Verify target executable actually belongs to AdenixBrowser before matching arguments
                wchar_t targetPathBuf[MAX_PATH] = {0};
                bool isAdenixTarget = false;
                if (SUCCEEDED(psl->GetPath(targetPathBuf, MAX_PATH, nullptr, 0)) && targetPathBuf[0] != L'\0') {
                    std::wstring targetName = std::filesystem::path(targetPathBuf).filename().wstring();
                    if (_wcsicmp(targetName.c_str(), L"AdenixBrowser.exe") == 0) {
                        isAdenixTarget = true;
                    }
                }
                if (isAdenixTarget) {
                    wchar_t argsBuf[1024] = {0};
                    if (SUCCEEDED(psl->GetArguments(argsBuf, 1024))) {
                        if (ContainsProfileArgumentCaseInsensitive(argsBuf, profileId)) {
                            matched = true;
                        }
                    }
                }
            }
            ppf->Release();
        }
        psl->Release();
        if (matched) {
            if (outPath) *outPath = entry.path();
            return true;
        }
    }
    return false;
}

bool SaveProfileCustomAvatarDataUrl(const std::filesystem::path& profileDir,
                                    const std::string& dataUrlOrBase64,
                                    std::string* outAvatarImageTag) {
    if (profileDir.empty() || dataUrlOrBase64.empty()) return false;
    std::string b64 = dataUrlOrBase64;
    size_t commaPos = b64.find(',');
    if (commaPos != std::string::npos) {
        b64 = b64.substr(commaPos + 1);
    }
    if (b64.size() > 3 * 1024 * 1024) return false;

    std::vector<uint8_t> raw;
    if (!DecodeBase64(b64, raw)) return false;
    // Validate PNG header magic (\x89PNG\r\n\x1a\n) + IHDR dimensions (prevent decompression bombs)
    static const uint8_t kPngMagic[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (raw.size() < 24 || raw.size() > 2 * 1024 * 1024 ||
        std::memcmp(raw.data(), kPngMagic, 8) != 0 ||
        raw[12] != 'I' || raw[13] != 'H' || raw[14] != 'D' || raw[15] != 'R') {
        return false;
    }
    uint32_t pngW = (static_cast<uint32_t>(raw[16]) << 24) | (static_cast<uint32_t>(raw[17]) << 16) |
                    (static_cast<uint32_t>(raw[18]) << 8) | static_cast<uint32_t>(raw[19]);
    uint32_t pngH = (static_cast<uint32_t>(raw[20]) << 24) | (static_cast<uint32_t>(raw[21]) << 16) |
                    (static_cast<uint32_t>(raw[22]) << 8) | static_cast<uint32_t>(raw[23]);
    if (pngW == 0 || pngH == 0 || pngW > 2048 || pngH > 2048) {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(profileDir, ec);
    std::filesystem::path outPath = profileDir / L"avatar_custom.png";
    std::filesystem::path tmpPath = outPath;
    tmpPath += L".tmp";

    std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    ofs.close();
    if (!ofs.good()) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return false;
    }

    std::filesystem::rename(tmpPath, outPath, ec);
    if (ec) {
        ec.clear();
        std::filesystem::copy_file(tmpPath, outPath, std::filesystem::copy_options::overwrite_existing, ec);
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
    }
    if (ec || !std::filesystem::exists(outPath, ec)) return false;

    if (outAvatarImageTag) {
        *outAvatarImageTag = "custom:avatar_custom.png";
    }
    return true;
}

std::string LoadProfileCustomAvatarDataUrl(const BrowserProfile& profile,
                                           const std::filesystem::path& profileDir) {
    // Strictly allow ONLY the canonical custom avatar file — never arbitrary filenames or DBs
    if (profileDir.empty() || profile.avatarImage != "custom:avatar_custom.png") {
        return "";
    }
    std::filesystem::path imgPath = profileDir / L"avatar_custom.png";
    std::error_code ec;
    if (!std::filesystem::exists(imgPath, ec) || std::filesystem::is_symlink(imgPath, ec)) {
        return "";
    }
    std::ifstream ifs(imgPath, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return "";
    std::streamsize sz = ifs.tellg();
    if (sz < 24 || sz > 2 * 1024 * 1024) return "";
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), sz)) return "";
    static const uint8_t kPngMagic[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (std::memcmp(buf.data(), kPngMagic, 8) != 0) return "";
    return "data:image/png;base64," + EncodeBase64(buf.data(), buf.size());
}

bool RenderProfileAvatarPngBytes(const BrowserProfile& profile,
                                 const std::filesystem::path& profileDir,
                                 int sizePx,
                                 std::vector<uint8_t>& outPngBytes) {
    if (sizePx < 16 || sizePx > 512) return false;
    ComInitGuard com;
    GdiplusSessionGuard gdip;
    if (!gdip.IsOk()) return false;

    unsigned char accentR = 0, accentG = 0xD2, accentB = 0xFF;
    ParseProfileHexColor(profile.colorHex, accentR, accentG, accentB);

    Gdiplus::Bitmap bmp(sizePx, sizePx, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        const Gdiplus::REAL cx = sizePx * 0.5f;
        const Gdiplus::REAL cy = sizePx * 0.5f;
        const Gdiplus::REAL outerR = sizePx * 0.48f;
        const Gdiplus::REAL innerR = sizePx * 0.42f;

        Gdiplus::SolidBrush ringFill(Gdiplus::Color(255, accentR, accentG, accentB));
        g.FillEllipse(&ringFill, cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f);

        DrawCircularAvatarContent(g, cx, cy, innerR, profile, profileDir);
    }
    return EncodeBitmapToPngBytes(bmp, outPngBytes);
}

bool GenerateProfileShortcutIcon(const BrowserProfile& profile,
                                 const std::filesystem::path& baseLogoPngPath,
                                 const std::filesystem::path& outIcoPath,
                                 const std::filesystem::path& profileDir) {
    ComInitGuard com;
    GdiplusSessionGuard gdip;
    if (!gdip.IsOk()) return false;

    std::filesystem::path resolvedProfDir = profileDir.empty() ? outIcoPath.parent_path() : profileDir;

    unsigned char accentR = 0, accentG = 0xD2, accentB = 0xFF;
    ParseProfileHexColor(profile.colorHex, accentR, accentG, accentB);

    const int kMasterSize = 256;
    Gdiplus::Bitmap master(kMasterSize, kMasterSize, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&master);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        bool drewBase = false;
        std::error_code ec;
        if (!baseLogoPngPath.empty() && std::filesystem::exists(baseLogoPngPath, ec)) {
            std::unique_ptr<Gdiplus::Bitmap> logo(Gdiplus::Bitmap::FromFile(baseLogoPngPath.c_str(), FALSE));
            if (logo && logo->GetLastStatus() == Gdiplus::Ok) {
                Gdiplus::Bitmap tinted(kMasterSize, kMasterSize, PixelFormat32bppARGB);
                {
                    Gdiplus::Graphics gt(&tinted);
                    gt.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                    gt.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
                    gt.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                    gt.DrawImage(logo.get(), Gdiplus::Rect(4, 2, 224, 224));
                }
                TintLogoTowardColor(tinted, accentR, accentG, accentB);
                g.DrawImage(&tinted, 0, 0);
                drewBase = true;
            }
        }

        if (!drewBase) {
            Gdiplus::SolidBrush backBrush(Gdiplus::Color(255, 15, 23, 42));
            Gdiplus::Pen rimPen(Gdiplus::Color(255, accentR, accentG, accentB), 10.0f);
            g.FillEllipse(&backBrush, 14, 14, 204, 204);
            g.DrawEllipse(&rimPen, 14, 14, 204, 204);
        }

        // Bottom-right circular Chrome-style profile badge (person / initials / preset / uploaded image)
        const Gdiplus::REAL cx = 190.0f;
        const Gdiplus::REAL cy = 190.0f;
        const Gdiplus::REAL outerR = 60.0f;
        const Gdiplus::REAL innerR = 52.0f;

        Gdiplus::SolidBrush ringBrush(Gdiplus::Color(245, 15, 23, 42));
        g.FillEllipse(&ringBrush, cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f);

        Gdiplus::Pen whiteHighlight(Gdiplus::Color(235, 255, 255, 255), 3.0f);
        g.DrawEllipse(&whiteHighlight, cx - innerR - 1.5f, cy - innerR - 1.5f, (innerR + 1.5f) * 2.0f, (innerR + 1.5f) * 2.0f);

        DrawCircularAvatarContent(g, cx, cy, innerR, profile, resolvedProfDir);
    }

    const int sizes[] = {16, 24, 32, 48, 64, 256};
    struct Frame {
        int size = 0;
        std::vector<uint8_t> bytes;
    };
    std::vector<Frame> frames;
    frames.reserve(6);

    for (int sz : sizes) {
        Gdiplus::Bitmap scaled(sz, sz, PixelFormat32bppARGB);
        {
            Gdiplus::Graphics gs(&scaled);
            gs.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            gs.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            gs.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            gs.Clear(Gdiplus::Color(0, 0, 0, 0));
            gs.DrawImage(&master, Gdiplus::Rect(0, 0, sz, sz));
        }

        Frame f;
        f.size = sz;
        bool encoded = (sz >= 256)
            ? EncodeBitmapToPngBytes(scaled, f.bytes)
            : EncodeBitmapToDib32Bytes(scaled, sz, f.bytes);
        if (!encoded || f.bytes.empty()) {
            return false;
        }
        frames.push_back(std::move(f));
    }

    std::error_code ec;
    std::filesystem::create_directories(outIcoPath.parent_path(), ec);
    std::filesystem::path tmpIco = outIcoPath;
    tmpIco += L".tmp";

    std::ofstream ofs(tmpIco, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;

    IcoDirHeader hdr;
    hdr.count = static_cast<uint16_t>(frames.size());
    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));

    uint32_t offset = static_cast<uint32_t>(sizeof(IcoDirHeader) + frames.size() * sizeof(IcoDirEntry));
    for (const auto& f : frames) {
        IcoDirEntry ent;
        ent.width = (f.size >= 256) ? 0 : static_cast<uint8_t>(f.size);
        ent.height = (f.size >= 256) ? 0 : static_cast<uint8_t>(f.size);
        ent.bytesInRes = static_cast<uint32_t>(f.bytes.size());
        ent.imageOffset = offset;
        offset += ent.bytesInRes;
        ofs.write(reinterpret_cast<const char*>(&ent), sizeof(ent));
    }
    for (const auto& f : frames) {
        ofs.write(reinterpret_cast<const char*>(f.bytes.data()), static_cast<std::streamsize>(f.bytes.size()));
    }
    ofs.close();
    if (!ofs.good()) {
        std::filesystem::remove(tmpIco, ec);
        return false;
    }

    std::filesystem::rename(tmpIco, outIcoPath, ec);
    if (ec) {
        ec.clear();
        std::filesystem::copy_file(tmpIco, outIcoPath, std::filesystem::copy_options::overwrite_existing, ec);
        std::error_code rmEc;
        std::filesystem::remove(tmpIco, rmEc);
    }
    return !ec && std::filesystem::exists(outIcoPath, ec);
}

bool CreateOrUpdateProfileDesktopShortcut(const BrowserProfile& profile,
                                          const std::filesystem::path& exePath,
                                          const std::filesystem::path& profileDir,
                                          const std::filesystem::path& baseLogoPngPath,
                                          std::filesystem::path* outShortcutPath) {
    if (exePath.empty() || profileDir.empty()) return false;

    std::filesystem::path icoPath = profileDir / L"profile_shortcut.ico";
    if (!GenerateProfileShortcutIcon(profile, baseLogoPngPath, icoPath, profileDir)) {
        return false;
    }

    std::filesystem::path targetLnk = GetDefaultProfileShortcutPath(profile);
    if (targetLnk.empty()) return false;

    std::filesystem::path existingLnk;
    bool hadExisting = FindExistingProfileDesktopShortcut(profile.id, &existingLnk);
    if (hadExisting && existingLnk != targetLnk) {
        std::error_code ec;
        std::filesystem::remove(existingLnk, ec);
    }

    ComInitGuard com;
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&psl))) || !psl) {
        return false;
    }

    std::string cleanProfileId = ProfileManager::SanitizeProfileId(profile.id);
    if (cleanProfileId.empty()) {
        psl->Release();
        return false;
    }
    std::wstring args = L"--profile=\"" + Utf8ToWideLocal(cleanProfileId) + L"\"";
    std::wstring desc = L"Adenix Browser (" + profile.name + L")";
    std::wstring workDir = exePath.parent_path().wstring();

    psl->SetPath(exePath.c_str());
    psl->SetArguments(args.c_str());
    psl->SetWorkingDirectory(workDir.c_str());
    psl->SetDescription(desc.c_str());
    psl->SetIconLocation(icoPath.c_str(), 0);

    IPropertyStore* pps = nullptr;
    if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&pps))) && pps) {
        static const PROPERTYKEY kAppUserModelIdKey = {
            {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}},
            5
        };
        std::wstring appId = BuildProfileAppUserModelId(profile.id);
        PROPVARIANT pv{};
        pv.vt = VT_LPWSTR;
        pv.pwszVal = const_cast<LPWSTR>(appId.c_str());
        pps->SetValue(kAppUserModelIdKey, pv);
        pps->Commit();
        pps->Release();
    }

    bool saved = false;
    IPersistFile* ppf = nullptr;
    if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
        saved = SUCCEEDED(ppf->Save(targetLnk.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();

    if (saved) {
        if (outShortcutPath) *outShortcutPath = targetLnk;
        SHChangeNotify(hadExisting ? SHCNE_UPDATEITEM : SHCNE_CREATE,
                       SHCNF_PATHW | SHCNF_FLUSHNOWAIT,
                       targetLnk.c_str(),
                       nullptr);
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return saved;
}

bool SyncProfileDesktopShortcutIfPresent(const BrowserProfile& profile,
                                         const std::filesystem::path& exePath,
                                         const std::filesystem::path& profileDir,
                                         const std::filesystem::path& baseLogoPngPath) {
    std::filesystem::path existing;
    if (!FindExistingProfileDesktopShortcut(profile.id, &existing)) {
        return false;
    }
    return CreateOrUpdateProfileDesktopShortcut(profile, exePath, profileDir, baseLogoPngPath, nullptr);
}

bool DeleteProfileDesktopShortcut(const std::string& profileId) {
    std::filesystem::path existing;
    if (!FindExistingProfileDesktopShortcut(profileId, &existing)) {
        return false;
    }
    std::error_code ec;
    bool removed = std::filesystem::remove(existing, ec);
    if (removed) {
        SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, existing.c_str(), nullptr);
    }
    return removed;
}

} // namespace adenix
