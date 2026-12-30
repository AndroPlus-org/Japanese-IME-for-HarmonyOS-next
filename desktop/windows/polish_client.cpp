#include "polish_client.h"

#include "../core/composer_wire.h"
#include "composer_api.h"

namespace shunti {
namespace win {
namespace polish_client {

struct Worker {
    HANDLE stop = nullptr;
    HWND to = nullptr;
    UINT msg = 0;
    WPARAM id = 0;
    std::string text;

    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE ev = nullptr;
    ~Worker() {
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        if (ev) CloseHandle(ev);
        if (stop) CloseHandle(stop);
    }

    bool stopped() const { return WaitForSingleObject(stop, 0) == WAIT_OBJECT_0; }

    bool connect() {
        const std::wstring name = pipe_name();
        bool launched = false;
        const ULONGLONG until = GetTickCount64() + 6000;
        while (!stopped()) {
            // サーバー側がこちらの権限で動けないように、身元の確認だけを許す
            pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe != INVALID_HANDLE_VALUE) return true;
            const DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND && !launched) { launched = true; if (!start_host()) return false; }
            else if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PIPE_BUSY) return false;   // 入れない (サンドボックスの中など)
            if (GetTickCount64() >= until) return false;
            Sleep(50);
        }
        return false;
    }
    bool io(bool write, char* p, size_t n, DWORD timeout) {
        while (n > 0) {
            OVERLAPPED ov{};
            ov.hEvent = ev;
            ResetEvent(ev);
            DWORD got = 0;
            const BOOL done = write ? WriteFile(pipe, p, DWORD(n), nullptr, &ov) : ReadFile(pipe, p, DWORD(n), nullptr, &ov);
            if (!done && GetLastError() != ERROR_IO_PENDING) return false;
            const HANDLE hs[2] = {ev, stop};
            if (WaitForMultipleObjects(2, hs, FALSE, timeout) != WAIT_OBJECT_0) {
                CancelIo(pipe);
                GetOverlappedResult(pipe, &ov, &got, TRUE);
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &got, TRUE) || got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    }
    polish::Reply ask() {
        polish::Reply r;
        r.status = polish::Status::NoHost;
        ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ev || !connect()) return r;
        wire::Writer w;
        w.u8(VERSION);
        w.bytes(text);
        uint32_t len = uint32_t(w.buf.size());
        if (!io(true, reinterpret_cast<char*>(&len), 4, 5000) || !io(true, w.buf.data(), w.buf.size(), 5000)) return r;
        uint32_t rlen = 0;
        r.status = polish::Status::Network;
        if (!io(false, reinterpret_cast<char*>(&rlen), 4, 200000) || rlen == 0 || rlen > (16u << 20)) return r;
        std::string in(rlen, '\0');
        if (!io(false, in.data(), in.size(), 5000)) return r;
        wire::Reader rd(in.data(), in.size());
        const auto st = polish::Status(rd.u8());
        r.text = rd.bytes();
        r.detail = rd.bytes();
        r.status = rd.ok() ? st : polish::Status::BadReply;
        return r;
    }
    void work() {
        auto* r = new polish::Reply(ask());
        if (stopped() || !PostMessageW(to, msg, id, LPARAM(r))) delete r;
    }
    static DWORD WINAPI entry(void* p) {
        HMODULE self = nullptr;   // このスレッドが終わるまで DLL を外させない (send で 1 つ数えてある)
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&Worker::entry), &self);
        {
            std::unique_ptr<Worker> w(static_cast<Worker*>(p));
            w->work();
        }
        FreeLibraryAndExitThread(self, 0);
    }
};

Request::~Request() {
    cancel();
    if (stop_) CloseHandle(stop_);
}
void Request::cancel() { if (stop_) SetEvent(stop_); }

std::shared_ptr<Request> send(HWND to, UINT msg, WPARAM id, const u16& text) {
    auto rq = std::make_shared<Request>();
    rq->stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    auto w = std::make_unique<Worker>();
    w->to = to;
    w->msg = msg;
    w->id = id;
    w->text = to_utf8(polish::to_lf(text));
    if (!rq->stop_ || !DuplicateHandle(GetCurrentProcess(), rq->stop_, GetCurrentProcess(), &w->stop, 0, FALSE, DUPLICATE_SAME_ACCESS)) return nullptr;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Worker::entry), &self)) return nullptr;
    HANDLE t = CreateThread(nullptr, 0, &Worker::entry, w.get(), 0, nullptr);
    if (!t) { FreeLibrary(self); return nullptr; }
    w.release();
    CloseHandle(t);
    return rq;
}

}  // namespace polish_client
}  // namespace win
}  // namespace shunti
