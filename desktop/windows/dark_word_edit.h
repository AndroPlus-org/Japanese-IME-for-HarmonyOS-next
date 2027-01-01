// 新語追加の「編集」の窓を、ダークモードの色にする (フォークだけの機能)。
// この窓はほかのアプリの中で開くので、ボタンの標準のダークの見た目が使えないことがある (部品のバージョンがアプリごとに違う)。ボタンも自分で描く
#pragma once
#include <windows.h>

#include "dark_mode.h"

namespace shunti {
namespace win {
namespace dark_edit {

constexpr COLORREF BG = RGB(32, 32, 32), CTRL = RGB(45, 45, 45), BTN = RGB(58, 58, 60), LINE = RGB(110, 110, 114), FOCUS = RGB(91, 155, 255), TEXT = RGB(255, 255, 255);

// 開いたときに 1 度だけ決める (開いている間に明暗が変わっても、そのまま)
inline bool on(HWND h) { return GetPropW(h, L"shunti_dark") != nullptr; }
inline bool begin(HWND h) {
    if (!windows_apps_dark()) return false;
    SetPropW(h, L"shunti_dark", HANDLE(1));
    set_dark_caption(h, true);
    return true;
}

inline void draw_button(const DRAWITEMSTRUCT& d) {
    const auto fill = [&](const RECT& r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(d.hDC, &r, b); DeleteObject(b); };
    const bool focus = (d.itemState & ODS_FOCUS) != 0;
    RECT r = d.rcItem;
    fill(r, focus ? FOCUS : LINE);
    InflateRect(&r, -1, -1);
    fill(r, (d.itemState & ODS_SELECTED) ? CTRL : BTN);
    wchar_t text[64] = {};
    GetWindowTextW(d.hwndItem, text, 64);
    SetBkMode(d.hDC, TRANSPARENT);
    SetTextColor(d.hDC, TEXT);
    DrawTextW(d.hDC, text, -1, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
}

// 窓の関数の初めに呼ぶ。扱ったら true (返す値は out)
inline bool message(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& out) {
    if (!on(h)) return false;
    const HDC dc = reinterpret_cast<HDC>(w);
    switch (m) {
        case WM_ERASEBKGND: {
            RECT r = {};
            GetClientRect(h, &r);
            SetDCBrushColor(dc, BG);
            FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            out = 1;
            return true;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT: {
            const COLORREF bg = m == WM_CTLCOLOREDIT ? CTRL : BG;
            SetTextColor(dc, TEXT);
            SetBkColor(dc, bg);
            SetDCBrushColor(dc, bg);
            out = LRESULT(GetStockObject(DC_BRUSH));
            return true;
        }
        case WM_DRAWITEM:
            draw_button(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
            out = TRUE;
            return true;
        case WM_NCDESTROY:
            RemovePropW(h, L"shunti_dark");
            return false;
    }
    return false;
}

}  // namespace dark_edit
}  // namespace win
}  // namespace shunti
