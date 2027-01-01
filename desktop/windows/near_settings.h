// 設定の画面の「近くの駅・市区町村」の項目 (フォークだけの機能)。settings_app.cpp の中に入れる
constexpr UINT NEAR_MSG = WM_APP + 9;   // wParam: 0 = 許可の答え (lParam = 1 なら許可)、1 = 調べ終わった (lParam = new std::wstring*、許可が無ければ nullptr)
bool g_near_asking = false;
void save();

void near_build() {   // make の親は g_page
    toggle(T(9134), ID_NEAR);
    make(L"STATIC", T(9135), SS_CENTERIMAGE, PX + 20, page_y(), 176, 24, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, PC, page_y(), 150, 24, ID_NEARFROM);
    page_y() += 32;
    button(T(9136), ID_NEARASK, PX + 20, 150);
    button(T(9137), ID_NEARSET, PX + 180, 240);
    page_y() += 34;
    make(L"STATIC", L"", SS_NOPREFIX, PX + 20, page_y(), PW - 20, 38, ID_NEARSTAT);
    page_y() += 42;
    hint(T(9138), 4);
}

void near_status(const std::wstring& t) { SetDlgItemTextW(g_page, ID_NEARSTAT, t.c_str()); }

std::string near_table() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::string t;
    read_file(fs::path(exe).parent_path() / L"near_places.tsv", t);
    return t;
}

// 近い駅の名前を「・」でつないだもの
std::wstring near_names(const NearPlaces& p) {
    std::wstring out;
    for (const auto& x : p.stations(3)) out += (out.empty() ? L"" : L"・") + std::wstring(x.begin(), x.end());
    return out.empty() ? T(9142) : T(9139) + out;
}

void near_enable() {
    EnableWindow(GetDlgItem(g_page, ID_NEARFROM), g_s.near_places);
    EnableWindow(GetDlgItem(g_page, ID_NEARASK), g_s.near_places && g_s.near_from.empty() && !g_near_asking);
}

// 手で決めた場所が表にあるかを見せる
void near_check_name() {
    if (!g_s.near_places || g_s.near_from.empty()) { near_status(L""); return; }
    const std::string t = near_table();
    NearPlaces p;
    p.attach(t.data(), t.size());
    double lat = 0, lng = 0;
    if (!p.locate(g_s.near_from, lat, lng)) { near_status(T(9143)); return; }
    p.set_here(lat, lng);
    near_status(near_names(p));
}

void near_show() {   // 設定の値を画面に
    check(ID_NEAR, g_s.near_places);
    const u16 f = from_utf8(g_s.near_from);
    SetDlgItemTextW(g_page, ID_NEARFROM, std::wstring(f.begin(), f.end()).c_str());
    near_enable();
}

void near_read() {   // 画面の値を設定に
    g_s.near_places = checked(ID_NEAR);
    wchar_t b[64] = L"";
    GetDlgItemTextW(g_page, ID_NEARFROM, b, 64);
    std::wstring s = b;
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\u3000')) s.pop_back();
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\u3000')) s.erase(0, 1);
    g_s.near_from = to_utf8(u16(s.begin(), s.end()));
}

// Windows に、位置情報を使ってよいかを聞く (画面のスレッドで呼ぶ決まり)。答えは NEAR_MSG で来る
void near_ask() {
    if (g_near_asking) return;
    g_near_asking = true;
    near_enable();
    near_status(T(9140));
    HWND wnd = g_wnd;
    try { winrt::init_apartment(winrt::apartment_type::single_threaded); } catch (...) {}   // もう別の形で始めてあれば、そのまま使う
    try {
        near_win::geo::Geolocator::RequestAccessAsync().Completed([wnd](auto const& op, auto st) {
            bool ok = false;
            try { ok = st == winrt::Windows::Foundation::AsyncStatus::Completed && op.GetResults() == near_win::geo::GeolocationAccessStatus::Allowed; } catch (...) {}
            PostMessageW(wnd, NEAR_MSG, 0, ok);
        });
    } catch (...) { PostMessageW(wnd, NEAR_MSG, 0, 0); }
}

void near_message(int what, LPARAM l) {
    if (what == 0 && l) {   // 許可された: 調べる
        HWND wnd = g_wnd;
        std::thread([wnd] {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            double lat = 0, lng = 0;
            const auto got = near_win::ask(lat, lng);
            std::wstring* out = nullptr;
            if (got == near_win::Got::Ok) {
                const std::string t = near_table();
                NearPlaces p;
                p.attach(t.data(), t.size());
                p.set_here(lat, lng);
                out = new std::wstring(near_names(p));
            } else if (got == near_win::Got::Failed) out = new std::wstring(T(9144));
            if (!PostMessageW(wnd, NEAR_MSG, 1, LPARAM(out))) delete out;
        }).detach();
        return;
    }
    std::unique_ptr<std::wstring> text(what == 1 ? reinterpret_cast<std::wstring*>(l) : nullptr);
    g_near_asking = false;
    near_enable();
    if (!g_s.near_places || !g_s.near_from.empty()) return;   // 待っている間に変えた
    if (text) near_status(*text);
    else near_status(T(9141));
}

void near_command(int id, int code) {
    if (id == ID_NEAR && code == BN_CLICKED) {
        save();
        near_enable();
        near_check_name();
        if (g_s.near_places && g_s.near_from.empty()) near_ask();
    } else if (id == ID_NEARFROM && code == EN_KILLFOCUS) {
        const std::string was = g_s.near_from;
        save();
        near_enable();
        if (was != g_s.near_from) near_check_name();
    } else if (id == ID_NEARASK && code == BN_CLICKED) near_ask();
    else if (id == ID_NEARSET && code == BN_CLICKED) ShellExecuteW(g_wnd, L"open", L"ms-settings:privacy-location", nullptr, nullptr, SW_SHOWNORMAL);
}
