// Theme colours and a small software canvas (GDI text plus antialiased shapes).
// Keeping the interface off the GPU is what keeps startup and idle memory low.
#pragma once
#include "common.h"

struct Theme {
    bool dark;
    COLORREF bg, panel, field, border, text, dim, disabled;
    COLORREF button, hover, press, accent, accentHover, accentPress, onAccent;
    COLORREF waveBg, waveSel, waveOn, waveOff, handle, playhead, ok, bad;
};
const Theme& themeFor(bool dark);
bool systemUsesDark();
void applyDarkFrame(HWND top, bool dark);   // title bar and popup menus
void applyDarkControl(HWND ctl, bool dark);

struct Fonts {
    HFONT normal = nullptr, bold = nullptr, big = nullptr, small_ = nullptr, icon = nullptr, iconSmall = nullptr;
    void create(int dpi);
    void destroy();
};

class Canvas {
public:
    ~Canvas() { release(); }
    bool resize(int w, int h);
    void release();
    HDC dc() const { return dc_; }
    int width() const { return w_; }
    int height() const { return h_; }
    uint32_t* row(int y) { return px_ + (size_t)y * w_; }

    void fill(RECT r, COLORREF c);
    void round(RECT r, int radius, COLORREF c);
    void frame(RECT r, int radius, COLORREF border, COLORREF inside, int thick);
    void vline(int x, int y0, int y1, COLORREF c) { fill({x, y0, x + 1, y1}, c); }
    void triangleDown(int cx, int y, int half, COLORREF c);
    int text(RECT r, const std::wstring& s, HFONT f, COLORREF c, UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    int textWidth(const std::wstring& s, HFONT f);

private:
    void blend(int x, int y, uint32_t c, float a);
    HDC dc_ = nullptr;
    HBITMAP bmp_ = nullptr, old_ = nullptr;
    uint32_t* px_ = nullptr;
    int w_ = 0, h_ = 0;
};
