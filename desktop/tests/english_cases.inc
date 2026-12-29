// 英語の予測 (Git → GitHub) の試験。core_test.cpp の main の中に入れる (conv・keys・expect・failures・work を使う)
{
    std::error_code ec;
    fs::remove(work / "learned_en.json", ec);
    fs::remove(work / "userdict_en.json", ec);
    Learning el(work / "learned_en.json");
    UserDict ed(work / "userdict_en.json");
    std::string table;
    {
        std::ifstream f(fs::path(__FILE__).parent_path() / ".." / "data" / "english_words.tsv", std::ios::binary);
        table.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    EnglishWords words;
    words.attach(table.data(), table.size());
    auto ok = [&](const std::string& name, bool good) {
        printf("%s english: %s\n", good ? "ok  " : "FAIL", name.c_str());
        if (!good) failures++;
    };
    Composer p(&conv, &el, &ed);
    p.set_english(&words);
    auto cands = [&](const char* k) {
        keys(p, k);
        std::vector<u16> v = p.view().cands;
        return v;
    };
    auto at = [](const std::vector<u16>& v, const u16& x) { return int(std::find(v.begin(), v.end(), x) - v.begin()); };
    auto has = [](const std::vector<u16>& v, const u16& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    auto clear = [&] { keys(p, "{esc}{esc}{esc}"); };

    for (bool caps : {false, true}) {   // 「大文字の後は英字のまま」のオフ・オン
        p.options.caps_alpha = caps;
        const std::string c = caps ? " (caps)" : "";
        struct { const char* k; const char16_t* want; } cases[] = {
            {"Git", u"GitHub"}, {"Gith", u"GitHub"}, {"Yout", u"YouTube"}, {"Micros", u"Microsoft"}, {"Java", u"JavaScript"},
            {"DEV", u"Development"}, {"kyouhaGit", u"今日はGitHub"},
        };
        for (auto& x : cases) {
            const auto v = cands(x.k);
            ok(x.k + c, at(v, x.want) == 1);   // 1 位は変えず、そのすぐ後ろ
            keys(p, "{tab}");
            expect((std::string("english: tab ") + x.k + c).c_str(), p.view().text, x.want);
            clear();
        }
    }
    p.options.caps_alpha = false;
    ok("lower case, engine already chose latin", has(cands("git"), u"GitHub")); clear();
    ok("lower case, not romaji", at(cands("andr"), u"Android") == 1); clear();
    ok("lower case, could be romaji: 4th", at(cands("gith"), u"GitHub") == 3);
    keys(p, "{tab}");
    expect("english: tab gith", p.view().text, u"GitHub"); clear();
    ok("two keys are too short", !has(cands("Gi"), u"GitHub")); clear();
    ok("nothing after the whole word", !has(cands("GitHub"), u"GitHubSpot")); clear();
    // 日本語の打ちかけの邪魔をしない: Tab は予測の無いときと同じ (予測が無くても打ったままの英字 (sout) を選ぶときは別)
    {
        Composer q(&conv, &el, &ed);
        bool same = true;
        for (const char* k : {"kak", "dev", "sout", "yorosiku", "kinou", "watasiha", "kaisi"}) {
            keys(p, k); keys(q, k);
            same = same && p.view().cands[0] == q.view().cands[0];
            keys(p, "{tab}"); keys(q, "{tab}");
            if (p.view().text != q.view().text && q.view().text != from_utf8(k)) { printf("     %s: %s / %s\n", k, u8(p.view().text).c_str(), u8(q.view().text).c_str()); same = false; }
            clear(); keys(q, "{esc}{esc}{esc}");
        }
        ok("tab is unchanged for japanese", same);
    }
    ok("romaji words are not offered", !has(cands("kawai"), u"kawaii")); clear();
    // Backspace で戻しても、古い予測が残らない
    keys(p, "Gith{bs}{bs}");
    ok("backspace removes the prediction", !has(p.view().cands, u"GitHub")); clear();
    // オフ
    words.enabled = false;
    ok("off", !has(cands("Git"), u"GitHub")); clear();
    words.enabled = true;
    // 覚える: 表に無い語は 2 回打つと出る。プライベートでは覚えない
    p.options.private_mode = true;
    for (int i = 0; i < 2; i++) { keys(p, "Zqwertor{f10}{enter}"); p.take_commit(); }
    p.options.private_mode = false;
    ok("private mode does not learn", !has(cands("Zqwe"), u"Zqwertor")); clear();
    p.options.caps_alpha = true;
    for (int i = 0; i < 2; i++) { keys(p, "Zqwertor{enter}"); expect("english: typed word", p.take_commit(), u"Zqwertor"); }
    ok("typed words are learned", has(cands("Zqwe"), u"Zqwertor")); clear();
    p.options.caps_alpha = false;
    // よく選ぶ語が先に出る (Git → GitLab)
    ok("GitLab is second", at(cands("Git"), u"GitLab") == 2); clear();
    for (int i = 0; i < 2; i++) { keys(p, "Git{tab}{tab}{enter}"); expect("english: pick", p.take_commit(), u"GitLab"); }
    ok("picked words come first", at(cands("Git"), u"GitLab") == 1); clear();
    // ユーザー辞書の語
    ed.add(u"てすと", u"QuuxBar", "noun", "");
    ok("user dictionary", at(cands("Quu"), u"QuuxBar") == 1); clear();
    // Ctrl+Delete で消した語は、どこまで打っても出さない
    keys(p, "Yout{tab}");
    { KeyEvent ev; ev.key = Key::Delete; ev.ctrl = true; p.press(ev); }
    clear();
    ok("deleted word is gone", !has(cands("You"), u"YouTube")); clear();
}
