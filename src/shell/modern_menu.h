#pragma once

#include <windows.h>

namespace adenix {

struct ModernMenuTheme {
  COLORREF bg = RGB(24, 27, 38);
  COLORREF hoverBg = RGB(42, 48, 66);
  COLORREF border = RGB(52, 58, 78);
  COLORREF separator = RGB(45, 50, 68);
  COLORREF textMain = RGB(248, 250, 252);
  COLORREF textSub = RGB(148, 163, 184);
  COLORREF textDisabled = RGB(100, 116, 139);
  COLORREF accent = RGB(56, 189, 248);
  bool isDark = true;
  float uiScale = 1.0f;
};

// Displays a modern rounded, animated GDI+ floating menu built from an HMENU.
// Supports TPM_RIGHTALIGN, submenus, checkmarks, tab-separated shortcuts,
// keyboard navigation, and disabled/separator items.
UINT TrackModernPopupMenu(HWND owner, HMENU hMenu, UINT flags,
                          int screenX, int screenY,
                          const ModernMenuTheme& theme);

} // namespace adenix
