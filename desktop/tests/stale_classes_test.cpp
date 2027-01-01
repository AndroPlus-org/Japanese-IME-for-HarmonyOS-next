// 更新の前の DLL が残した窓のクラスを消す (stale_classes.h) の試験
#include "../windows/stale_classes.h"

#include <cstdio>

static int g_old = 0, g_new = 0;
static LRESULT CALLBACK old_proc(HWND h, UINT m, WPARAM w, LPARAM l) { g_old++; return DefWindowProcW(h, m, w, l); }
static LRESULT CALLBACK new_proc(HWND h, UINT m, WPARAM w, LPARAM l) { g_new++; return DefWindowProcW(h, m, w, l); }

static bool reg(const wchar_t* name, WNDPROC p) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = p;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    return RegisterClassW(&wc) != 0;
}

int main() {
    int failures = 0;
    auto ok = [&](const char* name, bool good) {
        printf("%s stale classes: %s\n", good ? "ok  " : "FAIL", name);
        if (!good) failures++;
    };
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    bool first = true, blocked = true, again = true;
    for (const wchar_t* n : shunti::win::DLL_WINDOW_CLASSES) first = reg(n, old_proc) && first;
    for (const wchar_t* n : shunti::win::DLL_WINDOW_CLASSES) blocked = !reg(n, new_proc) && blocked;   // 残っていると登録し直せない
    shunti::win::drop_stale_classes(inst);
    for (const wchar_t* n : shunti::win::DLL_WINDOW_CLASSES) again = reg(n, new_proc) && again;
    ok("registered before the update", first);
    ok("the old registration blocks the new one", blocked);
    ok("registered again", again);
    HWND h = CreateWindowExW(0, shunti::win::DLL_WINDOW_CLASSES[0], L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    ok("the new function is called, not the old one", h && g_new > 0 && g_old == 0);
    if (h) DestroyWindow(h);
    return failures != 0;
}
