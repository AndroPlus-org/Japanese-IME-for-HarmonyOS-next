// モデルの受け取り (windows/llm_download.h) を本物のサーバーで見る (手で動かす。940 MB を 1 回受け取る。CI では動かさない)。引数: 作業用のフォルダ
#include "../windows/llm_download.h"

#include <chrono>
#include <cstdio>

using namespace shunti;
static int g_bad = 0;
static void ok(const char* n, bool b) { printf("%s %s\n", b ? "ok  " : "FAIL", n); g_bad += !b; }

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    namespace lm = win::llm_model;
    lm::test_dir() = argv[1];
    std::error_code ec;
    std::filesystem::remove_all(lm::dir(), ec);
    std::filesystem::path part = lm::file();
    part += L".part";
    unsigned long long last = 0;
    {
        LmJob j;
        const int r = lm_download(j, [&](unsigned long long n) { last = n; if (n > lm::SIZE / 3) j.stop = true; });
        ok("stops when asked", r == -1 && !lm::ready() && std::filesystem::file_size(part, ec) == last);
    }
    {
        LmJob j;
        unsigned long long first = 0;
        const int r = lm_download(j, [&](unsigned long long n) { if (!first) first = n; });
        printf("     result %d, went on from %llu MB\n", r, first >> 20);
        ok("goes on from where it stopped", r == 0 && first > last);
        ok("ready", lm::ready() && !std::filesystem::exists(part, ec));
    }
    {   // 中身が違えば使わない (大きさは同じで、先頭の 1 字だけ違う)
        std::filesystem::rename(lm::file(), part, ec);
        { std::fstream f(part, std::ios::binary | std::ios::in | std::ios::out); f.put('x'); }
        LmJob j;
        const int r = lm_download(j, [](unsigned long long) {});
        ok("refuses wrong contents", r == 9122 && !lm::ready() && !std::filesystem::exists(part, ec));
    }
    std::filesystem::remove_all(lm::dir(), ec);
    printf(g_bad ? "llm_download_test: %d failed\n" : "llm_download_test: all ok\n", g_bad);
    return g_bad != 0;
}
