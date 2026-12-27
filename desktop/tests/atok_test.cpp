// ATOK から移る人のための機能の試験: 表記からの読み (再変換)・部分確定・ATOK の単語ファイルの読み込み・バックアップ
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "../core/backup.h"
#include "../core/composer.h"
#include "../core/settings.h"

using namespace shunti;
namespace fs = std::filesystem;

static int failures = 0;
static void check(const char* name, bool ok, const std::string& note = "") {
    printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, note.empty() ? "" : ": ", note.c_str());
    if (!ok) failures++;
}
static std::string read_all(const char* p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
static void type(Composer& c, const char* s) {
    for (; *s; s++) {
        KeyEvent k;
        k.ch = char16_t(*s);
        c.press(k);
    }
}
static void key(Composer& c, Key k, bool shift = false) {
    KeyEvent e;
    e.key = k;
    e.shift = shift;
    c.press(e);
}

static void test_reading(Converter& conv, const fs::path& work) {
    struct Case { const char16_t *text, *want; };
    const Case cases[] = {
        {u"今日は天気がいい", u"きょうはてんきがいい"},
        {u"会議の資料を確認しました", u"かいぎのしりょうをかくにんしました"},
        {u"お世話になっております", u"おせわになっております"},
        {u"東京都千代田区", u"とうきょうとちよだく"},
        {u"人々", u"ひとびと"},
        {u"スマートフォンの設定", u"すまーとふぉんのせってい"},
        {u"資料", u"しりょう"},
        {u"Windowsの更新を確認", u"Windowsのこうしんをかくにん"},
        {u"3月の予定", u"さんがつのよてい"},
        {u"12月25日に発売", u"じゅうにがつ25にちにはつばい"},
        {u"食べられなかった", u"たべられなかった"},
        {u"。", u""},
    };
    UserDict dict(work / "ud_reading.json");
    dict.add(u"しゅんてぃ", u"俊亭", "noun", "");
    Composer c(&conv, nullptr, &dict, work / "unk.json");
    for (auto& x : cases) {
        const auto t0 = std::chrono::steady_clock::now();
        const u16 r = c.reading_of(x.text);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        char b[32];
        snprintf(b, sizeof b, " (%.0f ms)", ms);
        check("reading", r == x.want, to_utf8(x.text) + " -> " + to_utf8(r) + b);
    }
    check("reading user dict", c.reading_of(u"俊亭") == u"しゅんてぃ");
    check("reading ascii only", c.reading_of(u"hello 123").empty());
    check("reading newline", c.reading_of(u"今日\n明日").empty());
    // 読みに戻して変換し、やめたら元の文に戻る
    check("reconvert start", c.start_reconvert(c.reading_of(u"会議の資料"), u"会議の資料") && c.converting(), to_utf8(c.view().text));
    key(c, Key::Escape);
    check("reconvert cancel", c.take_commit() == u"会議の資料" && !c.composing());
}

// 再変換の始まりは元の表記のまま。次の候補で変わり、Enter ならそのまま、Esc でも元に戻る
static void test_original_first(Converter& conv, const fs::path& work) {
    UserDict dict(work / "ud_orig.json");
    Learning learn(work / "learn_orig.json");
    Composer c(&conv, &learn, &dict, work / "unk_orig.json");
    conv.set_typo(true, -1.f);   // 打ち間違いの直しを強めても、元の語が別の語にならない
    for (const char16_t* t : {u"記者", u"帰社", u"史料", u"会議の史料を確認した", u"記者が帰社した", u"Windowsの更新", u"髙橋さん", u"食べられる", u"12月25日に発売"}) {
        const u16 text = t, r = c.reading_of(text);
        const bool started = c.start_reconvert(r, text);
        const View v = c.view();
        check("original first", started && v.text == text && v.cand_open && !v.cands.empty() && v.cand_sel == 0 && text.compare(0, v.cands[0].size(), v.cands[0]) == 0,
              to_utf8(text) + " [" + std::to_string(v.spans.size()) + "] " + to_utf8(v.cands.size() > 1 ? v.cands[1] : u16()) + " " + to_utf8(v.cands.size() > 2 ? v.cands[2] : u16()));
        key(c, Key::Space);
        check("original next", c.view().text != text && c.converting());
        key(c, Key::Escape);
        check("original escape", c.take_commit() == text && !c.composing());
        c.start_reconvert(r, text);
        key(c, Key::Enter);
        check("original enter", c.take_commit() == text && !c.composing());
    }
    check("original kana converts", c.start_reconvert(u"かいぎのしりょう", u"かいぎのしりょう") && c.view().text == u"会議の資料", to_utf8(c.view().text));
    c.cancel();
    conv.set_typo(true);
}

static void test_commit_front(Converter& conv, const fs::path& work) {
    UserDict dict(work / "ud_commit.json");
    Learning learn(work / "learn_commit.json");
    Composer c(&conv, &learn, &dict, work / "unk2.json");
    c.options.cand_tree = true;
    auto start = [&] {
        type(c, "kyouhakaiginosiryouwotukurimasu");
        key(c, Key::Space);
        c.take_commit();
        return c.view().text;
    };
    const u16 all = start();
    const Span f0 = c.view().spans[0];
    const u16 first = all.substr(0, size_t(f0.len));
    const size_t n = c.view().spans.size();
    key(c, Key::CommitSeg);
    u16 got = c.take_commit();
    check("commit front", got == first && c.converting() && c.view().text == all.substr(first.size()) && c.view().spans.size() == n - 1,
          to_utf8(got) + " | " + to_utf8(c.view().text));
    check("commit front focus", c.view().spans[0].kind == SpanKind::Focused && c.view().cand_open && !c.view().cands.empty());
    bool tree_ok = !c.view().tree.empty();
    int re = -1;
    for (auto& t : c.view().tree) for (auto& w : t.main) { tree_ok = tree_ok && w.rs >= 0 && (re < 0 || w.rs == re); re = w.re; }
    check("commit front tree", tree_ok && c.view().tree_rs == c.view().tree[0].main[0].rs);
    // 残りの文節は、今までどおり選べる・全部確定できる
    key(c, Key::Space);
    const u16 rest = c.view().text;
    key(c, Key::Enter);
    check("commit front rest", c.take_commit() == rest && !c.composing());

    // 2 つ目の文節を選んでいれば、そこまでを確定する
    const u16 all2 = start();
    key(c, Key::Right);
    const Span f1 = c.view().spans[1];
    key(c, Key::CommitSeg);
    check("commit to focus", c.take_commit() == all2.substr(0, size_t(f1.start + f1.len)) && c.converting());
    // Esc で残りだけが読みに戻る
    key(c, Key::Escape);
    check("commit front escape", c.composing() && !c.converting() && c.view().typed.find(u"きょう") == u16::npos, to_utf8(c.view().typed));
    c.cancel();

    // 1 つずつ最後まで
    const u16 all3 = start();
    u16 sum;
    for (int i = 0; i < 20 && c.composing(); i++) { key(c, Key::CommitSeg); sum += c.take_commit(); }
    check("commit one by one", sum == all3 && !c.composing(), to_utf8(sum));

    // ↓ に割り当てたとき (shift つき): 候補を選び始めたら次の候補、そうでなければ部分確定
    start();
    key(c, Key::Down);
    const int sel = c.view().cand_sel;
    key(c, Key::CommitSeg, true);
    check("down browses", c.take_commit().empty() && c.view().cand_sel == sel + 1);
    key(c, Key::Right);
    key(c, Key::CommitSeg, true);
    check("down commits", !c.take_commit().empty() && c.converting());
    c.cancel();

    // 再変換の途中で一部を確定したら、Esc で元の文は戻さない (確定した分と二重になる)
    c.start_reconvert(u"きょうはかいぎです", u"今日は会議です");
    key(c, Key::CommitSeg);
    const u16 part = c.take_commit();
    key(c, Key::Escape);
    check("commit front in reconvert", !part.empty() && c.take_commit().empty() && c.composing());
    c.cancel();
}

static void test_import(const fs::path& work) {
    UserDict d(work / "ud_import.json");
    auto r = d.import_text(u"!!ATOK_TANGO_TEXT_HEADER_1\r\n"
                           u"ほしぐま\t星熊\t固有人姓\r\nゆうぎ\t勇儀\t固有人名\r\nたまも\t玉藻\t固有人他*\r\n"
                           u"ぐぐる\tググる\tラ行五段\r\nばずる\tバズる\tラ行五段*\r\nえが\t描\tカ行五段\r\nたべる\t食べる\t一段動詞\r\n"
                           u"えもい\tエモい\t形容詞\r\nかわい\t可愛\t形容詞\r\nしんちょく\t進捗\t名詞サ変\r\nあいする\t愛する\tサ変動詞\r\n"
                           u"きゅうと\t京都\t固有地名\r\nじゃすと\tジャスト\t固有組織\r\nすまほ\tスマホ\t固有商品\r\nしずか\t静か\t形容動詞\r\n"
                           u"おつかれ\tお疲れ\t独立語\r\n");
    struct Want { const char16_t *r, *w; const char *pos, *group; };
    const Want want[] = {
        {u"ほしぐま", u"星熊", "person", ""}, {u"ゆうぎ", u"勇儀", "person", ""}, {u"たまも", u"玉藻", "person", ""},
        {u"ぐぐる", u"ググる", "verb", "godan"}, {u"ばずる", u"バズる", "verb", "godan"}, {u"えがく", u"描く", "verb", "godan"},
        {u"たべる", u"食べる", "verb", "ichidan"}, {u"えもい", u"エモい", "adjective", ""}, {u"かわいい", u"可愛い", "adjective", ""},
        {u"しんちょく", u"進捗", "noun", ""}, {u"あい", u"愛", "noun", ""}, {u"きゅうと", u"京都", "place", ""},
        {u"じゃすと", u"ジャスト", "org", ""}, {u"すまほ", u"スマホ", "org", ""}, {u"しずか", u"静か", "noun", ""}, {u"おつかれ", u"お疲れ", "noun", ""},
    };
    check("atok import count", r.first == int(std::size(want)) && r.second.empty(), std::to_string(r.first) + (r.second.empty() ? "" : " " + r.second[0]));
    for (size_t i = 0; i < std::size(want) && i < d.entries().size(); i++) {
        const auto& e = d.entries()[i];
        check("atok import", e.reading == want[i].r && e.word == want[i].w && e.pos == want[i].pos && e.group == want[i].group,
              to_utf8(e.reading) + " " + to_utf8(e.word) + " " + e.pos + " " + e.group);
    }
    // ATOK の見出しが無いファイルでは、語尾を足さない (形の合わない行は今までどおり断る)
    UserDict m(work / "ud_import2.json");
    auto r2 = m.import_text(u"!Microsoft IME Dictionary Tool\r\nだめ\t駄目\t動詞\r\nつかう\t使う\t動詞ワ行五段\r\n");
    check("other import unchanged", r2.first == 1 && r2.second.size() == 1 && m.entries()[0].pos == "verb");
}

static void test_backup(const fs::path& work) {
    auto put = [](const fs::path& p, const std::string& s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; };
    auto get = [](const fs::path& p) { std::string s; read_file(p, s); return s; };
    const fs::path a = work / "pc_a", b = work / "pc_b";
    fs::create_directories(a);
    fs::create_directories(b);
    {
        UserDict d(a / "userdict.json");
        d.add(u"しゅんてぃ", u"俊亭", "noun", "");
        Learning l(a / "learned.json");
        l.record(u"しりょう", u"史料");
        Settings s;
        s.keymap = "atok";
        save_settings(a / "settings.json", s);
        put(a / "userdict.d" / fs::u8path(u8"仕事.json"), "[]");
        put(a / "layout_mine.tsv", "x");
        put(a / "ai_learn_12ab.bin", std::string("\0\1\2", 3));
        put(a / "clips.json", "秘密");
        put(a / "note.txt", "x");
    }
    int n = 0;
    const std::string bk = make_backup(a, &n);
    // 学習の控え (recent_learn.tsv)・クリップボードの履歴・関係の無いファイルは入れない
    check("backup files", n == 6 && bk.find("clips.json") == std::string::npos && bk.find("recent_learn") == std::string::npos && bk.find("note.txt") == std::string::npos,
          std::to_string(n));
    // 戻す先: 別の辞書と学習があり、開いたままの物 (IME) が読み直す
    UserDict db(b / "userdict.json");
    db.add(u"けす", u"消す語", "noun", "");
    Learning lb(b / "learned.json");
    lb.record(u"かいぎ", u"懐疑");
    StyleLog sb(b / "style.json");
    sb.record(u"事", {1.f, 0.f});
    put(b / "romaji.tsv", "a\tb");
    put(b / "recent_learn.tsv", "1\tL\tかいぎ\t懐疑\t0\t0\n2\tC\tあ\t亜\t\n");
    check("restore", restore_backup(b, bk, &n) == RestoreError::None && n == 6);
    db.refresh();
    check("restore dict", db.entries().size() == 1 && db.entries()[0].word == u"俊亭");
    check("restore learned", !lb.counts(u"しりょう").empty() && lb.counts(u"かいぎ").empty());
    check("restore clears missing", sb.counts().empty() && !fs::exists(b / "romaji.tsv"));
    Settings s;
    load_settings(b / "settings.json", s);
    check("restore settings", s.keymap == "atok" && get(b / "userdict.d" / fs::u8path(u8"仕事.json")) == "[]" && get(b / "ai_learn_12ab.bin").size() == 3);
    check("restore keeps own log only", get(b / "recent_learn.tsv") == "2\tC\tあ\t亜\t\n");
    // 戻す前の状態に、もう一度戻せる
    check("undo restore", restore_backup(b, get(b / BACKUP_BEFORE)) == RestoreError::None);
    db.refresh();
    check("undo restore dict", db.entries().size() == 1 && db.entries()[0].word == u"消す語" && !lb.counts(u"かいぎ").empty() && get(b / "romaji.tsv") == "a\tb" &&
                                   !fs::exists(b / "layout_mine.tsv"));
    // 壊れた・別のファイルでは何も変えない
    std::string bad = bk;
    bad[bad.size() / 2] ^= 1;
    check("broken backup", restore_backup(b, bad) == RestoreError::Broken && restore_backup(b, bk.substr(0, bk.size() - 3)) == RestoreError::Broken &&
                               restore_backup(b, "PK\3\4") == RestoreError::NotBackup && restore_backup(b, "") == RestoreError::NotBackup);
    db.refresh();
    check("broken backup changes nothing", db.entries()[0].word == u"消す語");
    // 設定のフォルダの外へ書かせる名前は受け付けない
    std::string evil = "SHUNTI-BACKUP-1\n";
    auto le = [&](uint64_t v, int k) { for (int i = 0; i < k; i++) evil.push_back(char(v >> (8 * i))); };
    for (const std::string name : {"../evil.json", "userdict.d/../../evil.json", "userdict.d\\..\\evil.json", "layout_../x.tsv", "C:evil.json"}) { le(name.size(), 4); evil += name; le(1, 8); evil += "x"; }
    uint64_t h = 1469598103934665603ULL;
    for (char c : evil) { h ^= uint8_t(c); h *= 1099511628211ULL; }
    le(h, 8);
    check("evil names", restore_backup(b, evil) == RestoreError::Broken && !fs::exists(work / "evil.json"));
}

int main(int argc, char** argv) {
    if (argc < 4) { printf("usage: atok_test <lex> <model> <workdir>\n"); return 2; }
    const fs::path work = argv[3];
    fs::remove_all(work);
    fs::create_directories(work);
    const std::string lex = read_all(argv[1]), model = read_all(argv[2]);
    Converter conv;
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) { printf("FAIL open\n"); return 1; }
    conv.set_suggest(true);
    test_import(work);
    test_backup(work);
    test_reading(conv, work);
    test_original_first(conv, work);
    test_commit_front(conv, work);
    printf(failures ? "\n%d FAILED\n" : "\nall ok\n", failures);
    return failures ? 1 : 0;
}
