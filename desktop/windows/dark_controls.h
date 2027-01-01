// 設定の画面の部品のうち、Windows がダークの見た目を用意していないものを、自分の色で描く (フォークだけの機能)。
// settings_app.cpp の無名の名前空間の中に取り込む (色は DARK_～)

bool dark_proc_message(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& out);
void apply_window_theme(HWND h);

// 題のついた囲み。標準の描き方は、白い立体の線になる
LRESULT CALLBACK dark_group_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, dark_group_sub, id);
    if (!g_dark) return DefSubclassProc(h, m, w, l);
    if (m == WM_ERASEBKGND) return 1;   // 中の部品を塗りつぶさない
    if (m == WM_SETTEXT || m == WM_ENABLE) {
        const LRESULT r = DefSubclassProc(h, m, w, l);
        InvalidateRect(h, nullptr, FALSE);
        return r;
    }
    if (m != WM_PAINT) return DefSubclassProc(h, m, w, l);
    PAINTSTRUCT ps;
    const HDC dc = BeginPaint(h, &ps);
    HGDIOBJ of = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)));
    wchar_t text[256] = {};
    GetWindowTextW(h, text, 256);
    RECT r = {}, t = {};
    GetClientRect(h, &r);
    DrawTextW(dc, text, -1, &t, DT_SINGLELINE | DT_CALCRECT);
    RECT top = {r.left, r.top, r.right, r.top + t.bottom};
    FillRect(dc, &top, dark_bg_brush());
    RECT frame = {r.left, r.top + t.bottom / 2, r.right, r.bottom};
    HBRUSH line = CreateSolidBrush(mix_color(DARK_BG, DARK_TEXT, 56));
    FrameRect(dc, &frame, line);
    DeleteObject(line);
    OffsetRect(&t, r.left + S(9), r.top);
    RECT gap = {t.left - S(3), t.top, t.right + S(3), t.bottom};
    if (text[0]) FillRect(dc, &gap, dark_bg_brush());
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, IsWindowEnabled(h) ? DARK_TEXT : DARK_DISABLED);
    DrawTextW(dc, text, -1, &t, DT_SINGLELINE);
    SelectObject(dc, of);
    EndPaint(h, &ps);
    return 0;
}

// 部品の枠 (WM_NCPAINT) を、1 本の線で描く
void dark_border(HWND h) {
    const HDC dc = GetWindowDC(h);
    if (!dc) return;
    RECT r = {}, c = {};
    GetWindowRect(h, &r);
    GetClientRect(h, &c);
    MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&c), 2);
    OffsetRect(&c, -r.left, -r.top);
    OffsetRect(&r, -r.left, -r.top);
    ExcludeClipRect(dc, c.left, c.top, c.right, c.bottom);
    FillRect(dc, &r, dark_ctrl_brush());
    HBRUSH line = CreateSolidBrush(mix_color(DARK_BG, DARK_TEXT, 90));
    FrameRect(dc, &r, line);
    DeleteObject(line);
    ReleaseDC(h, dc);
}

// 見た目の編集の見本: 標準の枠は、明るい白の立体の線になる
LRESULT CALLBACK dark_border_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, dark_border_sub, id);
    if (m != WM_NCPAINT || !g_dark) return DefSubclassProc(h, m, w, l);
    dark_border(h);
    return 0;
}

// キーの入力欄の字 (標準の部品と同じ「Ctrl + K」の形)
std::wstring hotkey_text(HWND h) {
    const WORD hot = WORD(SendMessageW(h, HKM_GETHOTKEY, 0, 0));
    const UINT vk = LOBYTE(hot);
    UINT mods = HIBYTE(hot);
    if (!vk && GetFocus() == h) {   // 修飾キーだけを押している間
        mods = (GetKeyState(VK_CONTROL) < 0 ? HOTKEYF_CONTROL : 0) | (GetKeyState(VK_SHIFT) < 0 ? HOTKEYF_SHIFT : 0) | (GetKeyState(VK_MENU) < 0 ? HOTKEYF_ALT : 0);
    }
    auto name = [](UINT v, bool ext) {
        wchar_t b[64] = {};
        GetKeyNameTextW(LONG(MapVirtualKeyW(v, MAPVK_VK_TO_VSC) << 16 | (ext ? 1u << 24 : 0)), b, 64);
        return std::wstring(b);
    };
    std::wstring s;
    if (mods & HOTKEYF_CONTROL) s += name(VK_CONTROL, false) + L" + ";
    if (mods & HOTKEYF_SHIFT) s += name(VK_SHIFT, false) + L" + ";
    if (mods & HOTKEYF_ALT) s += name(VK_MENU, false) + L" + ";
    if (vk) s += name(vk, (mods & HOTKEYF_EXT) != 0);
    return s.empty() ? T(9154) : s;
}

LRESULT CALLBACK dark_hotkey_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, dark_hotkey_sub, id);
    if (!g_dark) return DefSubclassProc(h, m, w, l);
    switch (m) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            const HDC dc = BeginPaint(h, &ps);
            RECT r = {};
            GetClientRect(h, &r);
            FillRect(dc, &r, dark_ctrl_brush());
            HGDIOBJ of = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, IsWindowEnabled(h) ? DARK_TEXT : DARK_DISABLED);
            const std::wstring s = hotkey_text(h);
            const int x = GetSystemMetrics(SM_CXEDGE), y = GetSystemMetrics(SM_CYEDGE);
            TextOutW(dc, x, y, s.c_str(), int(s.size()));
            SIZE sz = {};
            GetTextExtentPoint32W(dc, s.c_str(), int(s.size()), &sz);
            if (GetFocus() == h) SetCaretPos(x + sz.cx, y);   // 標準の部品は、字を描くときにカーソルも動かす
            SelectObject(dc, of);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_NCPAINT:
            dark_border(h);
            return 0;
    }
    const LRESULT r = DefSubclassProc(h, m, w, l);
    // 標準の部品は、キーを押すたびに WM_PAINT を通さずに白い地で描く
    if (m == HKM_SETHOTKEY || m == WM_KEYDOWN || m == WM_KEYUP || m == WM_SYSKEYDOWN || m == WM_SYSKEYUP || m == WM_CHAR || m == WM_SYSCHAR ||
        m == WM_SETFOCUS || m == WM_KILLFOCUS || m == WM_ENABLE || m == WM_SETFONT || m == WM_LBUTTONDOWN)
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    return r;
}

// 一覧の行の頭のチェック。標準の絵は、ダークでも明るい白の四角なので、今の見た目の絵に替える
void list_checks(HWND lv) {
    if (!(ListView_GetExtendedListViewStyle(lv) & LVS_EX_CHECKBOXES)) return;
    HTHEME th = OpenThemeData(lv, L"Button");
    if (!th) return;
    HDC dc = CreateCompatibleDC(nullptr);
    SIZE sz = {S(13), S(13)};
    GetThemePartSize(th, dc, 3, 1, nullptr, TS_DRAW, &sz);   // BP_CHECKBOX = 3
    const int pad = S(2), cx = sz.cx + pad, cy = sz.cy + pad;
    HIMAGELIST list = ImageList_Create(cx, cy, ILC_COLOR32, 2, 0);
    for (int look : {1, 5}) {   // CBS_UNCHECKEDNORMAL = 1・CBS_CHECKEDNORMAL = 5
        BITMAPINFO bi = {};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB};
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) continue;
        HGDIOBJ ob = SelectObject(dc, bmp);
        RECT box = {pad, pad / 2, pad + sz.cx, pad / 2 + sz.cy};
        DrawThemeBackground(th, dc, 3, look, &box, nullptr);
        SelectObject(dc, ob);
        ImageList_Add(list, bmp, nullptr);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    CloseThemeData(th);
    if (HIMAGELIST old = ListView_SetImageList(lv, list, LVSIL_STATE)) ImageList_Destroy(old);
}

// コンボボックスの開いた一覧は別の窓なので、そのスクロールバーにも見た目を当てる
void combo_list_theme(HWND c, const wchar_t* name) {
    COMBOBOXINFO ci = {sizeof ci};
    if (GetComboBoxInfo(c, &ci) && ci.hwndList) SetWindowTheme(ci.hwndList, name, nullptr);
}

// 部品ごとの追加の手当て。扱ったら true。apply_control_theme から呼ぶ (on = ダークの色で塗る)
bool dark_extra_theme(HWND c, const wchar_t* cls, bool on) {
    if (!lstrcmpiW(cls, L"ShuntiImePage")) {   // 項目を置く窓: 自分のスクロールバー
        SetWindowTheme(c, on ? dm_theme(L"DarkMode_Explorer") : nullptr, nullptr);
        return true;
    }
    if (!lstrcmpiW(cls, L"Edit") && (GetWindowLongPtrW(c, GWL_STYLE) & WS_VSCROLL)) {   // DarkMode_CFD のスクロールバーは明るいまま
        SetWindowTheme(c, on ? dm_theme(L"DarkMode_Explorer") : nullptr, nullptr);
        return true;
    }
    if (!lstrcmpiW(cls, HOTKEY_CLASSW)) {
        if (on) SetWindowSubclass(c, dark_hotkey_sub, 5, 0);
        RedrawWindow(c, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return true;
    }
    if (!lstrcmpiW(cls, L"ShuntiImeThemePreview")) {
        if (on) SetWindowSubclass(c, dark_border_sub, 5, 0);
        RedrawWindow(c, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return true;
    }
    if (!lstrcmpiW(cls, PROGRESS_CLASSW)) {   // Windows の見た目のままだと、残りの部分が明るい
        if (on) SetWindowTheme(c, L"", L"");
        else SetWindowTheme(c, nullptr, nullptr);
        SendMessageW(c, PBM_SETBKCOLOR, 0, on ? LPARAM(mix_color(DARK_BG, DARK_TEXT, 40)) : LPARAM(CLR_DEFAULT));
        SendMessageW(c, PBM_SETBARCOLOR, 0, on ? LPARAM(DARK_SEL_BG) : LPARAM(CLR_DEFAULT));
        return true;
    }
    return false;
}

// 確認や知らせの窓 (dark_msgbox.h) の色
BoxColors box_colors() { return {g_dark, g_native_dark, DARK_BG, mix_color(DARK_BG, DARK_TEXT, 14), DARK_TEXT}; }

// 右クリックのメニューの明暗を、今の色に合わせる
void refresh_menu_look() {
    static bool dark = false;
    if (dark == g_native_dark) return;
    dark = g_native_dark;
    set_menu_look(int(dark ? MenuLook::Dark : MenuLook::Default));
}

// 明るい地に黒い字で描いてある所を、暗い地に白い字へ裏返す
void invert_to_dark(HDC dc, const RECT& r) {
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, 0, 0, DSTINVERT);
    HDC one = CreateCompatibleDC(dc);   // 黒くなった地を、一覧の地の色まで明るくする
    HBITMAP bmp = CreateCompatibleBitmap(dc, r.right - r.left, r.bottom - r.top);
    HGDIOBJ ob = SelectObject(one, bmp);
    RECT all = {0, 0, r.right - r.left, r.bottom - r.top};
    FillRect(one, &all, dark_list_brush());
    BitBlt(dc, r.left, r.top, all.right, all.bottom, one, 0, 0, SRCPAINT);
    SelectObject(one, ob);
    DeleteObject(bmp);
    DeleteDC(one);
}

// フォントを選ぶ窓の一覧の 1 行。Windows が明るい色で描くので、裏で描かせてから裏返して写す
LRESULT dark_font_row(HWND h, WPARAM w, const DRAWITEMSTRUCT& d) {
    const RECT r = d.rcItem;
    HDC mem = CreateCompatibleDC(d.hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d.hDC, std::max<int>(1, r.right - r.left), std::max<int>(1, r.bottom - r.top));
    HGDIOBJ ob = SelectObject(mem, bmp), of = SelectObject(mem, GetCurrentObject(d.hDC, OBJ_FONT));
    SetViewportOrgEx(mem, -r.left, -r.top, nullptr);
    FillRect(mem, &r, GetSysColorBrush(COLOR_WINDOW));
    DRAWITEMSTRUCT back = d;
    back.hDC = mem;
    const LRESULT out = DefSubclassProc(h, WM_DRAWITEM, w, LPARAM(&back));
    if (!(d.itemState & ODS_SELECTED)) invert_to_dark(mem, r);
    BitBlt(d.hDC, r.left, r.top, r.right - r.left, r.bottom - r.top, mem, r.left, r.top, SRCCOPY);
    SelectObject(mem, of);
    SelectObject(mem, ob);
    DeleteObject(bmp);
    DeleteDC(mem);
    return out;
}

// 色を選ぶ窓・フォントを選ぶ窓 (Windows が出す昔からの形の窓)
LRESULT CALLBACK dark_dialog_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, dark_dialog_sub, id);
    LRESULT out = 0;
    if (g_dark && dark_proc_message(h, m, w, l, out)) return out;
    if (m == WM_DRAWITEM && g_native_dark && reinterpret_cast<const DRAWITEMSTRUCT*>(l)->CtlType == ODT_COMBOBOX)
        return dark_font_row(h, w, *reinterpret_cast<const DRAWITEMSTRUCT*>(l));
    const HWND sample = m == WM_PAINT && g_native_dark && GetDlgItem(h, 0x0470) ? GetDlgItem(h, 0x0444) : nullptr;   // フォントの窓 (cmb1) の見本 (stc5)
    if (!sample) return DefSubclassProc(h, m, w, l);
    RECT r = {};
    GetWindowRect(sample, &r);
    MapWindowPoints(nullptr, h, reinterpret_cast<POINT*>(&r), 2);
    InvalidateRect(h, &r, FALSE);   // 見本を全部描かせてから裏返す
    out = DefSubclassProc(h, m, w, l);
    const HDC dc = GetDC(h);
    invert_to_dark(dc, r);
    ReleaseDC(h, dc);
    return out;
}
void dark_dialog(HWND h) {
    DWORD_PTR have = 0;
    if (!g_dark || FindWindowExW(h, nullptr, L"DUIViewWndClassName", nullptr) || GetWindowSubclass(h, dark_dialog_sub, 1, &have)) return;   // ファイルを選ぶ窓は、Windows が暗くする
    SetWindowSubclass(h, dark_dialog_sub, 1, 0);
    apply_window_theme(h);
}
