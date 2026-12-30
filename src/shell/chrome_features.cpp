#include "main_window.h"
#include "shell_dialog_helper.h"
#include "../profiles/profile_manager.h"
#include "../storage/database_manager.h"
#include "../utils/qr_generator.h"

#include <algorithm>
#include <cmath>
#include <windows.h>
#include <unknwn.h>
#include <objidl.h>
#include <commdlg.h>
#include <cctype>
#include <cwctype>
#include <dwmapi.h>
#include <gdiplus.h>
#include "modern_ui_helpers.h"
#include <windowsx.h>
#include <iomanip>
#include <shlobj.h>
#include <shobjidl.h>
#include <sstream>

namespace adenix {
namespace {

std::string WideToUtf8Local(const std::wstring &w) {
  if (w.empty())
    return "";
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr,
                              nullptr);
  if (n <= 1)
    return "";
  std::string s(static_cast<size_t>(n - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
  return s;
}

bool CopyTextToClipboard(HWND owner, const std::wstring &text) {
  if (!OpenClipboard(owner))
    return false;
  EmptyClipboard();
  size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!hMem) {
    CloseClipboard();
    return false;
  }
  void *ptr = GlobalLock(hMem);
  if (ptr) {
    memcpy(ptr, text.c_str(), bytes);
    GlobalUnlock(hMem);
  }
  if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
    GlobalFree(hMem);
    CloseClipboard();
    return false;
  }
  CloseClipboard();
  return true;
}

bool GetPngEncoderClsid(CLSID *outClsid) {
  UINT num = 0, size = 0;
  Gdiplus::GetImageEncodersSize(&num, &size);
  if (size == 0)
    return false;
  std::vector<uint8_t> buf(size);
  auto *encoders = reinterpret_cast<Gdiplus::ImageCodecInfo *>(buf.data());
  if (Gdiplus::GetImageEncoders(num, size, encoders) != Gdiplus::Ok)
    return false;
  for (UINT i = 0; i < num; ++i) {
    if (wcscmp(encoders[i].MimeType, L"image/png") == 0) {
      *outClsid = encoders[i].Clsid;
      return true;
    }
  }
  return false;
}

void ApplyThemedDialogChrome(HWND hwnd, bool isDark, COLORREF /*captionCol*/) {
  BOOL dark = isDark ? TRUE : FALSE;
  DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
  DWORD cornerPref = 2; // DWMWCP_ROUND
  DwmSetWindowAttribute(hwnd, 33, &cornerPref, sizeof(cornerPref));
}

const wchar_t *ResolveModernUiFontFace() {
  static wchar_t s_face[64] = L"";
  if (s_face[0] != L'\0')
    return s_face;
  bool hasVar = false;
  HDC hdc = GetDC(nullptr);
  if (hdc) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Segoe UI Variable Text");
    EnumFontFamiliesExW(
        hdc, &lf,
        [](const LOGFONTW *, const TEXTMETRICW *, DWORD, LPARAM lp) -> int {
          *reinterpret_cast<bool *>(lp) = true;
          return 0;
        },
        reinterpret_cast<LPARAM>(&hasVar), 0);
    ReleaseDC(nullptr, hdc);
  }
  wcscpy_s(s_face, hasVar ? L"Segoe UI Variable Text" : L"Segoe UI");
  return s_face;
}

HFONT CreateUiFont(int height, int weight = FW_NORMAL) {
  return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                     ResolveModernUiFontFace());
}

struct ModernCardColors {
  COLORREF bg;
  COLORREF surface;
  COLORREF inputBg;
  COLORREF border;
  COLORREF div;
  COLORREF textMain;
  COLORREF textSub;
  COLORREF accent;
};

ModernCardColors MakeModalPalette(const ThemeColors &colors, bool isDark) {
  ModernCardColors p{};
  p.bg = isDark ? RGB(26, 30, 42) : RGB(249, 250, 252);
  p.surface = isDark ? RGB(20, 24, 34) : RGB(255, 255, 255);
  p.inputBg = isDark ? RGB(18, 22, 32) : RGB(243, 246, 250);
  p.border = isDark ? RGB(54, 62, 84) : RGB(212, 219, 230);
  p.div = isDark ? RGB(42, 48, 66) : RGB(228, 233, 242);
  p.textMain = isDark ? RGB(241, 245, 249) : RGB(15, 23, 42);
  p.textSub = isDark ? RGB(148, 163, 184) : RGB(95, 107, 124);
  p.accent = colors.accent;
  return p;
}

void DrawModernModalCardBase(Gdiplus::Graphics &g, HDC memDC, int cw, int ch,
                             const ModernCardColors &pal, bool isDark,
                             ModernBadgeKind badge, COLORREF washRgb,
                             const std::wstring &title, const std::wstring &sub,
                             HFONT hFontTitle, HFONT hFontSub,
                             RECT &outCloseRc, bool closeHovered) {
  g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
  g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

  RECT fullRc = {0, 0, cw, ch};
  Gdiplus::SolidBrush clearBr(GpClr(pal.bg));
  GpFillWinRect(g, clearBr, fullRc);

  Gdiplus::Color cardBdr = GpClr(pal.border);
  GpFillRoundRect(g, 0.5f, 0.5f, static_cast<float>(cw) - 1.0f,
                  static_cast<float>(ch) - 1.0f, 14.0f, GpClr(pal.bg), &cardBdr, 1.0f);

  Gdiplus::Color hdrTop(isDark ? 34 : 20, GetRValue(washRgb), GetGValue(washRgb), GetBValue(washRgb));
  Gdiplus::Color hdrBot(0, GetRValue(washRgb), GetGValue(washRgb), GetBValue(washRgb));
  Gdiplus::LinearGradientBrush hdrWash(
      Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(0.0f, 64.0f), hdrTop, hdrBot);
  g.FillRectangle(&hdrWash, 1.0f, 1.0f, static_cast<float>(cw) - 2.0f, 63.0f);

  Gdiplus::Pen divPen(GpClr(pal.div), 1.0f);
  g.DrawLine(&divPen, 20.0f, 64.0f, static_cast<float>(cw) - 20.0f, 64.0f);

  DrawModernBadgeGdiPlus(g, 22.0f, 16.0f, 32.0f, badge, isDark);

  SetBkMode(memDC, TRANSPARENT);
  HGDIOBJ oldF = SelectObject(memDC, hFontTitle);
  SetTextColor(memDC, pal.textMain);
  RECT titleRc = {64, 14, cw - 52, 36};
  DrawTextW(memDC, title.c_str(), -1, &titleRc,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

  SelectObject(memDC, hFontSub);
  SetTextColor(memDC, pal.textSub);
  RECT subRc = {64, 35, cw - 52, 53};
  DrawTextW(memDC, sub.c_str(), -1, &subRc,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(memDC, oldF);

  outCloseRc = {cw - 42, 18, cw - 14, 46};
  DrawModernCloseButtonGdiPlus(g, outCloseRc, closeHovered, isDark);
}

void DrawSmallPillTag(Gdiplus::Graphics &g, HDC memDC, int x, int y, int w, int h,
                      const std::wstring &txt, HFONT hFont, COLORREF bgCol, COLORREF fgCol) {
  Gdiplus::Color bdr(90, GetRValue(fgCol), GetGValue(fgCol), GetBValue(fgCol));
  GpFillRoundRect(g, static_cast<float>(x), static_cast<float>(y),
                  static_cast<float>(w), static_cast<float>(h), 6.0f,
                  GpClr(bgCol), &bdr, 1.0f);
  HGDIOBJ prevF = SelectObject(memDC, hFont);
  SetTextColor(memDC, fgCol);
  RECT rc = {x, y, x + w, y + h};
  DrawTextW(memDC, txt.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(memDC, prevF);
}

// ============================================================================
// Pure C++ Safe Omnibox Math Evaluator
// ============================================================================
class MathParser {
public:
  explicit MathParser(const std::wstring &s) : s_(s) {}

  bool Parse(double &outVal) {
    SkipWs();
    if (pos_ < s_.size() && s_[pos_] == L'=') {
      ++pos_;
      SkipWs();
    }
    if (pos_ >= s_.size())
      return false;
    outVal = ParseExpr();
    SkipWs();
    if (ok_ && pos_ == s_.size() && std::isfinite(outVal) && hasOperator_) {
      return true;
    }
    return false;
  }

private:
  void SkipWs() {
    while (pos_ < s_.size() && iswspace(s_[pos_]))
      ++pos_;
  }

  double ParseExpr() {
    double v = ParseTerm();
    while (ok_) {
      SkipWs();
      if (pos_ < s_.size() && (s_[pos_] == L'+' || s_[pos_] == L'-')) {
        wchar_t op = s_[pos_++];
        hasOperator_ = true;
        double rhs = ParseTerm();
        v = (op == L'+') ? (v + rhs) : (v - rhs);
      } else {
        break;
      }
    }
    return v;
  }

  double ParseTerm() {
    double v = ParsePower();
    while (ok_) {
      SkipWs();
      if (pos_ < s_.size() &&
          (s_[pos_] == L'*' || s_[pos_] == L'/' || s_[pos_] == L'%')) {
        wchar_t op = s_[pos_++];
        hasOperator_ = true;
        double rhs = ParsePower();
        if (op == L'*') {
          v *= rhs;
        } else if (op == L'/') {
          if (std::fabs(rhs) < 1e-15) {
            ok_ = false;
            return 0.0;
          }
          v /= rhs;
        } else {
          if (std::fabs(rhs) < 1e-15) {
            ok_ = false;
            return 0.0;
          }
          v = std::fmod(v, rhs);
        }
      } else {
        break;
      }
    }
    return v;
  }

  double ParsePower() {
    double base = ParseUnary();
    SkipWs();
    if (ok_ && pos_ < s_.size() && s_[pos_] == L'^') {
      ++pos_;
      hasOperator_ = true;
      double exp = ParsePower();
      return std::pow(base, exp);
    }
    return base;
  }

  double ParseUnary() {
    SkipWs();
    if (pos_ < s_.size() && (s_[pos_] == L'+' || s_[pos_] == L'-')) {
      wchar_t op = s_[pos_++];
      double v = ParseUnary();
      return (op == L'-') ? -v : v;
    }
    return ParsePrimary();
  }

  double ParsePrimary() {
    SkipWs();
    if (pos_ >= s_.size()) {
      ok_ = false;
      return 0.0;
    }
    if (s_[pos_] == L'(') {
      ++pos_;
      double v = ParseExpr();
      SkipWs();
      if (pos_ < s_.size() && s_[pos_] == L')') {
        ++pos_;
        return v;
      }
      ok_ = false;
      return 0.0;
    }
    if (iswalpha(s_[pos_])) {
      size_t start = pos_;
      while (pos_ < s_.size() && iswalpha(s_[pos_]))
        ++pos_;
      std::wstring ident = s_.substr(start, pos_ - start);
      for (auto &ch : ident)
        ch = static_cast<wchar_t>(towlower(ch));
      if (ident == L"pi") {
        hasOperator_ = true;
        return 3.14159265358979323846;
      }
      if (ident == L"sqrt") {
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == L'(') {
          ++pos_;
          double arg = ParseExpr();
          SkipWs();
          if (pos_ < s_.size() && s_[pos_] == L')' && arg >= 0.0) {
            ++pos_;
            hasOperator_ = true;
            return std::sqrt(arg);
          }
        }
      }
      ok_ = false;
      return 0.0;
    }
    if (iswdigit(s_[pos_]) || s_[pos_] == L'.') {
      size_t start = pos_;
      bool seenDot = false;
      while (pos_ < s_.size() && (iswdigit(s_[pos_]) || s_[pos_] == L'.')) {
        if (s_[pos_] == L'.') {
          if (seenDot) {
            ok_ = false;
            return 0.0;
          }
          seenDot = true;
        }
        ++pos_;
      }
      try {
        return std::stod(s_.substr(start, pos_ - start));
      } catch (...) {
        ok_ = false;
        return 0.0;
      }
    }
    ok_ = false;
    return 0.0;
  }

  std::wstring s_;
  size_t pos_ = 0;
  bool ok_ = true;
  bool hasOperator_ = false;
};

struct ModalPumpHelper {
  static void RunModalLoop(HWND dlg, HWND owner, bool &isDone) {
    if (owner && IsWindow(owner))
      EnableWindow(owner, FALSE);
    MSG msg;
    while (!isDone && IsWindow(dlg)) {
      BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
      if (gm <= 0) {
        if (gm == 0) PostQuitMessage(static_cast<int>(msg.wParam));
        break;
      }
      if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
        PostMessageW(dlg, WM_CLOSE, 0, 0);
        continue;
      }
      if (!IsDialogMessageW(dlg, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
    if (owner && IsWindow(owner)) {
      EnableWindow(owner, TRUE);
      SetActiveWindow(owner);
    }
    if (IsWindow(dlg)) {
      DestroyWindow(dlg);
    }
  }
};

struct QrDialogState {
  QrMatrix qr;
  std::wstring url;
  ThemeColors colors;
  ModernCardColors pal;
  bool isDark = true;
  bool isIndo = true;
  bool done = false;
  bool closeHovered = false;
  RECT rClose = {0, 0, 0, 0};
  HWND hBtnCopy = nullptr;
  HWND hBtnSave = nullptr;
  HWND hBtnClose = nullptr;
  HBRUSH hBgBrush = nullptr;
  HFONT hFont = nullptr;
  HFONT hFontBold = nullptr;
  HFONT hFontSub = nullptr;
  HFONT hFontBtn = nullptr;
};

LRESULT CALLBACK QrDialogWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                 LPARAM lParam) {
  auto *st = reinterpret_cast<QrDialogState *>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (uMsg) {
  case WM_NCCREATE: {
    auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
    st = reinterpret_cast<QrDialogState *>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  case WM_CREATE: {
    if (!st)
      return -1;
    ApplyThemedDialogChrome(hwnd, st->isDark, st->colors.bgDark);
    st->pal = MakeModalPalette(st->colors, st->isDark);
    st->hBgBrush = CreateSolidBrush(st->pal.bg);
    st->hFont = CreateUiFont(-12);
    st->hFontSub = CreateUiFont(-11);
    st->hFontBold = CreateUiFont(-15, FW_BOLD);
    st->hFontBtn = CreateUiFont(-13, FW_SEMIBOLD);

    st->hBtnCopy = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Salin URL" : L"Copy URL",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 24, 392, 114, 36, hwnd,
        reinterpret_cast<HMENU>(101), nullptr, nullptr);
    st->hBtnSave = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Simpan PNG" : L"Save PNG",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 148, 392, 114, 36, hwnd,
        reinterpret_cast<HMENU>(102), nullptr, nullptr);
    st->hBtnClose = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Tutup" : L"Close",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 272, 392, 116, 36, hwnd,
        reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
    for (HWND b : {st->hBtnCopy, st->hBtnSave, st->hBtnClose}) {
      SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBtn), TRUE);
      AttachModernButtonHoverTracking(b);
    }
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    if (HandlePopupFadeTimer(hwnd, wParam))
      return 0;
    break;
  case WM_NCHITTEST: {
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(hwnd, &pt);
      if (pt.y >= 0 && pt.y < 64 && !PtInRect(&st->rClose, pt)) {
        return HTCAPTION;
      }
    }
    break;
  }
  case WM_MOUSEMOVE: {
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      bool hov = PtInRect(&st->rClose, pt) != FALSE;
      if (hov != st->closeHovered) {
        st->closeHovered = hov;
        TRACKMOUSEEVENT tme = {sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        InvalidateRect(hwnd, &st->rClose, FALSE);
      }
    }
    return 0;
  }
  case WM_MOUSELEAVE:
    if (st && st->closeHovered) {
      st->closeHovered = false;
      InvalidateRect(hwnd, &st->rClose, FALSE);
    }
    return 0;
  case WM_SETCURSOR:
    if (st && LOWORD(lParam) == HTCLIENT) {
      POINT pt{};
      GetCursorPos(&pt);
      ScreenToClient(hwnd, &pt);
      if (PtInRect(&st->rClose, pt)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
    }
    break;
  case WM_LBUTTONUP:
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (PtInRect(&st->rClose, pt)) {
        st->done = true;
        return 0;
      }
    }
    break;
  case WM_DRAWITEM: {
    auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lParam);
    if (st && dis && (dis->CtlID == 101 || dis->CtlID == 102 || dis->CtlID == IDCANCEL)) {
      DrawModernOwnerPillButton(dis, st->hFontBtn, st->pal.bg, st->pal.accent,
                                st->pal.textMain, st->pal.border,
                                dis->CtlID == 101, st->isDark);
      return TRUE;
    }
    break;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (st && rc.right > 0 && rc.bottom > 0) {
      int cw = rc.right, ch = rc.bottom;
      HDC memDC = CreateCompatibleDC(hdc);
      HBITMAP memBmp = CreateCompatibleBitmap(hdc, cw, ch);
      HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

      Gdiplus::Graphics g(memDC);
      DrawModernModalCardBase(
          g, memDC, cw, ch, st->pal, st->isDark, ModernBadgeKind::QrCode,
          RGB(6, 182, 212),
          st->isIndo ? L"Kode QR Halaman Ini" : L"QR Code for This Page",
          st->isIndo ? L"Pindai untuk membuka di perangkat lain"
                     : L"Scan to open on another device",
          st->hFontBold, st->hFontSub, st->rClose, st->closeHovered);

      // Rounded quiet-zone card + QR modules
      int cardSize = 244;
      int cardX = (cw - cardSize) / 2;
      int cardY = 80;
      Gdiplus::Color cardBdr = GpClr(st->pal.border);
      GpFillRoundRect(g, static_cast<float>(cardX), static_cast<float>(cardY),
                      static_cast<float>(cardSize), static_cast<float>(cardSize),
                      12.0f, Gdiplus::Color(255, 255, 255, 255), &cardBdr, 1.0f);

      if (st->qr.IsValid()) {
        int quiet = 2;
        int totalMods = st->qr.size + quiet * 2;
        int modPx = (std::max)(2, (cardSize - 20) / totalMods);
        int qrPx = st->qr.size * modPx;
        int startX = cardX + (cardSize - qrPx) / 2;
        int startY = cardY + (cardSize - qrPx) / 2;
        Gdiplus::SolidBrush darkBr(Gdiplus::Color(255, 15, 23, 42));
        for (int y = 0; y < st->qr.size; ++y) {
          for (int x = 0; x < st->qr.size; ++x) {
            if (st->qr.At(x, y)) {
              g.FillRectangle(&darkBr, startX + x * modPx, startY + y * modPx,
                              modPx, modPx);
            }
          }
        }
      } else {
        HGDIOBJ oldF = SelectObject(memDC, st->hFont);
        SetTextColor(memDC, RGB(220, 38, 38));
        RECT errRc = {cardX + 14, cardY + 14, cardX + cardSize - 14, cardY + cardSize - 14};
        DrawTextW(memDC,
                  st->isIndo ? L"URL terlalu panjang untuk Kode QR (>367 byte)"
                             : L"URL is too long for QR Code (>367 bytes)",
                  -1, &errRc, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
        SelectObject(memDC, oldF);
      }

      // Rounded URL pill beneath QR
      Gdiplus::Color urlBdr = GpClr(st->pal.div);
      GpFillRoundRect(g, 24.0f, 338.0f, static_cast<float>(cw - 48), 36.0f, 9.0f,
                      GpClr(st->pal.inputBg), &urlBdr, 1.0f);
      HGDIOBJ oldF = SelectObject(memDC, st->hFont);
      SetTextColor(memDC, st->pal.textSub);
      RECT urlRc = {34, 338, cw - 34, 374};
      DrawTextW(memDC, st->url.c_str(), -1, &urlRc,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      SelectObject(memDC, oldF);

      BitBlt(hdc, 0, 0, cw, ch, memDC, 0, 0, SRCCOPY);
      SelectObject(memDC, oldBmp);
      DeleteObject(memBmp);
      DeleteDC(memDC);
    }
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_COMMAND: {
    if (!st)
      break;
    WORD id = LOWORD(wParam);
    if (id == 101) {
      CopyTextToClipboard(hwnd, st->url);
      SetWindowTextW(st->hBtnCopy, st->isIndo ? L"✓ Tersalin" : L"✓ Copied");
      InvalidateRect(st->hBtnCopy, nullptr, FALSE);
      return 0;
    }
    if (id == 102 && st->qr.IsValid()) {
      shell_dialogs::FileDialogOptions dlgOpts;
      dlgOpts.owner = hwnd;
      dlgOpts.title = st->isIndo ? L"Simpan Kode QR sebagai PNG" : L"Save QR Code as PNG";
      dlgOpts.defaultFileName = L"adenix-qr.png";
      dlgOpts.defaultExt = L"png";
      dlgOpts.filters = {{L"PNG Image (*.png)", L"*.png"}};
      std::wstring chosen = shell_dialogs::PickSaveFile(dlgOpts);
      if (!chosen.empty() && IsWindow(hwnd)) {
        const int quiet = 4;
        const int scale = 8;
        int imgPx = (st->qr.size + quiet * 2) * scale;
        Gdiplus::Bitmap bmp(imgPx, imgPx, PixelFormat32bppARGB);
        Gdiplus::Graphics g(&bmp);
        g.Clear(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::SolidBrush black(Gdiplus::Color(255, 0, 0, 0));
        for (int y = 0; y < st->qr.size; ++y) {
          for (int x = 0; x < st->qr.size; ++x) {
            if (st->qr.At(x, y)) {
              g.FillRectangle(&black, (x + quiet) * scale, (y + quiet) * scale,
                              scale, scale);
            }
          }
        }
        CLSID pngClsid{};
        if (GetPngEncoderClsid(&pngClsid)) {
          bmp.Save(chosen.c_str(), &pngClsid, nullptr);
        }
      }
      return 0;
    }
    if (id == IDCANCEL || id == IDOK) {
      st->done = true;
      return 0;
    }
    break;
  }
  case WM_CLOSE:
    if (st)
      st->done = true;
    return 0;
  case WM_DESTROY:
    RemovePropW(hwnd, L"AdenixPopAlpha");
    if (st) {
      if (st->hBgBrush) DeleteObject(st->hBgBrush);
      if (st->hFont) DeleteObject(st->hFont);
      if (st->hFontSub) DeleteObject(st->hFontSub);
      if (st->hFontBold) DeleteObject(st->hFontBold);
      if (st->hFontBtn) DeleteObject(st->hFontBtn);
    }
    return 0;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

// ============================================================================
// Chrome-Style Tab Search Dropdown (Ctrl+Shift+A & Top-Left Chevron)
// ============================================================================
struct TabSearchEntry {
  bool isOpenTab = true;
  bool isAudioVideo = false;
  bool isActive = false;
  bool isPinned = false;
  bool isMuted = false;
  uint32_t tabId = 0;
  size_t recentRevIdx = 0;
  uint64_t idleSeconds = 0;
  std::wstring title;
  std::wstring url;
  std::wstring host;
  std::wstring subtitle;
  std::wstring groupTitle;
  uint32_t groupColorRgb = 0;
};

struct TabSearchDisplayRow {
  enum class Kind { SectionHeader, RecentlyClosedHeader, TabItem };
  Kind kind = Kind::TabItem;
  std::wstring text;
  size_t entryIdx = 0;
  int y = 0;
  int h = 50;
};

struct TabSearchState {
  MainWindow *mw = nullptr;
  std::vector<TabSearchEntry> allEntries;
  std::vector<TabSearchDisplayRow> rows;
  ThemeColors colors;
  bool isDark = true;
  bool isIndo = true;
  bool done = false;
  bool closedCollapsed = false;
  bool closedByDeactivate = false;
  int popupW = 368;
  int popupH = 404;
  int headerH = 56;
  int totalContentH = 0;
  int scrollOffset = 0;
  int scrollTarget = 0;
  float scrollAnim = 0.0f;
  BYTE popupAlpha = 155;
  int selectedRowIdx = -1;
  int hoveredRowIdx = -1;
  bool hoveredCloseBtn = false;
  bool mouseTracked = false;
  HWND hEdit = nullptr;
  HBRUSH hBgBrush = nullptr;
  HBRUSH hInputBrush = nullptr;
  HFONT hFontTitle = nullptr;
  HFONT hFontEdit = nullptr;
  HFONT hFontSub = nullptr;
  HFONT hFontHdr = nullptr;
  HFONT hFontBadge = nullptr;
};

Gdiplus::Color TsGpClr(COLORREF c, BYTE alpha = 255) {
  return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void TsFillRoundRect(Gdiplus::Graphics &g, float x, float y, float w, float h,
                     float r, const Gdiplus::Color &fillClr,
                     const Gdiplus::Color *borderClr = nullptr,
                     float borderWidth = 1.0f) {
  if (w <= 0.0f || h <= 0.0f) return;
  float maxR = (std::min)(w, h) * 0.5f;
  float rr = (std::min)(r, maxR);
  float d = rr * 2.0f;
  Gdiplus::GraphicsPath path;
  if (d <= 0.5f) {
    path.AddRectangle(Gdiplus::RectF(x, y, w, h));
  } else {
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
  }
  Gdiplus::SolidBrush br(fillClr);
  g.FillPath(&br, &path);
  if (borderClr) {
    Gdiplus::Pen pen(*borderClr, borderWidth);
    g.DrawPath(&pen, &path);
  }
}

std::wstring TsExtractHost(const std::wstring &url) {
  if (url.empty()) return L"";
  if (url.rfind(L"adenix://", 0) == 0) return url;
  std::wstring h = url;
  size_t scheme = h.find(L"://");
  if (scheme != std::wstring::npos) h = h.substr(scheme + 3);
  size_t slash = h.find(L'/');
  if (slash != std::wstring::npos) h = h.substr(0, slash);
  size_t q = h.find(L'?');
  if (q != std::wstring::npos) h = h.substr(0, q);
  if (h.rfind(L"www.", 0) == 0) h = h.substr(4);
  return h;
}

std::wstring TsFormatRelativeTime(uint64_t secs, bool isActive, bool isOpen,
                                  bool isIndo) {
  if (!isOpen) {
    return isIndo ? L"Baru saja ditutup" : L"Recently closed";
  }
  if (isActive) {
    return isIndo ? L"Aktif sekarang" : L"Active now";
  }
  if (secs < 60) {
    uint64_t s = (std::max)(uint64_t{1}, secs);
    return isIndo ? (std::to_wstring(s) + L" dtk lalu")
                  : (std::to_wstring(s) + (s == 1 ? L" sec ago" : L" secs ago"));
  }
  if (secs < 3600) {
    uint64_t m = secs / 60;
    return isIndo ? (std::to_wstring(m) + L" mnt lalu")
                  : (std::to_wstring(m) + (m == 1 ? L" min ago" : L" mins ago"));
  }
  uint64_t h = secs / 3600;
  if (h < 24) {
    return isIndo ? (std::to_wstring(h) + L" jam lalu")
                  : (std::to_wstring(h) + (h == 1 ? L" hr ago" : L" hrs ago"));
  }
  uint64_t d = h / 24;
  return isIndo ? (std::to_wstring(d) + L" hari lalu")
                : (std::to_wstring(d) + (d == 1 ? L" day ago" : L" days ago"));
}

void PopulateTabSearchEntries(TabSearchState *st) {
  if (!st || !st->mw || !st->mw->GetTabManager()) return;
  st->allEntries.clear();
  auto *tm = st->mw->GetTabManager();
  for (const auto &t : tm->GetTabs()) {
    if (!t) continue;
    TabSearchEntry e;
    e.isOpenTab = true;
    e.isAudioVideo = t->IsPlayingAudio();
    e.isActive = t->IsActive();
    e.isPinned = t->IsPinned();
    e.isMuted = t->IsMuted();
    e.tabId = t->GetId();
    e.idleSeconds = t->GetIdleDurationSeconds();
    e.title = t->GetTitle().empty() ? L"New Tab" : t->GetTitle();
    e.url = t->GetUrl();
    e.host = TsExtractHost(e.url);
    if (t->GetGroupId() != 0) {
      if (const auto *grp = tm->GetGroup(t->GetGroupId())) {
        e.groupTitle = grp->title;
        e.groupColorRgb = grp->colorRgb;
      }
    }
    std::wstring rel = TsFormatRelativeTime(e.idleSeconds, e.isActive, true, st->isIndo);
    e.subtitle = e.host.empty() ? rel : (e.host + L"  •  " + rel);
    st->allEntries.push_back(std::move(e));
  }

  const auto &closed = st->mw->GetRecentlyClosedTabs();
  size_t revIdx = 0;
  for (auto it = closed.rbegin(); it != closed.rend(); ++it, ++revIdx) {
    TabSearchEntry e;
    e.isOpenTab = false;
    e.recentRevIdx = revIdx;
    e.title = it->first.empty() ? it->second : it->first;
    e.url = it->second;
    e.host = TsExtractHost(e.url);
    std::wstring rel = TsFormatRelativeTime(0, false, false, st->isIndo);
    e.subtitle = e.host.empty() ? rel : (e.host + L"  •  " + rel);
    st->allEntries.push_back(std::move(e));
  }
}

void RebuildTabSearchRows(TabSearchState *st, HWND hwnd = nullptr) {
  if (!st) return;
  wchar_t buf[256] = {};
  if (st->hEdit) {
    GetWindowTextW(st->hEdit, buf, 256);
  }
  std::wstring q = buf;
  for (auto &c : q) c = static_cast<wchar_t>(towlower(c));

  std::vector<size_t> audioIdx, openIdx, closedIdx;
  for (size_t i = 0; i < st->allEntries.size(); ++i) {
    const auto &e = st->allEntries[i];
    std::wstring lt = e.title, lu = e.url, lg = e.groupTitle;
    for (auto &c : lt) c = static_cast<wchar_t>(towlower(c));
    for (auto &c : lu) c = static_cast<wchar_t>(towlower(c));
    for (auto &c : lg) c = static_cast<wchar_t>(towlower(c));
    bool match = q.empty() || lt.find(q) != std::wstring::npos ||
                 lu.find(q) != std::wstring::npos ||
                 lg.find(q) != std::wstring::npos;
    if (!match) continue;
    if (e.isOpenTab && e.isAudioVideo) audioIdx.push_back(i);
    else if (e.isOpenTab) openIdx.push_back(i);
    else closedIdx.push_back(i);
  }

  st->rows.clear();
  int curY = 4;
  auto addHeader = [&](TabSearchDisplayRow::Kind k, const std::wstring &txt) {
    TabSearchDisplayRow r;
    r.kind = k;
    r.text = txt;
    r.y = curY;
    r.h = 30;
    curY += r.h;
    st->rows.push_back(std::move(r));
  };
  auto addItems = [&](const std::vector<size_t> &indices) {
    for (size_t idx : indices) {
      TabSearchDisplayRow r;
      r.kind = TabSearchDisplayRow::Kind::TabItem;
      r.entryIdx = idx;
      r.y = curY;
      r.h = 54;
      curY += r.h;
      st->rows.push_back(std::move(r));
    }
  };

  if (!audioIdx.empty()) {
    addHeader(TabSearchDisplayRow::Kind::SectionHeader,
              st->isIndo ? L"Audio & Video" : L"Audio & Video");
    addItems(audioIdx);
  }
  if (!openIdx.empty()) {
    addHeader(TabSearchDisplayRow::Kind::SectionHeader,
              st->isIndo ? L"Tab Terbuka" : L"Open Tabs");
    addItems(openIdx);
  }
  if (!closedIdx.empty()) {
    addHeader(TabSearchDisplayRow::Kind::RecentlyClosedHeader,
              st->isIndo ? L"Baru Saja Ditutup" : L"Recently Closed");
    if (!st->closedCollapsed || !q.empty()) {
      addItems(closedIdx);
    }
  }

  st->totalContentH = curY + 6;
  int desiredH = (std::clamp)(st->headerH + st->totalContentH + 6, 152, 520);
  if (st->rows.empty()) desiredH = 172;
  st->popupH = desiredH;

  int viewH = (std::max)(40, st->popupH - st->headerH - 4);
  int maxScroll = (std::max)(0, st->totalContentH - viewH);
  st->scrollTarget = std::clamp(st->scrollTarget, 0, maxScroll);
  st->scrollOffset = std::clamp(st->scrollOffset, 0, maxScroll);
  st->scrollAnim = static_cast<float>(st->scrollOffset);

  // Select first interactive TabItem row
  st->selectedRowIdx = -1;
  for (int i = 0; i < static_cast<int>(st->rows.size()); ++i) {
    if (st->rows[i].kind == TabSearchDisplayRow::Kind::TabItem) {
      st->selectedRowIdx = i;
      break;
    }
  }

  if (hwnd && IsWindow(hwnd)) {
    SetWindowPos(hwnd, nullptr, 0, 0, st->popupW, st->popupH,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    DWORD cornerPref = 2; // DWMWCP_ROUND
    if (FAILED(DwmSetWindowAttribute(hwnd, 33, &cornerPref, sizeof(cornerPref)))) {
      HRGN rgn = CreateRoundRectRgn(0, 0, st->popupW + 1, st->popupH + 1, 20, 20);
      if (rgn) SetWindowRgn(hwnd, rgn, TRUE);
    }
    InvalidateRect(hwnd, nullptr, FALSE);
  }
}

void EnsureTabSearchRowVisible(TabSearchState *st, int rowIdx, HWND hwnd = nullptr) {
  if (!st || rowIdx < 0 || rowIdx >= static_cast<int>(st->rows.size())) return;
  const auto &r = st->rows[rowIdx];
  int viewH = (std::max)(40, st->popupH - st->headerH - 4);
  if (r.y < st->scrollTarget) {
    st->scrollTarget = r.y;
  } else if (r.y + r.h > st->scrollTarget + viewH) {
    st->scrollTarget = r.y + r.h - viewH;
  }
  int maxScroll = (std::max)(0, st->totalContentH - viewH);
  st->scrollTarget = std::clamp(st->scrollTarget, 0, maxScroll);
  if (hwnd && IsWindow(hwnd)) {
    SetTimer(hwnd, 882, 10, nullptr);
  } else {
    st->scrollOffset = st->scrollTarget;
    st->scrollAnim = static_cast<float>(st->scrollTarget);
  }
}

void ActivateTabSearchRow(TabSearchState *st, int rowIdx) {
  if (!st || rowIdx < 0 || rowIdx >= static_cast<int>(st->rows.size())) return;
  const auto &r = st->rows[rowIdx];
  if (r.kind == TabSearchDisplayRow::Kind::RecentlyClosedHeader) {
    st->closedCollapsed = !st->closedCollapsed;
    return;
  }
  if (r.kind != TabSearchDisplayRow::Kind::TabItem ||
      r.entryIdx >= st->allEntries.size()) {
    return;
  }
  const auto &e = st->allEntries[r.entryIdx];
  if (e.isOpenTab && st->mw && st->mw->GetTabManager()) {
    st->mw->GetTabManager()->SelectTab(e.tabId);
  } else if (!e.isOpenTab && st->mw) {
    st->mw->ReopenRecentlyClosedAt(e.recentRevIdx);
  }
  st->done = true;
}

LRESULT CALLBACK TabSearchWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                  LPARAM lParam) {
  auto *st = reinterpret_cast<TabSearchState *>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (uMsg) {
  case WM_NCCREATE: {
    auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
    st = reinterpret_cast<TabSearchState *>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  case WM_CREATE: {
    if (!st) return -1;
    DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33, &cornerPref, sizeof(cornerPref));
    BOOL dark = st->isDark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));

    COLORREF popBg = st->isDark ? RGB(26, 29, 38) : RGB(255, 255, 255);
    COLORREF inputBg = st->isDark ? RGB(19, 22, 30) : RGB(243, 245, 249);
    st->hBgBrush = CreateSolidBrush(popBg);
    st->hInputBrush = CreateSolidBrush(inputBg);
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    st->hFontTitle = CreateUiFont(-MulDiv(14, dpi, 96), FW_SEMIBOLD);
    st->hFontSub = CreateUiFont(-MulDiv(12, dpi, 96), FW_NORMAL);
    st->hFontHdr = CreateUiFont(-MulDiv(12, dpi, 96), FW_SEMIBOLD);
    st->hFontBadge = CreateUiFont(-MulDiv(11, dpi, 96), FW_SEMIBOLD);

    st->hEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 40, 19, 198, 22, hwnd,
        reinterpret_cast<HMENU>(201), nullptr, nullptr);
    st->hFontEdit = CreateUiFont(-MulDiv(14, dpi, 96), FW_NORMAL);
    SendMessageW(st->hEdit, WM_SETFONT,
                 reinterpret_cast<WPARAM>(st->hFontEdit ? st->hFontEdit : st->hFontTitle), TRUE);
    SendMessageW(st->hEdit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(st->isIndo ? L"Cari tab..."
                                                     : L"Search tabs..."));

    RebuildTabSearchRows(st, hwnd);
    SetLayeredWindowAttributes(hwnd, 0, st->popupAlpha, LWA_ALPHA);
    SetTimer(hwnd, 881, 10, nullptr);
    SetFocus(st->hEdit);
    return 0;
  }
  case WM_TIMER: {
    if (!st) break;
    if (wParam == 881) {
      if (st->popupAlpha < 255) {
        int nextA = static_cast<int>(st->popupAlpha) + 26;
        st->popupAlpha = static_cast<BYTE>((std::min)(255, nextA));
        SetLayeredWindowAttributes(hwnd, 0, st->popupAlpha, LWA_ALPHA);
      } else {
        KillTimer(hwnd, 881);
      }
      return 0;
    }
    if (wParam == 882) {
      float diff = static_cast<float>(st->scrollTarget) - st->scrollAnim;
      if (std::fabs(diff) <= 0.6f) {
        st->scrollAnim = static_cast<float>(st->scrollTarget);
        st->scrollOffset = st->scrollTarget;
        KillTimer(hwnd, 882);
      } else {
        st->scrollAnim += diff * 0.30f;
        st->scrollOffset = static_cast<int>(std::lround(st->scrollAnim));
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    break;
  }
  case WM_ACTIVATE: {
    if (st && LOWORD(wParam) == WA_INACTIVE) {
      HWND other = reinterpret_cast<HWND>(lParam);
      if (other != st->hEdit) {
        st->closedByDeactivate = true;
        st->done = true;
      }
    }
    return 0;
  }
  case WM_CTLCOLOREDIT:
    if (st && st->hInputBrush) {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      COLORREF inputBg = st->isDark ? RGB(19, 22, 30) : RGB(243, 245, 249);
      COLORREF txt = st->isDark ? RGB(241, 245, 249) : RGB(24, 28, 36);
      SetBkColor(hdc, inputBg);
      SetTextColor(hdc, txt);
      return reinterpret_cast<LRESULT>(st->hInputBrush);
    }
    break;
  case WM_MOUSEMOVE: {
    if (!st) break;
    if (!st->mouseTracked) {
      TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tme);
      st->mouseTracked = true;
    }
    int mx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
    int my = static_cast<int>(static_cast<short>(HIWORD(lParam)));
    int newHover = -1;
    bool newClose = false;
    if (my >= st->headerH) {
      int contentY = (my - st->headerH) + st->scrollOffset;
      for (int i = 0; i < static_cast<int>(st->rows.size()); ++i) {
        const auto &r = st->rows[i];
        if (contentY >= r.y && contentY < r.y + r.h) {
          if (r.kind != TabSearchDisplayRow::Kind::SectionHeader) {
            newHover = i;
            if (r.kind == TabSearchDisplayRow::Kind::TabItem &&
                r.entryIdx < st->allEntries.size() &&
                st->allEntries[r.entryIdx].isOpenTab &&
                mx >= st->popupW - 44 && mx <= st->popupW - 14) {
              newClose = true;
            }
          }
          break;
        }
      }
    }
    if (newHover != st->hoveredRowIdx || newClose != st->hoveredCloseBtn) {
      st->hoveredRowIdx = newHover;
      st->hoveredCloseBtn = newClose;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
    return 0;
  }
  case WM_MOUSELEAVE:
    if (st) {
      st->mouseTracked = false;
      if (st->hoveredRowIdx != -1 || st->hoveredCloseBtn) {
        st->hoveredRowIdx = -1;
        st->hoveredCloseBtn = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
    }
    return 0;
  case WM_MOUSEWHEEL: {
    if (!st) break;
    short delta = GET_WHEEL_DELTA_WPARAM(wParam);
    int viewH = (std::max)(40, st->popupH - st->headerH - 4);
    int maxScroll = (std::max)(0, st->totalContentH - viewH);
    st->scrollTarget = std::clamp(st->scrollTarget - (delta > 0 ? 58 : -58), 0, maxScroll);
    SetTimer(hwnd, 882, 10, nullptr);
    return 0;
  }
  case WM_LBUTTONDOWN: {
    if (!st) break;
    int mx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
    int my = static_cast<int>(static_cast<short>(HIWORD(lParam)));
    if (my < st->headerH) {
      SetFocus(st->hEdit);
      return 0;
    }
    int contentY = (my - st->headerH) + st->scrollOffset;
    for (int i = 0; i < static_cast<int>(st->rows.size()); ++i) {
      const auto &r = st->rows[i];
      if (contentY >= r.y && contentY < r.y + r.h) {
        if (r.kind == TabSearchDisplayRow::Kind::RecentlyClosedHeader) {
          st->closedCollapsed = !st->closedCollapsed;
          RebuildTabSearchRows(st, hwnd);
          return 0;
        }
        if (r.kind == TabSearchDisplayRow::Kind::TabItem &&
            r.entryIdx < st->allEntries.size()) {
          const auto &e = st->allEntries[r.entryIdx];
          if (e.isOpenTab && mx >= st->popupW - 44 && mx <= st->popupW - 14) {
            if (st->mw && st->mw->CloseTabById(e.tabId)) {
              PopulateTabSearchEntries(st);
              RebuildTabSearchRows(st, hwnd);
            }
            return 0;
          }
          ActivateTabSearchRow(st, i);
          return 0;
        }
      }
    }
    return 0;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (st && rc.right > 0 && rc.bottom > 0) {
      HDC memDC = CreateCompatibleDC(hdc);
      HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
      HGDIOBJ oldBmp = SelectObject(memDC, bmp);

      COLORREF bgCol = st->isDark ? RGB(26, 29, 38) : RGB(255, 255, 255);
      COLORREF inputBg = st->isDark ? RGB(19, 22, 30) : RGB(243, 245, 249);
      COLORREF inputBdr = st->isDark ? RGB(48, 55, 72) : RGB(224, 229, 238);
      COLORREF borderCol = st->isDark ? RGB(54, 60, 78) : RGB(218, 223, 232);
      COLORREF divCol = st->isDark ? RGB(40, 45, 60) : RGB(236, 239, 244);
      COLORREF rowHoverCol = st->isDark ? RGB(39, 45, 60) : RGB(241, 244, 249);
      COLORREF rowActiveCol = st->isDark ? RGB(33, 45, 68) : RGB(236, 243, 254);
      COLORREF textCol = st->isDark ? RGB(241, 245, 249) : RGB(24, 28, 36);
      COLORREF subCol = st->isDark ? RGB(148, 163, 184) : RGB(100, 110, 126);
      COLORREF hdrCol = st->isDark ? RGB(156, 168, 190) : RGB(90, 99, 115);
      COLORREF iconTileCol = st->isDark ? RGB(37, 42, 56) : RGB(241, 244, 248);

      HBRUSH bgBr = CreateSolidBrush(bgCol);
      FillRect(memDC, &rc, bgBr);
      DeleteObject(bgBr);

      RECT calcScRc = {0, 0, 0, 0};
      HGDIOBJ oldScCalcF = SelectObject(memDC, st->hFontBadge);
      DrawTextW(memDC, L"Ctrl+Shift+A", -1, &calcScRc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
      SelectObject(memDC, oldScCalcF);
      int scPillW = (std::max)(82, static_cast<int>(calcScRc.right - calcScRc.left) + 16);
      int scPillRight = rc.right - 18;
      int scPillLeft = scPillRight - scPillW;

      {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        // Sleek rounded search input pill
        Gdiplus::Color pillBdr = TsGpClr(inputBdr);
        TsFillRoundRect(g, 10.0f, 10.0f, static_cast<float>(rc.right - 20), 38.0f, 10.0f,
                        TsGpClr(inputBg), &pillBdr, 1.0f);
        // Magnifying glass vector icon inside search pill
        Gdiplus::Pen searchPen(TsGpClr(subCol), 1.65f);
        searchPen.SetStartCap(Gdiplus::LineCapRound);
        searchPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawEllipse(&searchPen, 20.0f, 21.5f, 11.0f, 11.0f);
        g.DrawLine(&searchPen, 29.2f, 30.7f, 33.2f, 34.7f);
        // Rounded shortcut keycap badge on right of search bar
        Gdiplus::Color kBdr = TsGpClr(st->isDark ? RGB(52, 60, 78) : RGB(214, 220, 230));
        Gdiplus::Color kFill = TsGpClr(st->isDark ? RGB(30, 35, 48) : RGB(255, 255, 255));
        TsFillRoundRect(g, static_cast<float>(scPillLeft), 17.0f,
                        static_cast<float>(scPillW), 24.0f, 6.0f,
                        kFill, &kBdr, 1.0f);
        // Subtle header divider line
        Gdiplus::Pen divPen(TsGpClr(divCol), 1.0f);
        g.DrawLine(&divPen, 0.0f, static_cast<float>(st->headerH),
                   static_cast<float>(rc.right), static_cast<float>(st->headerH));
      }

      SetBkMode(memDC, TRANSPARENT);
      HGDIOBJ oldFont = SelectObject(memDC, st->hFontBadge);
      SetTextColor(memDC, subCol);
      RECT shortcutRc = {scPillLeft, 17, scPillRight, 41};
      DrawTextW(memDC, L"Ctrl+Shift+A", -1, &shortcutRc,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);

      // Clip scrollable list region
      HRGN listClip = CreateRectRgn(0, st->headerH + 1, rc.right, rc.bottom - 2);
      SelectClipRgn(memDC, listClip);

      if (st->rows.empty()) {
        SelectObject(memDC, st->hFontSub);
        SetTextColor(memDC, subCol);
        RECT emptyRc = {16, st->headerH + 18, rc.right - 16, rc.bottom - 18};
        DrawTextW(memDC,
                  st->isIndo ? L"Tidak ada tab yang cocok dengan pencarian Anda."
                             : L"No matching tabs found.",
                  -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      } else {
        static const COLORREF kIconPalette[6] = {
            RGB(26, 115, 232), RGB(16, 185, 129), RGB(139, 92, 246),
            RGB(245, 158, 11), RGB(236, 72, 153), RGB(6, 182, 212)};

        for (int i = 0; i < static_cast<int>(st->rows.size()); ++i) {
          const auto &r = st->rows[i];
          int drawY = st->headerH + r.y - st->scrollOffset;
          if (drawY + r.h < st->headerH || drawY > rc.bottom) continue;

          if (r.kind == TabSearchDisplayRow::Kind::SectionHeader ||
              r.kind == TabSearchDisplayRow::Kind::RecentlyClosedHeader) {
            bool isHdrHover = (r.kind == TabSearchDisplayRow::Kind::RecentlyClosedHeader &&
                               st->hoveredRowIdx == i);
            if (isHdrHover) {
              HBRUSH hBr = CreateSolidBrush(rowHoverCol);
              RECT hr = {0, drawY, rc.right, drawY + r.h};
              FillRect(memDC, &hr, hBr);
              DeleteObject(hBr);
            }
            SelectObject(memDC, st->hFontHdr);
            SetTextColor(memDC, hdrCol);
            RECT hrTxt = {16, drawY, rc.right - 40, drawY + r.h};
            DrawTextW(memDC, r.text.c_str(), -1, &hrTxt,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            if (r.kind == TabSearchDisplayRow::Kind::RecentlyClosedHeader) {
              Gdiplus::Graphics cg(memDC);
              cg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
              Gdiplus::Pen cp(TsGpClr(subCol), 1.6f);
              cp.SetStartCap(Gdiplus::LineCapRound);
              cp.SetEndCap(Gdiplus::LineCapRound);
              cp.SetLineJoin(Gdiplus::LineJoinRound);
              float cx = static_cast<float>(rc.right - 24);
              float cy = drawY + r.h * 0.5f;
              if (st->closedCollapsed) {
                Gdiplus::PointF pts[3] = {{cx - 4.0f, cy - 2.0f}, {cx, cy + 2.5f}, {cx + 4.0f, cy - 2.0f}};
                cg.DrawLines(&cp, pts, 3);
              } else {
                Gdiplus::PointF pts[3] = {{cx - 4.0f, cy + 2.0f}, {cx, cy - 2.5f}, {cx + 4.0f, cy + 2.0f}};
                cg.DrawLines(&cp, pts, 3);
              }
            }
            continue;
          }

          if (r.entryIdx >= st->allEntries.size()) continue;
          const auto &e = st->allEntries[r.entryIdx];
          bool isRowHighlighted = (st->hoveredRowIdx == i || st->selectedRowIdx == i);
          if (isRowHighlighted || e.isActive) {
            Gdiplus::Graphics rg(memDC);
            rg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            COLORREF rFill = isRowHighlighted
                ? (e.isActive ? rowActiveCol : rowHoverCol)
                : (st->isDark ? RGB(31, 38, 54) : RGB(244, 248, 255));
            Gdiplus::Color actBdr(e.isActive ? 110 : 0, GetRValue(st->colors.accent),
                                  GetGValue(st->colors.accent), GetBValue(st->colors.accent));
            TsFillRoundRect(rg, 8.0f, static_cast<float>(drawY + 2),
                            static_cast<float>(rc.right - 16), static_cast<float>(r.h - 4), 10.0f,
                            TsGpClr(rFill), e.isActive ? &actBdr : nullptr, 1.0f);
            if (isRowHighlighted) {
              TsFillRoundRect(rg, 10.0f, static_cast<float>(drawY + 12), 3.0f,
                              static_cast<float>(r.h - 24), 1.5f, TsGpClr(st->colors.accent));
            }
          }

          // Rounded Favicon Tile (x=16, 32x32) with real site icon when cached
          float fx = 16.0f, fy = drawY + 11.0f;
          HICON hFav = (st->mw && !e.url.empty()) ? st->mw->LookupTabFavicon(e.url) : nullptr;
          {
            Gdiplus::Graphics fg(memDC);
            fg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            Gdiplus::Color tileBdr = TsGpClr(st->isDark ? RGB(50, 58, 76) : RGB(228, 233, 240));
            TsFillRoundRect(fg, fx, fy, 32.0f, 32.0f, 9.0f, TsGpClr(iconTileCol), &tileBdr, 1.0f);
            if (!hFav) {
              bool isInternal = (e.url.rfind(L"adenix://", 0) == 0);
              if (isInternal) {
                Gdiplus::Color embClr = TsGpClr(st->colors.accent);
                Gdiplus::Pen ep(embClr, 1.55f);
                fg.DrawEllipse(&ep, fx + 8.5f, fy + 8.5f, 15.0f, 15.0f);
                Gdiplus::SolidBrush dotBr(embClr);
                fg.FillEllipse(&dotBr, fx + 13.6f, fy + 13.6f, 4.8f, 4.8f);
              } else {
                size_t hVal = 0;
                for (wchar_t ch : e.host) hVal = hVal * 31 + static_cast<size_t>(ch);
                COLORREF palCol = kIconPalette[hVal % 6];
                TsFillRoundRect(fg, fx + 5.0f, fy + 5.0f, 22.0f, 22.0f, 6.0f, TsGpClr(palCol));
              }
            }
          }

          if (hFav) {
            DrawIconEx(memDC, static_cast<int>(fx) + 8, static_cast<int>(fy) + 8,
                       hFav, 16, 16, 0, nullptr, DI_NORMAL);
          } else if (e.url.rfind(L"adenix://", 0) != 0) {
            wchar_t initial[2] = {L"W"[0], L'\0'};
            if (!e.host.empty() && iswalnum(e.host[0])) {
              initial[0] = static_cast<wchar_t>(towupper(e.host[0]));
            } else if (!e.title.empty() && iswalnum(e.title[0])) {
              initial[0] = static_cast<wchar_t>(towupper(e.title[0]));
            }
            SelectObject(memDC, st->hFontBadge);
            SetTextColor(memDC, RGB(255, 255, 255));
            RECT monoRc = {16, drawY + 11, 48, drawY + 43};
            DrawTextW(memDC, initial, 1, &monoRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
          }

          // Group indicator bar if tab belongs to a group
          int titleLeft = 58;
          if (!e.groupTitle.empty()) {
            Gdiplus::Graphics gg(memDC);
            gg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            COLORREF gCol = RGB((e.groupColorRgb >> 16) & 0xFF,
                                (e.groupColorRgb >> 8) & 0xFF,
                                e.groupColorRgb & 0xFF);
            TsFillRoundRect(gg, 58.0f, drawY + 12.0f, 4.0f, 13.0f, 2.0f, TsGpClr(gCol));
            titleLeft = 66;
          }

          int rightMargin = e.isOpenTab ? (rc.right - 46) : (rc.right - 18);
          SelectObject(memDC, st->hFontTitle);
          SetTextColor(memDC, textCol);
          RECT tRc = {titleLeft, drawY + 7, rightMargin, drawY + 28};
          DrawTextW(memDC, e.title.c_str(), -1, &tRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

          SelectObject(memDC, st->hFontSub);
          SetTextColor(memDC, e.isActive ? st->colors.accent : subCol);
          RECT sRc = {58, drawY + 28, rightMargin, drawY + 46};
          DrawTextW(memDC, e.subtitle.c_str(), -1, &sRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

          // Right-side indicator: Audio dot or Close (X) button on open tabs
          if (e.isAudioVideo && !isRowHighlighted) {
            Gdiplus::Graphics ag(memDC);
            ag.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            Gdiplus::SolidBrush audBr(Gdiplus::Color(255, 217, 48, 37));
            ag.FillEllipse(&audBr, static_cast<float>(rc.right - 34), drawY + 18.0f, 14.0f, 14.0f);
            Gdiplus::Pen ap(Gdiplus::Color(255, 255, 255, 255), 1.4f);
            ag.DrawEllipse(&ap, static_cast<float>(rc.right - 31), drawY + 21.0f, 8.0f, 8.0f);
          } else if (e.isOpenTab && isRowHighlighted) {
            bool isCloseHov = (st->hoveredRowIdx == i && st->hoveredCloseBtn);
            Gdiplus::Graphics xg(memDC);
            xg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            float cx = static_cast<float>(rc.right - 29);
            float cy = drawY + r.h * 0.5f;
            if (isCloseHov) {
              Gdiplus::SolidBrush cBr(TsGpClr(st->isDark ? RGB(64, 72, 92) : RGB(212, 216, 222)));
              xg.FillEllipse(&cBr, cx - 11.0f, cy - 11.0f, 22.0f, 22.0f);
            }
            Gdiplus::Pen xp(TsGpClr(isCloseHov ? textCol : subCol), 1.55f);
            xp.SetStartCap(Gdiplus::LineCapRound);
            xp.SetEndCap(Gdiplus::LineCapRound);
            xg.DrawLine(&xp, cx - 4.0f, cy - 4.0f, cx + 4.0f, cy + 4.0f);
            xg.DrawLine(&xp, cx + 4.0f, cy - 4.0f, cx - 4.0f, cy + 4.0f);
          }
        }

        // Thin scrollbar thumb if overflowing
        int viewH = (std::max)(40, st->popupH - st->headerH - 4);
        if (st->totalContentH > viewH) {
          Gdiplus::Graphics sg(memDC);
          sg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
          float ratio = static_cast<float>(viewH) / static_cast<float>(st->totalContentH);
          float thumbH = (std::max)(24.0f, viewH * ratio);
          float maxScroll = static_cast<float>((std::max)(1, st->totalContentH - viewH));
          float thumbY = st->headerH + 2.0f + (st->scrollOffset / maxScroll) * (viewH - thumbH);
          TsFillRoundRect(sg, static_cast<float>(rc.right - 6), thumbY, 4.0f, thumbH, 2.0f,
                          TsGpClr(subCol, 120));
        }
      }

      SelectClipRgn(memDC, nullptr);
      DeleteObject(listClip);
      SelectObject(memDC, oldFont);

      // Clean rounded 1px outer card border
      {
        Gdiplus::Graphics bg(memDC);
        bg.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        Gdiplus::Pen bPen(TsGpClr(borderCol), 1.2f);
        Gdiplus::GraphicsPath bPath;
        float w = static_cast<float>(rc.right) - 1.0f;
        float h = static_cast<float>(rc.bottom) - 1.0f;
        float r = 12.0f;
        bPath.AddArc(0.5f, 0.5f, r * 2.0f, r * 2.0f, 180.0f, 90.0f);
        bPath.AddArc(w - r * 2.0f, 0.5f, r * 2.0f, r * 2.0f, 270.0f, 90.0f);
        bPath.AddArc(w - r * 2.0f, h - r * 2.0f, r * 2.0f, r * 2.0f, 0.0f, 90.0f);
        bPath.AddArc(0.5f, h - r * 2.0f, r * 2.0f, r * 2.0f, 90.0f, 90.0f);
        bPath.CloseFigure();
        bg.DrawPath(&bPen, &bPath);
      }

      BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDC, 0, 0, SRCCOPY);
      SelectObject(memDC, oldBmp);
      DeleteObject(bmp);
      DeleteDC(memDC);
    }
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_COMMAND: {
    if (!st) break;
    WORD id = LOWORD(wParam);
    WORD code = HIWORD(wParam);
    if (id == 201 && code == EN_CHANGE) {
      st->scrollOffset = 0;
      st->scrollTarget = 0;
      st->scrollAnim = 0.0f;
      RebuildTabSearchRows(st, hwnd);
      return 0;
    }
    if (id == IDOK) {
      ActivateTabSearchRow(st, st->selectedRowIdx);
      return 0;
    }
    if (id == IDCANCEL) {
      st->done = true;
      return 0;
    }
    break;
  }
  case WM_CLOSE:
    if (st) st->done = true;
    return 0;
  case WM_DESTROY:
    if (st) {
      if (st->hBgBrush) DeleteObject(st->hBgBrush);
      if (st->hInputBrush) DeleteObject(st->hInputBrush);
      if (st->hFontTitle) DeleteObject(st->hFontTitle);
      if (st->hFontEdit) DeleteObject(st->hFontEdit);
      if (st->hFontSub) DeleteObject(st->hFontSub);
      if (st->hFontHdr) DeleteObject(st->hFontHdr);
      if (st->hFontBadge) DeleteObject(st->hFontBadge);
    }
    return 0;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

// ============================================================================
// Tab Group Editor Dialog
// ============================================================================
constexpr uint32_t kTabGroupPalette[6] = {
    0x06B6D4, // Cyan
    0x8B5CF6, // Violet
    0x10B981, // Emerald
    0xF59E0B, // Amber
    0xF43F5E, // Rose
    0x3B82F6  // Blue
};

struct TabGroupDialogState {
  std::wstring title;
  uint32_t colorRgb = kTabGroupPalette[0];
  int selectedIdx = 0;
  int hoveredColorIdx = -1;
  ThemeColors colors;
  ModernCardColors pal;
  bool isDark = true;
  bool isIndo = true;
  bool accepted = false;
  bool done = false;
  bool closeHovered = false;
  RECT rClose = {0, 0, 0, 0};
  RECT rcEditBox = {24, 98, 380, 132};
  HWND hEdit = nullptr;
  HBRUSH hBgBrush = nullptr;
  HBRUSH hInputBrush = nullptr;
  HFONT hFont = nullptr;
  HFONT hFontSub = nullptr;
  HFONT hFontLabel = nullptr;
  HFONT hFontBold = nullptr;
  HFONT hFontBtn = nullptr;
};

LRESULT CALLBACK TabGroupDialogWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                       LPARAM lParam) {
  auto *st = reinterpret_cast<TabGroupDialogState *>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (uMsg) {
  case WM_NCCREATE: {
    auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
    st = reinterpret_cast<TabGroupDialogState *>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  case WM_CREATE: {
    if (!st)
      return -1;
    ApplyThemedDialogChrome(hwnd, st->isDark, st->colors.bgDark);
    st->pal = MakeModalPalette(st->colors, st->isDark);
    st->hBgBrush = CreateSolidBrush(st->pal.bg);
    st->hInputBrush = CreateSolidBrush(st->pal.inputBg);
    st->hFont = CreateUiFont(-13);
    st->hFontSub = CreateUiFont(-11);
    st->hFontLabel = CreateUiFont(-12, FW_SEMIBOLD);
    st->hFontBold = CreateUiFont(-15, FW_BOLD);
    st->hFontBtn = CreateUiFont(-13, FW_SEMIBOLD);

    st->hEdit = CreateWindowExW(
        0, L"EDIT", st->title.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 34, 106, 336, 20, hwnd,
        reinterpret_cast<HMENU>(301), nullptr, nullptr);
    SendMessageW(st->hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont),
                 TRUE);
    SendMessageW(st->hEdit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(st->isIndo ? L"Nama grup (opsional)..."
                                                     : L"Group name (optional)..."));
    SendMessageW(st->hEdit, EM_SETSEL, 0, -1);

    HWND hOk = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Simpan" : L"Save",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 182, 204, 100, 36, hwnd,
        reinterpret_cast<HMENU>(IDOK), nullptr, nullptr);
    HWND hCancel = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Batal" : L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 290, 204, 90, 36, hwnd,
        reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
    SendMessageW(hOk, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBtn), TRUE);
    SendMessageW(hCancel, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBtn), TRUE);
    AttachModernButtonHoverTracking(hOk);
    AttachModernButtonHoverTracking(hCancel);
    SetFocus(st->hEdit);
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    if (HandlePopupFadeTimer(hwnd, wParam))
      return 0;
    break;
  case WM_NCHITTEST: {
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(hwnd, &pt);
      if (pt.y >= 0 && pt.y < 64 && !PtInRect(&st->rClose, pt)) {
        return HTCAPTION;
      }
    }
    break;
  }
  case WM_CTLCOLOREDIT:
    if (st && st->hInputBrush) {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkColor(hdc, st->pal.inputBg);
      SetTextColor(hdc, st->pal.textMain);
      return reinterpret_cast<LRESULT>(st->hInputBrush);
    }
    break;
  case WM_CTLCOLORSTATIC:
    if (st && st->hBgBrush) {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkColor(hdc, st->pal.bg);
      SetTextColor(hdc, st->pal.textMain);
      return reinterpret_cast<LRESULT>(st->hBgBrush);
    }
    break;
  case WM_MOUSEMOVE: {
    if (!st)
      break;
    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    bool closeHov = PtInRect(&st->rClose, pt) != FALSE;
    int colHov = -1;
    if (pt.y >= 150 && pt.y <= 186) {
      for (int i = 0; i < 6; ++i) {
        int cx = 42 + i * 52;
        if (pt.x >= cx - 18 && pt.x <= cx + 18) {
          colHov = i;
          break;
        }
      }
    }
    if (closeHov != st->closeHovered || colHov != st->hoveredColorIdx) {
      st->closeHovered = closeHov;
      st->hoveredColorIdx = colHov;
      TRACKMOUSEEVENT tme = {sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tme);
      InvalidateRect(hwnd, nullptr, FALSE);
    }
    return 0;
  }
  case WM_MOUSELEAVE:
    if (st && (st->closeHovered || st->hoveredColorIdx != -1)) {
      st->closeHovered = false;
      st->hoveredColorIdx = -1;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
    return 0;
  case WM_SETCURSOR:
    if (st && LOWORD(lParam) == HTCLIENT) {
      POINT pt{};
      GetCursorPos(&pt);
      ScreenToClient(hwnd, &pt);
      if (PtInRect(&st->rClose, pt) || st->hoveredColorIdx >= 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
    }
    break;
  case WM_LBUTTONDOWN: {
    if (!st)
      break;
    int x = GET_X_LPARAM(lParam);
    int y = GET_Y_LPARAM(lParam);
    if (y >= 150 && y <= 186) {
      for (int i = 0; i < 6; ++i) {
        int cx = 42 + i * 52;
        if (x >= cx - 18 && x <= cx + 18) {
          st->selectedIdx = i;
          st->colorRgb = kTabGroupPalette[i];
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
      }
    }
    break;
  }
  case WM_LBUTTONUP:
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (PtInRect(&st->rClose, pt)) {
        st->done = true;
        return 0;
      }
    }
    break;
  case WM_DRAWITEM: {
    auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lParam);
    if (st && dis && (dis->CtlID == IDOK || dis->CtlID == IDCANCEL)) {
      DrawModernOwnerPillButton(dis, st->hFontBtn, st->pal.bg, st->pal.accent,
                                st->pal.textMain, st->pal.border,
                                dis->CtlID == IDOK, st->isDark);
      return TRUE;
    }
    break;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (st && rc.right > 0 && rc.bottom > 0) {
      int cw = rc.right, ch = rc.bottom;
      HDC memDC = CreateCompatibleDC(hdc);
      HBITMAP memBmp = CreateCompatibleBitmap(hdc, cw, ch);
      HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

      Gdiplus::Graphics g(memDC);
      DrawModernModalCardBase(
          g, memDC, cw, ch, st->pal, st->isDark, ModernBadgeKind::TabGroup,
          RGB(168, 85, 247),
          st->isIndo ? L"Atur Grup Tab" : L"Edit Tab Group",
          st->isIndo ? L"Kelompokkan tab dengan nama dan warna"
                     : L"Organize tabs with a label and color",
          st->hFontBold, st->hFontSub, st->rClose, st->closeHovered);

      HGDIOBJ oldFont = SelectObject(memDC, st->hFontLabel);
      SetTextColor(memDC, st->pal.textSub);
      RECT lblName = {24, 74, cw - 24, 94};
      DrawTextW(memDC, st->isIndo ? L"Nama Grup" : L"Group Name", -1, &lblName,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

      RECT lblCol = {24, 136, cw - 24, 152};
      DrawTextW(memDC, st->isIndo ? L"Warna Grup" : L"Group Color", -1, &lblCol,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      SelectObject(memDC, oldFont);

      DrawModernDialogInputFrame(memDC, st->rcEditBox, st->pal.inputBg,
                                 st->pal.border, st->pal.accent,
                                 st->hEdit && GetFocus() == st->hEdit);

      for (int i = 0; i < 6; ++i) {
        uint32_t c = kTabGroupPalette[i];
        BYTE r = static_cast<BYTE>((c >> 16) & 0xFF);
        BYTE gCol = static_cast<BYTE>((c >> 8) & 0xFF);
        BYTE b = static_cast<BYTE>(c & 0xFF);
        float cx = static_cast<float>(42 + i * 52);
        float cy = 170.0f;
        if (st->selectedIdx == i || st->hoveredColorIdx == i) {
          Gdiplus::Color glow(st->selectedIdx == i ? 70 : 40, r, gCol, b);
          Gdiplus::SolidBrush gbr(glow);
          g.FillEllipse(&gbr, cx - 17.5f, cy - 17.5f, 35.0f, 35.0f);
        }
        Gdiplus::SolidBrush br(Gdiplus::Color(255, r, gCol, b));
        g.FillEllipse(&br, cx - 13.0f, cy - 13.0f, 26.0f, 26.0f);
        if (st->selectedIdx == i) {
          Gdiplus::Pen ring(GpClr(st->pal.textMain), 2.2f);
          g.DrawEllipse(&ring, cx - 16.0f, cy - 16.0f, 32.0f, 32.0f);
          Gdiplus::Pen chk(Gdiplus::Color(255, 255, 255, 255), 2.0f);
          chk.SetStartCap(Gdiplus::LineCapRound);
          chk.SetEndCap(Gdiplus::LineCapRound);
          chk.SetLineJoin(Gdiplus::LineJoinRound);
          Gdiplus::PointF pts[3] = {{cx - 4.5f, cy + 0.5f}, {cx - 1.2f, cy + 3.8f}, {cx + 5.0f, cy - 3.5f}};
          g.DrawLines(&chk, pts, 3);
        }
      }

      BitBlt(hdc, 0, 0, cw, ch, memDC, 0, 0, SRCCOPY);
      SelectObject(memDC, oldBmp);
      DeleteObject(memBmp);
      DeleteDC(memDC);
    }
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_COMMAND: {
    if (!st)
      break;
    WORD id = LOWORD(wParam);
    WORD code = HIWORD(wParam);
    if (id == 301 && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    if (id == IDOK) {
      wchar_t buf[128] = {};
      if (st->hEdit)
        GetWindowTextW(st->hEdit, buf, 128);
      st->title = buf;
      st->accepted = true;
      st->done = true;
      return 0;
    }
    if (id == IDCANCEL) {
      st->done = true;
      return 0;
    }
    break;
  }
  case WM_CLOSE:
    if (st)
      st->done = true;
    return 0;
  case WM_DESTROY:
    RemovePropW(hwnd, L"AdenixPopAlpha");
    if (st) {
      if (st->hBgBrush) DeleteObject(st->hBgBrush);
      if (st->hInputBrush) DeleteObject(st->hInputBrush);
      if (st->hFont) DeleteObject(st->hFont);
      if (st->hFontSub) DeleteObject(st->hFontSub);
      if (st->hFontLabel) DeleteObject(st->hFontLabel);
      if (st->hFontBold) DeleteObject(st->hFontBold);
      if (st->hFontBtn) DeleteObject(st->hFontBtn);
    }
    return 0;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

// ============================================================================
// Browser Task Manager Dialog (Shift+Esc)
// ============================================================================
struct TaskManagerRow {
  enum class Kind { Tab, Separator, Process };
  Kind kind = Kind::Tab;
  uint32_t tabId = 0;
  std::wstring badge;
  COLORREF badgeFg = RGB(56, 189, 248);
  COLORREF badgeBg = RGB(14, 34, 52);
  std::wstring title;
  std::wstring subtitle;
  std::wstring rightMetric;
};

struct TaskManagerState {
  MainWindow *mw = nullptr;
  MemoryManager *memMgr = nullptr;
  std::vector<TaskManagerRow> rows;
  std::wstring summaryText;
  ThemeColors colors;
  ModernCardColors pal;
  bool isDark = true;
  bool isIndo = true;
  bool done = false;
  bool closeHovered = false;
  RECT rClose = {0, 0, 0, 0};
  HWND hList = nullptr;
  HBRUSH hBgBrush = nullptr;
  HBRUSH hListBrush = nullptr;
  HFONT hFont = nullptr;
  HFONT hFontSub = nullptr;
  HFONT hFontBold = nullptr;
  HFONT hFontTitle = nullptr;
  HFONT hFontBtn = nullptr;
  HFONT hFontBadge = nullptr;
};

void PopulateTaskManagerList(TaskManagerState *st, HWND hwndDlg = nullptr) {
  if (!st || !st->mw || !st->mw->GetTabManager() || !st->hList)
    return;
  int prevSel = static_cast<int>(SendMessageW(st->hList, LB_GETCURSEL, 0, 0));
  SendMessageW(st->hList, WM_SETREDRAW, FALSE, 0);
  SendMessageW(st->hList, LB_RESETCONTENT, 0, 0);
  st->rows.clear();

  const auto &tabs = st->mw->GetTabManager()->GetTabs();
  for (const auto &t : tabs) {
    if (!t)
      continue;
    TaskManagerRow row;
    row.kind = TaskManagerRow::Kind::Tab;
    row.tabId = t->GetId();
    if (t->IsActive()) {
      row.badge = st->isIndo ? L"Aktif" : L"Active";
      row.badgeFg = st->isDark ? RGB(52, 211, 153) : RGB(5, 150, 105);
      row.badgeBg = st->isDark ? RGB(16, 48, 38) : RGB(220, 252, 231);
    } else if (t->GetLifecycleState() == TabLifecycleState::Suspended) {
      row.badge = st->isIndo ? L"Tidur" : L"Sleeping";
      row.badgeFg = st->isDark ? RGB(167, 139, 250) : RGB(109, 40, 217);
      row.badgeBg = st->isDark ? RGB(38, 28, 66) : RGB(237, 233, 254);
    } else if (t->IsKeepAwake()) {
      row.badge = L"Realtime";
      row.badgeFg = st->isDark ? RGB(56, 189, 248) : RGB(2, 132, 199);
      row.badgeBg = st->isDark ? RGB(14, 42, 62) : RGB(224, 242, 254);
    } else {
      row.badge = st->isIndo ? L"Latar" : L"Idle";
      row.badgeFg = st->isDark ? RGB(148, 163, 184) : RGB(71, 85, 105);
      row.badgeBg = st->isDark ? RGB(35, 41, 56) : RGB(241, 245, 249);
    }
    row.title = t->GetTitle().empty() ? t->GetUrl() : t->GetTitle();
    row.subtitle = t->GetUrl();
    if (t->IsPlayingAudio()) row.rightMetric = L"🔊 Audio";
    else if (t->IsPinned()) row.rightMetric = st->isIndo ? L"📌 Disematkan" : L"📌 Pinned";
    st->rows.push_back(std::move(row));
    SendMessageW(st->hList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L" "));
  }

  if (st->memMgr) {
    st->mw->SyncWebView2ProcessRoles();
    auto procs = st->memMgr->GetProcessBreakdown();
    if (!procs.empty()) {
      TaskManagerRow sep;
      sep.kind = TaskManagerRow::Kind::Separator;
      sep.title = st->isIndo
          ? L"PROSES SISTEM & RENDERER OS (Private Working Set)"
          : L"SYSTEM & RENDERER PROCESSES (Private Working Set)";
      st->rows.push_back(std::move(sep));
      SendMessageW(st->hList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L" "));
      for (const auto &p : procs) {
        TaskManagerRow pr;
        pr.kind = TaskManagerRow::Kind::Process;
        pr.badge = L"PID " + std::to_wstring(p.pid);
        pr.badgeFg = st->isDark ? RGB(56, 189, 248) : RGB(29, 78, 216);
        pr.badgeBg = st->isDark ? RGB(18, 36, 56) : RGB(219, 234, 254);
        pr.title = p.role;
        pr.subtitle = p.processName;
        size_t displayBytes = p.privateWorkingSetBytes > 0 ? p.privateWorkingSetBytes : p.workingSetBytes;
        std::wostringstream metric;
        metric << MemoryManager::FormatBytes(displayBytes)
               << L"  ·  CPU " << std::fixed << std::setprecision(1) << p.cpuPercent << L"%";
        pr.rightMetric = metric.str();
        st->rows.push_back(std::move(pr));
        SendMessageW(st->hList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L" "));
      }
    }
  }

  if (prevSel >= 0 && prevSel < static_cast<int>(st->rows.size())) {
    SendMessageW(st->hList, LB_SETCURSEL, prevSel, 0);
  } else if (!st->rows.empty()) {
    SendMessageW(st->hList, LB_SETCURSEL, 0, 0);
  }
  SendMessageW(st->hList, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(st->hList, nullptr, TRUE);

  if (st->memMgr) {
    auto m = st->memMgr->GetCurrentMetrics();
    size_t treePws = m.processTreePrivateWorkingSetBytes > 0
        ? m.processTreePrivateWorkingSetBytes
        : m.processTreeWorkingSetBytes;
    size_t limitMb = st->memMgr->GetMemoryLimitMb();
    std::wostringstream oss;
    oss << (st->isIndo ? L"RAM (Task Mgr): " : L"RAM (Task Mgr): ")
        << MemoryManager::FormatBytes(treePws);
    if (limitMb > 0) {
      oss << L" / " << limitMb << L" MB";
    }
    oss << L"   •   Main: " << MemoryManager::FormatBytes(m.workingSetBytes)
        << L"   •   CPU: " << std::fixed << std::setprecision(1) << m.processTreeCpuPercent << L"%"
        << L"   •   " << (st->isIndo ? L"Aktif: " : L"Active: ") << m.activeTabsCount
        << L"   •   " << (st->isIndo ? L"Tidur: " : L"Sleep: ") << m.sleepingTabsCount;
    st->summaryText = oss.str();
    if (hwndDlg && IsWindow(hwndDlg)) {
      RECT sumRc = {20, 74, 696, 108};
      InvalidateRect(hwndDlg, &sumRc, FALSE);
    }
  }
}

LRESULT CALLBACK TaskManagerWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                    LPARAM lParam) {
  auto *st = reinterpret_cast<TaskManagerState *>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (uMsg) {
  case WM_NCCREATE: {
    auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
    st = reinterpret_cast<TaskManagerState *>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  case WM_CREATE: {
    if (!st)
      return -1;
    ApplyThemedDialogChrome(hwnd, st->isDark, st->colors.bgDark);
    st->pal = MakeModalPalette(st->colors, st->isDark);
    st->hBgBrush = CreateSolidBrush(st->pal.bg);
    st->hListBrush = CreateSolidBrush(st->pal.surface);
    st->hFont = CreateUiFont(-13, FW_SEMIBOLD);
    st->hFontSub = CreateUiFont(-11);
    st->hFontBold = CreateUiFont(-15, FW_BOLD);
    st->hFontTitle = CreateUiFont(-13, FW_SEMIBOLD);
    st->hFontBtn = CreateUiFont(-12, FW_SEMIBOLD);
    st->hFontBadge = CreateUiFont(-11, FW_BOLD);

    st->hList = CreateWindowExW(
        0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
        28, 120, 660, 290, hwnd, reinterpret_cast<HMENU>(401), nullptr, nullptr);
    SendMessageW(st->hList, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);

    HWND bFocus = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Buka Tab" : L"Switch Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 24, 428, 114, 36, hwnd,
        reinterpret_cast<HMENU>(402), nullptr, nullptr);
    HWND bSleep = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Hibernasi Tab" : L"Sleep Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 146, 428, 122, 36, hwnd,
        reinterpret_cast<HMENU>(403), nullptr, nullptr);
    HWND bTrim = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Tidurkan Lain" : L"Sleep Others",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 276, 428, 126, 36, hwnd,
        reinterpret_cast<HMENU>(404), nullptr, nullptr);
    HWND bEnd = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Tutup Paksa" : L"End Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 410, 428, 118, 36, hwnd,
        reinterpret_cast<HMENU>(405), nullptr, nullptr);
    HWND bClose = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Tutup" : L"Close",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 594, 428, 98, 36, hwnd,
        reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
    for (HWND b : {bFocus, bSleep, bTrim, bEnd, bClose}) {
      SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBtn), TRUE);
      AttachModernButtonHoverTracking(b);
    }

    PopulateTaskManagerList(st, hwnd);
    SetTimer(hwnd, 1, 1500, nullptr);
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    if (HandlePopupFadeTimer(hwnd, wParam))
      return 0;
    if (wParam == 1 && st) {
      st->mw->UpdateMemoryBadge();
      PopulateTaskManagerList(st, hwnd);
    }
    return 0;
  case WM_NCHITTEST: {
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(hwnd, &pt);
      if (pt.y >= 0 && pt.y < 64 && !PtInRect(&st->rClose, pt)) {
        return HTCAPTION;
      }
    }
    break;
  }
  case WM_MOUSEMOVE:
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      bool hov = PtInRect(&st->rClose, pt) != FALSE;
      if (hov != st->closeHovered) {
        st->closeHovered = hov;
        TRACKMOUSEEVENT tme = {sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        InvalidateRect(hwnd, &st->rClose, FALSE);
      }
    }
    return 0;
  case WM_MOUSELEAVE:
    if (st && st->closeHovered) {
      st->closeHovered = false;
      InvalidateRect(hwnd, &st->rClose, FALSE);
    }
    return 0;
  case WM_SETCURSOR:
    if (st && LOWORD(lParam) == HTCLIENT) {
      POINT pt{};
      GetCursorPos(&pt);
      ScreenToClient(hwnd, &pt);
      if (PtInRect(&st->rClose, pt)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
    }
    break;
  case WM_LBUTTONUP:
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (PtInRect(&st->rClose, pt)) {
        st->done = true;
        return 0;
      }
    }
    break;
  case WM_MEASUREITEM: {
    auto *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lParam);
    if (mis && mis->CtlID == 401) {
      mis->itemHeight = 44;
      return TRUE;
    }
    break;
  }
  case WM_CTLCOLORLISTBOX:
    if (st && st->hListBrush) {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkColor(hdc, st->pal.surface);
      SetTextColor(hdc, st->pal.textMain);
      return reinterpret_cast<LRESULT>(st->hListBrush);
    }
    break;
  case WM_DRAWITEM: {
    auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lParam);
    if (!st || !dis)
      break;
    if (dis->CtlID == 401) {
      HDC hdc = dis->hDC;
      RECT rc = dis->rcItem;
      int idx = static_cast<int>(dis->itemID);
      HBRUSH bgBr = CreateSolidBrush(st->pal.surface);
      FillRect(hdc, &rc, bgBr);
      DeleteObject(bgBr);
      if (idx < 0 || idx >= static_cast<int>(st->rows.size()))
        return TRUE;

      const auto &r = st->rows[idx];
      SetBkMode(hdc, TRANSPARENT);
      Gdiplus::Graphics g(hdc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

      if (r.kind == TaskManagerRow::Kind::Separator) {
        Gdiplus::Pen linePen(GpClr(st->pal.div), 1.0f);
        g.DrawLine(&linePen, static_cast<float>(rc.left + 8), static_cast<float>(rc.top + 10),
                   static_cast<float>(rc.right - 8), static_cast<float>(rc.top + 10));
        HGDIOBJ oldF = SelectObject(hdc, st->hFontBadge);
        SetTextColor(hdc, st->pal.textSub);
        RECT tr = {rc.left + 10, rc.top + 16, rc.right - 10, rc.bottom - 2};
        DrawTextW(hdc, r.title.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, oldF);
        return TRUE;
      }

      bool selected = (dis->itemState & ODS_SELECTED) != 0;
      if (selected) {
        COLORREF selFill = st->isDark ? RGB(34, 42, 60) : RGB(236, 243, 254);
        Gdiplus::Color selBdr(150, GetRValue(st->pal.accent), GetGValue(st->pal.accent), GetBValue(st->pal.accent));
        GpFillRoundRect(g, static_cast<float>(rc.left + 4), static_cast<float>(rc.top + 2),
                        static_cast<float>(rc.right - rc.left - 8),
                        static_cast<float>(rc.bottom - rc.top - 4), 8.0f,
                        GpClr(selFill), &selBdr, 1.0f);
        GpFillRoundRect(g, static_cast<float>(rc.left + 4), static_cast<float>(rc.top + 8),
                        3.5f, static_cast<float>(rc.bottom - rc.top - 16), 2.0f,
                        GpClr(st->pal.accent));
      } else {
        Gdiplus::Pen div(GpClr(st->pal.div), 1.0f);
        g.DrawLine(&div, static_cast<float>(rc.left + 12), static_cast<float>(rc.bottom - 1),
                   static_cast<float>(rc.right - 12), static_cast<float>(rc.bottom - 1));
      }

      int pillW = (r.kind == TaskManagerRow::Kind::Process) ? 74 : 66;
      DrawSmallPillTag(g, hdc, rc.left + 14, rc.top + 11, pillW, 22, r.badge,
                       st->hFontBadge, r.badgeBg, r.badgeFg);

      int textLeft = rc.left + 14 + pillW + 12;
      int rightEdge = rc.right - 14;
      if (!r.rightMetric.empty()) {
        HGDIOBJ oldF = SelectObject(hdc, st->hFontSub);
        SetTextColor(hdc, selected ? st->pal.accent : st->pal.textSub);
        RECT metRc = {rc.right - 184, rc.top + 4, rightEdge, rc.bottom - 4};
        DrawTextW(hdc, r.rightMetric.c_str(), -1, &metRc,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, oldF);
        rightEdge -= 188;
      }

      HGDIOBJ oldF = SelectObject(hdc, st->hFont);
      SetTextColor(hdc, st->pal.textMain);
      RECT titleRc = {textLeft, rc.top + 5, rightEdge, rc.top + 24};
      DrawTextW(hdc, r.title.c_str(), -1, &titleRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

      SelectObject(hdc, st->hFontSub);
      SetTextColor(hdc, st->pal.textSub);
      RECT subRc = {textLeft, rc.top + 23, rightEdge, rc.bottom - 5};
      DrawTextW(hdc, r.subtitle.c_str(), -1, &subRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      SelectObject(hdc, oldF);
      return TRUE;
    }
    if (((dis->CtlID >= 402 && dis->CtlID <= 405) || dis->CtlID == IDCANCEL)) {
      DrawModernOwnerPillButton(dis, st->hFontBtn, st->pal.bg, st->pal.accent,
                                st->pal.textMain, st->pal.border,
                                dis->CtlID == 402, st->isDark);
      return TRUE;
    }
    break;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (st && rc.right > 0 && rc.bottom > 0) {
      int cw = rc.right, ch = rc.bottom;
      HDC memDC = CreateCompatibleDC(hdc);
      HBITMAP memBmp = CreateCompatibleBitmap(hdc, cw, ch);
      HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

      Gdiplus::Graphics g(memDC);
      DrawModernModalCardBase(
          g, memDC, cw, ch, st->pal, st->isDark, ModernBadgeKind::TaskManager,
          RGB(16, 185, 129),
          st->isIndo ? L"Pengelola Tugas Adenix (Shift+Esc)"
                     : L"Adenix Task Manager (Shift+Esc)",
          st->isIndo ? L"Pantau tab, memori pohon proses, dan penggunaan CPU"
                     : L"Monitor tabs, real OS process tree RAM, and CPU usage",
          st->hFontBold, st->hFontSub, st->rClose, st->closeHovered);

      // Summary telemetry bar
      Gdiplus::Color barBdr = GpClr(st->pal.div);
      GpFillRoundRect(g, 24.0f, 74.0f, static_cast<float>(cw - 48), 32.0f, 9.0f,
                      GpClr(st->pal.inputBg), &barBdr, 1.0f);
      HGDIOBJ oldF = SelectObject(memDC, st->hFontSub);
      SetTextColor(memDC, st->pal.textMain);
      RECT sumRc = {36, 74, cw - 36, 106};
      DrawTextW(memDC, st->summaryText.c_str(), -1, &sumRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      SelectObject(memDC, oldF);

      // Rounded container behind owner-drawn ListBox
      Gdiplus::Color listBdr = GpClr(st->pal.border);
      GpFillRoundRect(g, 24.0f, 114.0f, static_cast<float>(cw - 48), 302.0f, 11.0f,
                      GpClr(st->pal.surface), &listBdr, 1.0f);

      BitBlt(hdc, 0, 0, cw, ch, memDC, 0, 0, SRCCOPY);
      SelectObject(memDC, oldBmp);
      DeleteObject(memBmp);
      DeleteDC(memDC);
    }
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_COMMAND: {
    if (!st || !st->mw || !st->mw->GetTabManager())
      break;
    WORD id = LOWORD(wParam);
    int sel = static_cast<int>(SendMessageW(st->hList, LB_GETCURSEL, 0, 0));
    uint32_t selTabId =
        (sel >= 0 && sel < static_cast<int>(st->rows.size())) ? st->rows[sel].tabId : 0;

    if (id == 402 || (id == 401 && HIWORD(wParam) == LBN_DBLCLK)) {
      if (selTabId != 0) {
        st->mw->GetTabManager()->SelectTab(selTabId);
        st->done = true;
      }
      return 0;
    }
    if (id == 403 && selTabId != 0) {
      const auto &tabs = st->mw->GetTabManager()->GetTabs();
      for (size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i] && tabs[i]->GetId() == selTabId) {
          st->mw->HibernateTab(i);
          break;
        }
      }
      PopulateTaskManagerList(st, hwnd);
      return 0;
    }
    if (id == 404) {
      st->mw->HibernateAllOtherTabs();
      PopulateTaskManagerList(st, hwnd);
      return 0;
    }
    if (id == 405 && selTabId != 0) {
      auto t = st->mw->GetTabManager()->GetTabById(selTabId);
      if (t) {
        if (selTabId == st->mw->GetSplitTabId()) {
          st->mw->ClearSplitTab();
        }
        if (auto v = t->GetBrowserView()) {
          v->Close();
          t->SetBrowserView(nullptr);
        }
        st->mw->GetTabManager()->CloseTab(selTabId);
        if (st->mw->GetTabManager()->GetTabCount() == 0) {
          st->mw->CreateNewTab();
        }
      }
      PopulateTaskManagerList(st, hwnd);
      return 0;
    }
    if (id == IDCANCEL || id == IDOK) {
      st->done = true;
      return 0;
    }
    break;
  }
  case WM_CLOSE:
    if (st)
      st->done = true;
    return 0;
  case WM_DESTROY:
    RemovePropW(hwnd, L"AdenixPopAlpha");
    KillTimer(hwnd, 1);
    if (st) {
      if (st->hBgBrush) DeleteObject(st->hBgBrush);
      if (st->hListBrush) DeleteObject(st->hListBrush);
      if (st->hFont) DeleteObject(st->hFont);
      if (st->hFontSub) DeleteObject(st->hFontSub);
      if (st->hFontBold) DeleteObject(st->hFontBold);
      if (st->hFontTitle) DeleteObject(st->hFontTitle);
      if (st->hFontBtn) DeleteObject(st->hFontBtn);
      if (st->hFontBadge) DeleteObject(st->hFontBadge);
    }
    return 0;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

// ============================================================================
// Reading List Dialog ("Daftar Bacaan")
// ============================================================================
struct ReadingListState {
  MainWindow *mw = nullptr;
  std::vector<DatabaseManager::ReadingListItem> items;
  ThemeColors colors;
  ModernCardColors pal;
  bool isDark = true;
  bool isIndo = true;
  bool done = false;
  bool closeHovered = false;
  RECT rClose = {0, 0, 0, 0};
  HWND hList = nullptr;
  HBRUSH hBgBrush = nullptr;
  HBRUSH hListBrush = nullptr;
  HFONT hFont = nullptr;
  HFONT hFontSub = nullptr;
  HFONT hFontBold = nullptr;
  HFONT hFontBtn = nullptr;
  HFONT hFontBadge = nullptr;
};

void RefreshReadingListBox(ReadingListState *st, HWND hwndDlg = nullptr) {
  if (!st || !st->hList)
    return;
  SendMessageW(st->hList, WM_SETREDRAW, FALSE, 0);
  SendMessageW(st->hList, LB_RESETCONTENT, 0, 0);
  st->items = DatabaseManager::Instance().GetReadingList(true);
  for (size_t i = 0; i < st->items.size(); ++i) {
    SendMessageW(st->hList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L" "));
  }
  if (!st->items.empty()) {
    SendMessageW(st->hList, LB_SETCURSEL, 0, 0);
  }
  SendMessageW(st->hList, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(st->hList, nullptr, TRUE);
  if (hwndDlg && IsWindow(hwndDlg)) {
    InvalidateRect(hwndDlg, nullptr, FALSE);
  }
}

LRESULT CALLBACK ReadingListWndProc(HWND hwnd, UINT uMsg, WPARAM wParam,
                                    LPARAM lParam) {
  auto *st = reinterpret_cast<ReadingListState *>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (uMsg) {
  case WM_NCCREATE: {
    auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
    st = reinterpret_cast<ReadingListState *>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
  }
  case WM_CREATE: {
    if (!st)
      return -1;
    ApplyThemedDialogChrome(hwnd, st->isDark, st->colors.bgDark);
    st->pal = MakeModalPalette(st->colors, st->isDark);
    st->hBgBrush = CreateSolidBrush(st->pal.bg);
    st->hListBrush = CreateSolidBrush(st->pal.surface);
    st->hFont = CreateUiFont(-13, FW_SEMIBOLD);
    st->hFontSub = CreateUiFont(-11);
    st->hFontBold = CreateUiFont(-15, FW_BOLD);
    st->hFontBtn = CreateUiFont(-12, FW_SEMIBOLD);
    st->hFontBadge = CreateUiFont(-11, FW_BOLD);

    st->hList = CreateWindowExW(
        0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
        28, 86, 580, 304, hwnd, reinterpret_cast<HMENU>(501), nullptr, nullptr);
    SendMessageW(st->hList, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);

    HWND bAdd = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"+ Simpan Tab Ini" : L"+ Save Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 24, 412, 134, 36, hwnd,
        reinterpret_cast<HMENU>(502), nullptr, nullptr);
    HWND bOpen = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Buka Tab" : L"Open Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 166, 412, 96, 36, hwnd,
        reinterpret_cast<HMENU>(503), nullptr, nullptr);
    HWND bRead = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Tandai Dibaca" : L"Toggle Read",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 270, 412, 118, 36, hwnd,
        reinterpret_cast<HMENU>(504), nullptr, nullptr);
    HWND bDel = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Hapus" : L"Delete",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 396, 412, 86, 36, hwnd,
        reinterpret_cast<HMENU>(505), nullptr, nullptr);
    HWND bClose = CreateWindowExW(
        0, L"BUTTON", st->isIndo ? L"Tutup" : L"Close",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 514, 412, 98, 36, hwnd,
        reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
    for (HWND b : {bAdd, bOpen, bRead, bDel, bClose}) {
      SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBtn), TRUE);
      AttachModernButtonHoverTracking(b);
    }

    RefreshReadingListBox(st, hwnd);
    return 0;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    if (HandlePopupFadeTimer(hwnd, wParam))
      return 0;
    break;
  case WM_NCHITTEST: {
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(hwnd, &pt);
      if (pt.y >= 0 && pt.y < 64 && !PtInRect(&st->rClose, pt)) {
        return HTCAPTION;
      }
    }
    break;
  }
  case WM_MOUSEMOVE:
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      bool hov = PtInRect(&st->rClose, pt) != FALSE;
      if (hov != st->closeHovered) {
        st->closeHovered = hov;
        TRACKMOUSEEVENT tme = {sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        InvalidateRect(hwnd, &st->rClose, FALSE);
      }
    }
    return 0;
  case WM_MOUSELEAVE:
    if (st && st->closeHovered) {
      st->closeHovered = false;
      InvalidateRect(hwnd, &st->rClose, FALSE);
    }
    return 0;
  case WM_SETCURSOR:
    if (st && LOWORD(lParam) == HTCLIENT) {
      POINT pt{};
      GetCursorPos(&pt);
      ScreenToClient(hwnd, &pt);
      if (PtInRect(&st->rClose, pt)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
    }
    break;
  case WM_LBUTTONUP:
    if (st) {
      POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (PtInRect(&st->rClose, pt)) {
        st->done = true;
        return 0;
      }
    }
    break;
  case WM_MEASUREITEM: {
    auto *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lParam);
    if (mis && mis->CtlID == 501) {
      mis->itemHeight = 48;
      return TRUE;
    }
    break;
  }
  case WM_CTLCOLORLISTBOX:
    if (st && st->hListBrush) {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkColor(hdc, st->pal.surface);
      SetTextColor(hdc, st->pal.textMain);
      return reinterpret_cast<LRESULT>(st->hListBrush);
    }
    break;
  case WM_DRAWITEM: {
    auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lParam);
    if (!st || !dis)
      break;
    if (dis->CtlID == 501) {
      HDC hdc = dis->hDC;
      RECT rc = dis->rcItem;
      int idx = static_cast<int>(dis->itemID);
      HBRUSH bgBr = CreateSolidBrush(st->pal.surface);
      FillRect(hdc, &rc, bgBr);
      DeleteObject(bgBr);
      if (idx < 0 || idx >= static_cast<int>(st->items.size()))
        return TRUE;

      const auto &item = st->items[idx];
      SetBkMode(hdc, TRANSPARENT);
      Gdiplus::Graphics g(hdc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

      bool selected = (dis->itemState & ODS_SELECTED) != 0;
      if (selected) {
        COLORREF selFill = st->isDark ? RGB(34, 42, 60) : RGB(236, 243, 254);
        Gdiplus::Color selBdr(150, GetRValue(st->pal.accent), GetGValue(st->pal.accent), GetBValue(st->pal.accent));
        GpFillRoundRect(g, static_cast<float>(rc.left + 4), static_cast<float>(rc.top + 2),
                        static_cast<float>(rc.right - rc.left - 8),
                        static_cast<float>(rc.bottom - rc.top - 4), 8.0f,
                        GpClr(selFill), &selBdr, 1.0f);
        GpFillRoundRect(g, static_cast<float>(rc.left + 4), static_cast<float>(rc.top + 8),
                        3.5f, static_cast<float>(rc.bottom - rc.top - 16), 2.0f,
                        GpClr(st->pal.accent));
      } else {
        Gdiplus::Pen div(GpClr(st->pal.div), 1.0f);
        g.DrawLine(&div, static_cast<float>(rc.left + 12), static_cast<float>(rc.bottom - 1),
                   static_cast<float>(rc.right - 12), static_cast<float>(rc.bottom - 1));
      }

      COLORREF bFg = item.isRead
          ? (st->isDark ? RGB(52, 211, 153) : RGB(5, 150, 105))
          : (st->isDark ? RGB(192, 132, 252) : RGB(126, 34, 206));
      COLORREF bBg = item.isRead
          ? (st->isDark ? RGB(16, 48, 38) : RGB(220, 252, 231))
          : (st->isDark ? RGB(42, 26, 62) : RGB(243, 232, 255));
      std::wstring bTxt = item.isRead
          ? (st->isIndo ? L"✓ Dibaca" : L"✓ Read")
          : (st->isIndo ? L"● Baru" : L"● Unread");
      DrawSmallPillTag(g, hdc, rc.left + 14, rc.top + 13, 68, 22, bTxt,
                       st->hFontBadge, bBg, bFg);

      int textLeft = rc.left + 94;
      HGDIOBJ oldF = SelectObject(hdc, st->hFont);
      SetTextColor(hdc, st->pal.textMain);
      RECT titleRc = {textLeft, rc.top + 6, rc.right - 14, rc.top + 25};
      DrawTextW(hdc, item.title.c_str(), -1, &titleRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

      SelectObject(hdc, st->hFontSub);
      SetTextColor(hdc, st->pal.textSub);
      RECT subRc = {textLeft, rc.top + 25, rc.right - 14, rc.bottom - 5};
      DrawTextW(hdc, item.url.c_str(), -1, &subRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      SelectObject(hdc, oldF);
      return TRUE;
    }
    if ((dis->CtlID >= 502 && dis->CtlID <= 505) || dis->CtlID == IDCANCEL) {
      DrawModernOwnerPillButton(dis, st->hFontBtn, st->pal.bg, st->pal.accent,
                                st->pal.textMain, st->pal.border,
                                dis->CtlID == 502, st->isDark);
      return TRUE;
    }
    break;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (st && rc.right > 0 && rc.bottom > 0) {
      int cw = rc.right, ch = rc.bottom;
      HDC memDC = CreateCompatibleDC(hdc);
      HBITMAP memBmp = CreateCompatibleBitmap(hdc, cw, ch);
      HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

      std::wstring sub = std::to_wstring(st->items.size()) +
          (st->isIndo ? L" halaman tersimpan untuk dibaca nanti"
                      : L" saved page(s) to read later");

      Gdiplus::Graphics g(memDC);
      DrawModernModalCardBase(
          g, memDC, cw, ch, st->pal, st->isDark, ModernBadgeKind::ReadingList,
          RGB(139, 92, 246),
          st->isIndo ? L"Daftar Bacaan (Ctrl+Shift+Y)" : L"Reading List (Ctrl+Shift+Y)",
          sub, st->hFontBold, st->hFontSub, st->rClose, st->closeHovered);

      Gdiplus::Color listBdr = GpClr(st->pal.border);
      GpFillRoundRect(g, 24.0f, 80.0f, static_cast<float>(cw - 48), 316.0f, 11.0f,
                      GpClr(st->pal.surface), &listBdr, 1.0f);

      if (st->items.empty()) {
        HGDIOBJ oldF = SelectObject(memDC, st->hFont);
        SetTextColor(memDC, st->pal.textSub);
        RECT emptyRc = {40, 140, cw - 40, 340};
        DrawTextW(memDC,
                  st->isIndo ? L"Daftar Bacaan kosong.\nKlik \"+ Simpan Tab Ini\" untuk menyimpan halaman saat ini."
                             : L"Your Reading List is empty.\nClick \"+ Save Tab\" to save the current webpage.",
                  -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(memDC, oldF);
      }

      BitBlt(hdc, 0, 0, cw, ch, memDC, 0, 0, SRCCOPY);
      SelectObject(memDC, oldBmp);
      DeleteObject(memBmp);
      DeleteDC(memDC);
    }
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_COMMAND: {
    if (!st)
      break;
    WORD id = LOWORD(wParam);
    int sel = static_cast<int>(SendMessageW(st->hList, LB_GETCURSEL, 0, 0));
    if (id == 502 && st->mw) {
      st->mw->AddActiveTabToReadingList();
      RefreshReadingListBox(st, hwnd);
      return 0;
    }
    if ((id == 503 || (id == 501 && HIWORD(wParam) == LBN_DBLCLK)) &&
        sel >= 0 && sel < static_cast<int>(st->items.size())) {
      const auto &item = st->items[sel];
      if (st->mw && !item.url.empty()) {
        DatabaseManager::Instance().SetReadingListRead(item.id, true);
        st->mw->CreateNewTab(item.url, true, item.title);
      }
      st->done = true;
      return 0;
    }
    if (id == 504 && sel >= 0 && sel < static_cast<int>(st->items.size())) {
      const auto &item = st->items[sel];
      DatabaseManager::Instance().SetReadingListRead(item.id, !item.isRead);
      RefreshReadingListBox(st, hwnd);
      return 0;
    }
    if (id == 505 && sel >= 0 && sel < static_cast<int>(st->items.size())) {
      DatabaseManager::Instance().DeleteReadingListItem(st->items[sel].id);
      RefreshReadingListBox(st, hwnd);
      return 0;
    }
    if (id == IDCANCEL || id == IDOK) {
      st->done = true;
      return 0;
    }
    break;
  }
  case WM_CLOSE:
    if (st)
      st->done = true;
    return 0;
  case WM_DESTROY:
    RemovePropW(hwnd, L"AdenixPopAlpha");
    if (st) {
      if (st->hBgBrush) DeleteObject(st->hBgBrush);
      if (st->hListBrush) DeleteObject(st->hListBrush);
      if (st->hFont) DeleteObject(st->hFont);
      if (st->hFontSub) DeleteObject(st->hFontSub);
      if (st->hFontBold) DeleteObject(st->hFontBold);
      if (st->hFontBtn) DeleteObject(st->hFontBtn);
      if (st->hFontBadge) DeleteObject(st->hFontBadge);
    }
    return 0;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

} // namespace

// ============================================================================
// MainWindow Feature Implementations
// ============================================================================
bool MainWindow::TryEvaluateMathExpression(const std::wstring &expr,
                                           std::wstring &outFormatted) {
  if (expr.size() < 2 || expr.size() > 160)
    return false;
  if (expr.find(L"://") != std::wstring::npos ||
      expr.find(L"www.") != std::wstring::npos) {
    return false;
  }
  MathParser parser(expr);
  double val = 0.0;
  if (!parser.Parse(val))
    return false;

  std::wostringstream oss;
  if (std::fabs(val - std::round(val)) < 1e-11 && std::fabs(val) < 1e15) {
    oss << static_cast<long long>(std::llround(val));
  } else {
    oss << std::setprecision(10) << val;
  }
  outFormatted = oss.str();
  return !outFormatted.empty();
}

void MainWindow::CloseTabsToRight(size_t fromTabIndex) {
  if (!tabManager_)
    return;
  const auto &tabs = tabManager_->GetTabs();
  if (fromTabIndex >= tabs.size())
    return;

  uint32_t anchorId = tabs[fromTabIndex]->GetId();
  std::vector<uint32_t> idsToClose;
  for (size_t i = fromTabIndex + 1; i < tabs.size(); ++i) {
    if (tabs[i] && !tabs[i]->IsPinned()) {
      if (!tabs[i]->GetUrl().empty() && tabs[i]->GetUrl() != L"adenix://newtab") {
        recentlyClosedTabs_.push_back({tabs[i]->GetTitle(), tabs[i]->GetUrl()});
        if (recentlyClosedTabs_.size() > 30) {
          recentlyClosedTabs_.erase(recentlyClosedTabs_.begin());
        }
      }
      idsToClose.push_back(tabs[i]->GetId());
      if (auto v = tabs[i]->GetBrowserView()) {
        v->Close();
        tabs[i]->SetBrowserView(nullptr);
      }
    }
  }
  if (idsToClose.empty())
    return;
  for (uint32_t id : idsToClose) {
    if (id == splitTabId_)
      splitTabId_ = 0;
    tabManager_->CloseTab(id);
  }
  if (memoryManager_) {
    memoryManager_->TrimWorkingSet();
  }
  tabManager_->SelectTab(anchorId);
  AttachViewForActiveTab();
  EnsureActiveTabVisible();
  InvalidateRect(hwnd_, nullptr, TRUE);
}

std::shared_ptr<TabModel> MainWindow::GetActiveSplitTab() const {
  if (splitTabId_ == 0 || !tabManager_)
    return nullptr;
  auto active = tabManager_->GetActiveTab();
  if (!active || active->GetId() == splitTabId_)
    return nullptr;
  return tabManager_->GetTabById(splitTabId_);
}

bool MainWindow::IsSplitViewActive() const {
  return !isAppMode_ && GetActiveSplitTab() != nullptr;
}

void MainWindow::ToggleSplitViewWithTab(uint32_t tabId) {
  if (!tabManager_ || isAppMode_)
    return;
  auto active = tabManager_->GetActiveTab();
  if (!active)
    return;
  if (splitTabId_ == tabId || tabId == 0) {
    splitTabId_ = 0;
  } else if (tabId == active->GetId()) {
    // Pick the nearest sibling tab automatically
    const auto &tabs = tabManager_->GetTabs();
    uint32_t candidate = 0;
    for (size_t i = 0; i < tabs.size(); ++i) {
      if (tabs[i] && tabs[i]->GetId() != active->GetId()) {
        candidate = tabs[i]->GetId();
        break;
      }
    }
    if (candidate == 0) {
      auto newSplit = tabManager_->CreateTab(L"adenix://newtab", L"New Tab", false, true);
      candidate = newSplit ? newSplit->GetId() : 0;
    }
    splitTabId_ = (splitTabId_ != 0) ? 0 : candidate;
  } else if (tabManager_->GetTabById(tabId)) {
    splitTabId_ = tabId;
  }
  AttachViewForActiveTab();
  LayoutChildren();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::ShowTabSearchDialog() {
  if (!hwnd_ || !tabManager_)
    return;

  static bool s_isShowing = false;
  static ULONGLONG s_lastClosedTick = 0;
  if (s_isShowing || (GetTickCount64() - s_lastClosedTick) < 180) {
    return;
  }

  static bool s_reg = false;
  if (!s_reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = TabSearchWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = L"AdenixTabSearchDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    s_reg = true;
  }

  TabSearchState st;
  st.mw = this;
  st.colors = colors_;
  st.isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ ||
               isCleanIncognitoMode_ || isTorMode_);
  st.isIndo = (currentLanguage_ == "id-ID");
  PopulateTabSearchEntries(&st);

  POINT pt = {8, tabStripHeight_ + 2};
  ClientToScreen(hwnd_, &pt);
  HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(hMon, &mi);
  if (pt.x + st.popupW > mi.rcWork.right - 10) {
    pt.x = mi.rcWork.right - st.popupW - 10;
  }
  if (pt.x < mi.rcWork.left + 8) pt.x = mi.rcWork.left + 8;

  s_isShowing = true;
  auto winAlive = aliveFlag_;
  HWND ownerHwnd = hwnd_;
  SetTabSearchOpen(true);
  InvalidateRect(hwnd_, nullptr, FALSE);

  HWND dlg = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"AdenixTabSearchDialog", L"",
      WS_POPUP | WS_VISIBLE, pt.x, pt.y, st.popupW, st.popupH, hwnd_,
      nullptr, hInstance_, &st);
  if (dlg) {
    DWORD cornerPref = 2; // DWMWCP_ROUND
    if (FAILED(DwmSetWindowAttribute(dlg, 33, &cornerPref, sizeof(cornerPref)))) {
      HRGN rgn = CreateRoundRectRgn(0, 0, st.popupW + 1, st.popupH + 1, 20, 20);
      if (rgn) SetWindowRgn(dlg, rgn, TRUE);
    }

    MSG msg;
    while (!st.done && IsWindow(dlg) && winAlive && winAlive->load() && IsWindow(ownerHwnd)) {
      BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
      if (gm <= 0) {
        if (gm == 0) PostQuitMessage(static_cast<int>(msg.wParam));
        break;
      }
      if (!winAlive || !winAlive->load() || !IsWindow(ownerHwnd)) {
        break;
      }
      if (msg.message == WM_KEYDOWN) {
        if (msg.wParam == VK_ESCAPE) {
          st.done = true;
          continue;
        }
        if (msg.wParam == VK_RETURN) {
          ActivateTabSearchRow(&st, st.selectedRowIdx);
          continue;
        }
        if (msg.wParam == VK_DOWN || msg.wParam == VK_UP) {
          int dir = (msg.wParam == VK_DOWN) ? 1 : -1;
          int count = static_cast<int>(st.rows.size());
          if (count > 0) {
            int cur = st.selectedRowIdx;
            for (int step = 1; step <= count; ++step) {
              int cand = (cur < 0)
                             ? (dir > 0 ? step - 1 : count - step)
                             : (cur + dir * step + count * 2) % count;
              if (st.rows[cand].kind == TabSearchDisplayRow::Kind::TabItem) {
                st.selectedRowIdx = cand;
                EnsureTabSearchRowVisible(&st, cand, dlg);
                InvalidateRect(dlg, nullptr, FALSE);
                break;
              }
            }
          }
          continue;
        }
      }
      if (msg.message == WM_MOUSEWHEEL &&
          (msg.hwnd == dlg || msg.hwnd == st.hEdit)) {
        SendMessageW(dlg, WM_MOUSEWHEEL, msg.wParam, msg.lParam);
        continue;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }

    if (st.closedByDeactivate) {
      s_lastClosedTick = GetTickCount64();
    }
    if (IsWindow(dlg)) {
      DestroyWindow(dlg);
    }
    if (winAlive && winAlive->load() && IsWindow(ownerHwnd)) {
      AttachViewForActiveTab();
      EnsureActiveTabVisible();
    }
  }

  s_isShowing = false;
  if (winAlive && winAlive->load() && IsWindow(ownerHwnd)) {
    SetTabSearchOpen(false);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
}

bool MainWindow::ShowTabGroupDialog(std::wstring &ioTitle,
                                    uint32_t &ioColorRgb) {
  if (!hwnd_)
    return false;
  static bool s_reg = false;
  if (!s_reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TabGroupDialogWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = L"AdenixTabGroupDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    s_reg = true;
  }

  TabGroupDialogState st;
  st.title = ioTitle;
  st.colorRgb = ioColorRgb;
  st.colors = colors_;
  st.isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ ||
               isCleanIncognitoMode_ || isTorMode_);
  st.isIndo = (currentLanguage_ == "id-ID");
  for (int i = 0; i < 6; ++i) {
    if (kTabGroupPalette[i] == ioColorRgb) {
      st.selectedIdx = i;
      break;
    }
  }

  RECT rcOwner{};
  GetWindowRect(hwnd_, &rcOwner);
  int w = 404, h = 264;
  int x = rcOwner.left + (rcOwner.right - rcOwner.left - w) / 2;
  int y = rcOwner.top + (rcOwner.bottom - rcOwner.top - h) / 2;
  HWND dlg = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"AdenixTabGroupDialog",
      st.isIndo ? L"Grup Tab" : L"Tab Group",
      WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE, x, y, w, h, hwnd_,
      nullptr, hInstance_, &st);
  if (!dlg)
    return false;
  ApplyRoundedPopupCorners(dlg, w, h, 14);
  StartPopupFadeIn(dlg);
  ModalPumpHelper::RunModalLoop(dlg, hwnd_, st.done);
  if (st.accepted) {
    ioTitle = st.title;
    ioColorRgb = st.colorRgb;
  }
  return st.accepted;
}

void MainWindow::ShowTaskManagerDialog() {
  if (!hwnd_ || !tabManager_)
    return;
  UpdateMemoryBadge();
  static bool s_reg = false;
  if (!s_reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
    wc.lpfnWndProc = TaskManagerWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = L"AdenixTaskManagerDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    s_reg = true;
  }

  TaskManagerState st;
  st.mw = this;
  st.memMgr = memoryManager_.get();
  st.colors = colors_;
  st.isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ ||
               isCleanIncognitoMode_ || isTorMode_);
  st.isIndo = (currentLanguage_ == "id-ID");

  RECT rcOwner{};
  GetWindowRect(hwnd_, &rcOwner);
  int w = 716, h = 486;
  int x = rcOwner.left + (rcOwner.right - rcOwner.left - w) / 2;
  int y = rcOwner.top + (rcOwner.bottom - rcOwner.top - h) / 2;
  HWND dlg = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"AdenixTaskManagerDialog",
      st.isIndo ? L"Pengelola Tugas Adenix" : L"Adenix Task Manager",
      WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE, x, y, w, h, hwnd_,
      nullptr, hInstance_, &st);
  if (dlg) {
    ApplyRoundedPopupCorners(dlg, w, h, 14);
    StartPopupFadeIn(dlg);
    ModalPumpHelper::RunModalLoop(dlg, hwnd_, st.done);
    AttachViewForActiveTab();
    EnsureActiveTabVisible();
    InvalidateRect(hwnd_, nullptr, TRUE);
  }
}

void MainWindow::ShowQrCodeDialog(const std::wstring &urlOverride) {
  if (!hwnd_)
    return;
  std::wstring url = urlOverride;
  if (url.empty() && tabManager_) {
    if (auto tab = tabManager_->GetActiveTab()) {
      url = tab->GetUrl();
    }
  }
  if (url.empty())
    url = L"https://adenix.biz.id";

  static bool s_reg = false;
  if (!s_reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
    wc.lpfnWndProc = QrDialogWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = L"AdenixQrDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    s_reg = true;
  }

  QrDialogState st;
  st.url = url;
  st.qr = EncodeQrCodeUtf8(WideToUtf8Local(url));
  st.colors = colors_;
  st.isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ ||
               isCleanIncognitoMode_ || isTorMode_);
  st.isIndo = (currentLanguage_ == "id-ID");

  RECT rcOwner{};
  GetWindowRect(hwnd_, &rcOwner);
  int w = 412, h = 452;
  int x = rcOwner.left + (rcOwner.right - rcOwner.left - w) / 2;
  int y = rcOwner.top + (rcOwner.bottom - rcOwner.top - h) / 2;
  HWND dlg = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"AdenixQrDialog",
      st.isIndo ? L"Kode QR Halaman" : L"Page QR Code",
      WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE, x, y, w, h, hwnd_,
      nullptr, hInstance_, &st);
  if (dlg) {
    ApplyRoundedPopupCorners(dlg, w, h, 14);
    StartPopupFadeIn(dlg);
    ModalPumpHelper::RunModalLoop(dlg, hwnd_, st.done);
  }
}

void MainWindow::AddActiveTabToReadingList(const std::wstring &customTitle,
                                           const std::wstring &customUrl) {
  std::wstring url = customUrl;
  std::wstring title = customTitle;
  if (url.empty() && tabManager_) {
    if (auto t = tabManager_->GetActiveTab()) {
      url = t->GetUrl();
      if (title.empty())
        title = t->GetTitle();
    }
  }
  if (url.empty() || url == L"adenix://newtab" || url == L"about:blank")
    return;
  if (title.empty())
    title = url;
  DatabaseManager::Instance().AddReadingListItem(title, url);
}

void MainWindow::ShowReadingListDialog() {
  if (!hwnd_)
    return;
  static bool s_reg = false;
  if (!s_reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
    wc.lpfnWndProc = ReadingListWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = L"AdenixReadingListDialog";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    s_reg = true;
  }

  ReadingListState st;
  st.mw = this;
  st.colors = colors_;
  st.isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ ||
               isCleanIncognitoMode_ || isTorMode_);
  st.isIndo = (currentLanguage_ == "id-ID");

  RECT rcOwner{};
  GetWindowRect(hwnd_, &rcOwner);
  int w = 636, h = 472;
  int x = rcOwner.left + (rcOwner.right - rcOwner.left - w) / 2;
  int y = rcOwner.top + (rcOwner.bottom - rcOwner.top - h) / 2;
  HWND dlg = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"AdenixReadingListDialog",
      st.isIndo ? L"Daftar Bacaan" : L"Reading List",
      WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE, x, y, w, h, hwnd_,
      nullptr, hInstance_, &st);
  if (dlg) {
    ApplyRoundedPopupCorners(dlg, w, h, 14);
    StartPopupFadeIn(dlg);
    ModalPumpHelper::RunModalLoop(dlg, hwnd_, st.done);
  }
}

void MainWindow::InstallCurrentSiteAsApp() {
  if (!tabManager_)
    return;
  auto tab = tabManager_->GetActiveTab();
  if (!tab)
    return;
  std::wstring url = tab->GetUrl();
  bool isIndo = (currentLanguage_ == "id-ID");
  if (url.empty() || url.rfind(L"adenix://", 0) == 0 ||
      url.rfind(L"data:", 0) == 0 || url == L"about:blank") {
    ShowAdenixDialog(
        isIndo ? L"Pasang Situs sebagai Aplikasi" : L"Install Site as App",
        isIndo ? L"Buka situs web terlebih dahulu sebelum memasangnya sebagai "
                 L"aplikasi desktop."
               : L"Open a webpage first before installing it as a desktop app.",
        AdenixDialogType::Info, L"OK");
    return;
  }

  std::wstring appName = tab->GetTitle();
  if (appName.empty())
    appName = GetHostFromUrl(url);
  if (appName.empty())
    appName = L"Adenix Web App";
  std::wstring dummyUrl = url;
  if (!ShowBookmarkPromptDialog(false, true, appName, dummyUrl) ||
      appName.empty()) {
    return;
  }

  std::wstring safeName = appName;
  for (wchar_t &c : safeName) {
    if (c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' ||
        c == L'\\' || c == L'|' || c == L'?' || c == L'*') {
      c = L'_';
    }
  }

  PWSTR desktopDir = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopDir)) ||
      !desktopDir) {
    return;
  }
  std::filesystem::path lnkPath =
      std::filesystem::path(desktopDir) / (safeName + L".lnk");
  CoTaskMemFree(desktopDir);

  wchar_t exePath[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exePath, MAX_PATH);
  std::filesystem::path icoPath = ResolveWindowIconPath();

  std::string cleanProf = ProfileManager::SanitizeProfileId(activeProfileId_);
  if (cleanProf.empty()) cleanProf = "default";
  std::wstring profW(cleanProf.begin(), cleanProf.end());
  // Percent-encode quotes/whitespace in URL so shortcut arguments cannot be injected
  std::wstring safeUrl;
  safeUrl.reserve(url.size());
  for (wchar_t ch : url) {
    if (ch == L'"') safeUrl += L"%22";
    else if (ch == L' ' || ch < 0x20) continue;
    else safeUrl.push_back(ch);
  }
  std::wstring args = L"--profile=\"" + profW + L"\" --app=\"" + safeUrl + L"\"";

  bool savedOk = false;
  IShellLinkW *pLink = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr,
                                 CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                 reinterpret_cast<void **>(&pLink))) &&
      pLink) {
    pLink->SetPath(exePath);
    pLink->SetArguments(args.c_str());
    pLink->SetDescription(appName.c_str());
    if (!icoPath.empty()) {
      pLink->SetIconLocation(icoPath.c_str(), 0);
    }
    IPersistFile *pFile = nullptr;
    if (SUCCEEDED(pLink->QueryInterface(IID_IPersistFile,
                                        reinterpret_cast<void **>(&pFile))) &&
        pFile) {
      savedOk = SUCCEEDED(pFile->Save(lnkPath.c_str(), TRUE));
      pFile->Release();
    }
    pLink->Release();
  }

  if (savedOk) {
    ShowAdenixDialog(
        isIndo ? L"Aplikasi Situs Terpasang" : L"Site App Installed",
        (isIndo ? L"Pintasan aplikasi desktop berhasil dibuat:\n"
                : L"Desktop app shortcut created:\n") +
            lnkPath.wstring(),
        AdenixDialogType::Success, L"OK");
  } else {
    ShowAdenixDialog(
        isIndo ? L"Gagal Memasang Aplikasi" : L"Site App Install Failed",
        isIndo ? L"Tidak dapat menyimpan pintasan aplikasi ke Desktop."
               : L"Unable to write desktop application shortcut.",
        AdenixDialogType::Error, L"OK");
  }
}

} // namespace adenix
