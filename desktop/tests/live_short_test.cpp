// ライブ変換で、短い言葉をかなのままにする設定 (ComposerOptions::live_short) の試験。引数: 辞書, モデル, 作業用のフォルダ
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "../core/composer.h"

using namespace shunti;
static int g_bad = 0, g_all = 0;
static void eq(const char* n, const u16& a, const u16& b) {
    g_all++;
    if (a != b) { g_bad++; printf("FAIL %s: got %s want %s\n", n, to_utf8(a).c_str(), to_utf8(b).c_str()); }
}
static std::vector<char> slurp(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    static const auto lex = slurp(argv[1]), model = slurp(argv[2]);
    const std::filesystem::path dir = argv[3];
    std::filesystem::create_directories(dir);
    std::filesystem::remove(dir / "live_short.json");
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) return 2;
    UserDict dict(dir / "live_short_dict.json");
    Learning learn(dir / "live_short.json");
    for (bool wait : {false, true}) {
        auto fresh = [&](int n) {
            auto c = std::make_unique<Composer>(&conv, &learn, &dict);
            c->options.live = c->options.live_display = true;
            c->options.live_wait = wait;
            c->options.live_commit = false;
            c->options.live_short = n;
            return c;
        };
        auto key = [](Composer& c, Key k) { KeyEvent e; e.key = k; c.press(e); };
        auto type = [&](Composer& c, const char* s) { for (; *s; s++) { KeyEvent e; e.ch = char16_t(*s); c.press(e); } c.flush_live(); };
        auto c = fresh(0);
        type(*c, "tarou");
        eq("off: converted", c->view().text, u"太郎");
        c = fresh(3);
        type(*c, "tarou");
        eq("3 letters stay kana", c->view().text, u"たろう");
        key(*c, Key::Enter);
        eq("enter puts in kana", c->take_commit(), u"たろう");
        for (int i = 0; i < 4; i++) { c = fresh(3); type(*c, "tarou"); key(*c, Key::Enter); c->take_commit(); }
        c = fresh(3);
        type(*c, "tarou");
        key(*c, Key::Space);
        eq("space still converts, kana was not learned", c->view().text, u"太郎");
        c = fresh(3);
        type(*c, "tarou");
        for (const char* s = "ha"; *s; s++) { KeyEvent e; e.ch = char16_t(*s); c->press(e); }
        if (wait) eq("no half-converted text while typing on", c->view().text, u"たろうは");
        c->flush_live();
        eq("longer text is converted", c->view().text, u"太郎は");
        key(*c, Key::Backspace);
        c->flush_live();
        eq("back to kana when short again", c->view().text, u"たろう");
        c = fresh(2);
        type(*c, "hai.");
        eq("punctuation is not counted", c->view().text, u"はい。");
        c = fresh(3);
        c->options.punct_commit = true;
        type(*c, "tarou.");
        eq("commit at punctuation keeps kana", c->take_commit(), u"たろう。");
        c = fresh(3);
        type(*c, "tarou");
        c->finish();
        eq("leaving the field keeps kana", c->take_commit(), u"たろう");
        c = fresh(3);
        c->options.live_display = false;
        c->options.space_literal = true;   // 空白で変換しない設定では効かせない (変換する手段が減るため)
        type(*c, "tarou");
        eq("not with literal space", c->view().text, u"太郎");
    }
    printf(g_bad ? "live_short_test: %d of %d failed\n" : "live_short_test: all ok (%d)\n", g_bad ? g_bad : g_all, g_all);
    return g_bad != 0;
}
