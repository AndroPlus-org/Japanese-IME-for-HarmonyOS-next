// 大きな AI のプロセス (shunti_llm.exe) と本物のモデルで、起動・答え・速さ・落ちたときの動きを見る (手で動かす。CI では動かさない)。
// 引数: 辞書, モデル, 作業用のフォルダ, shunti_llm.exe のフォルダ, 大きな AI のモデルのフォルダ
#include <windows.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>

#include "../core/composer.h"
#include "../windows/llm_client.h"
#include "../windows/llm_model.h"

using namespace shunti;
using Clock = std::chrono::steady_clock;
static std::filesystem::path g_bin;
namespace shunti { namespace win { std::filesystem::path module_dir() { return g_bin; } } }
static int g_bad = 0;
static void ok(const char* n, bool b) { printf("%s %s\n", b ? "ok  " : "FAIL", n); g_bad += !b; }
static std::vector<char> slurp(const wchar_t* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static double ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
static DWORD child() {
    PROCESSENTRY32W e{sizeof e};
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    DWORD id = 0;
    for (BOOL b = Process32FirstW(s, &e); b; b = Process32NextW(s, &e)) if (e.th32ParentProcessID == GetCurrentProcessId() && !wcscmp(e.szExeFile, L"shunti_llm.exe")) id = e.th32ProcessID;
    CloseHandle(s);
    return id;
}
static bool settle(Picker* p, int limit) { const auto t = Clock::now(); while (p->busy() && ms(t) < limit) Sleep(5); return !p->busy(); }
static void type(Composer& c, const char* s, int gap) { for (; *s; s++) { KeyEvent e; if (*s == ' ') e.key = Key::Space; else if (*s == '\n') e.key = Key::Enter; else e.ch = char16_t(*s); c.press(e); if (gap) Sleep(DWORD(gap)); } }

int wmain(int argc, wchar_t** argv) {
    if (argc < 6) return 2;
    SetConsoleOutputCP(CP_UTF8);
    g_bin = argv[4];
    win::llm_model::test_dir() = argv[5];
    static const auto lex = slurp(argv[1]), model = slurp(argv[2]);
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) return 2;
    ok("off: no picker", win::llm_client::configure(false) == nullptr);
    Picker* p = win::llm_client::configure(true);
    ok("on", p != nullptr);
    if (!p) return 1;
    conv.set_picker(p);
    auto t = Clock::now();
    float d = 0;
    ok("does not wait while loading", !p->ask(u"冷凍のピザを買った。", u"すぐに回答する", u"すぐに解凍する", Clock::now() + std::chrono::seconds(5), d) && ms(t) < 50);
    Sleep(50);
    ok("loads", settle(p, 60000));
    printf("     first answer after %.0f ms\n", ms(t));
    ok("prefers 解凍", p->ask(u"冷凍のピザを買った。", u"すぐに回答する", u"すぐに解凍する", Clock::now(), d) && d > 1);
    printf("     diff %.2f\n", d);
    ok("prefers 回答", p->ask(u"メールで質問が届いた。", u"すぐに回答する", u"すぐに解凍する", Clock::now() + std::chrono::seconds(2), d) && d < -1);
    printf("     diff %.2f\n", d);
    { std::ifstream f(win::llm_model::status_file()); std::string a, b, c; std::getline(f, a); std::getline(f, b); std::getline(f, c); printf("     status: %s / %s / %s ms\n", a.c_str(), b.c_str(), c.c_str()); ok("status", a == "ok" && !b.empty()); }

    // 本当の打ち方: 1 打 60 ms、手が止まって 200 ms で変換、その後 200 ms ごとに見に行く
    UserDict dict(std::filesystem::path(argv[3]) / "llm_dict.json");
    struct Case { const char16_t* ctx; const char* keys; } cases[] = {
        {u"荷物を倉庫に運んだ。", "bujiniosameta"}, {u"税金の支払いを済ませた。", "bujiniosameta"}, {u"冷凍のピザを買った。", "sugunikaitousuru"}, {u"メールで質問が届いた。", "sugunikaitousuru"},
        {u"水族館に行った。", "kawauhatotemokawaikatta"}, {u"猫が二匹いる。", "katteirunekogasaikinnfutottekita"}, {u"新しい上司が来た。", "kaiginoshikaiwotsutomeru"}, {u"会社に就職した。", "raigetsukaratsutomeru"}};
    for (const Case& k : cases) {
        Composer c(&conv, nullptr, &dict);
        c.options.live = c.options.live_display = c.options.live_wait = true;
        c.options.live_commit = false;
        c.set_keep(32);
        c.set_context_provider([&] { return u16(k.ctx); });
        type(c, k.keys, 60);
        Sleep(200);
        c.flush_live();
        const u16 before = c.view().text;
        const auto t0 = Clock::now();
        int polls = 0;
        while (c.live_waiting() && polls < 20) { Sleep(200); c.flush_live(); polls++; }
        const u16 after = c.view().text;
        const double shown = ms(t0);
        // 手を止めずにすぐ空白を押したとき
        Composer q(&conv, nullptr, &dict);
        q.options = c.options;
        q.set_keep(32);
        const u16 other = u16(k.ctx) + u"次の日。";   // 覚えた答えを使わないように、文脈を変える
        q.set_context_provider([&] { return other; });
        type(q, k.keys, 60);
        const auto t1 = Clock::now();
        type(q, " ", 0);
        printf("     %s%s -> %s (%.0f ms after the pause, %d polls) | space at once %s %.0f ms\n", to_utf8(k.ctx).c_str(), to_utf8(before).c_str(), to_utf8(after).c_str(), shown, polls, to_utf8(q.view().text).c_str(), ms(t1));
    }
    // 落ちても、変換は待たずに続き、次の頼みで起き直す
    const DWORD id = child();
    ok("one child", id != 0);
    if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, id)) { TerminateProcess(h, 1); CloseHandle(h); }
    Sleep(300);
    t = Clock::now();
    ok("no answer after a crash", !p->ask(u"", u"花が咲く。", u"鼻が咲く。", Clock::now() + std::chrono::milliseconds(300), d));
    printf("     returned in %.0f ms\n", ms(t));
    t = Clock::now();
    ok("asks return at once while down", !p->ask(u"", u"雨が降る。", u"飴が降る。", Clock::now() + std::chrono::milliseconds(300), d) && ms(t) < 50);
    Sleep(11000);
    bool back = false;
    for (int i = 0; i < 100 && !back; i++) { back = p->ask(u"", u"雨が降る。", u"飴が降る。", Clock::now() + std::chrono::milliseconds(200), d); Sleep(50); }
    ok("comes back", back && d < 0);
    win::llm_client::configure(false);
    Sleep(2500);
    ok("ends when turned off", child() == 0);
    printf(g_bad ? "llm_client_test: %d failed\n" : "llm_client_test: all ok\n", g_bad);
    return g_bad != 0;
}
