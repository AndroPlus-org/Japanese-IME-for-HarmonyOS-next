// shunti_llm.exe: 大きな AI で、文の候補の自然さを点にするプロセス (フォークだけの機能。設定でオンにし、モデルを受け取ったときだけ動く)。
// 変換の常駐 (shunti_host.exe) が起動し、標準入力と標準出力でやりとりする (llm_proto.h)。GPU のドライバーの不具合などで落ちても、
// 変換の常駐は今までの変換を続ける。計算には llama.cpp (MIT、third_party\llama) の DLL を使う。llm\ フォルダに置いたものだけを読む。
//   shunti_llm.exe --serve <モデル>             点を付ける
//   shunti_llm.exe --bench <モデル> <TSV> [cpu]  速さを測る (TSV = 印, 文脈, 候補...)
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <fcntl.h>
#include <sstream>
#include <thread>

#include "llm_proto.h"
#include "llm_score.h"

using namespace shunti::llm;
namespace fs = std::filesystem;

namespace {

Api g_api;
decltype(&::ggml_backend_load_all_from_path) g_load_all = nullptr;
decltype(&::ggml_backend_dev_count) g_dev_count = nullptr;
decltype(&::ggml_backend_dev_get) g_dev_get = nullptr;
decltype(&::ggml_backend_dev_type) g_dev_type = nullptr;
decltype(&::ggml_backend_dev_description) g_dev_desc = nullptr;

bool load_runtime() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    const fs::path dir = fs::path(buf).parent_path() / L"llm";
    auto open = [&](const wchar_t* n) { return LoadLibraryExW((dir / n).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32); };
    HMODULE base = open(L"ggml-base.dll"), ggml = open(L"ggml.dll"), lib = open(L"llama.dll");
    if (!base || !ggml || !lib) return false;
    bool ok = true;
#define X(f) ok &= (g_api.f = reinterpret_cast<decltype(&::f)>(GetProcAddress(lib, #f))) != nullptr;
    SHUNTI_LLAMA_FNS(X)
#undef X
    auto get = [&](const char* n) { FARPROC p = GetProcAddress(ggml, n); return p ? p : GetProcAddress(base, n); };
    ok &= (g_load_all = reinterpret_cast<decltype(g_load_all)>(get("ggml_backend_load_all_from_path"))) != nullptr;
    ok &= (g_dev_count = reinterpret_cast<decltype(g_dev_count)>(get("ggml_backend_dev_count"))) != nullptr;
    ok &= (g_dev_get = reinterpret_cast<decltype(g_dev_get)>(get("ggml_backend_dev_get"))) != nullptr;
    ok &= (g_dev_type = reinterpret_cast<decltype(g_dev_type)>(get("ggml_backend_dev_type"))) != nullptr;
    ok &= (g_dev_desc = reinterpret_cast<decltype(g_dev_desc)>(get("ggml_backend_dev_description"))) != nullptr;
    if (!ok) return false;
    g_api.llama_log_set([](ggml_log_level, const char*, void*) {}, nullptr);
    g_load_all(dir.string().c_str());
    g_api.llama_backend_init();
    return true;
}

// 使う GPU: 専用の GPU があればそれ、無ければ内蔵の GPU。どちらも無ければ nullptr (CPU)
ggml_backend_dev_t pick_gpu() {
    ggml_backend_dev_t igpu = nullptr;
    for (size_t i = 0; i < g_dev_count(); i++) {
        ggml_backend_dev_t d = g_dev_get(i);
        if (g_dev_type(d) == GGML_BACKEND_DEVICE_TYPE_GPU) return d;
        if (g_dev_type(d) == GGML_BACKEND_DEVICE_TYPE_IGPU && !igpu) igpu = d;
    }
    return igpu;
}

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// モデルを開き、試しに点を付けて速さを見る (最初の方は GPU のプログラムの準備で遅いので数えない)
bool open_on(Scorer& s, const char* model, ggml_backend_dev_t dev, Hello& h) {
    const double t0 = now_ms();
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 8);
    if (!s.open(model, dev, threads)) return false;
    s.prepare();
    h.device = dev ? g_dev_desc(dev) : "CPU";
    h.gpu = dev != nullptr;
    h.load_ms = float(now_ms() - t0);
    std::vector<float> o;
    const std::vector<std::pair<std::string, std::vector<std::string>>> W = {
        {"", {"今日は天気がいいので公園を歩く。", "京は天気がいいので公園を歩く。"}},
        {"メールで質問が届いた。", {"すぐに回答する。", "すぐに解凍する。"}},
        {"冷凍のピザを買った。", {"すぐに回答する。", "すぐに解凍する。"}},
        {"会議の資料を確認した。", {"明日までに直します。", "明日までに治します。"}}};
    double sum = 0;
    for (size_t i = 0; i < W.size(); i++) {
        s.warm(W[i].first);
        const double t = now_ms();
        if (!s.score(W[i].first, W[i].second, o)) return false;
        if (i >= 2) sum += now_ms() - t;
    }
    h.score_ms = float(sum / double(W.size() - 2));
    return true;
}

// GPU で動かす。GPU が無いか、遅すぎるときは CPU でも測って、速い方にする
bool start(Scorer& s, const char* model, bool cpu, Hello& h) {
    constexpr float SLOW = 150;
    ggml_backend_dev_t gpu = cpu ? nullptr : pick_gpu();
    if (!gpu) return open_on(s, model, nullptr, h);
    const bool ok = open_on(s, model, gpu, h);
    if (ok && h.score_ms <= SLOW) return true;
    Hello c;
    if (!open_on(s, model, nullptr, c)) return ok && open_on(s, model, gpu, h);
    if (ok && h.score_ms <= c.score_ms) return open_on(s, model, gpu, h);
    h = c;
    return true;
}

int serve(const char* model) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    auto send = [](const std::string& b) {
        const uint32_t n = uint32_t(b.size());
        fwrite(&n, 4, 1, stdout);
        fwrite(b.data(), 1, b.size(), stdout);
        return fflush(stdout) == 0;
    };
    Hello h;
    Scorer s(g_api);
    h.ok = load_runtime() && start(s, model, false, h);
    if (!send(put_hello(h)) || !h.ok) return 1;
    std::string in;
    for (;;) {
        uint32_t n = 0;
        if (fread(&n, 4, 1, stdin) != 1 || n > (1u << 20)) return 0;   // 常駐が終われば終わる
        in.resize(n);
        if (fread(in.data(), 1, n, stdin) != n) return 0;
        Request q;
        if (!get_request(in, q)) return 1;
        Reply r;
        r.id = q.id;
        const double t = now_ms();
        if (q.cands.empty()) s.warm(q.ctx);   // 文脈だけ: 先に計算しておく
        else r.ok = s.score(q.ctx, q.cands, r.scores);
        r.ms = float(now_ms() - t);
        if (!send(put_reply(r))) return 0;
    }
}

int bench(const char* model, const char* tsv, bool cpu) {
    Hello h;
    Scorer s(g_api);
    if (!load_runtime() || !start(s, model, cpu, h)) { printf("open failed\n"); return 1; }
    printf("device %s load %.0f ms, warm score %.1f ms\n", h.device.c_str(), h.load_ms, h.score_ms);
    std::ifstream f(tsv, std::ios::binary);
    std::string l;
    std::vector<double> ms, warm;
    double tok = 0, dec = 0;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        std::vector<std::string> q;
        std::stringstream ss(l);
        for (std::string x; std::getline(ss, x, '\t');) q.push_back(x);
        if (q.size() < 4) continue;
        const std::vector<std::string> c(q.begin() + 2, q.end());
        std::vector<float> o;
        const double w = now_ms();
        s.warm(q[1]);
        warm.push_back(now_ms() - w);
        const double t = now_ms();
        const bool ok = s.score(q[1], c, o);
        ms.push_back(now_ms() - t);
        tok += s.last_tokens();
        dec += s.decode_ms();
        printf("%s", q[0].c_str());
        for (size_t i = 0; i < c.size(); i++) printf("\t%.3f", ok ? o[i] : 0.f);
        printf("\t%d tok\t%.1f ms\n", s.last_tokens(), ms.back());
    }
    std::sort(ms.begin(), ms.end());
    std::sort(warm.begin(), warm.end());
    if (!warm.empty()) printf("context ms p50 %.1f p90 %.1f\n", warm[warm.size() / 2], warm[warm.size() * 9 / 10]);
    double sum = 0;
    for (double x : ms) sum += x;
    if (!ms.empty())
        printf("summary n %zu tokens %.1f decode %.1f ms avg %.1f p50 %.1f p90 %.1f p99 %.1f max %.1f\n", ms.size(), tok / double(ms.size()), dec / double(ms.size()), sum / double(ms.size()),
               ms[ms.size() / 2], ms[ms.size() * 9 / 10], ms[ms.size() * 99 / 100], ms.back());
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** wargv) {
    std::vector<std::string> args;
    for (int i = 0; i < argc; i++) {   // モデルの場所に日本語が入ることがある (利用者の名前)。llama.cpp には UTF-8 で渡す
        std::string u(size_t(WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, u.data(), int(u.size()), nullptr, nullptr);
        u.pop_back();
        args.push_back(u);
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);   // 落ちたときに窓を出さない
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const std::string mode = argc > 1 ? args[1] : "";
    if (mode == "--serve" && argc > 2) return serve(args[2].c_str());
    if (mode == "--bench" && argc > 3) return bench(args[2].c_str(), args[3].c_str(), argc > 4);
    return 2;
}
