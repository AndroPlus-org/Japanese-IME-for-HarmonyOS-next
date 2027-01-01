// 大きな AI のモデルを Hugging Face から受け取る (フォークだけの機能。設定の画面が使う)
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "llm_model.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace shunti {

struct LmJob {   // 受け取りの最中だけある。窓を閉じたら stop で止める
    std::atomic<bool> stop{false};
    HWND wnd = nullptr;
};
struct LmSha256 {
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    LmSha256() {
        ok = BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 && BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    ~LmSha256() { if (h) BCryptDestroyHash(h); if (a) BCryptCloseAlgorithmProvider(a, 0); }
    void add(const char* p, size_t n) { ok = ok && BCryptHashData(h, reinterpret_cast<PUCHAR>(const_cast<char*>(p)), ULONG(n), 0) >= 0; }
    std::string hex() {
        UCHAR o[32];
        std::string s;
        if (!ok || BCryptFinishHash(h, o, sizeof o, 0) < 0) return s;
        for (UCHAR b : o) { s += "0123456789abcdef"[b >> 4]; s += "0123456789abcdef"[b & 15]; }
        return s;
    }
};

// 受け取って、中身を確かめてから名前を付ける。返り値 = 失敗したときの文言の番号 (0 = 成功、-1 = 自分で止めた)
inline int lm_download(LmJob& job, const std::function<void(unsigned long long)>& progress) {
    namespace lm = win::llm_model;
    std::error_code ec;
    std::filesystem::create_directories(lm::dir(), ec);
    std::filesystem::path part = lm::file();
    part += L".part";
    LmSha256 sha;
    unsigned long long have = std::filesystem::file_size(part, ec);
    if (ec || have > lm::SIZE) { have = 0; std::filesystem::remove(part, ec); }
    const auto space = std::filesystem::space(lm::dir(), ec);
    if (!ec && space.available < lm::SIZE - have + (200ull << 20)) return 9119;
    std::vector<char> buf(1 << 20);
    if (have) {   // 前に受け取った分の中身も、確かめる計算に入れる
        std::ifstream f(part, std::ios::binary);
        unsigned long long n = 0;
        while (n < have && !job.stop) {
            f.read(buf.data(), std::streamsize(std::min<unsigned long long>(buf.size(), have - n)));
            if (f.gcount() <= 0) return 9121;
            sha.add(buf.data(), size_t(f.gcount()));
            n += (unsigned long long)f.gcount();
        }
    }
    std::ofstream out(part, std::ios::binary | std::ios::app);
    if (!out) return 9121;
    for (int tries = 0; have < lm::SIZE; tries++) {   // 途中で切れたら、続きから 5 回までやり直す
        if (job.stop) return -1;
        if (tries > 5) return 9120;
        if (tries) Sleep(1000 * tries);
        HINTERNET s = WinHttpOpen(L"shunti-IME-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s) return 9120;
        WinHttpSetTimeouts(s, 10000, 10000, 15000, 20000);
        HINTERNET c = WinHttpConnect(s, lm::HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
        HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", lm::PATH, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
        const std::wstring range = L"Range: bytes=" + std::to_wstring(have) + L"-\r\n";
        if (r && WinHttpSendRequest(r, range.c_str(), DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD code = 0, sz = sizeof code;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
            if (code == 206 || (code == 200 && have == 0)) {
                DWORD got = 0;
                while (!job.stop && have < lm::SIZE && WinHttpReadData(r, buf.data(), DWORD(std::min<unsigned long long>(buf.size(), lm::SIZE - have)), &got) && got) {
                    out.write(buf.data(), got);
                    if (!out) break;
                    sha.add(buf.data(), got);
                    have += got;
                    tries = 0;
                    progress(have);
                }
            }
        }
        if (r) WinHttpCloseHandle(r);
        if (c) WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        if (!out) return 9121;
    }
    out.close();
    if (!out) return 9121;
    if (sha.hex() != lm::SHA256) { std::filesystem::remove(part, ec); return 9122; }
    std::filesystem::rename(part, lm::file(), ec);
    return ec ? 9121 : 0;
}

}  // namespace shunti
