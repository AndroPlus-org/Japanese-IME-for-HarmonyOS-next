// 分野別の追加辞書の試験 (core/field_words.h・field_feed.h・settings.cpp)。引数: 辞書, モデル, 作業用のフォルダ, 表 (desktop/data/field_words.tsv)
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "../core/composer.h"
#include "../core/settings.h"

using namespace shunti;
namespace fs = std::filesystem;
static int g_bad = 0, g_all = 0;
static void yes(const char* n, bool ok, const std::string& got = "") {
    g_all++;
    if (!ok) { g_bad++; printf("FAIL %s: got %s\n", n, got.c_str()); }
}
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static std::string join(const std::vector<u16>& v) {
    std::string s;
    for (size_t i = 0; i < v.size() && i < 12; i++) s += (i ? "/" : "") + to_utf8(v[i]);
    return s;
}
static int at(const std::vector<u16>& v, const u16& x) {
    auto i = std::find(v.begin(), v.end(), x);
    return i == v.end() ? 999 : int(i - v.begin());
}

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    static const std::string lex = slurp(argv[1]), model = slurp(argv[2]), real = slurp(argv[4]);
    const fs::path dir = fs::path(argv[3]) / "field_words";
    fs::remove_all(dir);
    fs::create_directories(dir);

    // ---- 表の引き方 (小さい表で)
    static const std::string small = "かくまく\t角膜\t1\tn\nかくまくか\t角膜下\t1\tn\nかくまくかいよう\t角膜潰瘍\t1\tn\nかくまくき\t隔膜器\t2\tn\nほし\t保志\t200\tP\n";
    FieldWords w;
    w.attach(small.data(), small.size());
    auto found = [&](const u16& kana, unsigned mask) {
        std::string s;
        w.each_in(kana, mask, [&](const FieldWords::Word& x) { s += x.surface + x.pos + ' '; });
        return s;
    };
    yes("読みの中の語を全部見つける", found(u"このかくまくかいようは", 0x3ff) == "角膜n 角膜下n 角膜潰瘍n ", found(u"このかくまくかいようは", 0x3ff));
    yes("分野で絞る", found(u"かくまくきとほし", 2) == "隔膜器n ", found(u"かくまくきとほし", 2));
    yes("表の最後の行", found(u"ほし", 0x200) == "保志P ", found(u"ほし", 0x200));
    yes("無い読み", found(u"あ", 0x3ff).empty() && found(u"んんん", 0x3ff).empty());
    yes("続きは読みの短い順", join(w.completions(u"かくまく", 0x3ff, 9)) == "角膜下/隔膜器/角膜潰瘍", join(w.completions(u"かくまく", 0x3ff, 9)));
    yes("続きを次のかなで絞る", join(w.completions(u"かくまく", 0x3ff, 9, {u"き", u"く"})) == "隔膜器", join(w.completions(u"かくまく", 0x3ff, 9, {u"き", u"く"})));
    FieldWords none;
    yes("表が無い", !none.ready() && none.completions(u"かくまく", 0x3ff, 9).empty());

    // ---- 設定
    yes("初めは VTuber だけオフ", field_default() == 0x5ff && Settings().field_words == 0x5ff);
    Settings s;
    s.field_words = 0x205;
    { std::ofstream(dir / "settings.json", std::ios::binary) << settings_json(s); }
    Settings back;
    yes("書いて読む", load_settings(dir / "settings.json", back) && back.field_words == 0x205, std::to_string(back.field_words));
    { std::ofstream(dir / "before.json", std::ios::binary) << "{\"version\": 5, \"field_med\": false, \"field_vtuber\": true}"; }
    Settings before;
    load_settings(dir / "before.json", before);
    yes("後から増えた分野は、前の設定のファイルでもオン", before.field_words == 0x7fe, std::to_string(before.field_words));
    { std::ofstream(dir / "old.json", std::ios::binary) << "{\"version\": 5}"; }
    Settings old;
    load_settings(dir / "old.json", old);
    yes("前の設定のファイルなら初めの値", old.field_words == 0x5ff, std::to_string(old.field_words));

    // ---- 変換 (本物の表)
    FieldWords words;
    words.attach(real.data(), real.size());
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) return 2;
    auto cands = [&](const u16& kana) { return conv.convert(u"", kana, 20).cands; };
    const u16 med = u"たいせいかんかくや", med_w = u"体性感覚野", vt = u"またたびりんじ", vt_w = u"木天蓼りんじ";
    yes("入れる前は出ない", at(cands(med), med_w) == 999, join(cands(med)));
    conv.set_fields(&words, field_default());
    yes("医学の語が出る", at(cands(med), med_w) == 0, join(cands(med)));
    yes("文の中でも出る", at(cands(u"たいせいかんかくやをしらべる"), u"体性感覚野を調べる") < 3, join(cands(u"たいせいかんかくやをしらべる")));
    yes("VTuber は初めは出ない", at(cands(vt), vt_w) == 999, join(cands(vt)));
    const u16 who = u"ふじわらとしゆきのうた", who_w = u"藤原敏行の歌";
    yes("有名人の名前が出る", at(cands(who), who_w) < 3, join(cands(who)));
    conv.set_fields(&words, 0x200);
    yes("VTuber をオンにすると出る", at(cands(vt), vt_w) < 3, join(cands(vt)));
    yes("オフにした分野は、すぐに消える", at(cands(med), med_w) == 999, join(cands(med)));
    UserDict::Form f;
    f.reading = u"ぞりちゃん"; f.surface = u"ゾリ茶ん"; f.tmpl_reading = u"ねこ"; f.tmpl_surface = u"猫";
    conv.set_user_words({f});
    yes("ユーザー辞書を入れ直しても残る", at(cands(vt), vt_w) < 3 && at(cands(u"ぞりちゃん"), u"ゾリ茶ん") == 0, join(cands(vt)));
    conv.set_fields(&words, field_default());
    yes("分野を変えても、ユーザー辞書の語は残る", at(cands(u"ぞりちゃん"), u"ゾリ茶ん") == 0 && at(cands(vt), vt_w) == 999, join(cands(vt)));
    yes("モデルを開き直しても出る", conv.open(lex.data(), lex.size(), model.data(), model.size(), 2) && at(cands(med), med_w) == 0, join(cands(med)));
    // 普段の言葉の 1 位は変わらない
    Converter plain;
    plain.set_latin_mid2(true);
    if (!plain.open(lex.data(), lex.size(), model.data(), model.size(), 2)) return 2;
    conv.set_fields(&words, (1u << FIELD_COUNT) - 1);
    for (const char16_t* k : {u"あとででんわします", u"きょうはいいてんきですね", u"かいぎのしりょうをおくります", u"ほしがきれいだ", u"かれのはなしをきいた", u"えきまえのみせでたべた"}) {
        const auto a = plain.convert(u"", k, 5).cands, b = cands(k);
        yes("普段の文", !a.empty() && !b.empty() && a[0] == b[0], to_utf8(a[0]) + " → " + to_utf8(b[0]));
    }

    // ---- 予測
    conv.set_fields(&words, field_default());
    Learning learn(dir / "learned.json");
    UserDict dict(dir / "dict.json");
    Composer c(&conv, &learn, &dict);
    c.options.live = true;
    for (const char* k = "kakumakuhan"; *k; k++) {
        KeyEvent e;
        e.ch = char16_t(*k);
        c.press(e);
        c.flush_live();
    }
    const auto v = c.view().cands;
    yes("打っている途中で続きを出す", at(v, u"角膜反射") >= 3 && at(v, u"角膜反射") < 6, join(v));

    printf("field_words_test: %d / %d\n", g_all - g_bad, g_all);
    return g_bad ? 1 : 0;
}
