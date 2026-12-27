// 推敲 (core/polish.cpp) と右 Ctrl の長押し (core/shortcut.h)、設定の読み書きの試験。引数: 作業用のフォルダ
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "../core/json.h"
#include "../core/polish.h"
#include "../core/settings.h"
#include "../core/shortcut.h"

using namespace shunti;
using namespace shunti::polish;

static int g_bad = 0;
static void ok(const char* name, bool v) {
    if (!v) { g_bad++; printf("FAIL %s\n", name); }
}

// before を after にする置き換えを順に行って after になるか。段落ごとなら置き換えの数も見る
static void plan(const char* name, const u16& a, const u16& b, int want_edits, bool want_ok = true) {
    std::vector<Edit> es;
    const bool r = plan_edits(a, b, es);
    if (r != want_ok) { g_bad++; printf("FAIL %s: plan %d\n", name, int(r)); return; }
    if (!r) return;
    u16 d = a;
    for (auto& e : es) {
        if (e.len == 0 || e.text.empty()) { g_bad++; printf("FAIL %s: empty edit\n", name); }
        d = apply_edit(d, e);
    }
    if (d != b) { g_bad++; printf("FAIL %s: got %s\n", name, to_utf8(d).c_str()); }
    if (want_edits >= 0 && int(es.size()) != want_edits) { g_bad++; printf("FAIL %s: %d edits\n", name, int(es.size())); }
}

static std::string message(const std::string& stop, const std::string& text) {
    return "{\"id\":\"m\",\"type\":\"message\",\"content\":[{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"x\"},{\"type\":\"text\",\"text\":" +
           json::quote(text) + "}],\"stop_reason\":\"" + stop + "\",\"usage\":{\"output_tokens\":3}}";
}

int main(int argc, char** argv) {
    // ---- 書き換えの計画
    plan("same", u"あいう", u"あいう", 0);
    plan("one word", u"明日の会議わ中止です", u"明日の会議は中止です", 1);
    plan("two lines", u"お疲れさまです\n資料を送りまうs\nよろしく", u"お疲れさまです\n資料を送ります\nよろしく", 1);
    plan("each line", u"aあ\nbい\ncう", u"aか\nbい\ncくけ", 2);
    plan("cr", u"一\r二", u"一つ\r二つ", 2);
    plan("crlf", u"一行\r\n二行", u"一ぎょう\r\n二ぎょう", 2);
    plan("insert keeps non empty", u"会議です", u"会議中です", 1);
    plan("delete keeps non empty", u"会議中です", u"会議です", 1);
    plan("lines added", u"一二", u"一\n二", 1);
    plan("empty line filled", u"一\n\n二", u"一\n三\n二", 1);
    plan("crlf whole", u"一\r\n二", u"一\r\n\r\n二", 1);
    plan("object kept", u"￼さん、確認お願いしまs", u"￼さん、確認お願いします", 1);
    plan("object between", u"前￼後ろ", u"まえ￼うしろ", 2);
    plan("object lost", u"前￼後ろ", u"まえうしろ", -1, false);
    plan("emoji", u"いいね👍", u"いいね👎", 1);
    plan("emoji zwj", u"家族👨‍👩‍👧だ", u"家族👨‍👩‍👦だ", 1);
    {
        std::vector<Edit> es;
        plan_edits(u"👍", u"👎", es);   // 前半のサロゲートが同じ
        ok("surrogate whole", es.size() == 1 && es[0].start == 0 && es[0].len == 2 && es[0].text.size() == 2);
        plan_edits(u"か\u3099x", u"か\u309Ax", es);
        ok("combining whole", es.size() == 1 && es[0].start == 0 && es[0].text == u"か\u309A");
    }
    {
        const Edit e{2, 3, u"wxyz"};
        ok("caret before", map_caret(1, e) == 1 && map_caret(2, e) == 2);
        ok("caret after", map_caret(5, e) == 6 && map_caret(9, e) == 10);
    }
    {
        size_t s = 0, n = 9;
        trim_range(u"\n 本文　\n\n。", s, n);
        ok("trim", s == 2 && n == 6);
        s = 0; n = 3;
        trim_range(u" \n ", s, n);
        ok("trim blank", n == 0);
    }
    ok("newline", to_lf(u"a\r\nb\rc\nd") == u"a\nb\nc\nd" && from_lf(u"a\nb", u"x\r\ny", u"\n") == u"a\r\nb" &&
                      from_lf(u"a\nb", u"x", u"\r") == u"a\rb" && from_lf(u"a\nb", u"x\ny", u"\r") == u"a\nb");
    ok("locate same", locate(u"xあいy", u"あい", 1) == 1);
    ok("locate moved", locate(u"前に足したxあいy", u"あい", 1) == 6);
    ok("locate twice", locate(u"あい、あい", u"あい", 1) == u16::npos);
    ok("locate gone", locate(u"あう", u"あい", 0) == u16::npos);

    // ---- API
    {
        json::Value v;
        const std::string b = request_body("claude-opus-5-6", "敬語に\"する\"", "本文\n2 行目 \\ \"x\"");
        ok("request json", json::Parser(b).parse(v));
        ok("request model", v.get_str("model") == "claude-opus-5-6" && v.get_str("fallbacks") == "default");
        ok("request instruction", v.get_str("system").find("敬語に\"する\"") != std::string::npos);
        const json::Value* m = v.get("messages");
        ok("request text", m && m->arr.size() == 1 && m->arr[0].get_str("content") == "<text>\n本文\n2 行目 \\ \"x\"\n</text>");
        json::Value h;
        ok("haiku", json::Parser(request_body("claude-haiku-5-5", "", "x")).parse(h) && !h.get("fallbacks"));
        ok("no sampling", !v.get("temperature") && !v.get("thinking"));
    }
    ok("reply", parse_reply(200, message("end_turn", "{\"text\":\"直した文\\r\\n次\"}")).text == "直した文\n次");
    ok("reply draft", parse_reply(200, message("end_turn", "{\"kind\":\"draft\",\"text\":\"ぜひレビューさせてください。\"}")).text == "ぜひレビューさせてください。");
    ok("reply status", parse_reply(200, message("end_turn", "{\"text\":\"a\"}")).status == Status::Ok);
    ok("reply refusal", parse_reply(200, message("refusal", "")).status == Status::Refused);
    ok("reply cut", parse_reply(200, message("max_tokens", "{\"text\":\"直し")).status == Status::BadReply);
    ok("reply schema", parse_reply(200, message("schema_enforcement_failed", "{\"text\":\"a\"}")).status == Status::BadReply);
    ok("reply not json", parse_reply(200, message("end_turn", "直した文")).status == Status::BadReply);
    ok("reply empty", parse_reply(200, message("end_turn", "{\"text\":\"\"}")).status == Status::BadReply);
    ok("reply html", parse_reply(200, "<html>").status == Status::BadReply);
    const std::string err = "{\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid x-api-key\"}}";
    ok("auth", parse_reply(401, err).status == Status::Auth && parse_reply(401, err).detail == "invalid x-api-key");
    ok("limits", parse_reply(429, "{}").status == Status::RateLimit && parse_reply(529, "").status == Status::Busy &&
                     parse_reply(402, "").status == Status::Billing && parse_reply(0, "").status == Status::Network &&
                     parse_reply(404, "").status == Status::BadModel && parse_reply(400, "").status == Status::BadReply);
    ok("retry", retryable(0) && retryable(529) && retryable(429) && !retryable(400) && !retryable(401) && !retryable(200));
    ok("model", valid_model("x") == DEFAULT_MODEL && valid_model("claude-haiku-5-5") == "claude-haiku-5-5");

    // ---- 右 Ctrl の長押し
    auto fired = [](const std::vector<PressDetector::Trigger>& v, uint32_t vk) {
        int n = 0;
        for (auto& t : v) n += t.key.vk == vk && t.kind == PressKind::Long && !t.release;
        return n;
    };
    {
        PressDetector d;
        d.add_binding({SC_VK_CONTROL}, PressKind::Long);
        d.add_binding({SC_VK_RCONTROL}, PressKind::Long);
        d.feed({0xA3, true, 0});
        auto t = d.tick(400);
        ok("rctrl long", fired(t, SC_VK_RCONTROL) == 1 && fired(t, SC_VK_CONTROL) == 0);
        t = d.feed({0xA3, false, 500});
        ok("rctrl release", t.size() == 1 && t[0].release && t[0].key.vk == SC_VK_RCONTROL);
        d.feed({0xA2, true, 1000});
        t = d.tick(1400);
        ok("lctrl long", fired(t, SC_VK_CONTROL) == 1 && fired(t, SC_VK_RCONTROL) == 0);
        d.feed({0xA2, false, 1500});
        d.feed({0xA3, true, 2000});
        d.feed({'C', true, 2100});   // 右 Ctrl+C
        ok("rctrl+c", d.tick(3000).empty());
        d.feed({'C', false, 3000});
        d.feed({0xA3, false, 3000});
        d.feed({0xA3, true, 4000});   // 離した知らせが左右の区別なしで来ても終わる
        d.feed({SC_VK_CONTROL, false, 4100});
        ok("rctrl generic up", d.tick(5000).empty() && !d.has_pending());
    }
    {
        PressDetector d;   // 推敲がオフ: 右 Ctrl も今までどおり Ctrl
        d.add_binding({SC_VK_CONTROL}, PressKind::Long);
        d.feed({0xA3, true, 0});
        ok("rctrl as ctrl", fired(d.tick(400), SC_VK_CONTROL) == 1);
    }

    // ---- 設定
    if (argc > 1) {
        const std::filesystem::path dir(argv[1]);
        std::filesystem::create_directories(dir);
        Settings s;
        ok("off by default", !s.polish && s.polish_model == DEFAULT_MODEL);
        s.polish = true;
        s.polish_model = "claude-haiku-5-5";
        s.polish_instruction = "敬語に\n「です」";
        Settings r;
        ok("settings", save_settings(dir / "settings.json", s) && load_settings(dir / "settings.json", r) && r.polish &&
                           r.polish_model == s.polish_model && r.polish_instruction == s.polish_instruction);
    }
    printf(g_bad ? "polish_test: %d failed\n" : "polish_test: all ok\n", g_bad);
    return g_bad ? 1 : 0;
}
