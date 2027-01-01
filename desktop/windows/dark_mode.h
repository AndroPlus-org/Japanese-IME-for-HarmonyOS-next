// ダークモードの共通の部品 (フォークだけの機能): 右クリックなどのメニューと、窓の題の帯を暗くする。
// メニューの暗い見た目には公開された呼び方が無いので、Windows の部品 (uxtheme.dll) の番号で呼ぶ。
// 番号の意味が決まっている Windows 10 1903 (18362) より前と、見つからないときは、何もしない (今まで通りの明るいメニュー)
#pragma once
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "advapi32.lib")

namespace shunti {
namespace win {

enum class MenuLook { Default = 0, Dark = 2 };   // SetPreferredAppMode の値 (ForceDark = 2)

// このプロセスのメニューの見た目を替えて、前の値を返す (替えられなければ -1)
inline int set_menu_look(int look) {
    using SetMode = int(WINAPI*)(int);
    using Flush = void(WINAPI*)();
    static const SetMode set_mode = [] {
        using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW v = {sizeof v};
        const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        const auto version = nt ? reinterpret_cast<Version>(GetProcAddress(nt, "RtlGetVersion")) : nullptr;
        if (!version || version(&v) != 0 || v.dwBuildNumber < 18362) return SetMode(nullptr);
        const HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return ux ? reinterpret_cast<SetMode>(GetProcAddress(ux, MAKEINTRESOURCEA(135))) : SetMode(nullptr);
    }();
    if (!set_mode) return -1;
    const int before = set_mode(look);
    if (const HMODULE ux = GetModuleHandleW(L"uxtheme.dll"))
        if (const auto flush = reinterpret_cast<Flush>(GetProcAddress(ux, MAKEINTRESOURCEA(136)))) flush();   // 作り置きの絵を捨てる
    return before;
}

// メニューを出している間だけ暗くして、終わったら元に戻す (IME はほかのアプリの中で動くので、変えたままにしない)
class DarkMenu {
public:
    explicit DarkMenu(bool dark) : before_(dark ? set_menu_look(int(MenuLook::Dark)) : -1) {}
    ~DarkMenu() { if (before_ >= 0) set_menu_look(before_); }
    DarkMenu(const DarkMenu&) = delete;
    DarkMenu& operator=(const DarkMenu&) = delete;

private:
    int before_;
};

// 窓の題の帯 (DWMWA_USE_IMMERSIVE_DARK_MODE)
inline void set_dark_caption(HWND h, bool dark) {
    const BOOL on = dark;
    DwmSetWindowAttribute(h, 20, &on, sizeof on);
}

// Windows のアプリの明暗
inline bool windows_apps_dark() {
    DWORD v = 1, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                        RRF_RT_REG_DWORD, nullptr, &v, &n) == ERROR_SUCCESS && v == 0;
}

}  // namespace win
}  // namespace shunti
