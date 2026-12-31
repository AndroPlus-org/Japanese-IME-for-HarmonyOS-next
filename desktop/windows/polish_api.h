// 推敲: Claude API との通信と API キーの保管。使うのは常駐のプロセス (shunti_host.exe) と設定の画面 (shunti_settings.exe) だけ。
// アプリの中の DLL は、キーにも通信にも触らず、直す文だけを常駐のプロセスに渡す (polish_client.h)。
#pragma once
#include <windows.h>
#include <dpapi.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "../core/polish.h"
#include "../core/settings.h"
#include "../core/store.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "crypt32.lib")

namespace shunti {
namespace win {
namespace polish_api {

// API キー: 設定のフォルダの polish_key.dat。Windows のログインしている人に結びつけて暗号化する (DPAPI)。
// settings.json に入れないのは、設定のファイルを人に見せたり写したりしたときに漏れないように
bool has_key(const std::filesystem::path& dir);
std::string load_key(const std::filesystem::path& dir);
bool save_key(const std::filesystem::path& dir, const std::string& key);   // 空なら消す

// 直す文 (UTF-8、改行は \n) を送り、直した文を受け取る。設定とキーは dir から読む。最長で数分待つ
polish::Reply run(const std::filesystem::path& dir, const std::string& text);
// キーとモデルが使えるかを確かめる (文は送らない。料金もかからない)
polish::Reply check(const std::string& key, const std::string& model);

// ---------------------------------------------------------------- 中身
namespace detail {

inline std::filesystem::path key_path(const std::filesystem::path& dir) { return dir / L"polish_key.dat"; }

// 送り先。試験のときだけ、手元の代わりのサーバーに替える
#ifdef SHUNTI_POLISH_TEST_PORT
constexpr const wchar_t* HOST = L"127.0.0.1";
constexpr INTERNET_PORT PORT = SHUNTI_POLISH_TEST_PORT;
constexpr DWORD SECURE = 0;
#else
constexpr const wchar_t* HOST = L"api.anthropic.com";
constexpr INTERNET_PORT PORT = INTERNET_DEFAULT_HTTPS_PORT;
constexpr DWORD SECURE = WINHTTP_FLAG_SECURE;
#endif

struct Http {
    int code = 0;   // 0 = つながらなかった
    std::string body;
    int retry_after = 0;   // 秒 (無ければ 0)
};

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};

inline Http request(const wchar_t* verb, const std::wstring& path, const std::string& key, bool beta, const std::string& body) {
    Http out;
    Handle s{WinHttpOpen(L"shunti-IME", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!s) return out;
    WinHttpSetTimeouts(s, 10000, 10000, 30000, 120000);   // 返事は書き終わってから一度に来るので長く待つ
    Handle c{WinHttpConnect(s, HOST, PORT, 0)};
    if (!c) return out;
    Handle r{WinHttpOpenRequest(c, verb, path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, SECURE)};
    if (!r) return out;
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;   // キーをほかの所に送らない
    WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    std::wstring hdr = L"content-type: application/json\r\nanthropic-version: 2026-10-21\r\nx-api-key: " + std::wstring(key.begin(), key.end()) + L"\r\n";
    if (beta) { const std::string b = polish::FALLBACK_BETA; hdr += L"anthropic-beta: " + std::wstring(b.begin(), b.end()) + L"\r\n"; }
    const BOOL sent = WinHttpSendRequest(r, hdr.c_str(), DWORD(-1), body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
                                         DWORD(body.size()), DWORD(body.size()), 0);
    SecureZeroMemory(hdr.data(), hdr.size() * sizeof(wchar_t));
    if (!sent || !WinHttpReceiveResponse(r, nullptr)) return out;
    DWORD code = 0, sz = sizeof code;
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX))
        return out;
    wchar_t ra[32] = L"";
    sz = sizeof ra;
    if (WinHttpQueryHeaders(r, WINHTTP_QUERY_RETRY_AFTER, WINHTTP_HEADER_NAME_BY_INDEX, ra, &sz, WINHTTP_NO_HEADER_INDEX)) out.retry_after = _wtoi(ra);
    for (;;) {
        DWORD avail = 0, got = 0;
        if (!WinHttpQueryDataAvailable(r, &avail)) return Http();   // 途中で切れた
        if (avail == 0) break;
        const size_t at = out.body.size();
        if (at + avail > (8u << 20)) return Http();
        out.body.resize(at + avail);
        if (!WinHttpReadData(r, &out.body[at], avail, &got)) return Http();
        out.body.resize(at + got);
        if (got == 0) break;
    }
    out.code = int(code);
    return out;
}

// 前後の空白・改行を除く。見出しに入れられない字があれば空
inline std::string clean_key(std::string k) {
    while (!k.empty() && (unsigned char)(k.back()) <= ' ') k.pop_back();
    while (!k.empty() && (unsigned char)(k[0]) <= ' ') k.erase(0, 1);
    for (unsigned char c : k) if (c <= ' ' || c >= 0x7F) return std::string();
    return k;
}

}  // namespace detail

inline bool has_key(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::exists(detail::key_path(dir), ec);
}

inline std::string load_key(const std::filesystem::path& dir) {
    std::string enc, out;
    if (!read_file(detail::key_path(dir), enc) || enc.empty()) return out;
    DATA_BLOB in{DWORD(enc.size()), reinterpret_cast<BYTE*>(enc.data())}, dec{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dec)) return out;
    out.assign(reinterpret_cast<const char*>(dec.pbData), dec.cbData);
    SecureZeroMemory(dec.pbData, dec.cbData);
    LocalFree(dec.pbData);
    return detail::clean_key(out);
}

inline bool save_key(const std::filesystem::path& dir, const std::string& key) {
    if (key.empty()) {
        std::error_code ec;
        std::filesystem::remove(detail::key_path(dir), ec);
        return !std::filesystem::exists(detail::key_path(dir), ec);
    }
    std::string k = detail::clean_key(key);
    if (k.empty()) return false;
    DATA_BLOB in{DWORD(k.size()), reinterpret_cast<BYTE*>(k.data())}, enc{};
    if (!CryptProtectData(&in, L"shunti IME", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &enc)) return false;
    const std::string data(reinterpret_cast<const char*>(enc.pbData), enc.cbData);
    LocalFree(enc.pbData);
    return write_file_atomic(detail::key_path(dir), data);
}

inline polish::Reply run(const std::filesystem::path& dir, const std::string& text) {
    polish::Reply r;
    Settings st;
    load_settings(dir / L"settings.json", st);
    if (!st.polish) { r.status = polish::Status::Disabled; return r; }
    if (from_utf8(text).size() > polish::MAX_CHARS) { r.status = polish::Status::TooLong; return r; }
    std::string key = load_key(dir);
    if (key.empty()) { r.status = polish::Status::NoKey; return r; }
    const std::string model = polish::valid_model(st.polish_model);
    const std::string body = polish::request_body(model, st.polish_instruction, text);
    for (int i = 0;; i++) {
        const ULONGLONG t0 = GetTickCount64();
        const detail::Http h = detail::request(L"POST", L"/v1/messages", key, polish::uses_fallback(model), body);
        r = polish::parse_reply(h.code, h.body);
        // 一時的な失敗は 2 回まで送り直す。長く待った後の時間切れは送り直さない (また待たせるだけになる)
        if (r.status == polish::Status::Ok || !polish::retryable(h.code) || i >= 2 || GetTickCount64() - t0 > 20000 || h.retry_after > 10) break;
        Sleep(DWORD(h.retry_after > 0 ? h.retry_after * 1000 : i == 0 ? 1000 : 3000));
    }
    SecureZeroMemory(key.data(), key.size());
    return r;
}

inline polish::Reply check(const std::string& key, const std::string& model) {
    polish::Reply r;
    const std::string k = detail::clean_key(key), m = polish::valid_model(model);
    if (k.empty()) { r.status = key.empty() ? polish::Status::NoKey : polish::Status::Auth; return r; }
    const detail::Http h = detail::request(L"GET", L"/v1/models/" + std::wstring(m.begin(), m.end()), k, false, "");
    if (h.code == 200) { r.status = polish::Status::Ok; return r; }
    return polish::parse_reply(h.code, h.body);
}

}  // namespace polish_api
}  // namespace win
}  // namespace shunti
