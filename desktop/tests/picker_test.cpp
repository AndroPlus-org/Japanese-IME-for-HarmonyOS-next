// 大きな AI の選び直し (core/picker.h) の試験。AI の代わりに、決めた答えを返すものを使う。引数: 辞書, モデル, 作業用のフォルダ
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>

#include "../core/composer.h"

using namespace shunti;
namespace fs = std::filesystem;

static int g_bad = 0, g_all = 0;
static void ok(const char* n, bool b) { g_all++; if (!b) { g_bad++; printf("FAIL %s\n", n); } }
static void eq(const char* n, const u16& a, const u16& b) {
    g_all++;
    if (a != b) { g_bad++; printf("FAIL %s: got %s want %s\n", n, to_utf8(a).c_str(), to_utf8(b).c_str()); }
}
static std::vector<char> slurp(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }

struct Fake : Picker {
    u16 like;             // この語を含む方を自然とする
    float by = 50;
    bool ready = true;    // false = まだ計算している
    bool late = false;    // true = 待てば答えが出る
    int asked = 0, warmed = 0, waited = 0;
    u16 warm_ctx, a_, b_;
    void warm(const u16& c) override { warmed++; warm_ctx = c; }
    bool ask(const u16&, const u16& a, const u16& b, std::chrono::steady_clock::time_point until, float& d) override {
        asked++; a_ = a; b_ = b;
        const bool wait = until > std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        waited += wait;
        if (!ready && !(late && wait)) return false;
        d = b.find(like) != u16::npos ? by : a.find(like) != u16::npos ? -by : 0;
        return true;
    }
    bool busy() override { return !ready; }
};

static void type(Composer& c, const char* s) { for (; *s; s++) { KeyEvent e; if (*s == ' ') e.key = Key::Space; else e.ch = char16_t(*s); c.press(e); } }
static u16 joined(const View& v) { return v.text; }

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    static const auto lex = slurp(argv[1]), model = slurp(argv[2]);
    const fs::path dir = argv[3];
    fs::create_directories(dir);
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) { printf("open failed\n"); return 2; }
    const u16 ctx = u"荷物を倉庫に運んだ。", read = u"ぶじにおさめた";
    const Conversion plain = conv.convert(ctx, read, 20);
    Fake f;
    conv.set_picker(&f);
    conv.convert(ctx, read, 20);
    ok("only inside a scope", f.asked == 0);
    // 1 位でない方 (聞かれた 2 番目) を自然にする
    { Converter::PickScope s(&conv, 0); conv.convert(ctx, read, 20); }
    ok("asked once", f.asked == 1 && f.a_ == plain.cands[0] && f.b_ != f.a_);
    const u16 alt = f.b_;
    f.like = alt;
    Conversion c;
    { Converter::PickScope s(&conv, 0); c = conv.convert(ctx, read, 20); }
    eq("swapped", c.cands[0], alt);
    eq("old top is second", c.cands[1], plain.cands[0]);
    ok("same candidates", c.cands.size() == plain.cands.size());
    u16 r, t, p;
    for (auto& w : c.words) { r += w.reading; t += w.surface; }
    for (auto& w : c.paths[0]) p += w.surface;
    eq("words reading", r, read);
    eq("words surface", t, alt);
    eq("first path", p, alt);
    ok("tree top", !c.tree.empty());
    f.by = 0.001f;   // ほんの少しの差では入れ替えない
    { Converter::PickScope s(&conv, 0); c = conv.convert(ctx, read, 20); }
    eq("small difference", c.cands[0], plain.cands[0]);
    f.by = 50;
    f.ready = false;
    { Converter::PickScope s(&conv, 0); c = conv.convert(ctx, read, 20); }
    eq("not ready", c.cands[0], plain.cands[0]);
    ok("missed", conv.pick_missed());
    f.ready = true;
    { Converter::PickScope s(&conv, 0); const int n = f.asked; conv.convert(u"", u"かき", 20); ok("short word without context", f.asked == n); }

    UserDict dict(dir / "picker_dict.json");
    auto fresh = [&](bool wait) {
        auto c = std::make_unique<Composer>(&conv, nullptr, &dict);
        c->options.live = c->options.live_display = true;
        c->options.live_wait = wait;
        c->options.live_commit = false;
        c->set_context_provider([&] { return ctx; });
        c->set_keep(32);
        return c;
    };
    for (bool wait : {true, false}) {   // 手が止まってから変換・打つたびに変換
        const std::string tag = wait ? " (wait)" : " (each key)";
        auto n = [&](const char* s) { static std::string b; b = s + tag; return b.c_str(); };
        f = Fake();
        f.like = alt;
        f.ready = false;
        auto c = fresh(wait);
        type(*c, "bujini");
        ok(n("warmed with the left text"), f.warmed > 0 && f.warm_ctx == ctx);
        type(*c, "osameta");
        if (wait) ok(n("first flush"), c->flush_live());
        eq(n("shown before the answer"), joined(c->view()), plain.cands[0]);
        ok(n("asks to come back"), c->live_waiting());
        ok(n("still waiting"), c->flush_live() && c->live_waiting());
        f.ready = true;
        ok(n("refreshes"), c->flush_live());
        eq(n("shown after the answer"), joined(c->view()), alt);
        ok(n("nothing left"), !c->live_waiting());
        type(*c, " ");
        eq(n("space keeps it"), joined(c->view()), alt);
        // 答えが出る前に空白
        f.ready = false;
        f.late = true;
        c = fresh(wait);
        type(*c, "bujiniosameta");
        if (wait) c->flush_live();
        type(*c, " ");
        eq(n("space waits"), joined(c->view()), alt);
        ok(n("waited once or twice"), f.waited > 0);
        // 間に合わなければ今までの結果。同じことを 2 度待たない
        f.late = false;
        f.waited = 0;
        c = fresh(wait);
        type(*c, "bujiniosameta");
        if (wait) c->flush_live();
        type(*c, " ");
        eq(n("space without an answer"), joined(c->view()), plain.cands[0]);
        ok(n("waits once"), f.waited == 1);
        // ほかのキーを押したら、一覧を入れ替えない
        f.ready = false;
        c = fresh(wait);
        type(*c, "bujiniosameta");
        if (wait) c->flush_live();
        KeyEvent tab; tab.key = Key::Tab;
        c->press(tab);
        ok(n("stops after another key"), !c->live_waiting());
        // 見に行くのは決まった回数まで
        c = fresh(wait);
        type(*c, "bujiniosameta");
        if (wait) c->flush_live();
        int k = 0;
        while (c->live_waiting() && k < 50) { c->flush_live(); k++; }
        ok(n("gives up"), k > 0 && k < 10);
        // パスワードの欄では聞かない
        f = Fake();
        c = fresh(wait);
        c->options.secure_field = true;
        type(*c, "bujiniosameta ");
        ok(n("not in a password field"), f.asked == 0 && f.warmed == 0);
    }
    conv.set_picker(nullptr);
    printf(g_bad ? "picker_test: %d of %d failed\n" : "picker_test: all ok (%d)\n", g_bad ? g_bad : g_all, g_all);
    return g_bad != 0;
}
