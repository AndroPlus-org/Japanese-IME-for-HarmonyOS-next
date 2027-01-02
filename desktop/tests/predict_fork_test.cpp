// このフォークだけの予測と候補の試験 (composer_fork.inc・typed_forms.h・datetime.cpp・flow の何度も打つ文)
// 引数: 辞書, モデル, 作業用のフォルダ
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "../core/composer.h"
#include "../core/datetime.h"
#include "../core/flow.h"
#include "../core/typed_forms.h"

using namespace shunti;
namespace fs = std::filesystem;
static int g_bad = 0, g_all = 0;
static std::string join(const std::vector<u16>& v) {
    std::string s;
    for (size_t i = 0; i < v.size() && i < 15; i++) s += (i ? "/" : "") + to_utf8(v[i]);
    return s;
}
static void yes(const char* n, bool ok, const std::string& got = "") {
    g_all++;
    if (!ok) { g_bad++; printf("FAIL %s: got %s\n", n, got.c_str()); }
}
static void eq(const char* n, const u16& a, const u16& b) { yes(n, a == b, to_utf8(a) + " want " + to_utf8(b)); }
static std::vector<char> slurp(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static int at(const std::vector<u16>& v, const u16& x) {
    auto i = std::find(v.begin(), v.end(), x);
    return i == v.end() ? 999 : int(i - v.begin());
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    static const auto lex = slurp(argv[1]), model = slurp(argv[2]);
    const fs::path dir = fs::path(argv[3]) / "predict_fork";
    fs::remove_all(dir);
    fs::create_directories(dir);
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) return 2;
    conv.set_suggest(true);
    conv.set_latin(true);
    UserDict dict(dir / "dict.json");
    Learning learn(dir / "learned.json");
    SentenceFlow flow;
    flow.load(dir / "flow.tsv");
    std::unique_ptr<Composer> c;
    auto fresh = [&](bool live = false) {
        c = std::make_unique<Composer>(&conv, &learn, &dict);
        c->flow = &flow;
        c->options.live = true;
        c->options.live_display = live;
        c->options.typo_keys = true;
    };
    // _ = 空白, ^ = Enter, > = 右, ほかは打つ字
    auto type = [&](const char* s) {
        for (; *s; s++) {
            KeyEvent e;
            if (*s == '_') e.key = Key::Space;
            else if (*s == '^') e.key = Key::Enter;
            else if (*s == '>') e.key = Key::Right;
            else e.ch = char16_t(*s);
            c->press(e);
            c->flush_live();
        }
    };
    auto fork = [&](const char* s, bool live = false) -> const View& { fresh(live); type(s); return c->view(); };
    auto phrases = [&] {
        u16 r;
        for (auto& sp : c->view().spans) r += (r.empty() ? u"" : u"|") + c->view().text.substr(sp.start, sp.len);
        return r;
    };

    // 書き方だけが違う同じ語で、予測の枠を埋めない
    {
        const View& v = fork("gomennna");
        yes("spelling variants take one slot", (at(v.cands, u"ごめんなさい") < 999) + (at(v.cands, u"御免なさい") < 999) + (at(v.cands, u"ごめん成さい") < 999) == 1, join(v.cands));
    }
    // 日付と時刻
    yes("month after next", at(fork("saraigetu_").cands, u"さらいげつ") < 999 && at(c->view().cands, u"再来月") < 999 && c->view().cands.size() > 4, join(c->view().cands));
    yes("clock forms", at(fork("12:30_").cands, u"12時30分") < 999 && at(c->view().cands, u"12時半") < 999 && at(c->view().cands, u"午後0時30分") < 999, join(c->view().cands));
    fork("12gatu25niti_");
    eq("month and day are one phrase", phrases(), u"12月25日");
    yes("weekday forms follow", c->view().cands.size() > 2 && c->view().cands[1].compare(0, 7, u"12月25日(") == 0, join(c->view().cands));
    fork("12gatu25nitinikaigi_");
    eq("a date in a sentence", phrases(), u"12月25日に|会議");
    // 2 回選んだ日付の形を、次から前に
    for (int i = 0; i < 2; i++) {
        fork("12gatu24niti_");
        const int n = [&] { for (size_t k = 0; k < c->view().cands.size(); k++) if (c->view().cands[k].compare(0, 6, u"12/24(") == 0) return int(k); return 0; }();
        yes("slash form is offered", n > 0, join(c->view().cands));
        for (int k = 0; k < n; k++) type("_");
        type("^");
        c->take_commit();
    }
    yes("the chosen date form comes first among dates", fork("3gatu3niti_").cands.size() > 1 && c->view().cands[1].compare(0, 4, u"3/3(") == 0, join(c->view().cands));
    eq("the zero padded date form is learned apart", date_shape(u"2027/01/02") + u" " + date_shape(u"2027/1/2"), u"0/0/0* 0/0/0");
    // 打ち間違いを直した文
    fork("taifuugakinnduiteiru_");
    eq("a corrected sentence is split", phrases(), u"台風が|気づいている");
    type(">");
    yes("the typed spelling or the other reading stays as a candidate", at(c->view().cands, u"近づいている") < 999, join(c->view().cands));
    yes("a word with a typo is completed", at(fork("arigatpugozaim").cands, u"ありがとうございます") < 999, join(c->view().cands));
    // アドレス
    for (const char* s : {"https://example.com/a", "taro.yamada@example.com"}) {
        const u16 w = from_utf8(s);
        eq("address while typing", fork(s).cands.empty() ? u"" : c->view().cands[0], w);
        type("_");
        eq("address with space", c->view().text, w);
        eq("address in live conversion", fork(s, true).text, w);
        type("^");
        eq("address in live conversion, enter", c->take_commit(), w);
        fork(s, true);
        type("_^");
        eq("address in live conversion, space and enter", c->take_commit(), w);
    }
    yes("words are not addresses", !is_address(u"sakura") && !is_address(u"a@b") && !is_address(u"http"));
    // 式
    size_t cut = 0;
    eq("sum", calc_answer(u"1+1=", cut), u"2");
    eq("order of operations", calc_answer(u"2+3*4=", cut), u"14");
    eq("parentheses", calc_answer(u"(2+3)*4=", cut), u"20");
    eq("decimals", calc_answer(u"10/4=", cut), u"2.5");
    eq("no answer when divided by zero", calc_answer(u"1/0=", cut), u"");
    eq("no answer without an operator", calc_answer(u"5=", cut), u"");
    yes("answer while typing", at(fork("100+200=").cands, u"300") < 3, join(c->view().cands));
    // 英字の読みで登録した語
    dict.add(u"mtg", u"打ち合わせ", "noun", "");
    for (auto& x : {std::pair<const char*, const char16_t*>{"mtgwo_", u"打ち合わせを"}, {"mtgha_", u"打ち合わせは"}, {"mtgga_", u"打ち合わせが"}, {"asitanomtgha_", u"明日の打ち合わせは"}}) {
        fork(x.first);
        eq("registered latin reading in a sentence", c->view().text, x.second);
    }
    eq("latin reading leaves other words alone", fork("sakura_").text, u"桜");
    // 再変換で、ほかの読みも
    {
        fresh();
        const u16 r = c->reading_of(u"一日");
        eq("common reading first", r, u"いちにち");
        c->start_reconvert(r, u"一日");
        const View& v = c->view();
        const int i = at(v.cands, u"一日");
        yes("the other reading is shown", std::any_of(v.cand_notes.begin(), v.cand_notes.end(), [](const u16& n) { return n.find(u"ついたち") != u16::npos; }) && i < 999, join(v.cand_notes));
    }
    // 動詞の活用がつながる候補を先に
    fork("fukuwokiteiru_>");
    yes("verb forms come before nouns", at(c->view().cands, u"来ている") < 4 && at(c->view().cands, u"着ている") < 4, join(c->view().cands));
    // 何度も打つ文。初めはオフ
    {
        const char* whole = "honnjitunogijirokuwookurimasu_^";
        const u16 want = u"本日の議事録を送ります";
        yes("off by default", !Composer::often_sentences);
        for (int i = 0; i < 4; i++) { fork(whole); eq("sentence", c->take_commit(), want); }
        yes("off: nothing is offered", flow.sentence_for(u"ほんじつの", {}).empty());
        Composer::often_sentences = true;
        for (int i = 0; i < 2; i++) { fork(whole); c->take_commit(); }
        yes("twice is not enough", at(fork("honnjituno").cands, want) == 999, join(c->view().cands));
        fork(whole);
        c->take_commit();
        yes("three times", at(fork("honnjituno").cands, want) < 3, join(c->view().cands));
        yes("needs three letters", at(fork("honn").cands, want) == 999, join(c->view().cands));
        fresh();
        c->options.private_mode = true;
        type("honnjituno");
        yes("not offered in a private field", at(c->view().cands, want) == 999, join(c->view().cands));
        for (int i = 0; i < 4; i++) { fresh(); c->options.private_mode = true; type("asitahakaigigaarimasu_^"); c->take_commit(); }
        yes("not counted in a private field", flow.sentence_for(u"あしたは", {}).empty());
        for (int i = 0; i < 3; i++) flow.note_sentence(u"みじかい", u"短い");
        yes("short text is not a sentence", flow.sentence_for(u"みじか", {}).empty());
        for (int i = 0; i < 2100; i++) {
            u16 r = u"てすとのぶん";
            for (int n = i; n; n /= 10) r += char16_t(u'0' + n % 10);
            flow.note_sentence(r, r);
        }
        yes("the most used sentence is kept over the limit", flow.sentence_for(u"ほんじつの", {}) == want);
        flow.clear();
        yes("forgotten with the rest", flow.sentence_for(u"ほんじつの", {}).empty());
        Composer::often_sentences = false;
    }
    printf(g_bad ? "predict_fork_test: %d of %d failed\n" : "predict_fork_test: all ok (%d)\n", g_bad ? g_bad : g_all, g_all);
    return g_bad != 0;
}
