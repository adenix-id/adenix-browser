#include "modern_menu.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace adenix {

namespace {

enum class MenuIconKind {
  None,
  NewTab,
  NewWindow,
  Incognito,
  Tor,
  Profile,
  Folder,
  Save,
  Find,
  Print,
  Shield,
  Lock,
  Layout,
  Palette,
  Sidebar,
  History,
  Bookmark,
  Download,
  Extension,
  Key,
  Trash,
  Zoom,
  Tools,
  Camera,
  Phone,
  Book,
  Cursor,
  Speaker,
  Pip,
  Qr,
  AppInstall,
  Upload,
  Activity,
  Code,
  Language,
  Settings,
  Theme,
  Help,
  Exit,
  Dot
};

struct ParsedMenuItem {
  UINT id = 0;
  std::wstring label;
  std::wstring shortcut;
  bool isSeparator = false;
  bool isDisabled = false;
  bool isChecked = false;
  MenuIconKind icon = MenuIconKind::None;
  HMENU hSubMenu = nullptr;
  RECT rect = {0, 0, 0, 0}; // Layout rect in content space (y starts at kPadY)
};

bool IsPictographOrModifier(wchar_t c) {
  return (c >= 0x2300 && c <= 0x2BFF) || (c >= 0xD800 && c <= 0xDFFF) ||
         c == 0xFE0F || c == 0x200D;
}

std::wstring StripLeadingEmoji(const std::wstring& s) {
  size_t i = 0;
  while (i < s.size() && (IsPictographOrModifier(s[i]) || s[i] == L' ')) {
    ++i;
  }
  return (i > 0 && i < s.size()) ? s.substr(i) : s;
}

MenuIconKind MapMenuIcon(UINT id, HMENU sub, const std::wstring& rawLabel, const std::wstring& cleanLabel) {
  switch (id) {
  case 3001: return MenuIconKind::NewTab;
  case 3002: return MenuIconKind::NewWindow;
  case 3038:
  case 3003: return MenuIconKind::Incognito;
  case 3004: return MenuIconKind::Tor;
  case 3006: return MenuIconKind::Shield;
  case 3104: return MenuIconKind::Lock;
  case 3007:
  case 3102:
  case 3103:
  case 3110:
  case 3111: return MenuIconKind::Sidebar;
  case 3105:
  case 3106:
  case 3107:
  case 3108:
  case 3109:
  case 3112:
  case 3140:
  case 3141:
  case 3142:
  case 3143:
  case 3144:
  case 3145:
  case 3146:
  case 3147:
  case 3148:
  case 3149:
  case 3150: return MenuIconKind::Layout;
  case 3120: case 3121: case 3122: case 3123: case 3124: case 3125:
    return MenuIconKind::Palette;
  case 3008: return MenuIconKind::Key;
  case 3009:
  case 3050: return MenuIconKind::History;
  case 3010:
  case 3035:
  case 3051:
  case 3092: return MenuIconKind::Bookmark;
  case 3011:
  case 3017:
  case 3100: return MenuIconKind::Download;
  case 3101: return MenuIconKind::Upload;
  case 3012: return MenuIconKind::Extension;
  case 3013: return MenuIconKind::Trash;
  case 3014: return MenuIconKind::Settings;
  case 3015:
  case 3033: return MenuIconKind::Code;
  case 3016: return MenuIconKind::Activity;
  case 3019: return MenuIconKind::Phone;
  case 3028: return MenuIconKind::Profile;
  case 3036: return MenuIconKind::Zoom;
  case 3037:
  case 3097:
  case 3098:
  case 3130:
  case 3131: return MenuIconKind::Camera;
  case 3088: return MenuIconKind::Book;
  case 3089: return MenuIconKind::Pip;
  case 3091: return MenuIconKind::Qr;
  case 3093: return MenuIconKind::AppInstall;
  case 3094: return MenuIconKind::Sidebar;
  case 3095: return MenuIconKind::Folder;
  case 3099: return MenuIconKind::Speaker;
  case 3113: return MenuIconKind::Cursor;
  case 3018: return MenuIconKind::Exit;
  case 3029: return MenuIconKind::Folder;
  case 3030:
  case 3090: return MenuIconKind::Find;
  case 3031: return MenuIconKind::Print;
  case 3032:
  case 3096: return MenuIconKind::Save;
  case 3052:
  case 3078:
  case 3079:
  case 3080:
  case 3081: return MenuIconKind::Help;
  case 3053: return MenuIconKind::Theme;
  case 3060:
  case 3061: return MenuIconKind::Language;
  case 3070:
  case 3071:
  case 3072: return MenuIconKind::Zoom;
  case 3085:
  case 3086:
  case 3087: return MenuIconKind::Profile;
  default: break;
  }
  if (id >= 3200 && id <= 3249) return MenuIconKind::Profile;
  if (sub != nullptr) {
    if (cleanLabel.find(L"Profil") != std::wstring::npos || cleanLabel.find(L"Profile") != std::wstring::npos) return MenuIconKind::Profile;
    if (cleanLabel.find(L"Gaya") != std::wstring::npos || cleanLabel.find(L"Layout") != std::wstring::npos) return MenuIconKind::Layout;
    if (cleanLabel.find(L"Palet") != std::wstring::npos || cleanLabel.find(L"Palette") != std::wstring::npos ||
        cleanLabel.find(L"Color") != std::wstring::npos || cleanLabel.find(L"Warna") != std::wstring::npos) return MenuIconKind::Palette;
    if (cleanLabel.find(L"Riwayat") != std::wstring::npos || cleanLabel.find(L"History") != std::wstring::npos) return MenuIconKind::History;
    if (cleanLabel.find(L"Markah") != std::wstring::npos || cleanLabel.find(L"Bookmark") != std::wstring::npos) return MenuIconKind::Bookmark;
    if (cleanLabel.find(L"Privasi") != std::wstring::npos || cleanLabel.find(L"Privacy") != std::wstring::npos ||
        cleanLabel.find(L"Shield") != std::wstring::npos) return MenuIconKind::Shield;
    if (cleanLabel.find(L"Halaman") != std::wstring::npos || cleanLabel.find(L"Page") != std::wstring::npos ||
        cleanLabel.find(L"Zoom") != std::wstring::npos || cleanLabel.find(L"Perbesar") != std::wstring::npos) return MenuIconKind::Zoom;
    if (cleanLabel.find(L"Alat") != std::wstring::npos || cleanLabel.find(L"Tool") != std::wstring::npos) return MenuIconKind::Tools;
    if (cleanLabel.find(L"Bahasa") != std::wstring::npos || cleanLabel.find(L"Language") != std::wstring::npos) return MenuIconKind::Language;
    if (cleanLabel.find(L"Bantuan") != std::wstring::npos || cleanLabel.find(L"Help") != std::wstring::npos) return MenuIconKind::Help;
  }
  if (!rawLabel.empty() && IsPictographOrModifier(rawLabel[0])) {
    return MenuIconKind::Dot;
  }
  return MenuIconKind::None;
}

const wchar_t* ResolveModernMenuFontFace() {
  static wchar_t s_face[64] = L"";
  if (s_face[0] != L'\0') return s_face;
  bool hasVar = false;
  HDC hdc = GetDC(nullptr);
  if (hdc) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Segoe UI Variable Text");
    EnumFontFamiliesExW(hdc, &lf,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
          *reinterpret_cast<bool*>(lp) = true;
          return 0;
        }, reinterpret_cast<LPARAM>(&hasVar), 0);
    ReleaseDC(nullptr, hdc);
  }
  wcscpy_s(s_face, hasVar ? L"Segoe UI Variable Text" : L"Segoe UI");
  return s_face;
}

struct ModernMenuWindowState;

std::wstring CleanMenuMnemonic(const std::wstring& raw) {
  std::wstring clean;
  clean.reserve(raw.size());
  for (size_t k = 0; k < raw.size(); ++k) {
    if (raw[k] == L'&') {
      if (k + 1 < raw.size() && raw[k + 1] == L'&') {
        clean.push_back(L'&');
        ++k;
      } else if (k + 1 < raw.size() && raw[k + 1] != L' ') {
        // Skip Win32 Alt-hotkey prefix before an identifier char (e.g. "&File")
      } else {
        // Keep standalone "&" (e.g. "Manage Profiles & Locks...")
        clean.push_back(L'&');
      }
    } else {
      clean.push_back(raw[k]);
    }
  }
  return clean;
}

std::vector<ParsedMenuItem> ParseHMenu(HMENU hMenu) {
  std::vector<ParsedMenuItem> items;
  if (!hMenu) return items;
  int count = GetMenuItemCount(hMenu);
  if (count <= 0) return items;

  for (int i = 0; i < count; ++i) {
    MENUITEMINFOW mii = {};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STATE | MIIM_FTYPE | MIIM_SUBMENU | MIIM_STRING;
    wchar_t buf[512] = {0};
    mii.dwTypeData = buf;
    mii.cch = 511;
    if (!GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii)) continue;

    ParsedMenuItem item;
    if (mii.fType & MFT_SEPARATOR) {
      item.isSeparator = true;
      items.push_back(std::move(item));
      continue;
    }

    item.id = mii.wID;
    item.isDisabled = (mii.fState & (MFS_DISABLED | MFS_GRAYED)) != 0;
    item.isChecked = (mii.fState & MFS_CHECKED) != 0;
    item.hSubMenu = mii.hSubMenu;

    std::wstring clean = CleanMenuMnemonic(buf);
    std::wstring mainRaw;
    size_t tabPos = clean.find(L'\t');
    if (tabPos != std::wstring::npos) {
      mainRaw = clean.substr(0, tabPos);
      item.shortcut = clean.substr(tabPos + 1);
    } else {
      mainRaw = clean;
    }
    item.label = StripLeadingEmoji(mainRaw);
    item.icon = MapMenuIcon(item.id, item.hSubMenu, mainRaw, item.label);
    items.push_back(std::move(item));
  }
  return items;
}

inline Gdiplus::Color ToGpColor(COLORREF c, BYTE a = 255) {
  return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
  float d = (std::min)(radius * 2.0f, (std::min)(r.Width, r.Height));
  if (d <= 0.1f) {
    path.AddRectangle(r);
    return;
  }
  path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
  path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
  path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
  path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
  path.CloseFigure();
}

int MeasureTextWidthGdi(HDC hdc, HFONT hFont, const std::wstring& text) {
  if (text.empty()) return 0;
  HGDIOBJ oldF = SelectObject(hdc, hFont);
  RECT rc = {0, 0, 0, 0};
  DrawTextW(hdc, text.c_str(), -1, &rc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(hdc, oldF);
  return static_cast<int>(rc.right - rc.left);
}

void DrawMenuVectorIcon(Gdiplus::Graphics& g, float cx, float cy, MenuIconKind kind,
                        const Gdiplus::Color& col, const Gdiplus::Color& accentCol) {
  Gdiplus::Pen pen(col, 1.45f);
  pen.SetStartCap(Gdiplus::LineCapRound);
  pen.SetEndCap(Gdiplus::LineCapRound);
  pen.SetLineJoin(Gdiplus::LineJoinRound);
  switch (kind) {
  case MenuIconKind::NewTab:
    g.DrawRectangle(&pen, cx - 5.5f, cy - 5.0f, 11.0f, 10.0f);
    g.DrawLine(&pen, cx, cy - 2.6f, cx, cy + 2.6f);
    g.DrawLine(&pen, cx - 2.6f, cy, cx + 2.6f, cy);
    break;
  case MenuIconKind::NewWindow:
    g.DrawRectangle(&pen, cx - 5.5f, cy - 4.8f, 11.0f, 9.6f);
    g.DrawLine(&pen, cx - 5.5f, cy - 1.8f, cx + 5.5f, cy - 1.8f);
    break;
  case MenuIconKind::Incognito:
    g.DrawEllipse(&pen, cx - 6.0f, cy - 1.0f, 4.8f, 4.8f);
    g.DrawEllipse(&pen, cx + 1.2f, cy - 1.0f, 4.8f, 4.8f);
    g.DrawLine(&pen, cx - 1.2f, cy + 1.0f, cx + 1.2f, cy + 1.0f);
    g.DrawLine(&pen, cx - 5.2f, cy - 3.0f, cx + 5.2f, cy - 3.0f);
    break;
  case MenuIconKind::Tor:
  case MenuIconKind::Shield: {
    Gdiplus::PointF pts[5] = {
        {cx, cy - 6.0f}, {cx + 5.0f, cy - 3.6f}, {cx + 4.2f, cy + 2.2f},
        {cx, cy + 6.0f}, {cx - 4.2f, cy + 2.2f}
    };
    Gdiplus::PointF full[6] = {pts[0], pts[1], pts[2], pts[3], pts[4], {cx - 5.0f, cy - 3.6f}};
    g.DrawPolygon(&pen, full, 6);
    break;
  }
  case MenuIconKind::Profile:
    g.DrawEllipse(&pen, cx - 2.6f, cy - 5.2f, 5.2f, 5.2f);
    g.DrawArc(&pen, cx - 5.0f, cy + 0.8f, 10.0f, 7.0f, 190.0f, 160.0f);
    break;
  case MenuIconKind::Folder: {
    Gdiplus::PointF fp[6] = {
        {cx - 5.5f, cy - 4.2f}, {cx - 1.2f, cy - 4.2f}, {cx + 0.2f, cy - 2.4f},
        {cx + 5.5f, cy - 2.4f}, {cx + 5.5f, cy + 4.4f}, {cx - 5.5f, cy + 4.4f}
    };
    g.DrawPolygon(&pen, fp, 6);
    break;
  }
  case MenuIconKind::Save:
  case MenuIconKind::Download:
    g.DrawLine(&pen, cx, cy - 5.2f, cx, cy + 2.2f);
    g.DrawLine(&pen, cx - 3.2f, cy - 0.8f, cx, cy + 2.4f);
    g.DrawLine(&pen, cx + 3.2f, cy - 0.8f, cx, cy + 2.4f);
    g.DrawLine(&pen, cx - 5.0f, cy + 5.0f, cx + 5.0f, cy + 5.0f);
    break;
  case MenuIconKind::Find:
  case MenuIconKind::Zoom:
    g.DrawEllipse(&pen, cx - 5.2f, cy - 5.2f, 8.2f, 8.2f);
    g.DrawLine(&pen, cx + 1.8f, cy + 1.8f, cx + 5.5f, cy + 5.5f);
    break;
  case MenuIconKind::Print:
    g.DrawRectangle(&pen, cx - 4.8f, cy - 2.0f, 9.6f, 5.2f);
    g.DrawRectangle(&pen, cx - 3.0f, cy - 5.2f, 6.0f, 3.2f);
    g.DrawRectangle(&pen, cx - 3.0f, cy + 1.5f, 6.0f, 3.8f);
    break;
  case MenuIconKind::Lock:
    g.DrawRectangle(&pen, cx - 4.4f, cy - 0.8f, 8.8f, 6.2f);
    g.DrawArc(&pen, cx - 2.8f, cy - 5.4f, 5.6f, 5.6f, 180.0f, 180.0f);
    break;
  case MenuIconKind::Layout:
    g.DrawRectangle(&pen, cx - 5.5f, cy - 4.8f, 11.0f, 9.6f);
    g.DrawLine(&pen, cx - 5.5f, cy - 1.2f, cx + 5.5f, cy - 1.2f);
    g.DrawLine(&pen, cx - 0.8f, cy - 4.8f, cx - 0.8f, cy - 1.2f);
    break;
  case MenuIconKind::Palette: {
    Gdiplus::Pen ap(accentCol, 1.5f);
    g.DrawEllipse(&ap, cx - 5.2f, cy - 5.2f, 10.4f, 10.4f);
    Gdiplus::SolidBrush db(accentCol);
    g.FillEllipse(&db, cx - 1.8f, cy - 1.8f, 3.6f, 3.6f);
    break;
  }
  case MenuIconKind::Sidebar:
    g.DrawRectangle(&pen, cx - 5.5f, cy - 4.8f, 11.0f, 9.6f);
    g.DrawLine(&pen, cx - 1.6f, cy - 4.8f, cx - 1.6f, cy + 4.8f);
    break;
  case MenuIconKind::History:
    g.DrawEllipse(&pen, cx - 5.4f, cy - 5.4f, 10.8f, 10.8f);
    g.DrawLine(&pen, cx, cy - 2.8f, cx, cy + 0.4f);
    g.DrawLine(&pen, cx, cy + 0.4f, cx + 2.6f, cy + 1.8f);
    break;
  case MenuIconKind::Bookmark: {
    Gdiplus::PointF sPts[10];
    for (int k = 0; k < 10; ++k) {
      double a = (-90.0 + k * 36.0) * 3.14159265358979323846 / 180.0;
      double r = (k % 2 == 0) ? 5.8 : 2.6;
      sPts[k] = Gdiplus::PointF(cx + static_cast<float>(std::cos(a) * r),
                                cy + static_cast<float>(std::sin(a) * r));
    }
    g.DrawPolygon(&pen, sPts, 10);
    break;
  }
  case MenuIconKind::Extension:
    g.DrawRectangle(&pen, cx - 5.0f, cy - 5.0f, 4.2f, 4.2f);
    g.DrawRectangle(&pen, cx + 0.8f, cy - 5.0f, 4.2f, 4.2f);
    g.DrawRectangle(&pen, cx - 5.0f, cy + 0.8f, 4.2f, 4.2f);
    g.DrawRectangle(&pen, cx + 0.8f, cy + 0.8f, 4.2f, 4.2f);
    break;
  case MenuIconKind::Key:
    g.DrawEllipse(&pen, cx - 5.4f, cy - 2.4f, 4.8f, 4.8f);
    g.DrawLine(&pen, cx - 0.6f, cy, cx + 5.6f, cy);
    g.DrawLine(&pen, cx + 3.6f, cy, cx + 3.6f, cy + 2.4f);
    break;
  case MenuIconKind::Trash:
    g.DrawLine(&pen, cx - 4.8f, cy - 3.6f, cx + 4.8f, cy - 3.6f);
    g.DrawLine(&pen, cx - 2.0f, cy - 5.4f, cx + 2.0f, cy - 5.4f);
    g.DrawRectangle(&pen, cx - 3.6f, cy - 3.6f, 7.2f, 8.8f);
    break;
  case MenuIconKind::Language:
    g.DrawEllipse(&pen, cx - 5.4f, cy - 5.4f, 10.8f, 10.8f);
    g.DrawEllipse(&pen, cx - 2.5f, cy - 5.4f, 5.0f, 10.8f);
    g.DrawLine(&pen, cx - 5.4f, cy, cx + 5.4f, cy);
    break;
  case MenuIconKind::Settings:
    g.DrawEllipse(&pen, cx - 4.8f, cy - 4.8f, 9.6f, 9.6f);
    g.DrawEllipse(&pen, cx - 1.8f, cy - 1.8f, 3.6f, 3.6f);
    break;
  case MenuIconKind::Theme:
    g.DrawArc(&pen, cx - 4.6f, cy - 4.6f, 9.2f, 9.2f, 40.0f, 250.0f);
    break;
  case MenuIconKind::Help:
    g.DrawEllipse(&pen, cx - 5.4f, cy - 5.4f, 10.8f, 10.8f);
    g.DrawLine(&pen, cx, cy - 0.6f, cx, cy + 3.2f);
    g.DrawLine(&pen, cx, cy - 3.0f, cx, cy - 2.6f);
    break;
  case MenuIconKind::Exit:
    g.DrawArc(&pen, cx - 5.0f, cy - 4.8f, 10.0f, 10.0f, 315.0f, 270.0f);
    g.DrawLine(&pen, cx, cy - 6.0f, cx, cy);
    break;
  case MenuIconKind::Tools:
    // Crisp 3 horizontal tuning sliders (never a cross 'X')
    g.DrawLine(&pen, cx - 5.2f, cy - 3.6f, cx + 5.2f, cy - 3.6f);
    g.DrawLine(&pen, cx - 5.2f, cy, cx + 5.2f, cy);
    g.DrawLine(&pen, cx - 5.2f, cy + 3.6f, cx + 5.2f, cy + 3.6f);
    g.DrawEllipse(&pen, cx - 3.0f, cy - 5.0f, 2.8f, 2.8f);
    g.DrawEllipse(&pen, cx + 0.8f, cy - 1.4f, 2.8f, 2.8f);
    g.DrawEllipse(&pen, cx - 2.2f, cy + 2.2f, 2.8f, 2.8f);
    break;
  case MenuIconKind::Camera:
    g.DrawRectangle(&pen, cx - 5.5f, cy - 2.6f, 11.0f, 7.6f);
    g.DrawLine(&pen, cx - 2.4f, cy - 2.6f, cx - 1.4f, cy - 4.8f);
    g.DrawLine(&pen, cx - 1.4f, cy - 4.8f, cx + 1.4f, cy - 4.8f);
    g.DrawLine(&pen, cx + 1.4f, cy - 4.8f, cx + 2.4f, cy - 2.6f);
    g.DrawEllipse(&pen, cx - 2.1f, cy - 0.8f, 4.2f, 4.2f);
    break;
  case MenuIconKind::Phone:
    g.DrawRectangle(&pen, cx - 3.6f, cy - 5.6f, 7.2f, 11.2f);
    g.DrawLine(&pen, cx - 1.2f, cy + 3.6f, cx + 1.2f, cy + 3.6f);
    break;
  case MenuIconKind::Book:
    g.DrawRectangle(&pen, cx - 4.6f, cy - 5.2f, 9.2f, 10.4f);
    g.DrawLine(&pen, cx - 2.2f, cy - 2.0f, cx + 2.2f, cy - 2.0f);
    g.DrawLine(&pen, cx - 2.2f, cy + 0.4f, cx + 2.2f, cy + 0.4f);
    g.DrawLine(&pen, cx - 2.2f, cy + 2.8f, cx + 1.0f, cy + 2.8f);
    break;
  case MenuIconKind::Cursor:
    g.DrawLine(&pen, cx, cy - 5.0f, cx, cy + 5.0f);
    g.DrawLine(&pen, cx - 2.4f, cy - 5.0f, cx + 2.4f, cy - 5.0f);
    g.DrawLine(&pen, cx - 2.4f, cy + 5.0f, cx + 2.4f, cy + 5.0f);
    break;
  case MenuIconKind::Speaker: {
    Gdiplus::PointF spk[4] = {
        {cx - 5.0f, cy - 1.8f}, {cx - 2.6f, cy - 1.8f},
        {cx + 0.6f, cy - 4.8f}, {cx + 0.6f, cy + 4.8f}
    };
    g.DrawLines(&pen, spk, 4);
    g.DrawLine(&pen, cx + 0.6f, cy + 4.8f, cx - 2.6f, cy + 1.8f);
    g.DrawLine(&pen, cx - 2.6f, cy + 1.8f, cx - 5.0f, cy + 1.8f);
    g.DrawLine(&pen, cx - 5.0f, cy + 1.8f, cx - 5.0f, cy - 1.8f);
    g.DrawArc(&pen, cx + 0.8f, cy - 3.2f, 4.4f, 6.4f, 300.0f, 120.0f);
    break;
  }
  case MenuIconKind::Pip:
    g.DrawRectangle(&pen, cx - 5.5f, cy - 4.6f, 11.0f, 9.2f);
    g.DrawRectangle(&pen, cx + 0.2f, cy + 0.2f, 4.4f, 3.4f);
    break;
  case MenuIconKind::Qr:
    g.DrawRectangle(&pen, cx - 5.0f, cy - 5.0f, 4.0f, 4.0f);
    g.DrawRectangle(&pen, cx + 1.0f, cy - 5.0f, 4.0f, 4.0f);
    g.DrawRectangle(&pen, cx - 5.0f, cy + 1.0f, 4.0f, 4.0f);
    g.DrawLine(&pen, cx + 1.4f, cy + 1.4f, cx + 5.0f, cy + 1.4f);
    g.DrawLine(&pen, cx + 3.2f, cy + 3.2f, cx + 5.0f, cy + 5.0f);
    break;
  case MenuIconKind::AppInstall:
    g.DrawRectangle(&pen, cx - 5.2f, cy - 4.6f, 10.4f, 9.2f);
    g.DrawLine(&pen, cx, cy - 2.2f, cx, cy + 2.4f);
    g.DrawLine(&pen, cx - 2.2f, cy + 0.2f, cx, cy + 2.4f);
    g.DrawLine(&pen, cx + 2.2f, cy + 0.2f, cx, cy + 2.4f);
    break;
  case MenuIconKind::Upload:
    g.DrawLine(&pen, cx, cy + 2.2f, cx, cy - 5.0f);
    g.DrawLine(&pen, cx - 3.0f, cy - 2.0f, cx, cy - 5.0f);
    g.DrawLine(&pen, cx + 3.0f, cy - 2.0f, cx, cy - 5.0f);
    g.DrawLine(&pen, cx - 5.0f, cy + 4.8f, cx + 5.0f, cy + 4.8f);
    break;
  case MenuIconKind::Activity: {
    Gdiplus::PointF pulse[6] = {
        {cx - 5.6f, cy}, {cx - 2.6f, cy}, {cx - 1.0f, cy - 4.4f},
        {cx + 1.2f, cy + 4.4f}, {cx + 2.8f, cy}, {cx + 5.6f, cy}
    };
    g.DrawLines(&pen, pulse, 6);
    break;
  }
  case MenuIconKind::Code:
    g.DrawLine(&pen, cx - 2.2f, cy - 3.4f, cx - 5.4f, cy);
    g.DrawLine(&pen, cx - 5.4f, cy, cx - 2.2f, cy + 3.4f);
    g.DrawLine(&pen, cx + 2.2f, cy - 3.4f, cx + 5.4f, cy);
    g.DrawLine(&pen, cx + 5.4f, cy, cx + 2.2f, cy + 3.4f);
    g.DrawLine(&pen, cx + 1.0f, cy - 4.4f, cx - 1.0f, cy + 4.4f);
    break;
  case MenuIconKind::Dot: {
    Gdiplus::SolidBrush db(col);
    g.FillEllipse(&db, cx - 2.2f, cy - 2.2f, 4.4f, 4.4f);
    break;
  }
  case MenuIconKind::None:
  default:
    break;
  }
}

struct ModernMenuWindowState {
  HWND hwnd = nullptr;
  HWND owner = nullptr;
  ModernMenuTheme theme;
  std::vector<ParsedMenuItem> items;
  int width = 220;
  int height = 100;
  int contentHeight = 100;
  int scrollOffset = 0;
  int maxScroll = 0;
  int hoveredIndex = -1;
  bool hasAnyChecked = false;
  bool hasAnyIcon = false;
  bool hasAnySubmenu = false;
  bool hasAnyShortcut = false;
  bool done = false;
  UINT resultCmd = 0;
  BYTE alpha = 115;
  ModernMenuWindowState* activeSubmenu = nullptr;
  int openSubmenuIndex = -1;
  ModernMenuWindowState* parentMenu = nullptr;
  int pendingSubmenuIndex = -1;
  HFONT hFont = nullptr;
  HFONT hFontSmall = nullptr;
  UINT dpi = 96;
  int padY = 6;
  int rowH = 32;
  int sepH = 9;
  int iconColW = 34;

  static constexpr int kRowH = 32;
  static constexpr UINT_PTR kTimerFade = 901;
  static constexpr UINT_PTR kTimerSubHover = 902;
  static constexpr UINT_PTR kTimerWatchdog = 903;
  static constexpr UINT_PTR kTimerSubClose = 904;

  void InitScale(UINT winDpi) {
    dpi = (winDpi > 0) ? winDpi : 96;
    padY = MulDiv(6, dpi, 96);
    rowH = MulDiv(32, dpi, 96);
    sepH = MulDiv(9, dpi, 96);
    iconColW = MulDiv(34, dpi, 96);
  }

  void Measure(HDC refDc) {
    hasAnyChecked = false;
    hasAnyIcon = false;
    hasAnySubmenu = false;
    hasAnyShortcut = false;
    int maxLabelW = MulDiv(115, dpi, 96);
    int maxShortcutW = 0;
    int totalH = padY * 2;

    for (const auto& it : items) {
      if (it.isSeparator) {
        totalH += sepH;
        continue;
      }
      if (it.isChecked) hasAnyChecked = true;
      if (it.icon != MenuIconKind::None) hasAnyIcon = true;
      if (it.hSubMenu) hasAnySubmenu = true;
      if (!it.shortcut.empty()) hasAnyShortcut = true;

      int lw = MeasureTextWidthGdi(refDc, hFont, it.label);
      if (lw > maxLabelW) maxLabelW = lw;

      if (!it.shortcut.empty()) {
        int sw = MeasureTextWidthGdi(refDc, hFontSmall, it.shortcut) + MulDiv(12, dpi, 96);
        if (sw > maxShortcutW) maxShortcutW = sw;
      }
      totalH += rowH;
    }

    bool showLeftCol = hasAnyChecked || hasAnyIcon;
    int leftPad = showLeftCol ? iconColW : MulDiv(14, dpi, 96);
    int rightPad = hasAnySubmenu ? MulDiv(30, dpi, 96) : MulDiv(16, dpi, 96);
    int shortcutGap = hasAnyShortcut ? (MulDiv(22, dpi, 96) + maxShortcutW) : 0;
    width = (std::clamp)(leftPad + maxLabelW + shortcutGap + rightPad, MulDiv(215, dpi, 96), MulDiv(540, dpi, 96));
    contentHeight = (std::max)(totalH, MulDiv(34, dpi, 96));
    height = contentHeight;

    int y = padY;
    for (auto& it : items) {
      if (it.isSeparator) {
        it.rect = {6, y, width - 6, y + sepH};
        y += sepH;
      } else {
        it.rect = {6, y, width - 6, y + rowH};
        y += rowH;
      }
    }
  }

  void ClampHeightToMonitor(int availHeight) {
    if (availHeight < contentHeight && availHeight >= 160) {
      height = availHeight;
      maxScroll = (std::max)(0, contentHeight - height);
      scrollOffset = (std::clamp)(scrollOffset, 0, maxScroll);
    } else {
      height = contentHeight;
      maxScroll = 0;
      scrollOffset = 0;
    }
  }

  void Paint(HDC hdc) {
    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, width, height);
    HGDIOBJ oldBmp = SelectObject(memDc, memBmp);

    {
      Gdiplus::Graphics g(memDc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

      Gdiplus::SolidBrush bgBrush(ToGpColor(theme.bg));
      g.FillRectangle(&bgBrush, 0, 0, width, height);

      for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        int topY = it.rect.top - scrollOffset;
        int botY = it.rect.bottom - scrollOffset;
        if (botY < padY || topY > height - padY) continue;

        if (it.isSeparator) {
          float sy = (topY + botY) * 0.5f;
          Gdiplus::Pen sepPen(ToGpColor(theme.separator), 1.0f);
          g.DrawLine(&sepPen, 14.0f, sy, static_cast<float>(width - 14), sy);
          continue;
        }

        bool isHov = (static_cast<int>(i) == hoveredIndex) && !it.isDisabled;
        bool isSubOpen = (static_cast<int>(i) == openSubmenuIndex);
        if (isHov || isSubOpen) {
          Gdiplus::GraphicsPath pill;
          AddRoundedRectPath(pill,
                             Gdiplus::RectF(static_cast<float>(it.rect.left),
                                            static_cast<float>(topY + 1),
                                            static_cast<float>(it.rect.right - it.rect.left),
                                            static_cast<float>(botY - topY - 2)),
                             7.0f);
          Gdiplus::SolidBrush hovBr(ToGpColor(theme.hoverBg));
          g.FillPath(&hovBr, &pill);
        }

        float cy = (topY + botY) * 0.5f;
        float iconCx = static_cast<float>(MulDiv(19, dpi, 96));
        if (it.isChecked) {
          Gdiplus::Pen chkPen(ToGpColor(theme.accent), 1.9f);
          chkPen.SetStartCap(Gdiplus::LineCapRound);
          chkPen.SetEndCap(Gdiplus::LineCapRound);
          chkPen.SetLineJoin(Gdiplus::LineJoinRound);
          Gdiplus::PointF pts[3] = {{iconCx - 4.0f, cy + 0.5f}, {iconCx - 0.8f, cy + 3.5f}, {iconCx + 4.4f, cy - 3.0f}};
          g.DrawLines(&chkPen, pts, 3);
        } else if (it.icon != MenuIconKind::None) {
          Gdiplus::Color icCol = ToGpColor(
              it.isDisabled ? theme.textDisabled : (isHov ? theme.accent : theme.textSub));
          DrawMenuVectorIcon(g, iconCx, cy, it.icon, icCol, ToGpColor(theme.accent));
        }

        if (!it.shortcut.empty()) {
          int scTextW = MeasureTextWidthGdi(memDc, hFontSmall, it.shortcut);
          int scPillW = scTextW + MulDiv(12, dpi, 96);
          int scRight = width - (hasAnySubmenu ? MulDiv(30, dpi, 96) : MulDiv(14, dpi, 96)) - (maxScroll > 0 ? 8 : 0);
          int scH = MulDiv(20, dpi, 96);
          Gdiplus::GraphicsPath kPill;
          AddRoundedRectPath(kPill, Gdiplus::RectF(static_cast<float>(scRight - scPillW),
                                                   cy - scH * 0.5f,
                                                   static_cast<float>(scPillW),
                                                   static_cast<float>(scH)), 5.0f);
          Gdiplus::SolidBrush kFill(ToGpColor(theme.isDark ? RGB(36, 42, 56) : RGB(241, 244, 249)));
          g.FillPath(&kFill, &kPill);
          Gdiplus::Pen kBdr(ToGpColor(theme.border), 1.0f);
          g.DrawPath(&kBdr, &kPill);
        }

        if (it.hSubMenu) {
          float ax = static_cast<float>(width - MulDiv(16, dpi, 96));
          Gdiplus::Pen arrPen(ToGpColor(it.isDisabled ? theme.textDisabled : (isHov || isSubOpen ? theme.accent : theme.textSub)), 1.6f);
          arrPen.SetStartCap(Gdiplus::LineCapRound);
          arrPen.SetEndCap(Gdiplus::LineCapRound);
          arrPen.SetLineJoin(Gdiplus::LineJoinRound);
          Gdiplus::PointF pts[3] = {{ax - 2.2f, cy - 3.6f}, {ax + 2.0f, cy}, {ax - 2.2f, cy + 3.6f}};
          g.DrawLines(&arrPen, pts, 3);
        }
      }
    }

    // Draw crisp ClearType text aligned cleanly beside icon column
    SetBkMode(memDc, TRANSPARENT);
    HRGN hTextClip = CreateRectRgn(2, padY, width - 2, height - padY);
    SelectClipRgn(memDc, hTextClip);

    bool showLeftCol = hasAnyChecked || hasAnyIcon;
    for (size_t i = 0; i < items.size(); ++i) {
      const auto& it = items[i];
      if (it.isSeparator) continue;
      int topY = it.rect.top - scrollOffset;
      int botY = it.rect.bottom - scrollOffset;
      if (botY < padY || topY > height - padY) continue;

      int textLeft = showLeftCol ? iconColW : MulDiv(14, dpi, 96);
      int textRight = width - (hasAnySubmenu ? MulDiv(30, dpi, 96) : MulDiv(14, dpi, 96)) - (maxScroll > 0 ? 8 : 0);

      if (!it.shortcut.empty()) {
        int scTextW = MeasureTextWidthGdi(memDc, hFontSmall, it.shortcut);
        int scPillW = scTextW + MulDiv(12, dpi, 96);
        HGDIOBJ oFs = SelectObject(memDc, hFontSmall);
        SetTextColor(memDc, it.isDisabled ? theme.textDisabled : theme.textSub);
        RECT scRc = {textRight - scPillW, topY, textRight, botY};
        DrawTextW(memDc, it.shortcut.c_str(), -1, &scRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(memDc, oFs);
        textRight -= (scPillW + MulDiv(10, dpi, 96));
      }

      HGDIOBJ oFl = SelectObject(memDc, hFont);
      SetTextColor(memDc, it.isDisabled ? theme.textDisabled : theme.textMain);
      RECT lblRc = {textLeft, topY, (std::max)(textLeft + 40, textRight), botY};
      DrawTextW(memDc, it.label.c_str(), -1, &lblRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      SelectObject(memDc, oFl);
    }

    SelectClipRgn(memDc, nullptr);
    DeleteObject(hTextClip);

    // Subtle scroll indicator thumb + clean rounded frame border on top
    {
      Gdiplus::Graphics g(memDc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      if (maxScroll > 0) {
        float trackH = static_cast<float>(height - padY * 2);
        float thumbH = (std::max)(24.0f, trackH * (static_cast<float>(height) / static_cast<float>(contentHeight)));
        float thumbY = static_cast<float>(padY) +
                       (static_cast<float>(scrollOffset) / static_cast<float>(maxScroll)) * (trackH - thumbH);
        Gdiplus::GraphicsPath thumb;
        AddRoundedRectPath(thumb, Gdiplus::RectF(static_cast<float>(width - 7), thumbY, 4.0f, thumbH), 2.0f);
        Gdiplus::SolidBrush thumbBr(ToGpColor(theme.textSub, 110));
        g.FillPath(&thumbBr, &thumb);
      }
      Gdiplus::Pen borderPen(ToGpColor(theme.border), 1.0f);
      Gdiplus::GraphicsPath framePath;
      AddRoundedRectPath(framePath, Gdiplus::RectF(0.5f, 0.5f, width - 1.0f, height - 1.0f), 9.0f);
      g.DrawPath(&borderPen, &framePath);
    }

    BitBlt(hdc, 0, 0, width, height, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);
  }

  void CloseSubmenu() {
    if (hwnd && IsWindow(hwnd)) {
      KillTimer(hwnd, kTimerSubClose);
    }
    if (activeSubmenu) {
      ModernMenuWindowState* sub = activeSubmenu;
      activeSubmenu = nullptr;
      openSubmenuIndex = -1;
      sub->CloseSubmenu();
      sub->done = true;
      if (sub->hwnd && IsWindow(sub->hwnd)) {
        DestroyWindow(sub->hwnd);
        sub->hwnd = nullptr;
      }
      delete sub;
    }
  }

  void CancelAll() {
    ModernMenuWindowState* root = this;
    while (root->parentMenu) root = root->parentMenu;
    root->done = true;
    root->resultCmd = 0;
    root->CloseSubmenu();
    if (root->hwnd && IsWindow(root->hwnd)) {
      DestroyWindow(root->hwnd);
      root->hwnd = nullptr;
    }
  }

  void CommitCommand(UINT cmd) {
    ModernMenuWindowState* root = this;
    while (root->parentMenu) root = root->parentMenu;
    root->resultCmd = cmd;
    root->done = true;
    root->CloseSubmenu();
    if (root->hwnd && IsWindow(root->hwnd)) {
      DestroyWindow(root->hwnd);
      root->hwnd = nullptr;
    }
  }

  bool PtInsideMenuTree(POINT screenPt, ModernMenuWindowState** outTarget = nullptr) {
    if (activeSubmenu && activeSubmenu->PtInsideMenuTree(screenPt, outTarget)) {
      return true;
    }
    if (hwnd && IsWindow(hwnd)) {
      RECT rc{};
      GetWindowRect(hwnd, &rc);
      if (PtInRect(&rc, screenPt)) {
        if (outTarget) *outTarget = this;
        return true;
      }
    }
    return false;
  }

  int HitTestClient(POINT clientPt) const {
    if (clientPt.y < padY || clientPt.y > height - padY) return -1;
    POINT contentPt = {clientPt.x, clientPt.y + scrollOffset};
    for (size_t i = 0; i < items.size(); ++i) {
      if (!items[i].isSeparator && PtInRect(&items[i].rect, contentPt)) {
        return static_cast<int>(i);
      }
    }
    return -1;
  }

  void ScrollBy(int deltaPixels) {
    if (maxScroll <= 0) return;
    int next = (std::clamp)(scrollOffset + deltaPixels, 0, maxScroll);
    if (next != scrollOffset) {
      scrollOffset = next;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
  }

  void EnsureHoveredVisible() {
    if (hoveredIndex < 0 || hoveredIndex >= static_cast<int>(items.size()) || maxScroll <= 0) return;
    const RECT& r = items[hoveredIndex].rect;
    if (r.top - padY < scrollOffset) {
      scrollOffset = (std::max)(0, static_cast<int>(r.top) - padY);
    } else if (r.bottom + padY > scrollOffset + height) {
      scrollOffset = (std::min)(maxScroll, static_cast<int>(r.bottom) + padY - height);
    }
  }

  void MoveSelection(int dir) {
    if (items.empty()) return;
    int n = static_cast<int>(items.size());
    int cur = hoveredIndex;
    for (int step = 0; step < n; ++step) {
      cur = (cur + dir + n) % n;
      if (!items[cur].isSeparator && !items[cur].isDisabled) {
        hoveredIndex = cur;
        EnsureHoveredVisible();
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
      }
    }
  }
};

const wchar_t* kModernMenuClass = L"AdenixModernMenuWndClass";

void PlacePopupSmartly(ModernMenuWindowState* st, int& x, int& y,
                       POINT anchorPt, bool rightAlign, bool isSubmenu = false) {
  x = rightAlign ? (anchorPt.x - st->width) : anchorPt.x;
  y = anchorPt.y;

  HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(hMon, &mi)) return;

  const RECT& wa = mi.rcWork;
  if (x + st->width > wa.right - 6) x = wa.right - st->width - 6;
  if (x < wa.left + 6) x = wa.left + 6;

  if (isSubmenu) {
    int maxWorkH = static_cast<int>(wa.bottom - wa.top - 12);
    st->ClampHeightToMonitor((std::min)(st->contentHeight, maxWorkH));
    y = anchorPt.y;
    if (y + st->height > wa.bottom - 6) {
      y = static_cast<int>(wa.bottom) - st->height - 6;
    }
    if (y < wa.top + 6) {
      y = static_cast<int>(wa.top) + 6;
    }
    return;
  }

  int availDown = static_cast<int>(wa.bottom - anchorPt.y - 8);
  int availUp = static_cast<int>(anchorPt.y - wa.top - 8);

  if (st->contentHeight <= availDown) {
    y = anchorPt.y;
    st->ClampHeightToMonitor(st->contentHeight);
  } else if (availUp > availDown && st->contentHeight <= availUp && availDown < 240) {
    // Only open above if opening below has very little room (<240px) AND opening above fits cleanly
    y = anchorPt.y - st->contentHeight;
    st->ClampHeightToMonitor(st->contentHeight);
  } else if (availDown >= 220) {
    // Keep dropdown below the toolbar so it NEVER covers the clicked button; enable scrolling
    y = anchorPt.y;
    st->ClampHeightToMonitor(availDown);
  } else {
    // Very near bottom of screen -> open upward within work area
    int maxH = (std::min)(st->contentHeight, availUp);
    y = (std::max)(static_cast<int>(wa.top) + 6, static_cast<int>(anchorPt.y) - maxH);
    st->ClampHeightToMonitor(maxH);
  }
}

void OpenSubmenuFor(ModernMenuWindowState* st, int idx);

LRESULT CALLBACK ModernMenuWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
  auto* st = reinterpret_cast<ModernMenuWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (uMsg) {
  case WM_NCCREATE: {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    return TRUE;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    if (st) st->Paint(hdc);
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_TIMER: {
    if (!st) break;
    if (wParam == ModernMenuWindowState::kTimerFade) {
      if (st->alpha < 255) {
        st->alpha = static_cast<BYTE>((std::min)(255, static_cast<int>(st->alpha) + 28));
        SetLayeredWindowAttributes(hwnd, 0, st->alpha, LWA_ALPHA);
      } else {
        KillTimer(hwnd, ModernMenuWindowState::kTimerFade);
      }
    } else if (wParam == ModernMenuWindowState::kTimerSubHover) {
      KillTimer(hwnd, ModernMenuWindowState::kTimerSubHover);
      int idx = st->pendingSubmenuIndex;
      if (idx >= 0 && idx == st->hoveredIndex && idx != st->openSubmenuIndex &&
          idx < static_cast<int>(st->items.size()) && st->items[idx].hSubMenu) {
        OpenSubmenuFor(st, idx);
      }
    } else if (wParam == ModernMenuWindowState::kTimerSubClose) {
      KillTimer(hwnd, ModernMenuWindowState::kTimerSubClose);
      POINT curPt{};
      GetCursorPos(&curPt);
      if (st->openSubmenuIndex >= 0 && st->hoveredIndex != st->openSubmenuIndex &&
          (!st->activeSubmenu || !st->activeSubmenu->PtInsideMenuTree(curPt))) {
        st->CloseSubmenu();
        InvalidateRect(hwnd, nullptr, FALSE);
      }
    }
    return 0;
  }
  case WM_MOUSEMOVE: {
    if (!st) break;
    POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
    int hit = st->HitTestClient(pt);
    if (hit == st->openSubmenuIndex && hit >= 0) {
      KillTimer(hwnd, ModernMenuWindowState::kTimerSubClose);
    }
    if (hit != st->hoveredIndex) {
      st->hoveredIndex = hit;
      InvalidateRect(hwnd, nullptr, FALSE);
      if (hit >= 0 && hit == st->openSubmenuIndex) {
        st->pendingSubmenuIndex = -1;
        KillTimer(hwnd, ModernMenuWindowState::kTimerSubHover);
        KillTimer(hwnd, ModernMenuWindowState::kTimerSubClose);
      } else if (hit >= 0 && st->items[hit].hSubMenu && !st->items[hit].isDisabled) {
        st->pendingSubmenuIndex = hit;
        SetTimer(hwnd, ModernMenuWindowState::kTimerSubHover, 140, nullptr);
        if (st->openSubmenuIndex >= 0) {
          SetTimer(hwnd, ModernMenuWindowState::kTimerSubClose, 220, nullptr);
        }
      } else {
        st->pendingSubmenuIndex = -1;
        KillTimer(hwnd, ModernMenuWindowState::kTimerSubHover);
        if (st->openSubmenuIndex >= 0 && hit >= 0 && hit != st->openSubmenuIndex) {
          // Grace delay lets diagonal cursor sweeps toward the open submenu succeed cleanly
          SetTimer(hwnd, ModernMenuWindowState::kTimerSubClose, 220, nullptr);
        }
      }
    }
    return 0;
  }
  case WM_MOUSEACTIVATE:
    return MA_NOACTIVATE;
  }
  return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void EnsureModernMenuClassRegistered() {
  static bool registered = false;
  if (registered) return;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_DROPSHADOW;
  wc.lpfnWndProc = ModernMenuWndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.lpszClassName = kModernMenuClass;
  RegisterClassExW(&wc);
  registered = true;
}

HWND CreateModernMenuHwnd(ModernMenuWindowState* st, int screenX, int screenY, bool rightAlign, bool isSubmenu = false) {
  EnsureModernMenuClassRegistered();

  HDC refDc = GetDC(st->owner);
  st->Measure(refDc);
  ReleaseDC(st->owner, refDc);

  int x = screenX;
  int y = screenY;
  PlacePopupSmartly(st, x, y, {screenX, screenY}, rightAlign, isSubmenu);

  DWORD menuExStyle = WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE;
  if (!st->owner) {
    menuExStyle |= WS_EX_TOPMOST;
  }
  HWND hWnd = CreateWindowExW(
      menuExStyle,
      kModernMenuClass, L"", WS_POPUP,
      x, y, st->width, st->height,
      st->owner, nullptr, GetModuleHandleW(nullptr), st);
  if (!hWnd) return nullptr;

  st->hwnd = hWnd;
  DWORD cornerPref = 2; // DWMWCP_ROUND (Windows 11)
  if (FAILED(DwmSetWindowAttribute(hWnd, 33, &cornerPref, sizeof(cornerPref)))) {
    // Windows 10 fallback: clip borderless popup to clean rounded corners
    HRGN rgn = CreateRoundRectRgn(0, 0, st->width + 1, st->height + 1, 16, 16);
    if (rgn) SetWindowRgn(hWnd, rgn, TRUE);
  }
  SetLayeredWindowAttributes(hWnd, 0, st->alpha, LWA_ALPHA);
  ShowWindow(hWnd, SW_SHOWNOACTIVATE);
  SetTimer(hWnd, ModernMenuWindowState::kTimerFade, 10, nullptr);
  return hWnd;
}

void OpenSubmenuFor(ModernMenuWindowState* st, int idx) {
  if (!st || idx < 0 || idx >= static_cast<int>(st->items.size())) return;
  const auto& it = st->items[idx];
  if (!it.hSubMenu || it.isDisabled) return;

  st->CloseSubmenu();

  auto* sub = new ModernMenuWindowState();
  sub->owner = st->owner;
  sub->theme = st->theme;
  sub->hFont = st->hFont;
  sub->hFontSmall = st->hFontSmall;
  sub->InitScale(st->dpi);
  sub->parentMenu = st;
  sub->items = ParseHMenu(it.hSubMenu);

  RECT parentRc{};
  GetWindowRect(st->hwnd, &parentRc);
  int subY = parentRc.top + it.rect.top - st->scrollOffset - st->padY;

  HDC refDc = GetDC(st->owner);
  sub->Measure(refDc);
  ReleaseDC(st->owner, refDc);

  // Inherit cascade direction so Level-2+ submenus never fold back on top of ancestor menus
  bool preferLeft = false;
  if (st->parentMenu && st->parentMenu->hwnd && IsWindow(st->parentMenu->hwnd)) {
    RECT grandRc{};
    GetWindowRect(st->parentMenu->hwnd, &grandRc);
    preferLeft = (parentRc.left < grandRc.left);
  }

  int subX = preferLeft ? (parentRc.left - sub->width + 4) : (parentRc.right - 4);
  HMONITOR hMon = MonitorFromRect(&parentRc, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(hMon, &mi)) {
    if (preferLeft) {
      if (subX < mi.rcWork.left + 6 && parentRc.right - 4 + sub->width <= mi.rcWork.right - 6) {
        subX = parentRc.right - 4;
      }
    } else {
      if (subX + sub->width > mi.rcWork.right - 6) {
        subX = parentRc.left - sub->width + 4;
      }
    }
  }

  if (!CreateModernMenuHwnd(sub, subX, subY, false, true)) {
    delete sub;
    return;
  }
  st->activeSubmenu = sub;
  st->openSubmenuIndex = idx;
  InvalidateRect(st->hwnd, nullptr, FALSE);
}

ModernMenuWindowState* DeepestActiveMenu(ModernMenuWindowState* root) {
  ModernMenuWindowState* cur = root;
  while (cur && cur->activeSubmenu) cur = cur->activeSubmenu;
  return cur;
}

void DestroyMenuStateTree(ModernMenuWindowState* st) {
  if (!st) return;
  if (st->activeSubmenu) {
    DestroyMenuStateTree(st->activeSubmenu);
    st->activeSubmenu = nullptr;
  }
  if (st->hwnd && IsWindow(st->hwnd)) {
    DestroyWindow(st->hwnd);
    st->hwnd = nullptr;
  }
  if (!st->parentMenu) {
    if (st->hFont) DeleteObject(st->hFont);
    if (st->hFontSmall) DeleteObject(st->hFontSmall);
  }
  delete st;
}

} // namespace

UINT TrackModernPopupMenu(HWND owner, HMENU hMenu, UINT flags,
                          int screenX, int screenY,
                          const ModernMenuTheme& theme) {
  static ModernMenuWindowState* s_activeMenuRoot = nullptr;
  if (s_activeMenuRoot != nullptr) {
    s_activeMenuRoot->CancelAll();
    return 0;
  }

  auto items = ParseHMenu(hMenu);
  if (items.empty()) return 0;

  UINT winDpi = owner ? GetDpiForWindow(owner) : 96;
  if (winDpi == 0) winDpi = 96;
  UINT dpi = (theme.uiScale > 0.1f)
      ? static_cast<UINT>((std::clamp)(static_cast<int>(std::lround(96.0 * theme.uiScale)), 72, 384))
      : winDpi;
  const wchar_t* face = ResolveModernMenuFontFace();
  HFONT hFont = CreateFontW(
      -MulDiv(14, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
  HFONT hFontSmall = CreateFontW(
      -MulDiv(11, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);

  auto* root = new ModernMenuWindowState();
  root->owner = owner;
  root->theme = theme;
  root->items = std::move(items);
  root->hFont = hFont;
  root->hFontSmall = hFontSmall;
  root->InitScale(dpi);

  bool rightAlign = (flags & TPM_RIGHTALIGN) != 0;
  if (!CreateModernMenuHwnd(root, screenX, screenY, rightAlign)) {
    DestroyMenuStateTree(root);
    return 0;
  }
  s_activeMenuRoot = root;
  SetCapture(root->hwnd);
  SetTimer(root->hwnd, ModernMenuWindowState::kTimerWatchdog, 35, nullptr);

  // If the menu was launched from WM_LBUTTONDOWN, swallow the opening button's
  // WM_LBUTTONUP so releasing the toolbar button NEVER accidentally fires a menu item!
  bool prevAsyncLDown = ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
  bool prevAsyncRDown = ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
  bool waitingInitialLUp = prevAsyncLDown || ((GetKeyState(VK_LBUTTON) & 0x8000) != 0);
  bool waitingInitialRUp = prevAsyncRDown || ((GetKeyState(VK_RBUTTON) & 0x8000) != 0);
  bool pressedInsideMenu = false;
  HWND initialFg = GetForegroundWindow();

  MSG msg{};
  while (!root->done && IsWindow(root->hwnd)) {
    BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
    if (gm <= 0) {
      if (gm == 0) PostQuitMessage(static_cast<int>(msg.wParam));
      break;
    }
    if (msg.message == WM_TIMER && msg.hwnd == root->hwnd &&
        msg.wParam == ModernMenuWindowState::kTimerWatchdog) {
      if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
        root->CancelAll();
        break;
      }
      HWND fg = GetForegroundWindow();
      if (fg && fg != initialFg && fg != root->hwnd && fg != root->owner) {
        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid != 0 && fgPid != GetCurrentProcessId()) {
          root->CancelAll();
          break;
        }
      }
      bool curLDown = ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
      bool curRDown = ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
      if ((curLDown && !prevAsyncLDown) || (curRDown && !prevAsyncRDown)) {
        POINT spt{};
        GetCursorPos(&spt);
        if (!root->PtInsideMenuTree(spt, nullptr)) {
          root->CancelAll();
          break;
        }
      }
      prevAsyncLDown = curLDown;
      prevAsyncRDown = curRDown;
      continue;
    }
    if (msg.message == WM_MOUSEMOVE) {
      POINT spt{};
      GetCursorPos(&spt);
      ModernMenuWindowState* target = nullptr;
      if (root->PtInsideMenuTree(spt, &target) && target) {
        // Cancel any pending submenu close timers on ancestors while cursor is inside child submenu
        for (ModernMenuWindowState* p = target->parentMenu; p; p = p->parentMenu) {
          if (p->hwnd && IsWindow(p->hwnd)) {
            KillTimer(p->hwnd, ModernMenuWindowState::kTimerSubClose);
            KillTimer(p->hwnd, ModernMenuWindowState::kTimerSubHover);
          }
          if (p->hoveredIndex != p->openSubmenuIndex && p->openSubmenuIndex >= 0) {
            p->hoveredIndex = p->openSubmenuIndex;
            InvalidateRect(p->hwnd, nullptr, FALSE);
          }
        }
        POINT cpt = spt;
        ScreenToClient(target->hwnd, &cpt);
        SendMessageW(target->hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(cpt.x, cpt.y));
      } else {
        for (ModernMenuWindowState* cur = root; cur; cur = cur->activeSubmenu) {
          int keepIdx = cur->openSubmenuIndex;
          if (cur->hoveredIndex != keepIdx) {
            cur->hoveredIndex = keepIdx;
            InvalidateRect(cur->hwnd, nullptr, FALSE);
          }
        }
      }
      continue;
    }

    if (msg.message == WM_MOUSEWHEEL) {
      POINT spt{};
      GetCursorPos(&spt);
      ModernMenuWindowState* target = nullptr;
      if (root->PtInsideMenuTree(spt, &target) && target) {
        short delta = GET_WHEEL_DELTA_WPARAM(msg.wParam);
        target->ScrollBy(-(delta / WHEEL_DELTA) * ModernMenuWindowState::kRowH * 2);
      } else {
        root->CancelAll();
        break;
      }
      continue;
    }

    if (msg.message == WM_RBUTTONUP && waitingInitialRUp) {
      waitingInitialRUp = false;
      continue;
    }

    if (msg.message == WM_LBUTTONUP && waitingInitialLUp) {
      waitingInitialLUp = false;
      continue;
    }

    if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONUP ||
        msg.message == WM_RBUTTONDOWN || msg.message == WM_RBUTTONUP ||
        msg.message == WM_NCLBUTTONDOWN || msg.message == WM_NCRBUTTONDOWN) {
      POINT spt{};
      GetCursorPos(&spt);
      ModernMenuWindowState* target = nullptr;
      bool inside = root->PtInsideMenuTree(spt, &target);

      if (!inside) {
        if (msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN ||
            msg.message == WM_NCLBUTTONDOWN || msg.message == WM_NCRBUTTONDOWN) {
          root->CancelAll();
          break;
        }
        pressedInsideMenu = false;
        continue;
      }

      if ((msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN) && target) {
        pressedInsideMenu = true;
        POINT cpt = spt;
        ScreenToClient(target->hwnd, &cpt);
        int hit = target->HitTestClient(cpt);
        if (hit >= 0) {
          const auto& it = target->items[hit];
          if (!it.isSeparator && !it.isDisabled && it.hSubMenu) {
            OpenSubmenuFor(target, hit);
          }
        }
        continue;
      }

      if (msg.message == WM_LBUTTONUP && pressedInsideMenu && target) {
        pressedInsideMenu = false;
        POINT cpt = spt;
        ScreenToClient(target->hwnd, &cpt);
        int hit = target->HitTestClient(cpt);
        if (hit >= 0) {
          const auto& it = target->items[hit];
          if (!it.isSeparator && !it.isDisabled && !it.hSubMenu) {
            target->CommitCommand(it.id);
            break;
          }
        }
        continue;
      }

      pressedInsideMenu = false;
      continue;
    }

    if (msg.message == WM_KEYDOWN) {
      ModernMenuWindowState* active = DeepestActiveMenu(root);
      if (msg.wParam == VK_ESCAPE) {
        if (active->parentMenu) {
          active->parentMenu->CloseSubmenu();
        } else {
          root->CancelAll();
        }
        continue;
      }
      if (msg.wParam == VK_F1) {
        root->CancelAll();
        continue;
      }
      if (msg.wParam == VK_DOWN) {
        active->MoveSelection(1);
        continue;
      }
      if (msg.wParam == VK_UP) {
        active->MoveSelection(-1);
        continue;
      }
      if (msg.wParam == VK_RIGHT) {
        int idx = active->hoveredIndex;
        if (idx >= 0 && active->items[idx].hSubMenu && !active->items[idx].isDisabled) {
          OpenSubmenuFor(active, idx);
          if (active->activeSubmenu) active->activeSubmenu->MoveSelection(1);
        }
        continue;
      }
      if (msg.wParam == VK_LEFT && active->parentMenu) {
        active->parentMenu->CloseSubmenu();
        continue;
      }
      if (msg.wParam == VK_RETURN) {
        int idx = active->hoveredIndex;
        if (idx >= 0 && !active->items[idx].isSeparator && !active->items[idx].isDisabled) {
          if (active->items[idx].hSubMenu) {
            OpenSubmenuFor(active, idx);
          } else {
            active->CommitCommand(active->items[idx].id);
            break;
          }
        }
        continue;
      }
      continue;
    }

    if (msg.message == WM_SYSKEYDOWN || msg.message == WM_CANCELMODE ||
        (msg.message == WM_CAPTURECHANGED && msg.hwnd == root->hwnd && !root->done)) {
      root->CancelAll();
      break;
    }

    if (msg.message == WM_ACTIVATEAPP && msg.wParam == FALSE) {
      root->CancelAll();
      break;
    }

    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  UINT result = root->resultCmd;
  if (root->hwnd && IsWindow(root->hwnd)) {
    KillTimer(root->hwnd, ModernMenuWindowState::kTimerWatchdog);
  }
  if (GetCapture() == root->hwnd) ReleaseCapture();
  DestroyMenuStateTree(root);
  if (s_activeMenuRoot == root) {
    s_activeMenuRoot = nullptr;
  }
  return result;
}

} // namespace adenix
