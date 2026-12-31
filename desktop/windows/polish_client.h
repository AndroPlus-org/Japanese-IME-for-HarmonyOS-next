// 推敲: アプリの中の DLL から常駐のプロセス (shunti_host.exe) に、直す文を渡して返事を待つ。
// 変換のパイプとは別のパイプを使う (返事に何秒もかかるので、打鍵を待たせないように)。
//   要求: [u32 長さ][u8 版][bytes 直す文]    応答: [u32 長さ][u8 状態 (polish::Status)][bytes 直した文][bytes 説明]
#pragma once
#include <windows.h>

#include <memory>
#include <string>

#include "../core/polish.h"

namespace shunti {
namespace win {
namespace polish_client {

constexpr unsigned char VERSION = 1;

inline std::wstring pipe_name() {
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"\\\\.\\pipe\\shunti-ime-polish-" + std::to_wstring(sid);
}

// 送った 1 回分。放すか cancel を呼ぶと、待つのをやめる
class Request {
public:
    ~Request();
    void cancel();

private:
    friend std::shared_ptr<Request> send(HWND, UINT, WPARAM, const u16&);
    friend struct Worker;
    HANDLE stop_ = nullptr;
};

// 別のスレッドで送り、終わったら to に msg を送る (wParam = id、lParam = new polish::Reply。受け取った側が delete する)
std::shared_ptr<Request> send(HWND to, UINT msg, WPARAM id, const u16& text);

}  // namespace polish_client
}  // namespace win
}  // namespace shunti
