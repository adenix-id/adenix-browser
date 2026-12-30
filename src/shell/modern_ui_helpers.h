#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

namespace adenix {

COLORREF BlendRgb(COLORREF base, COLORREF tint, double weight);

inline Gdiplus::Color GpClr(COLORREF c, BYTE alpha = 255) {
  return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void GpAddRoundRect(Gdiplus::GraphicsPath &path, float x, float y, float w, float h, float r);
void GpFillRoundRect(Gdiplus::Graphics &g, float x, float y, float w, float h, float r,
                     const Gdiplus::Color &fillClr, const Gdiplus::Color *borderClr = nullptr,
                     float borderWidth = 1.0f);
void GpFillWinRect(Gdiplus::Graphics &g, const Gdiplus::Brush &br, const RECT &rc);

void ApplyRoundedPopupCorners(HWND hWnd, int w, int h, int radius = 10);
void StartPopupFadeIn(HWND hWnd);
bool HandlePopupFadeTimer(HWND hWnd, WPARAM timerId);

enum class ModernBadgeKind {
  AdenixLogo,
  Bookmark,
  Lock,
  Info,
  Success,
  Warning,
  Error,
  Question,
  Update,
  QrCode,
  TaskManager,
  ReadingList,
  TabGroup,
  Shield
};

void DrawModernBadgeGdiPlus(Gdiplus::Graphics &g, float x, float y, float size,
                            ModernBadgeKind kind, bool isDark);
void DrawModernCloseButtonGdiPlus(Gdiplus::Graphics &g, const RECT &rc, bool hovered, bool isDark);
void DrawModernGradientButton(Gdiplus::Graphics &g, const RECT &rc, const wchar_t *text,
                              HFONT hFont, COLORREF bgParent, COLORREF accentCol,
                              COLORREF textMain, COLORREF borderCol,
                              bool isPrimary, bool isHovered, bool isPressed,
                              bool isFocused, bool isDark, float radius = 10.0f);
void DrawModernDialogInputFrame(HDC hdc, const RECT &rc, COLORREF fillCol, COLORREF borderCol,
                                COLORREF accentCol, bool focused);
void AttachModernButtonHoverTracking(HWND hBtn);
void DrawModernOwnerPillButton(const DRAWITEMSTRUCT *dis, HFONT hFont, COLORREF bgParent,
                               COLORREF accentCol, COLORREF textMain, COLORREF borderCol,
                               bool isPrimary, bool isDark);

} // namespace adenix
