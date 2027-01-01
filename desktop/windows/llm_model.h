// 大きな AI のモデル (フォークだけの機能) の置き場所と、受け取る元。常駐と設定の画面の両方が使う。
#pragma once
#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <string>

namespace shunti {
namespace win {
namespace llm_model {

// TinySwallow-1.5B (Sakana AI・Swallow Team、Apache License 2.0) を GGUF の Q4_K_M にしたもの。版と中身を固定する
constexpr wchar_t FILE_NAME[] = L"TinySwallow-1.5B-Q4_K_M.gguf";
constexpr wchar_t HOST[] = L"huggingface.co";
constexpr wchar_t PATH[] = L"/mmnga/TinySwallow-1.5B-gguf/resolve/717ac6b609f797f36cac88055beff8d8520f8d70/TinySwallow-1.5B-Q4_K_M.gguf";
constexpr unsigned long long SIZE = 986048448ull;
constexpr char SHA256[] = "823e43c47bcef6624e6ba8ed6a70a7aab0453c08abfe0fcb6b50bcc1e0d2ce50";

#ifdef SHUNTI_LLM_TEST
inline std::filesystem::path& test_dir() { static std::filesystem::path d; return d; }   // 試験 (tests/llm_client_test.cpp) で使うフォルダ
#endif
// %LOCALAPPDATA%\shunti IME\llm (大きいので、ほかのパソコンへ移る AppData\Roaming には置かない)
inline std::filesystem::path dir() {
#ifdef SHUNTI_LLM_TEST
    return test_dir();
#endif
    static const std::filesystem::path d = [] {
        std::filesystem::path p;
        PWSTR w = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &w))) p = std::filesystem::path(w) / L"shunti IME" / L"llm";
        CoTaskMemFree(w);
        return p;
    }();
    return d;
}
inline std::filesystem::path file() { return dir() / FILE_NAME; }
inline std::filesystem::path status_file() { return dir() / L"status.txt"; }   // 常駐が書く: 1 行目 = ok・fail、2 行目 = 動かしている物、3 行目 = 1 回の時間 (ms)
// 受け取りが終わっているか (確かめてから名前を付けるので、大きさだけ見る)
inline bool ready() {
    std::error_code ec;
    return !dir().empty() && std::filesystem::file_size(file(), ec) == SIZE && !ec;
}

}  // namespace llm_model
}  // namespace win
}  // namespace shunti
