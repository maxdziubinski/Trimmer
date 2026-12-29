#include "gfx.h"
#include <cmath>
#include <dwmapi.h>
#include <uxtheme.h>

static const Theme kDark = {
    true,
    RGB(32, 32, 32), RGB(39, 39, 39), RGB(27, 27, 27), RGB(66, 66, 66), RGB(243, 243, 243), RGB(165, 165, 165), RGB(105, 105, 105),
    RGB(52, 52, 52), RGB(62, 62, 62), RGB(46, 46, 46), RGB(76, 194, 255), RGB(98, 203, 255), RGB(62, 168, 222), RGB(0, 24, 38),
    RGB(24, 24, 24), RGB(30, 47, 58), RGB(76, 194, 255), RGB(84, 84, 84), RGB(255, 200, 87), RGB(255, 255, 255), RGB(108, 203, 95), RGB(255, 140, 130),
};
static const Theme kLight = {
    false,
    RGB(243, 243, 243), RGB(251, 251, 251), RGB(255, 255, 255), RGB(208, 208, 208), RGB(27, 27, 27), RGB(96, 96, 96), RGB(160, 160, 160),
    RGB(253, 253, 253), RGB(245, 245, 245), RGB(235, 235, 235), RGB(0, 95, 184), RGB(25, 110, 192), RGB(0, 80, 156), RGB(255, 255, 255),
    RGB(228, 228, 228), RGB(216, 232, 247), RGB(0, 95, 184), RGB(168, 168, 168), RGB(196, 88, 0), RGB(20, 20, 20), RGB(15, 123, 15), RGB(196, 43, 28),
};
const Theme& themeFor(bool dark) { return dark ? kDark : kLight; }

bool systemUsesDark() {
    DWORD v = 1, n = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD,
                 nullptr, &v, &n);
    return v == 0;
}

void applyDarkFrame(HWND top, bool dark) {
    BOOL b = dark;
    DwmSetWindowAttribute(top, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &b, sizeof b);
    // Popup menus follow the theme only through this undocumented but stable
    // uxtheme export (since 1903); without it they simply stay light.
    static auto setMode = [] {
        HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
        return (int(WINAPI*)(int))(ux ? GetProcAddress(ux, MAKEINTRESOURCEA(135)) : nullptr);
    }();
    static auto flush = [] {
        HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
        return (void(WINAPI*)())(ux ? GetProcAddress(ux, MAKEINTRESOURCEA(136)) : nullptr);
    }();
    if (setMode) setMode(dark ? 2 : 3);
    if (flush) flush();
}
void applyDarkControl(HWND ctl, bool dark) { SetWindowTheme(ctl, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr); }

void Fonts::create(int dpi) {
    destroy();
    auto mk = [&](const wchar_t* face, int px, int weight) {
        return CreateFontW(-MulDiv(px, dpi, 96), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH, face);
    };
    normal = mk(L"Segoe UI", 12, FW_NORMAL);
    bold = mk(L"Segoe UI Semibold", 13, FW_SEMIBOLD);
    big = mk(L"Segoe UI", 16, FW_NORMAL);
    small_ = mk(L"Segoe UI", 11, FW_NORMAL);
    icon = mk(L"Segoe MDL2 Assets", 15, FW_NORMAL);
    iconSmall = mk(L"Segoe MDL2 Assets", 10, FW_NORMAL);
}
void Fonts::destroy() {
    for (HFONT* f : {&normal, &bold, &big, &small_, &icon, &iconSmall})
        if (*f) DeleteObject(*f), *f = nullptr;
}

static uint32_t rgb(COLORREF c) { return (uint32_t)GetRValue(c) << 16 | (uint32_t)GetGValue(c) << 8 | GetBValue(c); }

bool Canvas::resize(int w, int h) {
    if (w == w_ && h == h_ && dc_) return true;
    release();
    if (w < 1 || h < 1) return false;
    BITMAPINFO bi = {};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    dc_ = CreateCompatibleDC(nullptr);
    bmp_ = CreateDIBSection(dc_, &bi, DIB_RGB_COLORS, (void**)&px_, nullptr, 0);
    if (!bmp_) {
        DeleteDC(dc_);
        dc_ = nullptr;
        return false;
    }
    old_ = (HBITMAP)SelectObject(dc_, bmp_);
    SetBkMode(dc_, TRANSPARENT);
    w_ = w, h_ = h;
    return true;
}
void Canvas::release() {
    if (!dc_) return;
    SelectObject(dc_, old_);
    DeleteObject(bmp_);
    DeleteDC(dc_);
    dc_ = nullptr, bmp_ = nullptr, px_ = nullptr;
    w_ = h_ = 0;
}

void Canvas::fill(RECT r, COLORREF c) {
    r.left = std::max(r.left, 0L), r.top = std::max(r.top, 0L);
    r.right = std::min<LONG>(r.right, w_), r.bottom = std::min<LONG>(r.bottom, h_);
    if (r.left >= r.right) return;
    uint32_t v = rgb(c);
    for (LONG y = r.top; y < r.bottom; y++) std::fill(row(y) + r.left, row(y) + r.right, v);
}

void Canvas::blend(int x, int y, uint32_t c, float a) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_ || a <= 0) return;
    uint32_t& d = row(y)[x];
    int k = (int)(std::min(a, 1.f) * 256);
    uint32_t rb = ((c & 0xff00ff) * k + (d & 0xff00ff) * (256 - k)) >> 8 & 0xff00ff;
    uint32_t g = ((c & 0xff00) * k + (d & 0xff00) * (256 - k)) >> 8 & 0xff00;
    d = rb | g;
}

void Canvas::round(RECT r, int rad, COLORREF col) {
    int w = r.right - r.left, h = r.bottom - r.top;
    rad = std::min({rad, w / 2, h / 2});
    if (rad <= 0) return fill(r, col);
    uint32_t c = rgb(col);
    fill({r.left, r.top + rad, r.right, r.bottom - rad}, col);
    fill({r.left + rad, r.top, r.right - rad, r.top + rad}, col);
    fill({r.left + rad, r.bottom - rad, r.right - rad, r.bottom}, col);
    for (int y = 0; y < rad; y++)
        for (int x = 0; x < rad; x++) {
            float dx = rad - x - .5f, dy = rad - y - .5f;
            float a = std::clamp(rad - std::sqrt(dx * dx + dy * dy) + .5f, 0.f, 1.f);
            blend(r.left + x, r.top + y, c, a);
            blend(r.right - 1 - x, r.top + y, c, a);
            blend(r.left + x, r.bottom - 1 - y, c, a);
            blend(r.right - 1 - x, r.bottom - 1 - y, c, a);
        }
}

void Canvas::frame(RECT r, int rad, COLORREF border, COLORREF inside, int t) {
    round(r, rad, border);
    InflateRect(&r, -t, -t);
    round(r, rad - t, inside);
}

void Canvas::triangleDown(int cx, int y, int half, COLORREF col) {
    uint32_t c = rgb(col);
    for (int i = 0; i <= half; i++) {
        for (int x = cx - half + i + 1; x < cx + half - i + 1; x++) blend(x, y + i, c, 1);
        blend(cx - half + i, y + i, c, .5f);
        blend(cx + half - i + 1, y + i, c, .5f);
    }
}

int Canvas::text(RECT r, const std::wstring& s, HFONT f, COLORREF c, UINT flags) {
    if (s.empty()) return 0;
    GdiFlush();
    HGDIOBJ o = SelectObject(dc_, f);
    SetTextColor(dc_, c);
    int h = DrawTextW(dc_, s.c_str(), (int)s.size(), &r, flags | DT_NOPREFIX);
    SelectObject(dc_, o);
    GdiFlush();
    return h;
}
int Canvas::textWidth(const std::wstring& s, HFONT f) {
    HGDIOBJ o = SelectObject(dc_, f);
    SIZE z = {};
    GetTextExtentPoint32W(dc_, s.c_str(), (int)s.size(), &z);
    SelectObject(dc_, o);
    return z.cx;
}
