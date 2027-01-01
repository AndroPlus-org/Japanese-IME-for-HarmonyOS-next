// 日本語モードのまま打つ英単語 (英単語の間の空白・打ったとおりの英単語・先頭だけ大文字の形) と、
// 「・」の行の続き (list_mark.h) の試験。引数: 辞書, モデル, 作業用のフォルダ, 英単語の一覧 (english_words.tsv)
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "../core/composer.h"
#include "../core/english_words.h"
#include "../core/list_mark.h"

using namespace shunti;
static int g_bad = 0, g_all = 0;
static void eq(const char* n, const u16& a, const u16& b) {
    g_all++;
    if (a != b) { g_bad++; printf("FAIL %s: got [%s] want [%s]\n", n, to_utf8(a).c_str(), to_utf8(b).c_str()); }
}
static void yes(const char* n, bool ok) { g_all++; if (!ok) { g_bad++; printf("FAIL %s\n", n); } }
static std::vector<char> slurp(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }

static void list_marks() {
    namespace lm = list_mark;
    eq("line", lm::line(u"買う物\n・りんご", false), u"・りんご");
    eq("first line", lm::line(u"・りんご", true), u"・りんご");
    eq("head of the line is not seen", lm::line(u"・りんご", false), u"");
    eq("other line", lm::line(u"・りんご\nみかん", true), u"");
    eq("mark in the middle", lm::line(u"赤・青", true), u"");
    eq("empty line", lm::line(u"・りんご\n", true), u"");
    size_t n = 9;
    yes("newline", lm::after(u"・りんご", u"買う物\n・りんご\n", n) == lm::After::Put && n == 0);
    yes("crlf", lm::after(u"・りんご", u"・りんご\r\n", n) == lm::After::Put);
    yes("no newline yet", lm::after(u"・りんご", u"・りんご", n) == lm::After::Wait);
    yes("sent", lm::after(u"・りんご", u"", n) == lm::After::Wait);
    yes("the app added its own mark", lm::after(u"・りんご", u"・りんご\n・", n) == lm::After::Wait);
    yes("other text", lm::after(u"・りんご", u"みかん\n", n) == lm::After::Wait);
    yes("only the mark", lm::after(u"・", u"・りんご\n・\n", n) == lm::After::Erase && n == 2);
    yes("only the mark, crlf", lm::after(u"・", u"・りんご\r\n・\r\n", n) == lm::After::Erase && n == 3);
}

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    list_marks();
    static const auto lex = slurp(argv[1]), model = slurp(argv[2]), words = slurp(argv[4]);
    const std::filesystem::path dir = argv[3];
    std::filesystem::create_directories(dir);
    Converter conv;
    conv.set_latin_mid2(true);
    conv.set_suggest(true);
    conv.set_latin(true);
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) return 2;
    EnglishWords english;
    english.attach(words.data(), words.size());
    std::unique_ptr<UserDict> dict;
    std::unique_ptr<Learning> learn;
    std::unique_ptr<Composer> c;
    // _ = 空白、^ = Enter。返すのは、確定した字と、入力中の字
    auto run = [&](const char* s, bool live = true) {
        for (const char* f : {"english_space.json", "english_space_dict.json"}) std::filesystem::remove(dir / f);
        dict = std::make_unique<UserDict>(dir / "english_space_dict.json");
        learn = std::make_unique<Learning>(dir / "english_space.json");
        c = std::make_unique<Composer>(&conv, learn.get(), dict.get());
        c->set_english(&english);
        c->options.live = true;
        c->options.live_display = live;
        c->options.live_commit = false;
        u16 out;
        for (; *s; s++) {
            KeyEvent e;
            if (*s == '_') e.key = Key::Space;
            else if (*s == '^') e.key = Key::Enter;
            else { e.ch = char16_t(*s); e.shift = *s >= 'A' && *s <= 'Z'; }
            c->press(e);
            out += c->take_commit();
        }
        c->flush_live();
        return out + c->view().text;
    };
    auto at = [&](const u16& w) { const auto& v = c->view().cands; return int(std::find(v.begin(), v.end(), w) - v.begin()); };
    eq("capitals", run("Good_Morning^"), u"Good Morning");
    eq("lower case", run("good_morning^"), u"good morning");
    eq("three words", run("good_morning_America^"), u"good morning America");
    eq("a space only between words", run("good_morning_desu^"), u"good morningです");
    eq("japanese after a word", run("iPhone_wokau^"), u"iPhoneを買う");
    eq("japanese after a word, lower case", run("apple_wokau^"), u"appleを買う");
    eq("japanese words keep no space", run("kyou_Good^"), u"今日Good");
    eq("space after a committed word", run("Good^_"), u"Good ");
    eq("wide space after japanese", run("kyou^_"), u"今日　");
    run("good_time");
    eq("english after english is the second", c->view().cands.size() > 1 ? c->view().cands[1] : u16(), u"time");
    Composer::english_space = false;
    eq("off", run("Good_Morning^"), u"GoodMorning");
    eq("off, committed word", run("Good^_"), u"Good　");
    Composer::english_space = true;
    // 打ったとおりの英単語
    eq("an english word in live conversion", run("update"), u"update");
    eq("an english word with space", run("update_", false), u"update");
    eq("two words", run("update_information^"), u"update information");
    run("takes");
    yes("takes is not english while typing", c->view().cands.empty() || c->view().cands[0] != u"takes");
    // 先頭だけ大文字
    run("appude-to");
    yes("capitalized form", at(u"Update") == at(u"update") + 1 && at(u"Update") < int(c->view().cands.size()));
    printf("%s: %d checks, %d failed\n", g_bad ? "NG" : "ok", g_all, g_bad);
    return g_bad ? 1 : 0;
}
