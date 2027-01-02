// 設定の画面の「分野別の追加辞書」の項目 (フォークだけの機能)。settings_app.cpp の中に入れる
enum { ID_FIELD0 = 1850 };   // ここから FIELD_COUNT 個

void field_build() {   // make の親は g_page。2 列に並べる
    section(T(9157));
    const int y = page_y(), rows = (FIELD_COUNT + 1) / 2;
    for (int i = 0; i < FIELD_COUNT; i++) {
        const u16 t = from_utf8(FIELDS[i].name);
        make(L"BUTTON", std::wstring(t.begin(), t.end()).c_str(), BS_AUTOCHECKBOX | WS_TABSTOP, PX + i / rows * (PW / 2), y + i % rows * 28, PW / 2 - 8, 22, ID_FIELD0 + i);
    }
    page_y() = y + rows * 28;
    hint(T(9158), 2);
}

void field_show() {   // 設定の値を画面に
    for (int i = 0; i < FIELD_COUNT; i++) check(ID_FIELD0 + i, g_s.field_words >> i & 1);
}

void field_read() {   // 画面の値を設定に
    g_s.field_words = 0;
    for (int i = 0; i < FIELD_COUNT; i++) g_s.field_words |= unsigned(checked(ID_FIELD0 + i)) << i;
}
