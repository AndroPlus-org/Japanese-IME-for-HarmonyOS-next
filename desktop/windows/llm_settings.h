// 設定の画面: 「大きな AI で選び直す」の窓 (フォークだけの機能)。settings_app.cpp の無名の名前空間の中に取り込む。
// モデルは、ここで「受け取る」を押したときだけ Hugging Face から受け取る。途中で止めても、次は続きから受け取る。
enum { ID_LLM = 185 };   // メインの窓のボタン
enum { LM_ON = 980, LM_NOTE, LM_MODEL, LM_STATE, LM_BAR, LM_GET, LM_DEL };
constexpr UINT LM_MSG = WM_APP + 40;   // wParam: 0 = 進み (lParam = 千分率)、1 = 終わり (lParam = 文言の番号。0 なら成功)
HWND g_lm = nullptr;

std::shared_ptr<LmJob> g_lm_job;

void lm_show() {
    if (!g_lm) return;
    const bool has = llm_model::ready(), busy = g_lm_job != nullptr;
    EnableWindow(GetDlgItem(g_lm, LM_ON), has);
    SendDlgItemMessageW(g_lm, LM_ON, BM_SETCHECK, g_s.llm && has ? BST_CHECKED : BST_UNCHECKED, 0);
    SetDlgItemTextW(g_lm, LM_GET, T(busy ? 9113 : 9112));
    ShowWindow(GetDlgItem(g_lm, LM_GET), has ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(g_lm, LM_DEL), has ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(g_lm, LM_BAR), busy ? SW_SHOW : SW_HIDE);
    if (busy) return;
    std::wstring t = T(has ? 9116 : 9115);
    if (has && g_s.llm) {   // 常駐が書いた、動かしている物と速さ
        std::string st, dev, ms;
        std::ifstream f(llm_model::status_file(), std::ios::binary);
        std::getline(f, st); std::getline(f, dev); std::getline(f, ms);
        if (st == "ok") t = W8(dev) + T(9117) + W8(ms) + T(9118);
        else if (st == "fail") t = T(9123);
        else t = T(9124);
    }
    if (dlg_text(g_lm, LM_STATE) != t) SetDlgItemTextW(g_lm, LM_STATE, t.c_str());
}

void lm_set(bool on) {
    std::error_code ec;
    std::filesystem::remove(llm_model::status_file(), ec);   // 次に動いたときに書かれる
    g_s.llm = on;
    keep_private();
    if (!save_settings(g_dir / L"settings.json", g_s)) MessageBoxW(g_lm, T(12), T(9106), MB_ICONWARNING);
    lm_show();
}

void lm_get() {
    if (g_lm_job) { g_lm_job->stop = true; return; }
    auto job = std::make_shared<LmJob>();
    job->wnd = g_lm;
    g_lm_job = job;
    SetDlgItemTextW(g_lm, LM_STATE, T(9114));
    SendDlgItemMessageW(g_lm, LM_BAR, PBM_SETPOS, 0, 0);
    lm_show();
    std::thread([job] {
        int last = -1;
        const int e = lm_download(*job, [&](unsigned long long n) {
            const int p = int(n * 1000 / llm_model::SIZE);
            if (p != last) PostMessageW(job->wnd, LM_MSG, 0, last = p);
        });
        PostMessageW(job->wnd, LM_MSG, 1, e);
    }).detach();
}

LRESULT CALLBACK lm_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_ACTIVATE && LOWORD(w) != WA_INACTIVE) { load_settings(g_dir / L"settings.json", g_s); lm_show(); }
    if (m == WM_TIMER) { lm_show(); return 0; }
    if (m == LM_MSG && g_lm_job) {
        if (w == 0) {
            SendDlgItemMessageW(h, LM_BAR, PBM_SETPOS, WPARAM(l), 0);
            const int mb = int(llm_model::SIZE / 1000 * (unsigned long long)l >> 20);
            SetDlgItemTextW(h, LM_STATE, (std::wstring(T(9114)) + L"  " + std::to_wstring(mb) + L" / " + std::to_wstring(llm_model::SIZE >> 20) + L" MB").c_str());
            return 0;
        }
        g_lm_job.reset();
        if (l == 0) lm_set(true);   // 受け取ったらすぐ使う (そのために受け取っている)
        lm_show();
        if (int(l) > 0) MessageBoxW(h, T(int(l)), T(9106), MB_ICONWARNING);
        return 0;
    }
    if (m == WM_COMMAND) {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == IDCANCEL) DestroyWindow(h);
        else if (id == LM_ON && code == BN_CLICKED) lm_set(SendDlgItemMessageW(h, LM_ON, BM_GETCHECK, 0, 0) == BST_CHECKED);
        else if (id == LM_GET && code == BN_CLICKED) lm_get();
        else if (id == LM_DEL && code == BN_CLICKED && MessageBoxW(h, T(9125), T(9106), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) == IDOK) {
            lm_set(false);
            HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
            std::error_code ec;
            for (int i = 0; i < 30; i++) {   // 常駐が次に変換するまでは、モデルを開いたままのことがある
                std::filesystem::remove(llm_model::file(), ec);
                if (!ec) break;
                Sleep(100);
            }
            SetCursor(old);
            if (ec) MessageBoxW(h, T(9126), T(9106), MB_ICONWARNING);
            lm_show();
        }
        return 0;
    }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) {
        if (g_lm_job) g_lm_job->stop = true;   // 受け取った分は残り、次は続きから
        g_lm_job.reset();
        KillTimer(h, 1);
        g_lm = nullptr;
        EnableWindow(g_wnd, TRUE);
        SetForegroundWindow(g_wnd);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void open_llm() {
    if (g_lm) { SetForegroundWindow(g_lm); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = lm_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"ShuntiImeLlm";
        RegisterClassExW(&wc);
        INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_PROGRESS_CLASS};
        InitCommonControlsEx(&icc);
        reg = true;
    }
    RECT r = {0, 0, S(520), S(286)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
    g_lm = CreateWindowExW(0, L"ShuntiImeLlm", T(9106), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_lm) return;
    HWND keep = g_wnd;
    g_wnd = g_lm;
    g_loading = true;
    make(L"BUTTON", T(9108), BS_AUTOCHECKBOX | WS_TABSTOP, 14, 12, 490, 22, LM_ON);
    make(L"STATIC", T(9109), SS_NOPREFIX, 14, 40, 492, 76, LM_NOTE);
    make(L"STATIC", T(9110), SS_NOPREFIX, 14, 122, 492, 58, LM_MODEL);
    make(L"STATIC", L"", SS_NOPREFIX, 14, 188, 492, 20, LM_STATE);
    HWND bar = make(PROGRESS_CLASSW, L"", 0, 14, 212, 492, 14, LM_BAR);
    SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
    make(L"BUTTON", T(9112), BS_PUSHBUTTON | WS_TABSTOP, 14, 246, 190, 25, LM_GET);
    make(L"BUTTON", T(9111), BS_PUSHBUTTON | WS_TABSTOP, 14, 246, 130, 25, LM_DEL);
    make(L"BUTTON", T(71), BS_PUSHBUTTON | WS_TABSTOP, 420, 246, 86, 25, IDCANCEL);
    g_wnd = keep;
    g_loading = false;
    lm_show();
    apply_window_theme(g_lm);
    SetTimer(g_lm, 1, 1000, nullptr);   // 常駐が書く、動かしている物と速さを映す
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_lm, SW_SHOW);
    SetFocus(GetDlgItem(g_lm, llm_model::ready() ? LM_ON : LM_GET));
}
