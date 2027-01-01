// 設定の画面の「このソフトについて」に足す、フォーク元の紹介とリンク (フォークだけの機能)。settings_app.cpp の中に入れる
enum { ID_SPONSOR = 193, ID_SITE, ID_ORIGIN };

void fork_links_build() {
    button(T(9152), ID_SPONSOR, PX, 130);
    button(L"androplus.jp", ID_SITE, PX + 138, 110);
    button(T(9153), ID_ORIGIN, PX + 256, 150);
    page_y() += 38;
    hint(T(9151), 2);
}

void fork_link_open(int id) {
    const wchar_t* url = id == ID_SPONSOR ? L"https://github.com/sponsors/AndroPlus-org"
                         : id == ID_SITE  ? L"https://androplus.jp"
                                          : L"https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next";
    ShellExecuteW(g_wnd, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}
