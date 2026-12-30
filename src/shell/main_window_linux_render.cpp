#ifndef _WIN32

#include "main_window_linux.h"

#include "../downloads/download_manager.h"
#include "../profiles/profile_manager.h"
#include "../profiles/profile_shortcut.h"
#include "../storage/database_manager.h"
#include "../tor/tor_manager.h"
#include "../utils/platform_utils.h"

#include <cairo/cairo.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace adenix {

namespace {

constexpr double kPi = 3.14159265358979323846;

inline RgbColor Rgb(uint8_t r, uint8_t g, uint8_t b) { return {r, g, b}; }

RgbColor BlendRgb(RgbColor base, RgbColor tint, double w) {
    w = std::clamp(w, 0.0, 1.0);
    auto lerp = [&](uint8_t a, uint8_t b) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(a * (1.0 - w) + b * w)), 0, 255));
    };
    return {lerp(base.r, tint.r), lerp(base.g, tint.g), lerp(base.b, tint.b)};
}

ThemeColors GetDarkThemeColors() {
    ThemeColors c;
    c.bgDark        = Rgb(24, 27, 35);    // #181B23 Calm Matte Charcoal Frame
    c.bgToolbar     = Rgb(35, 40, 52);    // #232834 Soft Dusk Slate Toolbar
    c.bgTabActive   = Rgb(43, 49, 64);    // #2B3140 Gently Elevated Active Tab
    c.bgTabInactive = Rgb(24, 27, 35);    // Frame Match
    c.bgOmnibox     = Rgb(26, 30, 39);    // #1A1E27 Soft Recessed Omnibox
    c.bgHover       = Rgb(52, 59, 77);    // #343B4D Gentle Slate Hover Pill
    c.textMain      = Rgb(226, 230, 238); // #E2E6EE Warm Silver Off-White
    c.textSub       = Rgb(148, 158, 178); // #949EB2 Muted Mist Slate
    c.accent        = Rgb(108, 154, 239); // #6C9AEF Calm Periwinkle-Sky
    c.accentPurple  = Rgb(139, 120, 224); // #8B78E0 Muted Lavender
    c.shieldsGreen  = Rgb(104, 186, 146); // #68BA92 Calm Sage-Emerald
    c.border        = Rgb(50, 56, 72);    // #323848 Soft Hairline Divider
    c.ramBadge      = Rgb(104, 186, 146);
    return c;
}

ThemeColors GetLightThemeColors() {
    ThemeColors c;
    c.bgDark        = Rgb(230, 234, 239); // #E6EAEF Soft Dove-Grey Frame
    c.bgToolbar     = Rgb(249, 250, 252); // #F9FAFC Soft Alabaster Toolbar
    c.bgTabActive   = Rgb(249, 250, 252); // Seamless Soft Active Tab
    c.bgTabInactive = Rgb(230, 234, 239); // Frame Match
    c.bgOmnibox     = Rgb(236, 240, 246); // #ECF0F6 Soft Mist Pill
    c.bgHover       = Rgb(220, 226, 236); // #DCE2EC Gentle Hover Pill
    c.textMain      = Rgb(35, 41, 54);    // #232936 Soft Charcoal Slate
    c.textSub       = Rgb(92, 103, 122);  // #5C677A Calm Mid Slate
    c.accent        = Rgb(61, 107, 197);  // #3D6BC5 Calm Sapphire Blue
    c.accentPurple  = Rgb(118, 92, 214);  // #765CD6 Muted Iris Violet
    c.shieldsGreen  = Rgb(45, 118, 86);   // #2D7656 Calm Sage Green
    c.border        = Rgb(218, 224, 234); // #DAE0EA Gentle Hairline
    c.ramBadge      = Rgb(45, 118, 86);
    return c;
}

ThemeColors GetPresetThemeColors(AppTheme theme, ColorPreset preset, UiStyle style) {
    ThemeColors c = (theme == AppTheme::Dark) ? GetDarkThemeColors() : GetLightThemeColors();
    bool isDark = (theme == AppTheme::Dark);

    switch (preset) {
    case ColorPreset::Midnight:
        if (isDark) {
            c.bgDark = Rgb(17, 19, 23);
            c.bgToolbar = Rgb(27, 30, 36);
            c.bgTabActive = (style == UiStyle::Chrome) ? c.bgToolbar : Rgb(37, 41, 50);
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(20, 23, 28);
            c.bgHover = Rgb(44, 49, 60);
            c.textMain = Rgb(234, 236, 239);
            c.textSub = Rgb(154, 162, 177);
            c.accent = Rgb(122, 162, 247);
            c.border = Rgb(43, 48, 59);
        } else {
            c.bgDark = Rgb(236, 238, 242);
            c.bgToolbar = Rgb(255, 255, 255);
            c.bgTabActive = c.bgToolbar;
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(241, 243, 246);
            c.bgHover = Rgb(226, 230, 237);
            c.textMain = Rgb(31, 35, 41);
            c.textSub = Rgb(101, 109, 123);
            c.accent = Rgb(37, 99, 235);
            c.border = Rgb(224, 228, 234);
        }
        break;
    case ColorPreset::Ocean:
        if (isDark) {
            c.bgDark = Rgb(14, 21, 35);
            c.bgToolbar = Rgb(24, 34, 54);
            c.bgTabActive = (style == UiStyle::Chrome) ? c.bgToolbar : Rgb(33, 46, 72);
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(17, 25, 41);
            c.bgHover = Rgb(42, 58, 90);
            c.accent = Rgb(56, 189, 248);
            c.border = Rgb(42, 56, 84);
        } else {
            c.bgDark = Rgb(225, 234, 246);
            c.bgToolbar = Rgb(248, 251, 255);
            c.bgTabActive = c.bgToolbar;
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(235, 242, 251);
            c.bgHover = Rgb(214, 226, 242);
            c.accent = Rgb(2, 132, 199);
            c.border = Rgb(208, 221, 238);
        }
        break;
    case ColorPreset::Emerald:
        if (isDark) {
            c.bgDark = Rgb(15, 24, 20);
            c.bgToolbar = Rgb(23, 37, 31);
            c.bgTabActive = (style == UiStyle::Chrome) ? c.bgToolbar : Rgb(31, 50, 42);
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(18, 29, 24);
            c.bgHover = Rgb(40, 62, 52);
            c.accent = Rgb(52, 211, 153);
            c.border = Rgb(40, 60, 51);
        } else {
            c.bgDark = Rgb(226, 239, 233);
            c.bgToolbar = Rgb(249, 252, 250);
            c.bgTabActive = c.bgToolbar;
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(236, 245, 240);
            c.bgHover = Rgb(214, 231, 222);
            c.accent = Rgb(5, 150, 105);
            c.border = Rgb(207, 226, 216);
        }
        break;
    case ColorPreset::Rose:
        if (isDark) {
            c.bgDark = Rgb(25, 18, 23);
            c.bgToolbar = Rgb(37, 27, 34);
            c.bgTabActive = (style == UiStyle::Chrome) ? c.bgToolbar : Rgb(49, 36, 45);
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(29, 21, 27);
            c.bgHover = Rgb(63, 46, 58);
            c.accent = Rgb(244, 114, 182);
            c.border = Rgb(61, 45, 56);
        } else {
            c.bgDark = Rgb(243, 230, 236);
            c.bgToolbar = Rgb(253, 249, 251);
            c.bgTabActive = c.bgToolbar;
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(247, 237, 242);
            c.bgHover = Rgb(235, 217, 226);
            c.accent = Rgb(219, 39, 119);
            c.border = Rgb(232, 214, 223);
        }
        break;
    case ColorPreset::Amber:
        if (isDark) {
            c.bgDark = Rgb(24, 20, 17);
            c.bgToolbar = Rgb(36, 30, 25);
            c.bgTabActive = (style == UiStyle::Chrome) ? c.bgToolbar : Rgb(48, 40, 33);
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(28, 23, 19);
            c.bgHover = Rgb(62, 52, 43);
            c.accent = Rgb(245, 158, 11);
            c.border = Rgb(58, 49, 41);
        } else {
            c.bgDark = Rgb(242, 235, 226);
            c.bgToolbar = Rgb(253, 250, 246);
            c.bgTabActive = c.bgToolbar;
            c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(247, 241, 233);
            c.bgHover = Rgb(234, 224, 212);
            c.accent = Rgb(217, 119, 6);
            c.border = Rgb(229, 219, 206);
        }
        break;
    case ColorPreset::Slate:
    default:
        if (isDark && style == UiStyle::Chrome) {
            c.bgTabActive = c.bgToolbar;
        }
        break;
    }

    if (style == UiStyle::Chrome && isDark) {
        c.bgTabActive = c.bgToolbar;
    } else if (style == UiStyle::Edge && preset == ColorPreset::Midnight) {
        if (isDark) {
            c.bgDark = Rgb(32, 32, 32); c.bgToolbar = Rgb(45, 45, 48);
            c.bgTabActive = c.bgToolbar; c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(35, 35, 38); c.bgHover = Rgb(58, 58, 62);
            c.border = Rgb(62, 62, 66); c.accent = Rgb(96, 205, 255);
        } else {
            c.bgDark = Rgb(243, 243, 243); c.bgToolbar = Rgb(255, 255, 255);
            c.bgTabActive = c.bgToolbar; c.bgTabInactive = c.bgDark;
            c.bgOmnibox = Rgb(246, 246, 246); c.bgHover = Rgb(232, 232, 232);
            c.border = Rgb(225, 225, 225); c.accent = Rgb(0, 103, 192);
        }
    } else if (style == UiStyle::Safari && preset == ColorPreset::Midnight) {
        if (isDark) {
            c.bgDark = Rgb(36, 38, 42); c.bgToolbar = Rgb(44, 46, 51);
            c.bgTabActive = Rgb(66, 69, 76); c.bgTabInactive = Rgb(29, 31, 35);
            c.bgOmnibox = Rgb(52, 55, 62); c.bgHover = Rgb(74, 77, 85);
            c.border = Rgb(64, 68, 76); c.accent = Rgb(10, 132, 255);
        } else {
            c.bgDark = Rgb(236, 238, 242); c.bgToolbar = Rgb(246, 247, 250);
            c.bgTabActive = Rgb(255, 255, 255); c.bgTabInactive = Rgb(224, 227, 233);
            c.bgOmnibox = Rgb(255, 255, 255); c.bgHover = Rgb(226, 229, 236);
            c.border = Rgb(212, 216, 224); c.accent = Rgb(0, 122, 255);
        }
    } else if (style == UiStyle::Adenix && preset == ColorPreset::Midnight) {
        if (isDark) {
            c.bgDark = Rgb(15, 17, 26); c.bgToolbar = Rgb(24, 28, 42);
            c.bgTabActive = Rgb(35, 41, 60); c.bgOmnibox = Rgb(19, 22, 34);
            c.accent = Rgb(99, 102, 241); c.accentPurple = Rgb(168, 85, 247);
        }
    }
    return c;
}

bool IsDefaultCyanHex(const std::string& hex) {
    if (hex.empty()) return true;
    std::string lower = hex;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return lower == "#00d2ff" || lower == "00d2ff";
}

ThemeColors BuildProfileThemedColors(AppTheme theme, ColorPreset preset, UiStyle style,
                                   const std::string& profileId, const std::string& colorHex) {
    ThemeColors c = GetPresetThemeColors(theme, preset, style);
    if (profileId == "default" && IsDefaultCyanHex(colorHex)) return c;

    unsigned char ar = 0x00, ag = 0xD2, ab = 0xFF;
    ParseProfileHexColor(colorHex, ar, ag, ab);
    RgbColor profCol = Rgb(ar, ag, ab);

    if (theme == AppTheme::Dark) {
        c.bgDark = BlendRgb(c.bgDark, profCol, 0.12);
        c.bgTabInactive = c.bgDark;
        c.bgToolbar = BlendRgb(c.bgToolbar, profCol, 0.14);
        c.bgTabActive = BlendRgb(c.bgTabActive, profCol, 0.16);
        c.bgOmnibox = BlendRgb(c.bgOmnibox, profCol, 0.10);
        c.bgHover = BlendRgb(c.bgHover, profCol, 0.18);
        c.border = BlendRgb(c.border, profCol, 0.20);
        c.accent = BlendRgb(profCol, Rgb(226, 230, 238), 0.15);
    } else {
        c.bgDark = BlendRgb(c.bgDark, profCol, 0.13);
        c.bgTabInactive = c.bgDark;
        c.bgToolbar = BlendRgb(c.bgToolbar, profCol, 0.04);
        c.bgTabActive = c.bgToolbar;
        c.bgOmnibox = BlendRgb(c.bgOmnibox, profCol, 0.08);
        c.bgHover = BlendRgb(c.bgHover, profCol, 0.13);
        c.border = BlendRgb(c.border, profCol, 0.16);
        double lum = 0.299 * ar + 0.587 * ag + 0.114 * ab;
        c.accent = (lum > 175.0) ? BlendRgb(profCol, Rgb(35, 41, 54), 0.30) : profCol;
    }
    return c;
}

inline void SetCairoRgb(cairo_t* cr, RgbColor c, double alpha = 1.0) {
    cairo_set_source_rgba(cr, c.r / 255.0, c.g / 255.0, c.b / 255.0, alpha);
}

void CairoRoundRectPath(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::min(r, std::min(w * 0.5, h * 0.5));
    if (r <= 0.1) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -kPi * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, kPi * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, kPi * 0.5, kPi);
    cairo_arc(cr, x + r, y + r, r, kPi, kPi * 1.5);
    cairo_close_path(cr);
}

void CairoFillRoundRect(cairo_t* cr, double x, double y, double w, double h, double r,
                        RgbColor fill, double fillAlpha = 1.0,
                        const RgbColor* border = nullptr, double borderAlpha = 1.0,
                        double borderWidth = 1.0) {
    CairoRoundRectPath(cr, x, y, w, h, r);
    SetCairoRgb(cr, fill, fillAlpha);
    if (border) {
        cairo_fill_preserve(cr);
        SetCairoRgb(cr, *border, borderAlpha);
        cairo_set_line_width(cr, borderWidth);
        cairo_stroke(cr);
    } else {
        cairo_fill(cr);
    }
}

void CairoDrawText(cairo_t* cr, const std::string& text, double x, double y, double w, double h,
                   const char* fontSpec, RgbColor color, PangoAlignment align = PANGO_ALIGN_CENTER,
                   bool ellipsize = true) {
    if (text.empty() || w <= 2 || h <= 2) return;
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string(fontSpec);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_width(layout, static_cast<int>(w * PANGO_SCALE));
    pango_layout_set_alignment(layout, align);
    if (ellipsize) {
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    }

    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(layout, &pw, &ph);
    double ty = y + (h - ph) * 0.5;
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    SetCairoRgb(cr, color, 1.0);
    cairo_move_to(cr, x, ty);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);

    pango_font_description_free(desc);
    g_object_unref(layout);
}

int MeasureTextWidthCairo(cairo_t* cr, const std::string& text, const char* fontSpec) {
    if (text.empty()) return 0;
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string(fontSpec);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(layout, &pw, &ph);
    pango_font_description_free(desc);
    g_object_unref(layout);
    return pw;
}

inline bool PtInRect(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

} // namespace

void MainWindow::ApplyActiveThemePalette() {
    if (isTorMode_) {
        colors_ = GetDarkThemeColors();
        colors_.bgDark        = Rgb(24, 18, 36);
        colors_.bgToolbar     = Rgb(34, 25, 50);
        colors_.bgTabActive   = Rgb(46, 34, 68);
        colors_.bgTabInactive = Rgb(24, 18, 36);
        colors_.bgOmnibox     = Rgb(20, 14, 30);
        colors_.border        = Rgb(72, 52, 108);
        colors_.bgHover       = Rgb(56, 42, 82);
        colors_.accent        = Rgb(168, 126, 238);
        colors_.textMain      = Rgb(230, 232, 242);
        colors_.textSub       = Rgb(182, 168, 212);
    } else if (isCleanIncognitoMode_) {
        colors_ = GetDarkThemeColors();
        colors_.bgDark        = Rgb(16, 32, 34);
        colors_.bgToolbar     = Rgb(22, 44, 46);
        colors_.bgTabActive   = Rgb(30, 60, 62);
        colors_.bgTabInactive = Rgb(16, 32, 34);
        colors_.bgOmnibox     = Rgb(14, 26, 28);
        colors_.border        = Rgb(44, 96, 94);
        colors_.bgHover       = Rgb(38, 72, 74);
        colors_.accent        = Rgb(96, 198, 184);
        colors_.textMain      = Rgb(226, 236, 236);
        colors_.textSub       = Rgb(148, 198, 194);
    } else if (isPrivateMode_) {
        colors_ = GetDarkThemeColors();
        colors_.bgDark        = Rgb(28, 22, 46);
        colors_.bgToolbar     = Rgb(38, 30, 62);
        colors_.bgTabActive   = Rgb(52, 40, 84);
        colors_.bgTabInactive = Rgb(28, 22, 46);
        colors_.bgOmnibox     = Rgb(22, 17, 36);
        colors_.border        = Rgb(74, 56, 118);
        colors_.bgHover       = Rgb(62, 49, 98);
        colors_.accent        = Rgb(180, 146, 245);
        colors_.textMain      = Rgb(230, 232, 242);
        colors_.textSub       = Rgb(180, 166, 214);
    } else {
        BrowserProfile prof;
        if (ProfileManager::Instance().IsInitialized()) {
            ProfileManager::Instance().GetProfile(activeProfileId_, &prof);
        }
        colors_ = BuildProfileThemedColors(currentTheme_, colorPreset_, uiStyle_, activeProfileId_, prof.colorHex);
    }
    bool preferDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);
    if (GtkSettings* gs = gtk_settings_get_default()) {
        g_object_set(gs, "gtk-application-prefer-dark-theme", preferDark ? TRUE : FALSE, nullptr);
    }
    ApplyThemeCss();
    QueueChromeRedraw();
}

MainWindow::TabLayoutInfo MainWindow::GetTabLayoutInfo(int curW) const {
    TabLayoutInfo info;
    info.tabTop = (uiStyle_ == UiStyle::Chrome || uiStyle_ == UiStyle::Edge) ? 6 : (compactMode_ ? 4 : 5);
    info.tabHeight = (uiStyle_ == UiStyle::Chrome || uiStyle_ == UiStyle::Edge)
        ? std::max(24, tabStripHeight_ - info.tabTop)
        : std::max(24, tabStripHeight_ - info.tabTop * 2);
    info.tabBottom = info.tabTop + info.tabHeight;

    int barH = isAppMode_ ? GetTopBarHeight() : tabStripHeight_;
    info.minBtnRect = {curW - 138, 0, curW - 92, barH};
    info.maxBtnRect = {curW - 92, 0, curW - 46, barH};
    info.closeBtnRect = {curW - 46, 0, curW, barH};
    info.tabSearchBtnRect = {8, std::max(3, (barH - 28) / 2), 36, std::max(3, (barH - 28) / 2) + 28};

    int captionReserved = 138 + ((isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_) ? 46 : 0);
    int leftOrigin = 42;
    int tabCount = tabManager_ ? static_cast<int>(tabManager_->GetTabCount()) : 0;
    if (tabCount <= 0) {
        info.tabWidth = 190;
        info.viewportLeft = leftOrigin;
        info.viewportRight = curW - captionReserved;
        info.newTabBtnRect = {leftOrigin + 4, info.tabTop + 2, leftOrigin + 34, info.tabBottom - 2};
        return info;
    }

    const int idealTabWidth = 190;
    const int minTabWidth = 120;
    const int pinnedTabWidth = 44;
    const int tabGap = 4;

    const auto& tabs = tabManager_->GetTabs();
    int pinnedCount = 0;
    int visibleNormalCount = 0;
    int groupHeadersWidth = 0;
    uint32_t prevGid = 0;
    for (const auto& t : tabs) {
        if (!t) continue;
        uint32_t gid = t->GetGroupId();
        const TabGroup* grp = (gid != 0) ? tabManager_->GetGroup(gid) : nullptr;
        if (gid != 0 && gid != prevGid && grp) {
            int hw = grp->title.empty() ? 28 : std::min(110, 26 + static_cast<int>(grp->title.size()) * 7);
            groupHeadersWidth += hw + tabGap;
        }
        prevGid = gid;
        if (grp && grp->collapsed && !t->IsActive()) continue;
        if (t->IsPinned()) pinnedCount++;
        else visibleNormalCount++;
    }
    int pinnedUsedWidth = pinnedCount * (pinnedTabWidth + tabGap) + groupHeadersWidth;

    int rightBoundaryNormal = curW - captionReserved - 10;
    int availableNormal = rightBoundaryNormal - leftOrigin;
    int availableForTabs = availableNormal - 36;
    int availableForNormalTabs = availableForTabs - pinnedUsedWidth;

    int neededNormalWidth = visibleNormalCount > 0
        ? (visibleNormalCount * idealTabWidth + (visibleNormalCount - 1) * tabGap) : 0;

    if (neededNormalWidth <= availableForNormalTabs) {
        info.isOverflow = false;
        info.tabWidth = idealTabWidth;
        info.viewportLeft = leftOrigin;
        info.viewportRight = curW - captionReserved;
        int endX = leftOrigin + pinnedUsedWidth + (visibleNormalCount > 0 ? visibleNormalCount * (info.tabWidth + tabGap) : 0);
        info.newTabBtnRect = {endX + 2, info.tabTop + 2, endX + 32, info.tabBottom - 2};
    } else {
        int possibleTabWidth = visibleNormalCount > 0
            ? ((availableForNormalTabs - (visibleNormalCount - 1) * tabGap) / visibleNormalCount)
            : idealTabWidth;
        if (possibleTabWidth >= minTabWidth) {
            info.isOverflow = false;
            info.tabWidth = possibleTabWidth;
            info.viewportLeft = leftOrigin;
            info.viewportRight = curW - captionReserved;
            int endX = leftOrigin + pinnedUsedWidth + (visibleNormalCount > 0 ? visibleNormalCount * (info.tabWidth + tabGap) : 0);
            info.newTabBtnRect = {endX + 2, info.tabTop + 2, endX + 32, info.tabBottom - 2};
        } else {
            info.isOverflow = true;
            info.tabWidth = minTabWidth;
            info.scrollLeftBtnRect = {38, info.tabTop, 64, info.tabBottom};
            info.newTabBtnRect = {curW - captionReserved - 34, info.tabTop + 2, curW - captionReserved - 4, info.tabBottom - 2};
            info.scrollRightBtnRect = {info.newTabBtnRect.left - 28, info.tabTop, info.newTabBtnRect.left, info.tabBottom};
            info.viewportLeft = info.scrollLeftBtnRect.right + 4;
            info.viewportRight = info.scrollRightBtnRect.left - 2;
            info.totalTabsWidth = pinnedUsedWidth + visibleNormalCount * (info.tabWidth + tabGap);
            int viewportWidth = info.viewportRight - info.viewportLeft;
            info.maxScrollOffset = std::max(0, info.totalTabsWidth - viewportWidth);
        }
    }
    return info;
}

std::vector<MainWindow::TabStripVisualItem> MainWindow::ComputeTabStripVisualItems(const TabLayoutInfo& layout) const {
    std::vector<TabStripVisualItem> out;
    if (!tabManager_) return out;
    const auto& tabs = tabManager_->GetTabs();
    int curX = layout.viewportLeft - (layout.isOverflow ? tabScrollOffset_ : 0);
    uint32_t prevGid = 0;

    for (size_t i = 0; i < tabs.size(); ++i) {
        const auto& t = tabs[i];
        if (!t) continue;
        uint32_t gid = t->GetGroupId();
        const TabGroup* grp = (gid != 0) ? tabManager_->GetGroup(gid) : nullptr;
        if (gid != 0 && gid != prevGid && grp) {
            int hw = grp->title.empty() ? 28 : std::min(110, 26 + static_cast<int>(grp->title.size()) * 7);
            TabStripVisualItem hdr;
            hdr.tabIndex = static_cast<int>(i);
            hdr.groupId = gid;
            hdr.isGroupHeader = true;
            hdr.rect = {curX, layout.tabTop + 4, curX + hw, layout.tabBottom - 4};
            out.push_back(hdr);
            curX += hw + 4;
        }
        prevGid = gid;
        if (grp && grp->collapsed && !t->IsActive()) continue;

        bool isPinned = t->IsPinned();
        int tabW = isPinned ? 44 : layout.tabWidth;
        TabStripVisualItem ti;
        ti.tabIndex = static_cast<int>(i);
        ti.groupId = gid;
        ti.isGroupHeader = false;
        ti.isPinned = isPinned;
        ti.rect = {curX, layout.tabTop, curX + tabW, layout.tabBottom};
        if (!isPinned) {
            ti.closeRect = {curX + tabW - 24, layout.tabTop + (layout.tabHeight - 18) / 2,
                            curX + tabW - 6, layout.tabTop + (layout.tabHeight + 18) / 2};
        }
        out.push_back(ti);
        curX += tabW + 4;
    }
    return out;
}

void MainWindow::EnsureActiveTabVisible() {
    auto layout = GetTabLayoutInfo(clientWidth_);
    if (!layout.isOverflow) {
        tabScrollOffset_ = 0;
        return;
    }
    if (!tabManager_) return;
    const auto& tabs = tabManager_->GetTabs();
    auto items = ComputeTabStripVisualItems(layout);
    for (const auto& it : items) {
        if (!it.isGroupHeader && it.tabIndex >= 0 && it.tabIndex < static_cast<int>(tabs.size()) &&
            tabs[it.tabIndex] && tabs[it.tabIndex]->IsActive()) {
            if (it.rect.left < layout.viewportLeft) {
                tabScrollOffset_ -= (layout.viewportLeft - it.rect.left) + 20;
            } else if (it.rect.right > layout.viewportRight) {
                tabScrollOffset_ += (it.rect.right - layout.viewportRight) + 20;
            }
            tabScrollOffset_ = std::clamp(tabScrollOffset_, 0, layout.maxScrollOffset);
            break;
        }
    }
}

// ---------- 60 FPS SMOOTH HOVER & FOCUS ANIMATIONS ----------

float MainWindow::GetBtnHoverAlpha(int btnId) const {
    auto it = btnHoverAnim_.find(btnId);
    return (it != btnHoverAnim_.end()) ? it->second : 0.0f;
}

float MainWindow::GetCaptionHoverAlpha(int btnId) const {
    auto it = captionHoverAnim_.find(btnId);
    return (it != captionHoverAnim_.end()) ? it->second : 0.0f;
}

float MainWindow::GetTabHoverAlpha(size_t idx) const {
    return (idx < tabHoverAnim_.size()) ? tabHoverAnim_[idx] : 0.0f;
}

float MainWindow::GetBookmarkHoverAlpha(size_t idx) const {
    return (idx < bookmarkHoverAnim_.size()) ? bookmarkHoverAnim_[idx] : 0.0f;
}

void MainWindow::StartHoverAnimation() {
    if (hoverAnimTimerId_ != 0) return;
    hoverAnimTimerId_ = g_timeout_add(16, +[](gpointer ud) -> gboolean {
        auto* self = reinterpret_cast<MainWindow*>(ud);
        if (!self || !self->window_) return G_SOURCE_REMOVE;
        if (!self->StepHoverAnimations()) {
            self->hoverAnimTimerId_ = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, this);
}

bool MainWindow::StepHoverAnimations() {
    bool anyActive = false;
    auto stepToward = [&](float& val, float target) {
        float diff = target - val;
        if (std::abs(diff) < 0.02f) {
            val = target;
        } else {
            val += diff * 0.30f;
            anyActive = true;
        }
    };

    const int allBtns[] = {1, 2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
    for (int id : allBtns) {
        float target = (hoveredBtn_ == id) ? 1.0f : 0.0f;
        float& cur = btnHoverAnim_[id];
        if (cur != target) stepToward(cur, target);
    }
    for (int id = 1; id <= 3; ++id) {
        float target = (hoveredCaptionBtn_ == id) ? 1.0f : 0.0f;
        float& cur = captionHoverAnim_[id];
        if (cur != target) stepToward(cur, target);
    }

    size_t nTabs = tabManager_ ? tabManager_->GetTabCount() : 0;
    if (tabHoverAnim_.size() != nTabs) tabHoverAnim_.assign(nTabs, 0.0f);
    for (size_t i = 0; i < nTabs; ++i) {
        float target = (hoveredTab_ == static_cast<int>(i)) ? 1.0f : 0.0f;
        if (tabHoverAnim_[i] != target) stepToward(tabHoverAnim_[i], target);
    }

    size_t nBm = bookmarkBarItems_.size();
    if (bookmarkHoverAnim_.size() != nBm) bookmarkHoverAnim_.assign(nBm, 0.0f);
    for (size_t i = 0; i < nBm; ++i) {
        float target = (hoveredBookmarkBarIndex_ == static_cast<int>(i)) ? 1.0f : 0.0f;
        if (bookmarkHoverAnim_[i] != target) stepToward(bookmarkHoverAnim_[i], target);
    }

    bool omniFocused = addressEntry_ && gtk_widget_has_focus(addressEntry_);
    float omniTarget = omniFocused ? 1.0f : 0.0f;
    if (omniboxFocusAnim_ != omniTarget) stepToward(omniboxFocusAnim_, omniTarget);

    // Animate download spinner if active download is running
    int dlActive = 0, dlPaused = 0;
    double dlPct = 0.0;
    bool dlIndet = false;
    DownloadManager::Instance().GetAggregateProgress(&dlActive, &dlPaused, &dlPct, &dlIndet);
    if (dlActive > 0 && dlIndet) {
        downloadSpinnerAngle_ = std::fmod(downloadSpinnerAngle_ + 6.0f, 360.0f);
        anyActive = true;
    }

    QueueChromeRedraw();
    return anyActive;
}

void MainWindow::QueueChromeRedraw() {
    if (chromeCanvas_) gtk_widget_queue_draw(chromeCanvas_);
    if (sidebarCanvas_ && sidebarVisible_) gtk_widget_queue_draw(sidebarCanvas_);
    if (verticalTabsCanvas_ && verticalTabsMode_) gtk_widget_queue_draw(verticalTabsCanvas_);
}

// ---------- MASTER CAIRO DRAW ----------

void MainWindow::DrawChromeCanvas(cairo_t* cr, int width, int /*height*/) {
    if (width <= 0) return;
    clientWidth_ = width;
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    RenderTabStripCairo(cr, width);
    if (!isAppMode_) {
        RenderToolbarCairo(cr, width);
        if (bookmarksBarVisible_) {
            RenderBookmarksBarCairo(cr, width);
        }
    }
}

void MainWindow::RenderTabStripCairo(cairo_t* cr, int curW) {
    int barH = isAppMode_ ? GetTopBarHeight() : tabStripHeight_;
    SetCairoRgb(cr, colors_.bgDark);
    cairo_rectangle(cr, 0, 0, curW, barH);
    cairo_fill(cr);

    auto layout = GetTabLayoutInfo(curW);
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);
    RgbColor iconNormalCol = isDark ? Rgb(235, 240, 248) : Rgb(44, 50, 60);

    if (isAppMode_) {
        auto activeTab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
        std::wstring appTitle = (activeTab && !activeTab->GetTitle().empty())
            ? activeTab->GetTitle()
            : (activeTab ? GetHostFromUrl(activeTab->GetUrl()) : L"Adenix Web App");

        auto drawAppBtn = [&](int id, RECT r, const char* sym) {
            float a = GetBtnHoverAlpha(id);
            if (a > 0.01f) {
                CairoFillRoundRect(cr, r.left, r.top, r.right - r.left, r.bottom - r.top, 8.0, colors_.bgHover, a * 0.94);
            }
            CairoDrawText(cr, sym, r.left, r.top, r.right - r.left, r.bottom - r.top,
                          "Sans Bold 11", (hoveredBtn_ == id) ? colors_.accent : iconNormalCol);
        };
        drawAppBtn(1, {10, 6, 40, barH - 6}, "←");
        drawAppBtn(3, {44, 6, 74, barH - 6}, "↻");
        CairoDrawText(cr, "🔒  " + platform::WideToUtf8(appTitle), 86, 4, curW - 234, barH - 8,
                      "Sans Bold 10", colors_.textMain, PANGO_ALIGN_LEFT, true);
    } else if (verticalTabsMode_) {
        // Slim title & quick vertical-tabs bar while tabs live in the Vertical Tabs pane
        {
            float tsHov = GetBtnHoverAlpha(22);
            RgbColor tsBg = (tsHov > 0.05f) ? colors_.bgHover : (isDark ? colors_.bgToolbar : Rgb(226, 232, 240));
            CairoFillRoundRect(cr, layout.tabSearchBtnRect.left, layout.tabSearchBtnRect.top,
                               28, 28, 8.0, tsBg, (tsHov > 0.05f) ? 0.95 : 0.78);
            CairoDrawText(cr, "◧", layout.tabSearchBtnRect.left, layout.tabSearchBtnRect.top, 28, 28,
                          "Sans 10", hoveredBtn_ == 22 ? colors_.accent : iconNormalCol);
        }
        auto activeTab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
        std::wstring titleStr = activeTab && !activeTab->GetTitle().empty()
            ? activeTab->GetTitle() : L"Adenix Browser";
        CairoDrawText(cr, platform::WideToUtf8(titleStr) + " — Adenix", 46, 2,
                      std::max<long>(80L, layout.minBtnRect.left - 96L), barH - 4,
                      "Sans Bold 9.2", colors_.textMain, PANGO_ALIGN_LEFT, true);
    } else {
        // 1. Top-left Tab Search Button (⌄)
        {
            float tsHov = GetBtnHoverAlpha(22);
            RgbColor tsBg = (tsHov > 0.05f) ? colors_.bgHover : (isDark ? colors_.bgToolbar : Rgb(226, 232, 240));
            double tsAlpha = (tsHov > 0.05f) ? (0.63 + tsHov * 0.37) : 0.78;
            CairoFillRoundRect(cr, layout.tabSearchBtnRect.left, layout.tabSearchBtnRect.top,
                               layout.tabSearchBtnRect.right - layout.tabSearchBtnRect.left,
                               layout.tabSearchBtnRect.bottom - layout.tabSearchBtnRect.top,
                               9.0, tsBg, tsAlpha);
            double tcx = (layout.tabSearchBtnRect.left + layout.tabSearchBtnRect.right) * 0.5;
            double tcy = (layout.tabSearchBtnRect.top + layout.tabSearchBtnRect.bottom) * 0.5;
            SetCairoRgb(cr, hoveredBtn_ == 22 ? colors_.accent : iconNormalCol);
            cairo_set_line_width(cr, 1.7);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_move_to(cr, tcx - 4.5, tcy - 2.0);
            cairo_line_to(cr, tcx, tcy + 3.0);
            cairo_line_to(cr, tcx + 4.5, tcy - 2.0);
            cairo_stroke(cr);
        }

        // 2. Tabs & Tab Group Headers (clipped to viewport)
        const auto& tabs = tabManager_->GetTabs();
        auto items = ComputeTabStripVisualItems(layout);

        cairo_save(cr);
        cairo_rectangle(cr, layout.viewportLeft, 0, layout.viewportRight - layout.viewportLeft, tabStripHeight_);
        cairo_clip(cr);

        for (const auto& it : items) {
            if (it.rect.right < layout.viewportLeft - 30 || it.rect.left > layout.viewportRight + 30) continue;

            if (it.isGroupHeader) {
                const TabGroup* grp = tabManager_->GetGroup(it.groupId);
                if (!grp) continue;
                RgbColor pillClr = Rgb((grp->colorRgb >> 16) & 0xFF, (grp->colorRgb >> 8) & 0xFF, grp->colorRgb & 0xFF);
                CairoFillRoundRect(cr, it.rect.left, it.rect.top,
                                   it.rect.right - it.rect.left, it.rect.bottom - it.rect.top,
                                   9.0, pillClr, hoveredGroupId_ == grp->id ? 1.0 : 0.88);
                std::wstring lbl = grp->title.empty()
                    ? (grp->collapsed ? L"▸" : L"▾")
                    : ((grp->collapsed ? L"▸ " : L"") + grp->title);
                CairoDrawText(cr, platform::WideToUtf8(lbl), it.rect.left + 5, it.rect.top,
                              (it.rect.right - it.rect.left) - 10, it.rect.bottom - it.rect.top,
                              "Sans Bold 8.5", Rgb(255, 255, 255), PANGO_ALIGN_CENTER, true);
                continue;
            }

            size_t i = static_cast<size_t>(it.tabIndex);
            if (i >= tabs.size() || !tabs[i]) continue;
            const auto& tab = tabs[i];
            bool isPinned = it.isPinned;
            bool isActive = tab->IsActive();
            float hoverAlpha = GetTabHoverAlpha(i);
            bool isHovered = (hoveredTab_ == static_cast<int>(i));
            bool isBeingDragged = (isTabDragging_ && tabDragSourceIdx_ == static_cast<int>(i));

            double tx = it.rect.left;
            double ty = it.rect.top;
            double tw = it.rect.right - it.rect.left;
            double th = it.rect.bottom - it.rect.top;

            double tabRadius = 10.0;
            if (uiStyle_ == UiStyle::Firefox || uiStyle_ == UiStyle::Edge) tabRadius = 7.5;
            else if (uiStyle_ == UiStyle::Safari) tabRadius = 9.0;
            bool joinedToolbar = (uiStyle_ == UiStyle::Chrome || uiStyle_ == UiStyle::Edge);
            double drawH = (isActive && joinedToolbar) ? (th + 2.0) : th;

            if (isActive) {
                if (!joinedToolbar) {
                    CairoFillRoundRect(cr, tx, ty + 1.0, tw, th, tabRadius, Rgb(0, 0, 0), isDark ? 0.27 : 0.08);
                }
                RgbColor bdr = isDark ? BlendRgb(colors_.border, Rgb(255, 255, 255), 0.14) : colors_.border;
                CairoFillRoundRect(cr, tx, ty, tw, drawH, tabRadius, colors_.bgTabActive, 1.0,
                                   joinedToolbar ? nullptr : &bdr, 1.0, 1.0);
                if (uiStyle_ == UiStyle::Firefox) {
                    double inset = 4.0;
                    CairoFillRoundRect(cr, tx + inset, ty + 1.0, std::max(6.0, tw - inset * 2.0), 2.5, 1.2, colors_.accent, 1.0);
                } else if (uiStyle_ == UiStyle::Adenix) {
                    double inset = isPinned ? 10.0 : 14.0;
                    if (tw > inset * 2.0 + 8.0) {
                        CairoFillRoundRect(cr, tx + inset, ty + 1.0, tw - inset * 2.0, 2.6, 1.3, colors_.accentPurple, 1.0);
                    }
                } else if (uiStyle_ != UiStyle::Safari && uiStyle_ != UiStyle::Chrome) {
                    double inset = isPinned ? 12.0 : 18.0;
                    if (tw > inset * 2.0 + 8.0) {
                        CairoFillRoundRect(cr, tx + inset, ty + 1.0, tw - inset * 2.0, 2.4, 1.2, colors_.accent, 1.0);
                    }
                }
            } else if (isBeingDragged) {
                CairoFillRoundRect(cr, tx, ty, tw, th, tabRadius, colors_.bgHover, 1.0, &colors_.accent, 1.0, 1.2);
            } else if (hoverAlpha > 0.01f || isPinned || uiStyle_ == UiStyle::Safari) {
                double a = (isPinned && hoverAlpha < 0.01f) ? 0.37 : (uiStyle_ == UiStyle::Safari && hoverAlpha < 0.01f ? 0.22 : std::clamp(static_cast<double>(hoverAlpha) * 0.92, 0.0, 1.0));
                CairoFillRoundRect(cr, tx, ty, tw, th, tabRadius, colors_.bgHover, a);
            }

            // Group bottom color bar
            if (it.groupId != 0) {
                if (const TabGroup* grp = tabManager_->GetGroup(it.groupId)) {
                    RgbColor gc = Rgb((grp->colorRgb >> 16) & 0xFF, (grp->colorRgb >> 8) & 0xFF, grp->colorRgb & 0xFF);
                    CairoFillRoundRect(cr, tx + 6.0, ty + th - 3.0, tw - 12.0, 2.5, 1.2, gc, 0.92);
                }
            }

            // Tab icon / favicon
            int iconX = isPinned ? (it.rect.left + (static_cast<int>(tw) - 16) / 2) : (it.rect.left + 11);
            int iconY = layout.tabTop + (layout.tabHeight - 16) / 2;

            if (tab->IsLoading()) {
                CairoDrawText(cr, "⏳", iconX, layout.tabTop, 16, layout.tabHeight, "Sans 9", colors_.accent);
            } else if (tab->IsMuted()) {
                CairoDrawText(cr, "🔇", iconX, layout.tabTop, 16, layout.tabHeight, "Sans 9", Rgb(248, 113, 113));
            } else if (tab->IsPlayingAudio()) {
                CairoDrawText(cr, "🔊", iconX, layout.tabTop, 16, layout.tabHeight, "Sans 9", colors_.accent);
            } else {
                GdkPixbuf* fav = GetFaviconPixbufForUrl(tab->GetUrl());
                if (fav) {
                    cairo_save(cr);
                    gdk_cairo_set_source_pixbuf(cr, fav, iconX, iconY);
                    cairo_paint(cr);
                    cairo_restore(cr);
                } else {
                    const char* glyph = "◈";
                    std::wstring u = tab->GetUrl();
                    if (u.find(L"history") != std::wstring::npos) glyph = "🕒";
                    else if (u.find(L"bookmarks") != std::wstring::npos) glyph = "⭐";
                    else if (u.find(L"downloads") != std::wstring::npos) glyph = "📥";
                    else if (u.find(L"extensions") != std::wstring::npos) glyph = "🧩";
                    else if (u.find(L"settings") != std::wstring::npos) glyph = "⚙";
                    else if (u.find(L"passwords") != std::wstring::npos) glyph = "🔑";
                    else if (u.find(L"profiles") != std::wstring::npos) glyph = "👥";
                    else if (u.find(L"ai") != std::wstring::npos) glyph = "✨";
                    else if (u.find(L"tor") != std::wstring::npos || isTorMode_) glyph = "🧅";
                    else if (u.rfind(L"http", 0) == 0) glyph = "🌐";
                    CairoDrawText(cr, glyph, iconX, layout.tabTop, 16, layout.tabHeight, "Sans 9",
                                  isActive ? colors_.accent : colors_.textSub);
                }
            }

            if (!isPinned) {
                std::wstring title = tab->GetTitle().empty() ? L"New Tab" : tab->GetTitle();
                if (tab->GetId() == splitTabId_) title = L"◫ " + title;
                else if (tab->IsKeepAwake()) title = L"⚡ " + title;
                else if (tab->GetLifecycleState() == TabLifecycleState::Suspended) title = L"💤 " + title;

                RgbColor titleClr = isActive ? colors_.textMain : (isHovered ? colors_.textMain : colors_.textSub);
                CairoDrawText(cr, platform::WideToUtf8(title),
                              it.rect.left + 32, layout.tabTop,
                              (it.rect.right - 26) - (it.rect.left + 32), layout.tabHeight,
                              isActive ? "Sans Bold 9" : "Sans 9", titleClr, PANGO_ALIGN_LEFT, true);

                // Close '×' circular button
                double ccx = (it.closeRect.left + it.closeRect.right) * 0.5;
                double ccy = (it.closeRect.top + it.closeRect.bottom) * 0.5;
                bool closeHov = isHovered && hoveredTabClose_;
                if (closeHov) {
                    cairo_arc(cr, ccx, ccy, 9.0, 0, 2.0 * kPi);
                    SetCairoRgb(cr, Rgb(239, 68, 68), 1.0);
                    cairo_fill(cr);
                } else if (isHovered || isActive) {
                    cairo_arc(cr, ccx, ccy, 8.5, 0, 2.0 * kPi);
                    if (isDark) cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
                    else cairo_set_source_rgba(cr, 0, 0, 0, 0.06);
                    cairo_fill(cr);
                }
                SetCairoRgb(cr, closeHov ? Rgb(255, 255, 255) : colors_.textSub);
                cairo_set_line_width(cr, 1.45);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_move_to(cr, ccx - 3.2, ccy - 3.2);
                cairo_line_to(cr, ccx + 3.2, ccy + 3.2);
                cairo_move_to(cr, ccx - 3.2, ccy + 3.2);
                cairo_line_to(cr, ccx + 3.2, ccy - 3.2);
                cairo_stroke(cr);
            }
        }
        cairo_restore(cr);

        // Overflow scroll arrows
        if (layout.isOverflow) {
            auto drawChevron = [&](RECT r, bool left, bool disabled, bool hov) {
                if (hov) {
                    CairoFillRoundRect(cr, r.left, r.top, r.right - r.left, r.bottom - r.top, 8.0, colors_.bgHover);
                }
                double cx = (r.left + r.right) * 0.5;
                double cy = (r.top + r.bottom) * 0.5;
                RgbColor col = disabled ? (isDark ? Rgb(80, 85, 96) : Rgb(190, 195, 204))
                                        : (hov ? colors_.accent : iconNormalCol);
                SetCairoRgb(cr, col);
                cairo_set_line_width(cr, 1.8);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                if (left) {
                    cairo_move_to(cr, cx + 2.5, cy - 4.5);
                    cairo_line_to(cr, cx - 2.5, cy);
                    cairo_line_to(cr, cx + 2.5, cy + 4.5);
                } else {
                    cairo_move_to(cr, cx - 2.5, cy - 4.5);
                    cairo_line_to(cr, cx + 2.5, cy);
                    cairo_line_to(cr, cx - 2.5, cy + 4.5);
                }
                cairo_stroke(cr);
            };
            drawChevron(layout.scrollLeftBtnRect, true, tabScrollOffset_ <= 0, hoveredScrollBtn_ == 1 && tabScrollOffset_ > 0);
            drawChevron(layout.scrollRightBtnRect, false, tabScrollOffset_ >= layout.maxScrollOffset,
                        hoveredScrollBtn_ == 2 && tabScrollOffset_ < layout.maxScrollOffset);
        }

        // 3. New Tab '+' Button
        {
            float ntAlpha = GetBtnHoverAlpha(5);
            double bx = layout.newTabBtnRect.left;
            double by = layout.newTabBtnRect.top;
            double bw = layout.newTabBtnRect.right - layout.newTabBtnRect.left;
            double bh = layout.newTabBtnRect.bottom - layout.newTabBtnRect.top;
            if (ntAlpha > 0.01f) {
                CairoFillRoundRect(cr, bx, by, bw, bh, bh * 0.5, colors_.bgHover, ntAlpha * 0.96);
            }
            double cx = bx + bw * 0.5;
            double cy = by + bh * 0.5;
            SetCairoRgb(cr, ntAlpha > 0.35f ? colors_.accent : iconNormalCol);
            cairo_set_line_width(cr, 1.75);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_move_to(cr, cx - 5.0, cy);
            cairo_line_to(cr, cx + 5.0, cy);
            cairo_move_to(cr, cx, cy - 5.0);
            cairo_line_to(cr, cx, cy + 5.0);
            cairo_stroke(cr);
        }
    }

    // Mode Badge Pill next to Caption Buttons
    if (isTorMode_ || isCleanIncognitoMode_ || isPrivateMode_) {
        int badgeW = 34, badgeH = 26;
        int badgeX = layout.minBtnRect.left - badgeW - 8;
        int badgeY = (barH - badgeH) / 2;
        RgbColor pillBdr = isCleanIncognitoMode_ ? Rgb(45, 212, 191) : Rgb(192, 132, 252);
        RgbColor pillBg = isCleanIncognitoMode_ ? Rgb(13, 46, 45) : Rgb(56, 38, 94);
        const char* capGlyph = isTorMode_ ? "🧅" : (isCleanIncognitoMode_ ? "🕶" : "🎭");
        CairoFillRoundRect(cr, badgeX, badgeY, badgeW, badgeH, 12.0, pillBg, 1.0, &pillBdr, 1.0, 1.0);
        CairoDrawText(cr, capGlyph, badgeX, badgeY, badgeW, badgeH, "Sans 9.5", Rgb(255, 255, 255));
    }

    // 4. Custom Frameless Window Caption Buttons (Minimize, Maximize/Restore, Close)
    RgbColor capHoverBg = (isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_)
        ? colors_.bgHover
        : (isDark ? Rgb(45, 52, 66) : Rgb(218, 224, 234));

    // Minimize
    {
        float ma = GetCaptionHoverAlpha(1);
        if (ma > 0.01f) {
            SetCairoRgb(cr, capHoverBg, ma);
            cairo_rectangle(cr, layout.minBtnRect.left, layout.minBtnRect.top,
                            layout.minBtnRect.right - layout.minBtnRect.left,
                            layout.minBtnRect.bottom - layout.minBtnRect.top);
            cairo_fill(cr);
        }
        double cx = (layout.minBtnRect.left + layout.minBtnRect.right) * 0.5;
        double cy = (layout.minBtnRect.top + layout.minBtnRect.bottom) * 0.5;
        SetCairoRgb(cr, iconNormalCol);
        cairo_set_line_width(cr, 1.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, cx - 5.5, cy + 1.0);
        cairo_line_to(cr, cx + 5.5, cy + 1.0);
        cairo_stroke(cr);
    }

    // Maximize / Restore
    {
        float mxa = GetCaptionHoverAlpha(2);
        if (mxa > 0.01f) {
            SetCairoRgb(cr, capHoverBg, mxa);
            cairo_rectangle(cr, layout.maxBtnRect.left, layout.maxBtnRect.top,
                            layout.maxBtnRect.right - layout.maxBtnRect.left,
                            layout.maxBtnRect.bottom - layout.maxBtnRect.top);
            cairo_fill(cr);
        }
        double cx = (layout.maxBtnRect.left + layout.maxBtnRect.right) * 0.5;
        double cy = (layout.maxBtnRect.top + layout.maxBtnRect.bottom) * 0.5;
        SetCairoRgb(cr, iconNormalCol);
        cairo_set_line_width(cr, 1.35);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        if (isMaximized_) {
            cairo_move_to(cr, cx - 3.0, cy - 3.0);
            cairo_line_to(cr, cx - 3.0, cy - 5.5);
            cairo_line_to(cr, cx + 5.5, cy - 5.5);
            cairo_line_to(cr, cx + 5.5, cy + 3.0);
            cairo_line_to(cr, cx + 3.0, cy + 3.0);
            cairo_stroke(cr);
            cairo_rectangle(cr, cx - 5.5, cy - 3.0, 8.5, 8.5);
            cairo_stroke(cr);
        } else {
            cairo_rectangle(cr, cx - 5.0, cy - 5.0, 10.0, 10.0);
            cairo_stroke(cr);
        }
    }

    // Close
    {
        float ca = GetCaptionHoverAlpha(3);
        if (ca > 0.01f) {
            SetCairoRgb(cr, Rgb(232, 17, 35), ca);
            cairo_rectangle(cr, layout.closeBtnRect.left, layout.closeBtnRect.top,
                            layout.closeBtnRect.right - layout.closeBtnRect.left,
                            layout.closeBtnRect.bottom - layout.closeBtnRect.top);
            cairo_fill(cr);
        }
        double cx = (layout.closeBtnRect.left + layout.closeBtnRect.right) * 0.5;
        double cy = (layout.closeBtnRect.top + layout.closeBtnRect.bottom) * 0.5;
        SetCairoRgb(cr, (ca > 0.45f) ? Rgb(255, 255, 255) : iconNormalCol);
        cairo_set_line_width(cr, 1.45);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, cx - 4.8, cy - 4.8);
        cairo_line_to(cr, cx + 4.8, cy + 4.8);
        cairo_move_to(cr, cx - 4.8, cy + 4.8);
        cairo_line_to(cr, cx + 4.8, cy - 4.8);
        cairo_stroke(cr);
    }
}

void MainWindow::RenderToolbarCairo(cairo_t* cr, int curW) {
    RECT rect = {0, tabStripHeight_, curW, tabStripHeight_ + toolbarHeight_};
    SetCairoRgb(cr, colors_.bgToolbar);
    cairo_rectangle(cr, rect.left, rect.top, curW, toolbarHeight_);
    cairo_fill(cr);

    // 1px bottom border
    SetCairoRgb(cr, colors_.border);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 0, rect.bottom - 0.5);
    cairo_line_to(cr, curW, rect.bottom - 0.5);
    cairo_stroke(cr);

    auto activeTab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    auto view = activeTab ? activeTab->GetBrowserView() : nullptr;
    bool canBack = view ? view->CanGoBack() : false;
    bool canForward = view ? view->CanGoForward() : false;
    bool isLoading = activeTab ? activeTab->IsLoading() : false;
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);

    auto DrawToolbarPill = [&](int btnId, const RECT& r, bool enabled, bool isActiveState = false) -> RgbColor {
        float hovA = enabled ? GetBtnHoverAlpha(btnId) : 0.0f;
        double bx = r.left, by = r.top, bw = r.right - r.left, bh = r.bottom - r.top;
        double rad = bh * 0.5;
        if (isActiveState) {
            RgbColor actBg = isDark ? Rgb(32, 45, 65) : Rgb(220, 235, 252);
            CairoFillRoundRect(cr, bx, by, bw, bh, rad, hovA > 0.2f ? colors_.bgHover : actBg, 1.0, &colors_.accent, 1.0, 1.0);
        } else if (hovA > 0.01f) {
            CairoFillRoundRect(cr, bx, by, bw, bh, rad, colors_.bgHover, hovA * 0.96);
        }
        RgbColor disCol = isDark ? Rgb(85, 92, 106) : Rgb(188, 194, 204);
        if (!enabled) return disCol;
        if (isActiveState) return colors_.accent;
        return (hovA > 0.4f) ? colors_.accent : colors_.textMain;
    };

    auto DrawToolbarBtn = [&](int btnId, const RECT& r, bool enabled = true) {
        bool tabVpActive = activeTab && activeTab->IsViewportEmulationActive();
        int tabUaIdx = activeTab ? activeTab->GetUaProfileIndex() : 0;
        bool isActive = (btnId == 12 && tabVpActive) || (btnId == 13 && tabUaIdx > 0);
        RgbColor fg = DrawToolbarPill(btnId, r, enabled, isActive);

        double cx = (r.left + r.right) * 0.5;
        double cy = (r.top + r.bottom) * 0.5;
        SetCairoRgb(cr, fg);
        cairo_set_line_width(cr, 1.75);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

        if (btnId == 1) { // Back arrow
            cairo_move_to(cr, cx + 5.0, cy);
            cairo_line_to(cr, cx - 5.0, cy);
            cairo_move_to(cr, cx - 0.5, cy - 4.5);
            cairo_line_to(cr, cx - 5.0, cy);
            cairo_line_to(cr, cx - 0.5, cy + 4.5);
            cairo_stroke(cr);
        } else if (btnId == 2) { // Forward arrow
            cairo_move_to(cr, cx - 5.0, cy);
            cairo_line_to(cr, cx + 5.0, cy);
            cairo_move_to(cr, cx + 0.5, cy - 4.5);
            cairo_line_to(cr, cx + 5.0, cy);
            cairo_line_to(cr, cx + 0.5, cy + 4.5);
            cairo_stroke(cr);
        } else if (btnId == 3) { // Reload / Stop
            if (isLoading) {
                cairo_move_to(cr, cx - 4.2, cy - 4.2); cairo_line_to(cr, cx + 4.2, cy + 4.2);
                cairo_move_to(cr, cx - 4.2, cy + 4.2); cairo_line_to(cr, cx + 4.2, cy - 4.2);
                cairo_stroke(cr);
            } else {
                cairo_new_sub_path(cr);
                cairo_arc(cr, cx, cy, 5.5, -40.0 * kPi / 180.0, 250.0 * kPi / 180.0);
                cairo_stroke(cr);
                cairo_move_to(cr, cx + 2.8, cy - 6.6);
                cairo_line_to(cr, cx + 5.6, cy - 3.6);
                cairo_line_to(cr, cx + 1.8, cy - 2.6);
                cairo_stroke(cr);
            }
        } else if (btnId == 4) { // Home outline
            cairo_move_to(cr, cx - 6.2, cy - 0.5);
            cairo_line_to(cr, cx, cy - 6.2);
            cairo_line_to(cr, cx + 6.2, cy - 0.5);
            cairo_stroke(cr);
            cairo_move_to(cr, cx - 4.5, cy - 1.5);
            cairo_line_to(cr, cx - 4.5, cy + 5.5);
            cairo_line_to(cr, cx + 4.5, cy + 5.5);
            cairo_line_to(cr, cx + 4.5, cy - 1.5);
            cairo_stroke(cr);
        } else if (btnId == 10) { // Hamburger 3-bar menu
            cairo_move_to(cr, cx - 5.8, cy - 4.2); cairo_line_to(cr, cx + 5.8, cy - 4.2);
            cairo_move_to(cr, cx - 5.8, cy);       cairo_line_to(cr, cx + 5.8, cy);
            cairo_move_to(cr, cx - 5.8, cy + 4.2); cairo_line_to(cr, cx + 5.8, cy + 4.2);
            cairo_stroke(cr);
        } else if (btnId == 9) { // Sidebar split pane
            cairo_rectangle(cr, cx - 6.0, cy - 5.0, 12.0, 10.0);
            cairo_move_to(cr, cx + 1.8, cy - 5.0);
            cairo_line_to(cr, cx + 1.8, cy + 5.0);
            cairo_stroke(cr);
            if (sidebarVisible_) {
                SetCairoRgb(cr, colors_.accent, 0.55);
                cairo_rectangle(cr, cx + 2.2, cy - 4.5, 3.3, 9.0);
                cairo_fill(cr);
            }
        } else if (btnId == 11) { // NexaFetch electric bolt
            cairo_move_to(cr, cx + 1.2, cy - 6.5);
            cairo_line_to(cr, cx - 4.2, cy + 0.5);
            cairo_line_to(cr, cx + 0.2, cy + 0.5);
            cairo_line_to(cr, cx - 1.2, cy + 6.5);
            cairo_line_to(cr, cx + 4.2, cy - 0.5);
            cairo_line_to(cr, cx + 0.2, cy - 0.5);
            cairo_stroke(cr);
        } else if (btnId == 12) { // Viewport phone outline
            CairoRoundRectPath(cr, cx - 4.5, cy - 6.8, 9.0, 13.6, 2.0);
            cairo_stroke(cr);
            cairo_move_to(cr, cx - 1.2, cy + 4.2);
            cairo_line_to(cr, cx + 1.2, cy + 4.2);
            cairo_stroke(cr);
        } else if (btnId == 13) { // User-Agent person outline
            cairo_new_sub_path(cr);
            cairo_arc(cr, cx, cy - 3.0, 2.8, 0, 2.0 * kPi);
            cairo_stroke(cr);
            cairo_new_sub_path(cr);
            cairo_arc(cr, cx, cy + 4.4, 5.2, kPi, 2.0 * kPi);
            cairo_stroke(cr);
        } else if (btnId == 14) { // Extensions 4-tile grid
            cairo_rectangle(cr, cx - 5.2, cy - 5.2, 4.2, 4.2);
            cairo_rectangle(cr, cx + 1.0, cy - 5.2, 4.2, 4.2);
            cairo_rectangle(cr, cx - 5.2, cy + 1.0, 4.2, 4.2);
            cairo_stroke(cr);
            cairo_new_sub_path(cr);
            cairo_arc(cr, cx + 3.1, cy + 3.1, 2.1, 0, 2.0 * kPi);
            cairo_stroke(cr);
        } else if (btnId == 16) { // Theme Toggle Sun / Moon
            if (currentTheme_ == AppTheme::Dark) {
                cairo_new_sub_path(cr);
                cairo_arc(cr, cx, cy, 3.2, 0, 2.0 * kPi);
                cairo_stroke(cr);
                for (int k = 0; k < 8; ++k) {
                    double ang = k * (kPi / 4.0);
                    cairo_move_to(cr, cx + std::cos(ang) * 5.2, cy + std::sin(ang) * 5.2);
                    cairo_line_to(cr, cx + std::cos(ang) * 6.8, cy + std::sin(ang) * 6.8);
                }
                cairo_stroke(cr);
            } else {
                cairo_set_line_width(cr, 1.65);
                cairo_new_sub_path(cr);
                cairo_arc(cr, cx, cy, 5.5, 45.0 * kPi / 180.0, 300.0 * kPi / 180.0);
                cairo_stroke(cr);
                cairo_new_sub_path(cr);
                cairo_arc(cr, cx + 2.5, cy - 1.0, 4.5, 80.0 * kPi / 180.0, 265.0 * kPi / 180.0);
                cairo_stroke(cr);
            }
        }
    };

    int btnH = 34;
    int btnY = rect.top + std::max(2, (toolbarHeight_ - btnH) / 2);

    DrawToolbarBtn(1, {12, btnY, 46, btnY + btnH}, canBack);
    DrawToolbarBtn(2, {50, btnY, 84, btnY + btnH}, canForward);
    DrawToolbarBtn(3, {88, btnY, 122, btnY + btnH}, true);
    DrawToolbarBtn(4, {126, btnY, 160, btnY + btnH}, true);

    // OMNIBOX MATERIAL YOU PILL (Exact Windows geometry!)
    int omniRight = GetOmniboxRight();
    int omniHeight = compactMode_ ? 34 : 40;
    int omniTop = rect.top + std::max(2, (toolbarHeight_ - omniHeight) / 2);
    RECT omniboxRect = {168, omniTop, omniRight, omniTop + omniHeight};

    bool hasFocus = addressEntry_ && gtk_widget_has_focus(addressEntry_);
    float focusAlpha = std::max(omniboxFocusAnim_, hasFocus ? 1.0f : 0.0f);
    double ox = omniboxRect.left, oy = omniboxRect.top;
    double ow = omniboxRect.right - omniboxRect.left, oh = omniboxRect.bottom - omniboxRect.top;

    if (focusAlpha > 0.01f) {
        CairoFillRoundRect(cr, ox - 2.0, oy - 2.0, ow + 4.0, oh + 4.0, 22.0,
                           colors_.accent, focusAlpha * (isDark ? 0.28 : 0.19));
    }
    RgbColor omniBgCol = (hasFocus && !isDark) ? Rgb(251, 252, 254) : colors_.bgOmnibox;
    bool isModeColored = (isPrivateMode_ || isCleanIncognitoMode_ || isTorMode_);
    RgbColor omniBdr = hasFocus
        ? colors_.accent
        : (isModeColored ? colors_.border : (isDark ? BlendRgb(colors_.border, Rgb(255, 255, 255), 0.06) : colors_.border));
    CairoFillRoundRect(cr, ox, oy, ow, oh, 20.0, omniBgCol, 1.0, &omniBdr, 1.0, (hasFocus || isModeColored) ? 1.5 : 1.0);

    // Left icon inside Omnibox: Security Lock / Mode Pill (btnId 19)
    RECT lockRect = {omniboxRect.left + 5, omniboxRect.top + 5, omniboxRect.left + 35, omniboxRect.bottom - 5};
    float lockHovA = GetBtnHoverAlpha(19);
    if (lockHovA > 0.01f) {
        CairoFillRoundRect(cr, lockRect.left, lockRect.top, 30, 30, 15.0, colors_.bgHover, lockHovA * 0.94);
    } else if (isTorMode_ || isCleanIncognitoMode_ || isPrivateMode_) {
        CairoFillRoundRect(cr, lockRect.left, lockRect.top, 30, 30, 15.0, colors_.accent, 0.16);
    }
    if (isTorMode_ || isCleanIncognitoMode_ || isPrivateMode_) {
        const char* lockGlyph = isTorMode_ ? "🧅" : (isCleanIncognitoMode_ ? "🕶" : "🎭");
        CairoDrawText(cr, lockGlyph, lockRect.left, lockRect.top, 30, 30, "Sans 9.5", colors_.textMain);
    } else {
        // Crisp vector padlock inside omnibox
        double lcx = (lockRect.left + lockRect.right) * 0.5;
        double lcy = (lockRect.top + lockRect.bottom) * 0.5;
        SetCairoRgb(cr, (hasFocus || hoveredBtn_ == 19) ? colors_.accent : colors_.textSub);
        cairo_set_line_width(cr, 1.45);
        CairoRoundRectPath(cr, lcx - 4.5, lcy - 1.0, 9.0, 6.8, 1.6);
        cairo_stroke(cr);
        cairo_new_sub_path(cr);
        cairo_arc(cr, lcx, lcy - 1.5, 3.0, kPi, 2.0 * kPi);
        cairo_stroke(cr);
    }

    // Right icons inside Omnibox:
    // 1. Zoom Percentage Badge (only if != 100%)
    if (currentZoomPct_ != 100) {
        RECT zoomRect = {omniRight - 200, omniboxRect.top + 5, omniRight - 134, omniboxRect.bottom - 5};
        bool zHov = (hoveredBtn_ == 17);
        RgbColor zBg = zHov ? (isDark ? Rgb(32, 42, 58) : Rgb(224, 231, 245))
                            : (isDark ? Rgb(22, 27, 38) : Rgb(235, 240, 247));
        RgbColor zBdr = zHov ? colors_.accent : colors_.border;
        CairoFillRoundRect(cr, zoomRect.left, zoomRect.top, zoomRect.right - zoomRect.left, zoomRect.bottom - zoomRect.top,
                           14.0, zBg, 1.0, &zBdr, 1.0, 1.0);
        CairoDrawText(cr, std::to_string(currentZoomPct_) + "%",
                      zoomRect.left, zoomRect.top, zoomRect.right - zoomRect.left, zoomRect.bottom - zoomRect.top,
                      "Sans 8.5", zHov ? colors_.accent : colors_.textMain);
    }

    // 2. Translate Button (btnId 18) "文A"
    {
        RECT trRect = {omniRight - 130, omniboxRect.top + 5, omniRight - 102, omniboxRect.bottom - 5};
        float trHovA = GetBtnHoverAlpha(18);
        if (trHovA > 0.01f || isCurrentPageTranslated_) {
            RgbColor trBg = isCurrentPageTranslated_
                ? (isDark ? Rgb(30, 58, 102) : Rgb(219, 234, 254))
                : colors_.bgHover;
            CairoFillRoundRect(cr, trRect.left, trRect.top, trRect.right - trRect.left, trRect.bottom - trRect.top,
                               14.0, trBg, isCurrentPageTranslated_ ? 1.0 : trHovA * 0.94,
                               isCurrentPageTranslated_ ? &colors_.accent : nullptr, 1.0, 1.0);
        }
        CairoDrawText(cr, "文A", trRect.left, trRect.top, trRect.right - trRect.left, trRect.bottom - trRect.top,
                      "Sans Bold 8.5", (isCurrentPageTranslated_ || hoveredBtn_ == 18) ? colors_.accent : colors_.textSub);
    }

    // 3. Vector 5-Point Bookmark Star (btnId 15)
    {
        std::wstring activeUrl = activeTab ? activeTab->GetUrl() : L"";
        bool isBookmarked = (!activeUrl.empty() && activeUrl != L"adenix://newtab" &&
                             bookmarkedUrlsCache_.count(activeUrl) > 0);
        RECT starRect = {omniRight - 96, omniboxRect.top + 5, omniRight - 68, omniboxRect.bottom - 5};
        float starHovA = GetBtnHoverAlpha(15);
        if (starHovA > 0.01f) {
            CairoFillRoundRect(cr, starRect.left, starRect.top, starRect.right - starRect.left, starRect.bottom - starRect.top,
                               14.0, colors_.bgHover, starHovA * 0.94);
        }
        double scx = (starRect.left + starRect.right) * 0.5;
        double scy = (starRect.top + starRect.bottom) * 0.5;
        cairo_new_path(cr);
        for (int k = 0; k < 10; ++k) {
            double ang = (-90.0 + k * 36.0) * kPi / 180.0;
            double rad = (k % 2 == 0) ? 7.0 : 3.1;
            double px = scx + std::cos(ang) * rad;
            double py = scy + std::sin(ang) * rad;
            if (k == 0) cairo_move_to(cr, px, py);
            else cairo_line_to(cr, px, py);
        }
        cairo_close_path(cr);
        if (isBookmarked) {
            SetCairoRgb(cr, Rgb(245, 158, 11));
            cairo_fill(cr);
        } else {
            SetCairoRgb(cr, (hoveredBtn_ == 15) ? colors_.accent : colors_.textSub);
            cairo_set_line_width(cr, 1.45);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_stroke(cr);
        }
    }

    // 4. Adenix Shields Badge inside right edge of Omnibox (btnId 8)
    RECT shieldsRect = {omniRight - 62, omniboxRect.top + 5, omniRight - 8, omniboxRect.bottom - 5};
    RenderShieldsBadgeCairo(cr, shieldsRect);

    // RIGHT TOOLBAR CONTROLS (Exact Windows layout, respects Quick Toolbar Badges preference!)
    if (ShouldShowToolbarBadges()) {
        RECT locRect = {curW - 510, btnY, curW - 432, btnY + btnH};
        RenderLocationBadgeCairo(cr, locRect);

        RECT vpnRect = {curW - 426, btnY, curW - 336, btnY + btnH};
        RenderVpnBadgeCairo(cr, vpnRect);

        DrawToolbarBtn(13, {curW - 330, btnY, curW - 298, btnY + btnH}); // User-Agent
        DrawToolbarBtn(12, {curW - 294, btnY, curW - 262, btnY + btnH}); // Viewport Studio
    }
    DrawToolbarBtn(11, {curW - 258, btnY, curW - 226, btnY + btnH}); // NexaFetch Bolt
    DrawToolbarBtn(14, {curW - 222, btnY, curW - 190, btnY + btnH}); // Extensions Grid

    // Built-in Downloads Button with Live Progress Ring (btnId 20)
    {
        RECT dlRect = {curW - 186, btnY, curW - 154, btnY + btnH};
        int dlActive = 0, dlPaused = 0;
        double dlPct = 0.0;
        bool dlIndet = false;
        DownloadManager::Instance().GetAggregateProgress(&dlActive, &dlPaused, &dlPct, &dlIndet);
        RgbColor iconFg = DrawToolbarPill(20, dlRect, true, false);
        if (dlActive > 0) iconFg = colors_.accent;

        double cx = (dlRect.left + dlRect.right) * 0.5;
        double cy = (dlRect.top + dlRect.bottom) * 0.5;
        if (dlActive > 0 || dlPaused > 0) {
            double r = 11.5;
            cairo_new_sub_path(cr);
            cairo_arc(cr, cx, cy, r, 0, 2.0 * kPi);
            SetCairoRgb(cr, isDark ? Rgb(148, 163, 184) : Rgb(100, 116, 139), 0.28);
            cairo_set_line_width(cr, 2.2);
            cairo_stroke(cr);

            RgbColor arcClr = (dlActive > 0) ? colors_.accent : Rgb(245, 158, 11);
            SetCairoRgb(cr, arcClr, 1.0);
            cairo_set_line_width(cr, 2.4);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_new_sub_path(cr);
            if (dlIndet && dlActive > 0) {
                double a0 = downloadSpinnerAngle_ * kPi / 180.0;
                cairo_arc(cr, cx, cy, r, a0, a0 + 115.0 * kPi / 180.0);
            } else {
                double sweep = std::max(12.0, dlPct * 3.6) * kPi / 180.0;
                cairo_arc(cr, cx, cy, r, -kPi * 0.5, -kPi * 0.5 + sweep);
            }
            cairo_stroke(cr);
        }

        SetCairoRgb(cr, iconFg);
        cairo_set_line_width(cr, 1.75);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, cx, cy - 5.5); cairo_line_to(cr, cx, cy + 2.0);
        cairo_move_to(cr, cx - 3.6, cy - 1.5); cairo_line_to(cr, cx, cy + 2.3); cairo_line_to(cr, cx + 3.6, cy - 1.5);
        cairo_move_to(cr, cx - 5.5, cy + 2.5);
        cairo_line_to(cr, cx - 5.5, cy + 5.5);
        cairo_line_to(cr, cx + 5.5, cy + 5.5);
        cairo_line_to(cr, cx + 5.5, cy + 2.5);
        cairo_stroke(cr);

        if (dlActive > 0) {
            cairo_arc(cr, cx + 9.5, cy + 7.5, 3.5, 0, 2.0 * kPi);
            SetCairoRgb(cr, colors_.accent);
            cairo_fill(cr);
        } else if (hasUnseenCompletedDownload_) {
            cairo_arc(cr, cx + 9.5, cy + 7.5, 3.5, 0, 2.0 * kPi);
            SetCairoRgb(cr, Rgb(16, 185, 129));
            cairo_fill(cr);
        }
    }

    DrawToolbarBtn(9,  {curW - 150, btnY, curW - 118, btnY + btnH}); // Sidebar
    DrawToolbarBtn(16, {curW - 114, btnY, curW - 82,  btnY + btnH}); // Theme Toggle

    // Profile Avatar Button (btnId 21)
    {
        RECT profRect = {curW - 78, btnY, curW - 46, btnY + btnH};
        float profHovA = GetBtnHoverAlpha(21);
        if (isTorMode_ || isCleanIncognitoMode_ || isPrivateMode_) {
            const char* glyph = isTorMode_ ? "🧅" : (isCleanIncognitoMode_ ? "🕶" : "🎭");
            RgbColor ringCol = isCleanIncognitoMode_ ? Rgb(45, 212, 191) : Rgb(192, 132, 252);
            double cx = (profRect.left + profRect.right) * 0.5;
            double cy = (profRect.top + profRect.bottom) * 0.5;
            cairo_arc(cr, cx, cy, 14.0, 0, 2.0 * kPi);
            SetCairoRgb(cr, hoveredBtn_ == 21 ? colors_.bgHover : ringCol, hoveredBtn_ == 21 ? 1.0 : 0.15);
            cairo_fill_preserve(cr);
            SetCairoRgb(cr, ringCol);
            cairo_set_line_width(cr, profHovA > 0.2f ? 2.2 : 1.6);
            cairo_stroke(cr);
            CairoDrawText(cr, glyph, profRect.left, profRect.top, profRect.right - profRect.left, btnH, "Sans 9.5", colors_.textMain);
        } else {
            if (profHovA > 0.01f) {
                CairoFillRoundRect(cr, profRect.left + 1, profRect.top + 1, btnH - 2, btnH - 2, (btnH - 2) * 0.5,
                                   colors_.bgHover, profHovA * 0.94);
            }
            if (GdkPixbuf* pb = EnsureProfileAvatarPixbuf()) {
                int ix = (profRect.left + profRect.right - 26) / 2;
                int iy = (profRect.top + profRect.bottom - 26) / 2;
                cairo_save(cr);
                gdk_cairo_set_source_pixbuf(cr, pb, ix, iy);
                cairo_paint(cr);
                cairo_restore(cr);
            }
        }
    }

    DrawToolbarBtn(10, {curW - 42, btnY, curW - 10, btnY + btnH}); // Hamburger Menu
}

void MainWindow::RenderShieldsBadgeCairo(cairo_t* cr, const RECT& rect) {
    float hovA = GetBtnHoverAlpha(8);
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);
    RgbColor bg, bdr, txt;
    if (shieldsUp_) {
        if (isDark) {
            bg  = BlendRgb(Rgb(34, 41, 58), Rgb(45, 55, 78), hovA);
            bdr = BlendRgb(Rgb(58, 72, 105), colors_.accent, hovA * 0.6);
            txt = Rgb(144, 178, 238);
        } else {
            bg  = BlendRgb(Rgb(237, 242, 250), Rgb(224, 233, 246), hovA);
            bdr = BlendRgb(Rgb(204, 216, 238), colors_.accent, hovA * 0.5);
            txt = Rgb(54, 91, 158);
        }
    } else {
        bg  = BlendRgb(colors_.bgOmnibox, colors_.bgHover, hovA);
        bdr = colors_.border;
        txt = colors_.textSub;
    }

    double w = rect.right - rect.left, h = rect.bottom - rect.top;
    CairoFillRoundRect(cr, rect.left, rect.top, w, h, h * 0.5, bg, 1.0, &bdr, 1.0, 1.0);

    // Draw crisp vector shield + count
    double sx = rect.left + 12.0;
    double sy = rect.top + h * 0.5;
    SetCairoRgb(cr, shieldsUp_ ? colors_.shieldsGreen : colors_.textSub);
    cairo_set_line_width(cr, 1.35);
    cairo_move_to(cr, sx, sy - 5.2);
    cairo_line_to(cr, sx + 4.4, sy - 3.4);
    cairo_line_to(cr, sx + 4.4, sy + 0.8);
    cairo_curve_to(cr, sx + 4.4, sy + 3.6, sx, sy + 5.6, sx, sy + 5.6);
    cairo_curve_to(cr, sx, sy + 5.6, sx - 4.4, sy + 3.6, sx - 4.4, sy + 0.8);
    cairo_line_to(cr, sx - 4.4, sy - 3.4);
    cairo_close_path(cr);
    cairo_stroke(cr);

    std::string label = shieldsUp_ ? std::to_string(blockedTrackersCount_) : "OFF";
    CairoDrawText(cr, label, rect.left + 18, rect.top, w - 22, h, "Sans Bold 8.5", txt, PANGO_ALIGN_CENTER, false);
}

void MainWindow::RenderVpnBadgeCairo(cairo_t* cr, const RECT& rect) {
    std::string dnsText = secureDnsEnabled_ ? "DNS: ON" : "DNS: OFF";
    float hovA = GetBtnHoverAlpha(7);
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);
    RgbColor bg, bdr, txt;
    if (secureDnsEnabled_) {
        if (isDark) {
            bg  = BlendRgb(Rgb(29, 41, 56), Rgb(39, 56, 76), hovA);
            bdr = BlendRgb(Rgb(56, 82, 112), colors_.accent, hovA * 0.6);
            txt = Rgb(132, 178, 232);
        } else {
            bg  = BlendRgb(Rgb(236, 243, 249), Rgb(222, 234, 245), hovA);
            bdr = BlendRgb(Rgb(200, 218, 238), colors_.accent, hovA * 0.5);
            txt = Rgb(46, 93, 149);
        }
    } else {
        bg  = BlendRgb(colors_.bgOmnibox, colors_.bgHover, hovA);
        bdr = colors_.border;
        txt = colors_.textSub;
    }

    double w = rect.right - rect.left, h = rect.bottom - rect.top;
    CairoFillRoundRect(cr, rect.left, rect.top, w, h, h * 0.5, bg, 1.0, &bdr, 1.0, 1.0);

    // Live status dot
    double dotX = rect.left + 12.0;
    double dotY = (rect.top + rect.bottom) * 0.5;
    RgbColor dotClr = secureDnsEnabled_
        ? (isDark ? Rgb(111, 190, 150) : Rgb(66, 148, 112))
        : txt;
    cairo_arc(cr, dotX, dotY, 3.2, 0, 2.0 * kPi);
    SetCairoRgb(cr, dotClr);
    cairo_fill(cr);

    CairoDrawText(cr, dnsText, rect.left + 18, rect.top, w - 24, h, "Sans Bold 8.5", txt, PANGO_ALIGN_CENTER, false);
}

void MainWindow::RenderLocationBadgeCairo(cairo_t* cr, const RECT& rect) {
    const auto& prof = TorManager::GetGeoProfile(activeGeoCountry_);
    bool isTunneled = (prof.code != "direct");
    std::string locText = "🌐 " + platform::WideToUtf8(prof.shortBadge);
    float hovA = GetBtnHoverAlpha(23);
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);

    RgbColor bg, bdr, txt;
    if (isTunneled) {
        if (isDark) {
            bg  = BlendRgb(Rgb(34, 48, 42), Rgb(44, 66, 56), hovA);
            bdr = BlendRgb(Rgb(74, 148, 118), colors_.accent, hovA * 0.6);
            txt = Rgb(134, 239, 172);
        } else {
            bg  = BlendRgb(Rgb(232, 248, 240), Rgb(214, 240, 226), hovA);
            bdr = BlendRgb(Rgb(110, 200, 155), colors_.accent, hovA * 0.5);
            txt = Rgb(22, 101, 52);
        }
    } else {
        bg  = BlendRgb(colors_.bgOmnibox, colors_.bgHover, hovA);
        bdr = BlendRgb(colors_.border, colors_.accent, hovA * 0.45);
        txt = colors_.textSub;
    }

    double w = rect.right - rect.left, h = rect.bottom - rect.top;
    CairoFillRoundRect(cr, rect.left, rect.top, w, h, h * 0.5, bg, 1.0, &bdr, 1.0, 1.0);
    CairoDrawText(cr, locText, rect.left + 4, rect.top, w - 8, h, "Sans Bold 8.5", txt, PANGO_ALIGN_CENTER, false);
}

void MainWindow::RenderBookmarksBarCairo(cairo_t* cr, int curW) {
    RECT rect = {0, tabStripHeight_ + toolbarHeight_, curW, tabStripHeight_ + toolbarHeight_ + bookmarksBarHeight_};
    SetCairoRgb(cr, colors_.bgToolbar);
    cairo_rectangle(cr, rect.left, rect.top, curW, bookmarksBarHeight_);
    cairo_fill(cr);

    SetCairoRgb(cr, colors_.border);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 0, rect.bottom - 0.5);
    cairo_line_to(cr, curW, rect.bottom - 0.5);
    cairo_stroke(cr);

    hasBookmarkOverflow_ = false;
    firstBookmarkOverflowIndex_ = -1;
    bookmarkBarOverflowRect_ = {0, 0, 0, 0};

    if (bookmarkBarItems_.empty()) {
        bool isIndo = (currentLanguage_ != "en-US");
        CairoDrawText(cr,
                      isIndo ? "⭐ Klik bintang (Ctrl+D) untuk menambahkan halaman ke bilah markah"
                             : "⭐ Click the star (Ctrl+D) to add pages to the bookmarks bar",
                      16, rect.top, curW - 32, bookmarksBarHeight_, "Sans 8.8", colors_.textSub, PANGO_ALIGN_LEFT, true);
        return;
    }

    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);
    int maxRight = curW - 38;
    int curX = 12;

    for (size_t i = 0; i < bookmarkBarItems_.size(); ++i) {
        auto& item = bookmarkBarItems_[i];
        std::string titleUtf8 = platform::WideToUtf8(item.title);
        int textW = MeasureTextWidthCairo(cr, titleUtf8, "Sans 8.8");
        int pillW = std::min(220, textW + 38);
        if (curX + pillW > maxRight) {
            hasBookmarkOverflow_ = true;
            firstBookmarkOverflowIndex_ = static_cast<int>(i);
            break;
        }

        item.rect = {curX, rect.top + 4, curX + pillW, rect.bottom - 4};
        float hovA = GetBookmarkHoverAlpha(i);
        bool isHov = (hoveredBookmarkBarIndex_ == static_cast<int>(i));
        double bx = item.rect.left, by = item.rect.top;
        double bw = item.rect.right - item.rect.left, bh = item.rect.bottom - item.rect.top;
        if (hovA > 0.01f) {
            CairoFillRoundRect(cr, bx, by, bw, bh, bh * 0.5, colors_.bgHover, hovA * 0.94);
        }

        RgbColor txtCol = isHov ? colors_.accent
                                : (item.isFolder && isDark ? Rgb(251, 191, 36) : colors_.textMain);
        int iconX = item.rect.left + 8;
        int iconY = item.rect.top + (static_cast<int>(bh) - 16) / 2;

        if (item.isFolder) {
            CairoDrawText(cr, "📁", iconX, item.rect.top, 16, bh, "Sans 9", txtCol);
        } else {
            GdkPixbuf* fav = GetFaviconPixbufForUrl(item.url);
            if (fav) {
                cairo_save(cr);
                gdk_cairo_set_source_pixbuf(cr, fav, iconX, iconY);
                cairo_paint(cr);
                cairo_restore(cr);
            } else {
                CairoDrawText(cr, "🌐", iconX, item.rect.top, 16, bh, "Sans 8.5", colors_.textSub);
            }
        }
        CairoDrawText(cr, titleUtf8, iconX + 22, item.rect.top, (item.rect.right - 8) - (iconX + 22), bh,
                      "Sans 8.8", txtCol, PANGO_ALIGN_LEFT, true);
        curX += pillW + 6;
    }

    if (hasBookmarkOverflow_) {
        bookmarkBarOverflowRect_ = {curW - 34, rect.top + 3, curW - 4, rect.bottom - 3};
        bool ovHov = (hoveredBookmarkBarIndex_ == 9999);
        if (ovHov) {
            double ow = bookmarkBarOverflowRect_.right - bookmarkBarOverflowRect_.left;
            double oh = bookmarkBarOverflowRect_.bottom - bookmarkBarOverflowRect_.top;
            CairoFillRoundRect(cr, bookmarkBarOverflowRect_.left, bookmarkBarOverflowRect_.top, ow, oh, oh * 0.5, colors_.bgHover);
        }
        CairoDrawText(cr, "»", bookmarkBarOverflowRect_.left, bookmarkBarOverflowRect_.top,
                      bookmarkBarOverflowRect_.right - bookmarkBarOverflowRect_.left,
                      bookmarkBarOverflowRect_.bottom - bookmarkBarOverflowRect_.top,
                      "Sans Bold 11", ovHov ? colors_.accent : colors_.textSub);
    }
}

void MainWindow::RenderSidebarCairo(cairo_t* cr, int width, int height) {
    SetCairoRgb(cr, colors_.bgToolbar);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_fill(cr);

    SetCairoRgb(cr, colors_.border);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 0.5, 0);
    cairo_line_to(cr, 0.5, height);
    cairo_stroke(cr);

    const struct { int id; const char* icon; } items[] = {
        {1, "📑"}, {2, "🕒"}, {3, "⚡"}, {4, "🧩"}, {5, "👤"}, {6, "📱"}, {7, "⚙"}
    };
    int startY = 10;
    int btnSize = 36;
    int btnX = (width - btnSize) / 2;
    for (const auto& item : items) {
        bool hov = (hoveredSidebarBtn_ == item.id);
        if (hov) {
            CairoFillRoundRect(cr, btnX, startY, btnSize, btnSize, 10.0, colors_.bgHover);
        }
        CairoDrawText(cr, item.icon, btnX, startY, btnSize, btnSize, "Sans 12", hov ? colors_.accent : colors_.textMain);
        startY += btnSize + 8;
    }
}

// ---------- HIT-TESTING & INTERACTIONS ----------

bool MainWindow::IsOverInteractiveTabArea(int x, int y) const {
    int curW = (chromeCanvas_ && gtk_widget_get_allocated_width(chromeCanvas_) > 0)
                   ? gtk_widget_get_allocated_width(chromeCanvas_)
                   : clientWidth_;
    auto layout = GetTabLayoutInfo(curW);
    if (PtInRect(layout.minBtnRect, x, y) || PtInRect(layout.maxBtnRect, x, y) ||
        PtInRect(layout.closeBtnRect, x, y) || PtInRect(layout.tabSearchBtnRect, x, y) ||
        PtInRect(layout.newTabBtnRect, x, y)) {
        return true;
    }
    if (layout.isOverflow && (PtInRect(layout.scrollLeftBtnRect, x, y) || PtInRect(layout.scrollRightBtnRect, x, y))) {
        return true;
    }
    if (isAppMode_) {
        return x < 80;
    }
    for (const auto& it : ComputeTabStripVisualItems(layout)) {
        if (PtInRect(it.rect, x, y)) return true;
    }
    return false;
}

void MainWindow::OnChromeMouseMove(int x, int y) {
    // Initiate WM window drag only after pointer moves >=5px so double-click maximize is never swallowed!
    if (pendingWindowDrag_) {
        double dx = static_cast<double>(x - dragStartX_);
        double dy = static_cast<double>(y - dragStartY_);
        if (std::hypot(dx, dy) >= 5.0) {
            pendingWindowDrag_ = false;
            lastTitlebarClickTime_ = 0;
            if (window_) {
                gtk_window_begin_move_drag(GTK_WINDOW(window_), 1,
                                           static_cast<gint>(dragStartRootX_),
                                           static_cast<gint>(dragStartRootY_),
                                           dragStartTime_);
            }
            return;
        }
    }

    // Handle live tab drag-to-reorder
    if (isTabMouseDown_ && tabDragSourceIdx_ >= 0) {
        if (!isTabDragging_ && (std::abs(x - tabDragStartX_) >= 6 || std::abs(y - tabDragStartY_) >= 6)) {
            isTabDragging_ = true;
        }
        if (isTabDragging_ && y <= tabStripHeight_ && tabManager_) {
            const auto& tabs = tabManager_->GetTabs();
            auto layout = GetTabLayoutInfo(clientWidth_);
            int curX = layout.viewportLeft - (layout.isOverflow ? tabScrollOffset_ : 0);
            int targetIdx = static_cast<int>(tabs.size()) - 1;
            for (size_t i = 0; i < tabs.size(); ++i) {
                int w = (tabs[i] && tabs[i]->IsPinned()) ? 44 : layout.tabWidth;
                if (x < curX + w + 4) { targetIdx = static_cast<int>(i); break; }
                curX += w + 4;
            }
            targetIdx = std::clamp(targetIdx, 0, static_cast<int>(tabs.size()) - 1);
            if (targetIdx != tabDragSourceIdx_ && tabs[tabDragSourceIdx_]->IsPinned() == tabs[targetIdx]->IsPinned()) {
                tabManager_->MoveTab(static_cast<size_t>(tabDragSourceIdx_), static_cast<size_t>(targetIdx));
                tabDragSourceIdx_ = targetIdx;
                QueueChromeRedraw();
            }
            return;
        }
    }

    int oldTab = hoveredTab_;
    bool oldTabClose = hoveredTabClose_;
    int oldBtn = hoveredBtn_;
    int oldCap = hoveredCaptionBtn_;
    int oldScroll = hoveredScrollBtn_;
    int oldBm = hoveredBookmarkBarIndex_;
    uint32_t oldGrp = hoveredGroupId_;

    hoveredTab_ = -1;
    hoveredTabClose_ = false;
    hoveredBtn_ = 0;
    hoveredCaptionBtn_ = 0;
    hoveredScrollBtn_ = 0;
    hoveredBookmarkBarIndex_ = -1;
    hoveredGroupId_ = 0;

    int barH = isAppMode_ ? GetTopBarHeight() : tabStripHeight_;
    if (y < barH) {
        int curW = (chromeCanvas_ && gtk_widget_get_allocated_width(chromeCanvas_) > 0)
                       ? gtk_widget_get_allocated_width(chromeCanvas_)
                       : clientWidth_;
        auto layout = GetTabLayoutInfo(curW);
        if (PtInRect(layout.minBtnRect, x, y)) hoveredCaptionBtn_ = 1;
        else if (PtInRect(layout.maxBtnRect, x, y)) hoveredCaptionBtn_ = 2;
        else if (PtInRect(layout.closeBtnRect, x, y)) hoveredCaptionBtn_ = 3;
        else if (isAppMode_) {
            if (x >= 10 && x < 40) hoveredBtn_ = 1;
            else if (x >= 44 && x < 74) hoveredBtn_ = 3;
        } else if (PtInRect(layout.tabSearchBtnRect, x, y)) {
            hoveredBtn_ = 22;
        } else if (PtInRect(layout.newTabBtnRect, x, y)) {
            hoveredBtn_ = 5;
        } else if (layout.isOverflow && PtInRect(layout.scrollLeftBtnRect, x, y)) {
            hoveredScrollBtn_ = 1;
        } else if (layout.isOverflow && PtInRect(layout.scrollRightBtnRect, x, y)) {
            hoveredScrollBtn_ = 2;
        } else if (x >= layout.viewportLeft && x <= layout.viewportRight) {
            for (const auto& it : ComputeTabStripVisualItems(layout)) {
                if (PtInRect(it.rect, x, y)) {
                    if (it.isGroupHeader) hoveredGroupId_ = it.groupId;
                    else {
                        hoveredTab_ = it.tabIndex;
                        hoveredTabClose_ = !it.isPinned && PtInRect(it.closeRect, x, y);
                    }
                    break;
                }
            }
        }
    } else if (!isAppMode_ && y < tabStripHeight_ + toolbarHeight_) {
        int btnH = 34;
        int btnY = tabStripHeight_ + std::max(2, (toolbarHeight_ - btnH) / 2);
        int omniRight = GetOmniboxRight();
        int omniHeight = compactMode_ ? 34 : 40;
        int omniTop = tabStripHeight_ + std::max(2, (toolbarHeight_ - omniHeight) / 2);
        int omniBot = omniTop + omniHeight;
        bool showBadges = ShouldShowToolbarBadges();
        if (PtInRect({12, btnY, 46, btnY + btnH}, x, y)) hoveredBtn_ = 1;
        else if (PtInRect({50, btnY, 84, btnY + btnH}, x, y)) hoveredBtn_ = 2;
        else if (PtInRect({88, btnY, 122, btnY + btnH}, x, y)) hoveredBtn_ = 3;
        else if (PtInRect({126, btnY, 160, btnY + btnH}, x, y)) hoveredBtn_ = 4;
        else if (PtInRect({173, omniTop + 4, 203, omniBot - 4}, x, y)) hoveredBtn_ = 19;
        else if (currentZoomPct_ != 100 && PtInRect({omniRight - 200, omniTop + 4, omniRight - 134, omniBot - 4}, x, y)) hoveredBtn_ = 17;
        else if (PtInRect({omniRight - 130, omniTop + 4, omniRight - 102, omniBot - 4}, x, y)) hoveredBtn_ = 18;
        else if (PtInRect({omniRight - 96, omniTop + 4, omniRight - 68, omniBot - 4}, x, y)) hoveredBtn_ = 15;
        else if (PtInRect({omniRight - 62, omniTop + 4, omniRight - 8, omniBot - 4}, x, y)) hoveredBtn_ = 8;
        else if (showBadges && PtInRect({clientWidth_ - 510, btnY, clientWidth_ - 432, btnY + btnH}, x, y)) hoveredBtn_ = 23;
        else if (showBadges && PtInRect({clientWidth_ - 426, btnY, clientWidth_ - 336, btnY + btnH}, x, y)) hoveredBtn_ = 7;
        else if (showBadges && PtInRect({clientWidth_ - 330, btnY, clientWidth_ - 298, btnY + btnH}, x, y)) hoveredBtn_ = 13;
        else if (showBadges && PtInRect({clientWidth_ - 294, btnY, clientWidth_ - 262, btnY + btnH}, x, y)) hoveredBtn_ = 12;
        else if (PtInRect({clientWidth_ - 258, btnY, clientWidth_ - 226, btnY + btnH}, x, y)) hoveredBtn_ = 11;
        else if (PtInRect({clientWidth_ - 222, btnY, clientWidth_ - 190, btnY + btnH}, x, y)) hoveredBtn_ = 14;
        else if (PtInRect({clientWidth_ - 186, btnY, clientWidth_ - 154, btnY + btnH}, x, y)) hoveredBtn_ = 20;
        else if (PtInRect({clientWidth_ - 150, btnY, clientWidth_ - 118, btnY + btnH}, x, y)) hoveredBtn_ = 9;
        else if (PtInRect({clientWidth_ - 114, btnY, clientWidth_ - 82, btnY + btnH}, x, y)) hoveredBtn_ = 16;
        else if (PtInRect({clientWidth_ - 78, btnY, clientWidth_ - 46, btnY + btnH}, x, y)) hoveredBtn_ = 21;
        else if (PtInRect({clientWidth_ - 42, btnY, clientWidth_ - 10, btnY + btnH}, x, y)) hoveredBtn_ = 10;
    } else if (!isAppMode_ && bookmarksBarVisible_) {
        if (hasBookmarkOverflow_ && PtInRect(bookmarkBarOverflowRect_, x, y)) {
            hoveredBookmarkBarIndex_ = 9999;
        } else {
            for (size_t i = 0; i < bookmarkBarItems_.size(); ++i) {
                if (PtInRect(bookmarkBarItems_[i].rect, x, y)) {
                    hoveredBookmarkBarIndex_ = static_cast<int>(i);
                    break;
                }
            }
        }
    }

    if (oldTab != hoveredTab_ || oldTabClose != hoveredTabClose_ || oldBtn != hoveredBtn_ ||
        oldCap != hoveredCaptionBtn_ || oldScroll != hoveredScrollBtn_ ||
        oldBm != hoveredBookmarkBarIndex_ || oldGrp != hoveredGroupId_) {
        StartHoverAnimation();
        QueueChromeRedraw();
    }
}

void MainWindow::OnChromeMouseLeave() {
    hoveredTab_ = -1;
    hoveredTabClose_ = false;
    hoveredBtn_ = 0;
    hoveredCaptionBtn_ = 0;
    hoveredScrollBtn_ = 0;
    hoveredBookmarkBarIndex_ = -1;
    hoveredGroupId_ = 0;
    StartHoverAnimation();
    QueueChromeRedraw();
}

bool MainWindow::OnChromeButtonPress(int x, int y, unsigned int button, unsigned int clickType,
                                     uint32_t eventTime, double rootX, double rootY) {
    int barH = isAppMode_ ? GetTopBarHeight() : tabStripHeight_;
    if (y < barH) {
        // Empty top bar: double-click maximizes/restores; click+drag (>=5px) moves window; right-click opens menu
        if (!IsOverInteractiveTabArea(x, y)) {
            if (button == 1) {
                bool isDoubleClick = (clickType == GDK_2BUTTON_PRESS) ||
                                     (clickType == GDK_BUTTON_PRESS && lastTitlebarClickTime_ > 0 &&
                                      eventTime >= lastTitlebarClickTime_ &&
                                      (eventTime - lastTitlebarClickTime_) <= 400 &&
                                      std::abs(x - lastTitlebarClickX_) <= 8 &&
                                      std::abs(y - lastTitlebarClickY_) <= 8);
                if (isDoubleClick) {
                    pendingWindowDrag_ = false;
                    lastTitlebarClickTime_ = 0;
                    ToggleMaximize();
                    return true;
                }
                if (clickType == GDK_BUTTON_PRESS) {
                    pendingWindowDrag_ = true;
                    dragStartX_ = x;
                    dragStartY_ = y;
                    dragStartRootX_ = rootX;
                    dragStartRootY_ = rootY;
                    dragStartTime_ = eventTime;
                    lastTitlebarClickTime_ = eventTime;
                    lastTitlebarClickX_ = x;
                    lastTitlebarClickY_ = y;
                }
                return true;
            }
            if (button == 3 && !isAppMode_ && clickType == GDK_BUTTON_PRESS) {
                ShowEmptyTabStripContextMenu(x, y);
                return true;
            }
            return true;
        }
        // Ignore GTK synthetic 2BUTTON/3BUTTON repeats on interactive buttons (prevents double/triple toggling!)
        if (clickType != GDK_BUTTON_PRESS) return true;
        OnChromeTabClick(x, y, button);
        return true;
    }

    if (clickType != GDK_BUTTON_PRESS) return true;

    if (!isAppMode_ && y < tabStripHeight_ + toolbarHeight_) {
        if (button == 1) {
            OnChromeToolbarClick(x, y);
        } else if (button == 3) {
            int btnY = tabStripHeight_ + 9;
            int btnH = 34;
            RECT backR = {12, btnY, 46, btnY + btnH};
            RECT fwdR = {50, btnY, 84, btnY + btnH};
            if (PtInRect(backR, x, y)) ShowBackHistoryMenu(backR);
            else if (PtInRect(fwdR, x, y)) ShowForwardHistoryMenu(fwdR);
        }
        return true;
    }

    if (!isAppMode_ && bookmarksBarVisible_) {
        OnChromeBookmarkClick(x, y, button);
        return true;
    }
    return false;
}

bool MainWindow::OnChromeButtonRelease(int /*x*/, int y, unsigned int /*button*/) {
    if (isTabDragging_ && tabDragSourceIdx_ >= 0 && !isAppMode_ && bookmarksBarVisible_ &&
        y >= tabStripHeight_ + toolbarHeight_ && tabManager_) {
        const auto& tabs = tabManager_->GetTabs();
        if (tabDragSourceIdx_ < static_cast<int>(tabs.size())) {
            auto t = tabs[static_cast<size_t>(tabDragSourceIdx_)];
            if (t && !t->GetUrl().empty() && t->GetUrl().rfind(L"adenix://", 0) != 0 &&
                !DatabaseManager::Instance().IsBookmarked(t->GetUrl())) {
                DatabaseManager::Instance().AddBookmark(t->GetTitle().empty() ? t->GetUrl() : t->GetTitle(), t->GetUrl(), 0);
                RebuildBookmarksBar();
            }
        }
    }
    pendingWindowDrag_ = false;
    isTabMouseDown_ = false;
    isTabDragging_ = false;
    tabDragSourceIdx_ = -1;
    QueueChromeRedraw();
    return false;
}

void MainWindow::OnChromeTabClick(int x, int y, unsigned int button) {
    int curW = (chromeCanvas_ && gtk_widget_get_allocated_width(chromeCanvas_) > 0)
                   ? gtk_widget_get_allocated_width(chromeCanvas_)
                   : clientWidth_;
    auto layout = GetTabLayoutInfo(curW);

    if (button == 1) {
        if (PtInRect(layout.minBtnRect, x, y)) { gtk_window_iconify(GTK_WINDOW(window_)); return; }
        if (PtInRect(layout.maxBtnRect, x, y)) { ToggleMaximize(); return; }
        if (PtInRect(layout.closeBtnRect, x, y)) { CloseWindow(); return; }

        if (isAppMode_) {
            auto t = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
            if (x >= 10 && x < 40 && t && t->GetBrowserView()) t->GetBrowserView()->GoBack();
            else if (x >= 44 && x < 74) ReloadCurrentTab(false);
            return;
        }

        if (verticalTabsMode_) {
            if (PtInRect(layout.tabSearchBtnRect, x, y)) { ShowTabSearchDialog(); return; }
            return;
        }
        if (PtInRect(layout.tabSearchBtnRect, x, y)) { ShowTabSearchDialog(); return; }
        if (PtInRect(layout.newTabBtnRect, x, y)) { CreateNewTab(L"adenix://newtab", true); return; }
        if (layout.isOverflow && PtInRect(layout.scrollLeftBtnRect, x, y)) {
            tabScrollOffset_ = std::max(0, tabScrollOffset_ - 160);
            QueueChromeRedraw();
            return;
        }
        if (layout.isOverflow && PtInRect(layout.scrollRightBtnRect, x, y)) {
            tabScrollOffset_ = std::min(layout.maxScrollOffset, tabScrollOffset_ + 160);
            QueueChromeRedraw();
            return;
        }
    }

    if (isAppMode_ || !tabManager_) return;
    const auto& tabs = tabManager_->GetTabs();
    for (const auto& it : ComputeTabStripVisualItems(layout)) {
        if (!PtInRect(it.rect, x, y)) continue;
        if (it.isGroupHeader) {
            if (button == 1) {
                tabManager_->ToggleGroupCollapsed(it.groupId);
                QueueChromeRedraw();
            }
            return;
        }
        if (it.tabIndex < 0 || it.tabIndex >= static_cast<int>(tabs.size())) return;
        if (button == 1) {
            if (!it.isPinned && PtInRect(it.closeRect, x, y)) {
                CloseTabByIndex(it.tabIndex);
                return;
            }
            tabManager_->SelectTab(tabs[it.tabIndex]->GetId());
            AttachViewForActiveTab();
            isTabMouseDown_ = true;
            isTabDragging_ = false;
            tabDragStartX_ = x;
            tabDragStartY_ = y;
            tabDragSourceIdx_ = it.tabIndex;
        } else if (button == 2) {
            CloseTabByIndex(it.tabIndex);
        } else if (button == 3) {
            ShowTabContextMenu(static_cast<size_t>(it.tabIndex), it.rect);
        }
        return;
    }
}

void MainWindow::OnChromeToolbarClick(int x, int y) {
    int btnH = 34;
    int btnY = tabStripHeight_ + std::max(2, (toolbarHeight_ - btnH) / 2);
    int omniRight = GetOmniboxRight();
    int omniHeight = compactMode_ ? 34 : 40;
    int omniTop = tabStripHeight_ + std::max(2, (toolbarHeight_ - omniHeight) / 2);
    int omniBot = omniTop + omniHeight;

    auto activeTab = tabManager_ ? tabManager_->GetActiveTab() : nullptr;
    auto view = activeTab ? activeTab->GetBrowserView() : nullptr;

    if (PtInRect({12, btnY, 46, btnY + btnH}, x, y)) { if (view) view->GoBack(); return; }
    if (PtInRect({50, btnY, 84, btnY + btnH}, x, y)) { if (view) view->GoForward(); return; }
    if (PtInRect({88, btnY, 122, btnY + btnH}, x, y)) {
        if (activeTab && activeTab->IsLoading() && view) view->Stop();
        else ReloadCurrentTab(false);
        return;
    }
    if (PtInRect({126, btnY, 160, btnY + btnH}, x, y)) { NavigateCurrentTab(L"adenix://newtab"); return; }

    RECT lockRect = {173, omniTop + 4, 203, omniBot - 4};
    if (PtInRect(lockRect, x, y)) { ShowSiteInfoPopup(&lockRect); return; }

    if (currentZoomPct_ != 100) {
        RECT zRect = {omniRight - 200, omniTop + 4, omniRight - 134, omniBot - 4};
        if (PtInRect(zRect, x, y)) { ShowZoomPopup(&zRect); return; }
    }
    RECT trRect = {omniRight - 130, omniTop + 4, omniRight - 102, omniBot - 4};
    if (PtInRect(trRect, x, y)) { ShowTranslatePopup(&trRect); return; }

    RECT starRect = {omniRight - 96, omniTop + 4, omniRight - 68, omniBot - 4};
    if (PtInRect(starRect, x, y)) { ShowBookmarkPromptPopup(&starRect); return; }

    RECT shieldsRect = {omniRight - 62, omniTop + 4, omniRight - 8, omniBot - 4};
    if (PtInRect(shieldsRect, x, y)) { ToggleShields(); return; }

    if (ShouldShowToolbarBadges()) {
        RECT locRect = {clientWidth_ - 510, btnY, clientWidth_ - 432, btnY + btnH};
        if (PtInRect(locRect, x, y)) { ShowLocationMenu(&locRect); return; }

        RECT vpnRect = {clientWidth_ - 426, btnY, clientWidth_ - 336, btnY + btnH};
        if (PtInRect(vpnRect, x, y)) { ShowDnsVpnPopup(&vpnRect); return; }

        RECT uaRect = {clientWidth_ - 330, btnY, clientWidth_ - 298, btnY + btnH};
        if (PtInRect(uaRect, x, y)) { ShowUserAgentMenu(&uaRect); return; }

        RECT vpRect = {clientWidth_ - 294, btnY, clientWidth_ - 262, btnY + btnH};
        if (PtInRect(vpRect, x, y)) { ShowViewportMenu(&vpRect); return; }
    }

    RECT nexaRect = {clientWidth_ - 258, btnY, clientWidth_ - 226, btnY + btnH};
    if (PtInRect(nexaRect, x, y)) { LaunchNexaFetchApp(); return; }

    RECT extRect = {clientWidth_ - 222, btnY, clientWidth_ - 190, btnY + btnH};
    if (PtInRect(extRect, x, y)) { ShowExtensionsMenu(&extRect); return; }

    RECT dlRect = {clientWidth_ - 186, btnY, clientWidth_ - 154, btnY + btnH};
    if (PtInRect(dlRect, x, y)) { ShowDownloadsPopup(&dlRect); return; }

    RECT sbRect = {clientWidth_ - 150, btnY, clientWidth_ - 118, btnY + btnH};
    if (PtInRect(sbRect, x, y)) { ToggleSidebar(); return; }

    RECT themeRect = {clientWidth_ - 114, btnY, clientWidth_ - 82, btnY + btnH};
    if (PtInRect(themeRect, x, y)) { ToggleTheme(); return; }

    RECT profRect = {clientWidth_ - 78, btnY, clientWidth_ - 46, btnY + btnH};
    if (PtInRect(profRect, x, y)) { ShowProfileMenu(&profRect); return; }

    RECT menuRect = {clientWidth_ - 42, btnY, clientWidth_ - 10, btnY + btnH};
    if (PtInRect(menuRect, x, y)) { ShowAppMenu(&menuRect); return; }

    // Clicking empty Omnibox pill focuses entry
    if (PtInRect({168, omniTop, omniRight, omniBot}, x, y)) {
        FocusAddressBar();
    }
}

void MainWindow::OnChromeBookmarkClick(int x, int y, unsigned int button) {
    if (hasBookmarkOverflow_ && PtInRect(bookmarkBarOverflowRect_, x, y)) {
        if (button == 1) ShowBookmarkOverflowMenu(bookmarkBarOverflowRect_);
        return;
    }
    for (const auto& item : bookmarkBarItems_) {
        if (!PtInRect(item.rect, x, y)) continue;
        if (button == 1) {
            if (item.isFolder) ShowBookmarkFolderMenu(item.id, item.rect);
            else NavigateCurrentTab(item.url);
        } else if (button == 2 && !item.isFolder) {
            CreateNewTab(item.url, false, item.title);
        } else if (button == 3) {
            ShowBookmarkItemContextMenu(item.id, item.title, item.url, item.isFolder, item.rect);
        }
        return;
    }
    if (button == 3) {
        RECT r = {x, y, x + 2, y + 2};
        ShowBookmarkItemContextMenu(0, L"", L"", true, r);
    }
}

void MainWindow::OnSidebarMouseMove(int /*x*/, int y) {
    int old = hoveredSidebarBtn_;
    int relY = y - 10;
    if (relY >= 0) {
        int idx = relY / 44;
        int rem = relY % 44;
        hoveredSidebarBtn_ = (idx >= 0 && idx < 7 && rem < 36) ? (idx + 1) : 0;
    } else {
        hoveredSidebarBtn_ = 0;
    }
    if (old != hoveredSidebarBtn_) QueueChromeRedraw();
}

void MainWindow::OnSidebarClick(int /*x*/, int y) {
    int relY = y - 10;
    if (relY < 0) return;
    int idx = relY / 44;
    switch (idx) {
        case 0: NavigateCurrentTab(L"adenix://bookmarks"); break;
        case 1: NavigateCurrentTab(L"adenix://history"); break;
        case 2: NavigateCurrentTab(L"adenix://downloads"); break;
        case 3: CreateNewTab(L"adenix://extensions", true); break;
        case 4: ShowUserAgentMenu(); break;
        case 5: ShowViewportMenu(); break;
        case 6: NavigateCurrentTab(L"adenix://settings"); break;
        default: break;
    }
}

void MainWindow::RenderVerticalTabsCairo(cairo_t* cr, int w, int h) {
    if (!verticalTabsMode_ || !tabManager_) return;
    bool isDark = (currentTheme_ == AppTheme::Dark || isPrivateMode_ || isTorMode_ || isCleanIncognitoMode_);
    SetCairoRgb(cr, colors_.bgDark);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);

    // Side border separating pane from webview
    SetCairoRgb(cr, colors_.border);
    cairo_set_line_width(cr, 1.0);
    double borderX = verticalTabsOnLeft_ ? (w - 0.5) : 0.5;
    cairo_move_to(cr, borderX, 0);
    cairo_line_to(cr, borderX, h);
    cairo_stroke(cr);

    // Header strip: Tab count + "+ New Tab" button
    const auto& tabs = tabManager_->GetTabs();
    int headerH = 38;
    CairoDrawText(cr, "Tabs (" + std::to_string(tabs.size()) + ")", 12, 4, w - 52, headerH - 4,
                  "Sans Bold 9.2", colors_.textSub, PANGO_ALIGN_LEFT, true);

    RECT ntRect = {w - 38, 6, w - 8, 32};
    CairoFillRoundRect(cr, ntRect.left, ntRect.top, 30, 26, 8.0, colors_.bgToolbar, 0.9, &colors_.border, 0.8, 1.0);
    CairoDrawText(cr, "+", ntRect.left, ntRect.top, 30, 26, "Sans Bold 12", colors_.textMain);

    int rowH = compactMode_ ? 32 : 36;
    int listTop = headerH + 2;
    int totalContentH = static_cast<int>(tabs.size()) * (rowH + 3);
    int maxScroll = std::max(0, totalContentH - std::max(0, h - listTop - 8));
    if (verticalTabScrollOffset_ > maxScroll) verticalTabScrollOffset_ = maxScroll;

    cairo_save(cr);
    cairo_rectangle(cr, 0, listTop, w, std::max(0, h - listTop));
    cairo_clip(cr);

    for (size_t i = 0; i < tabs.size(); ++i) {
        const auto& tab = tabs[i];
        if (!tab) continue;
        int ry = listTop + static_cast<int>(i) * (rowH + 3) - verticalTabScrollOffset_;
        if (ry + rowH < listTop || ry > h) continue;

        RECT rowR = {8, ry, w - 8, ry + rowH};
        bool active = tab->IsActive();
        bool hovered = (hoveredVerticalTab_ == static_cast<int>(i));

        if (active) {
            RgbColor bdr = isDark ? BlendRgb(colors_.border, Rgb(255, 255, 255), 0.14) : colors_.border;
            CairoFillRoundRect(cr, rowR.left, rowR.top, rowR.right - rowR.left, rowH, 8.0, colors_.bgTabActive, 1.0, &bdr, 1.0, 1.0);
            CairoFillRoundRect(cr, rowR.left + 2.0, rowR.top + 6.0, 3.0, rowH - 12.0, 1.5, colors_.accent, 1.0);
        } else if (hovered) {
            CairoFillRoundRect(cr, rowR.left, rowR.top, rowR.right - rowR.left, rowH, 8.0, colors_.bgHover, 0.88);
        }

        if (tab->GetGroupId() != 0) {
            if (const TabGroup* grp = tabManager_->GetGroup(tab->GetGroupId())) {
                RgbColor gc = Rgb((grp->colorRgb >> 16) & 0xFF, (grp->colorRgb >> 8) & 0xFF, grp->colorRgb & 0xFF);
                CairoFillRoundRect(cr, rowR.left + 2.0, rowR.top + 4.0, 3.0, rowH - 8.0, 1.5, gc, 0.95);
            }
        }

        int iconX = rowR.left + 10;
        int iconY = rowR.top + (rowH - 16) / 2;
        if (tab->IsLoading()) {
            CairoDrawText(cr, "⏳", iconX, rowR.top, 16, rowH, "Sans 9", colors_.accent);
        } else if (tab->IsMuted()) {
            CairoDrawText(cr, "🔇", iconX, rowR.top, 16, rowH, "Sans 9", Rgb(248, 113, 113));
        } else if (tab->IsPlayingAudio()) {
            CairoDrawText(cr, "🔊", iconX, rowR.top, 16, rowH, "Sans 9", colors_.accent);
        } else if (GdkPixbuf* fav = GetFaviconPixbufForUrl(tab->GetUrl())) {
            cairo_save(cr);
            gdk_cairo_set_source_pixbuf(cr, fav, iconX, iconY);
            cairo_paint(cr);
            cairo_restore(cr);
        } else {
            CairoDrawText(cr, tab->IsPinned() ? "📌" : "◈", iconX, rowR.top, 16, rowH, "Sans 9",
                          active ? colors_.accent : colors_.textSub);
        }

        std::wstring title = tab->GetTitle().empty() ? L"New Tab" : tab->GetTitle();
        if (tab->IsPinned()) title = L"📌 " + title;
        CairoDrawText(cr, platform::WideToUtf8(title), rowR.left + 32, rowR.top,
                      (rowR.right - rowR.left) - 56, rowH,
                      active ? "Sans Bold 9" : "Sans 9", active ? colors_.textMain : colors_.textSub, PANGO_ALIGN_LEFT, true);

        if (active || hovered) {
            RECT closeR = {rowR.right - 24, rowR.top + (rowH - 18) / 2, rowR.right - 6, rowR.top + (rowH + 18) / 2};
            if (hovered && hoveredVerticalTabClose_) {
                CairoFillRoundRect(cr, closeR.left, closeR.top, 18, 18, 9.0, Rgb(239, 68, 68), 0.95);
            }
            CairoDrawText(cr, "✕", closeR.left, closeR.top, 18, 18, "Sans 8",
                          (hovered && hoveredVerticalTabClose_) ? Rgb(255, 255, 255) : colors_.textSub);
        }
    }
    cairo_restore(cr);
}

void MainWindow::OnVerticalTabsMouseMove(int x, int y) {
    if (!verticalTabsMode_ || !tabManager_) return;
    int oldIdx = hoveredVerticalTab_;
    bool oldClose = hoveredVerticalTabClose_;
    hoveredVerticalTab_ = -1;
    hoveredVerticalTabClose_ = false;
    int w = verticalTabsWidth_;
    int rowH = compactMode_ ? 32 : 36;
    int listTop = 40;
    if (y >= listTop && x >= 8 && x <= w - 8) {
        int rel = (y - listTop) + verticalTabScrollOffset_;
        int idx = rel / (rowH + 3);
        int rem = rel % (rowH + 3);
        const auto& tabs = tabManager_->GetTabs();
        if (idx >= 0 && idx < static_cast<int>(tabs.size()) && rem < rowH) {
            hoveredVerticalTab_ = idx;
            hoveredVerticalTabClose_ = (x >= w - 34 && x <= w - 12);
        }
    }
    if (oldIdx != hoveredVerticalTab_ || oldClose != hoveredVerticalTabClose_) {
        QueueChromeRedraw();
    }
}

void MainWindow::OnVerticalTabsClick(int x, int y, unsigned int button) {
    if (!verticalTabsMode_ || !tabManager_) return;
    int w = verticalTabsWidth_;
    if (button == 1 && y >= 6 && y <= 32 && x >= w - 38 && x <= w - 8) {
        CreateNewTab(L"adenix://newtab", true);
        return;
    }
    int rowH = compactMode_ ? 32 : 36;
    int listTop = 40;
    if (y < listTop) return;
    int rel = (y - listTop) + verticalTabScrollOffset_;
    int idx = rel / (rowH + 3);
    int rem = rel % (rowH + 3);
    const auto& tabs = tabManager_->GetTabs();
    if (idx < 0 || idx >= static_cast<int>(tabs.size()) || rem >= rowH) return;

    if (button == 2) {
        CloseTabByIndex(idx);
        return;
    }
    if (button == 3) {
        RECT r = {x, y, x + 2, y + 2};
        ShowTabContextMenu(static_cast<size_t>(idx), r);
        return;
    }
    if (button == 1) {
        if (x >= w - 34 && x <= w - 12) {
            CloseTabByIndex(idx);
        } else {
            tabManager_->SelectTab(tabs[static_cast<size_t>(idx)]->GetId());
            AttachViewForActiveTab();
            QueueChromeRedraw();
        }
    }
}

void MainWindow::OnVerticalTabsScroll(double deltaY) {
    if (!verticalTabsMode_ || !tabManager_) return;
    verticalTabScrollOffset_ = std::max(0, verticalTabScrollOffset_ + static_cast<int>(deltaY * 36));
    QueueChromeRedraw();
}

} // namespace adenix

#endif // !_WIN32
