// 確認や知らせの窓 (MessageBoxW) を、ダークモードの色にする (フォークだけの機能)。
// MessageBoxW には色を決める方法が無いので、出てくる所を見張って、その窓の塗り方だけを替える。呼ぶ側は今まで通り MessageBoxW を呼ぶ
#pragma once
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "uxtheme.lib")

#include <algorithm>

#include "dark_mode.h"

namespace shunti {
namespace win {

struct BoxColors {
    bool on = false;       // false なら何もしない (Windows の標準の見た目)
    bool native = true;    // ボタンに Windows のダークの見た目を使う
    COLORREF bg = RGB(32, 32, 32), foot = RGB(45, 45, 45), text = RGB(255, 255, 255);   // 本文の地・ボタンの並ぶ所の地・字
};

namespace dark_box {

inline BoxColors (*colors)() = nullptr;
inline void (*other)(HWND) = nullptr;   // MessageBoxW のほかの、Windows が出す窓 (色やフォントを選ぶ窓) が出たとき
struct Look { BoxColors c; HBRUSH bg, foot; };

// ボタンの並ぶ所の上の端。ボタンの上下に同じだけ空ける
inline int foot_top(HWND h) {
    RECT rc = {};
    GetClientRect(h, &rc);
    int top = rc.bottom, bottom = 0;
    for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        wchar_t cls[16] = {};
        GetClassNameW(c, cls, 16);
        if (lstrcmpiW(cls, L"Button") != 0) continue;
        RECT r = {};
        GetWindowRect(c, &r);
        MapWindowPoints(nullptr, h, reinterpret_cast<POINT*>(&r), 2);
        top = std::min<int>(top, r.top);
        bottom = std::max<int>(bottom, r.bottom);
    }
    return bottom ? std::max<int>(0, top - (rc.bottom - bottom)) : int(rc.bottom);
}

inline LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    Look* k = reinterpret_cast<Look*>(ref);
    switch (m) {
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            SetTextColor(HDC(w), k->c.text);
            SetBkColor(HDC(w), m == WM_CTLCOLORBTN ? k->c.foot : k->c.bg);
            return LRESULT(m == WM_CTLCOLORBTN ? k->foot : k->bg);
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {   // 標準の描き方は、ボタンの並ぶ所を明るい色で塗る
            PAINTSTRUCT ps;
            const HDC dc = BeginPaint(h, &ps);
            RECT r = {};
            GetClientRect(h, &r);
            RECT f = r;
            r.bottom = f.top = foot_top(h);
            FillRect(dc, &r, k->bg);
            FillRect(dc, &f, k->foot);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_NCDESTROY: {
            RemoveWindowSubclass(h, proc, id);
            const LRESULT r = DefSubclassProc(h, m, w, l);
            DeleteObject(k->bg);
            DeleteObject(k->foot);
            delete k;
            return r;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

// MessageBoxW の窓か。本文の番号 (0xFFFF) があり、部品はボタンと字・絵だけ (ファイルを選ぶ窓などと分ける)
inline bool is_dialog(HWND h) {
    wchar_t cls[16] = {};
    GetClassNameW(h, cls, 16);
    return lstrcmpW(cls, L"#32770") == 0;
}
inline bool is_box(HWND h) {
    wchar_t cls[16] = {};
    if (!GetDlgItem(h, 0xFFFF)) return false;
    for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        GetClassNameW(c, cls, 16);
        if (lstrcmpiW(cls, L"Button") != 0 && lstrcmpiW(cls, L"Static") != 0) return false;
    }
    return true;
}

inline LRESULT CALLBACK watch(int code, WPARAM w, LPARAM l) {
    const HWND h = HWND(w);
    DWORD_PTR have = 0;
    if (code == HCBT_ACTIVATE && colors && is_dialog(h) && !GetWindowSubclass(h, proc, 1, &have)) {
        const BoxColors c = colors();
        if (c.on && !is_box(h)) {
            if (other) other(h);
        } else if (c.on) {
            SetWindowSubclass(h, proc, 1, DWORD_PTR(new Look{c, CreateSolidBrush(c.bg), CreateSolidBrush(c.foot)}));
            set_dark_caption(h, c.native);
            for (HWND b = GetWindow(h, GW_CHILD); b && c.native; b = GetWindow(b, GW_HWNDNEXT)) SetWindowTheme(b, L"DarkMode_Explorer", nullptr);
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}

}  // namespace dark_box

// このスレッドの MessageBoxW を見張り始める (1 度だけ呼ぶ)。色は、窓が出るたびに colors に聞く
inline void dark_message_boxes(BoxColors (*colors)(), void (*other)(HWND) = nullptr) {
    dark_box::colors = colors;
    dark_box::other = other;
    SetWindowsHookExW(WH_CBT, dark_box::watch, nullptr, GetCurrentThreadId());
}

}  // namespace win
}  // namespace shunti
