#include "llm_client.h"

#include <windows.h>

#include <condition_variable>
#include <fstream>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "globals.h"
#include "llm_model.h"
#include "llm_proto.h"

namespace shunti {
namespace win {
namespace llm_client {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto IDLE = std::chrono::minutes(15);      // これだけ聞かれなければ、プロセスを終えてメモリを空ける
constexpr auto HANG = std::chrono::seconds(5);       // 1 回の計算がこれより長ければ、止まったとみなして終わらせる
constexpr auto LOADING = std::chrono::seconds(120);  // モデルを開くのを待つ長さ
constexpr int MAX_FAILS = 3;                         // 続けて失敗したら、設定を入れ直すか再起動するまで使わない
constexpr size_t CACHE = 256;

class Client : public Picker {
public:
    Client() {
        std::thread([this] { work(); }).detach();
        std::thread([this] { watch(); }).detach();
    }

    void enable(bool on) {
        std::lock_guard<std::mutex> l(m_);
        if (on == on_) return;
        on_ = on;
        fails_ = 0;
        job_.reset();
        warm_.reset();
        cv_.notify_all();
    }

    void warm(const u16& ctx) override {
        std::lock_guard<std::mutex> l(m_);
        if (!on_ || (loaded_ && ctx == warmed_)) return;
        warm_ = ctx;
        cv_.notify_all();
    }

    bool ask(const u16& ctx, const u16& a, const u16& b, Clock::time_point until, float& diff) override {
        const u16 key = ctx + u'\x01' + a + u'\x01' + b;
        std::unique_lock<std::mutex> l(m_);
        if (!on_ || fails_ >= MAX_FAILS) return false;
        auto hit = [&] {
            const auto it = cache_.find(key);
            if (it == cache_.end()) return false;
            diff = it->second;
            return true;
        };
        if (hit()) return true;
        if (!(busy_ && doing_ == key)) job_ = Job{key, ctx, a, b};   // いちばん新しい頼みだけを計算する (打ち続けている間の古い頼みは要らない)
        cv_.notify_all();
        if (!loaded_) return false;   // モデルを開いている間は待たせない
        done_.wait_until(l, until, [&] { return cache_.count(key) || !on_ || fails_ >= MAX_FAILS || !loaded_; });
        return hit();
    }

    bool busy() override {
        std::lock_guard<std::mutex> l(m_);
        return busy_ || job_.has_value();
    }

private:
    struct Job { u16 key, ctx, a, b; };

    void put(const u16& key, float v) {
        if (!cache_.emplace(key, v).second) return;
        order_.push_back(key);
        if (order_.size() > CACHE) { cache_.erase(order_.front()); order_.pop_front(); }
    }

    void work() {
        std::unique_lock<std::mutex> l(m_);
        auto last = Clock::now();
        for (;;) {
            cv_.wait_for(l, std::chrono::seconds(30), [&] { return (on_ && fails_ < MAX_FAILS && (job_ || warm_)) || (!on_ && proc_); });
            if (!on_ || (proc_ && Clock::now() - last > IDLE && !job_ && !warm_)) { stop(l); continue; }
            if (fails_ >= MAX_FAILS || (!job_ && !warm_)) continue;
            last = Clock::now();
            if (!proc_) {
                busy_ = true;
                l.unlock();
                const bool ok = start();
                l.lock();
                busy_ = false;
                loaded_ = ok;
                if (!ok) { fail(l); continue; }
            }
            if (job_) {
                const Job j = *job_;
                job_.reset();
                warm_.reset();
                busy_ = true;
                doing_ = j.key;
                llm::Request q;
                q.ctx = to_utf8(j.ctx);
                q.cands = {to_utf8(j.a), to_utf8(j.b)};
                l.unlock();
                llm::Reply r;
                const bool ok = exchange(q, r);
                l.lock();
                busy_ = false;
                if (!ok) { fail(l); continue; }
                fails_ = 0;
                warmed_ = j.ctx;
                put(j.key, r.ok && r.scores.size() == 2 ? r.scores[1] - r.scores[0] : -1e9f);   // 点を付けられない文は、何度も聞かない
                done_.notify_all();
            } else {
                llm::Request q;
                const u16 ctx = *warm_;
                warm_.reset();
                q.ctx = to_utf8(ctx);
                busy_ = true;
                doing_.clear();
                l.unlock();
                llm::Reply r;
                const bool ok = exchange(q, r);
                l.lock();
                busy_ = false;
                if (!ok) { fail(l); continue; }
                warmed_ = ctx;
            }
        }
    }

    // 起動・やりとりに失敗した。少し間を置いてから次の頼みで起動し直す
    void fail(std::unique_lock<std::mutex>& l) {
        stop(l);
        fails_++;
        if (fails_ >= MAX_FAILS) status(false, "", 0);
        done_.notify_all();
        cv_.wait_for(l, std::chrono::seconds(10 * fails_), [&] { return !on_; });
    }

    // 止まったままの計算を終わらせる (GPU のドライバーの不具合など)
    void watch() {
        for (;;) {
            Sleep(1000);
            std::lock_guard<std::mutex> l(p_);
            if (proc_ && began_ != Clock::time_point() && Clock::now() - began_ > limit_) TerminateProcess(proc_, 1);
        }
    }

    // プロセスを終える。終わるのを待つ間、聞きに来た変換を止めないように m_ を外す
    void stop(std::unique_lock<std::mutex>& m) {
        loaded_ = false;
        warmed_ = u"\x01";
        m.unlock();
        kill();
        m.lock();
    }
    void kill() {
        std::lock_guard<std::mutex> l(p_);
        for (HANDLE* h : {&in_, &out_}) { if (*h) CloseHandle(*h); *h = nullptr; }
        if (proc_) {
            if (WaitForSingleObject(proc_, 1000) != WAIT_OBJECT_0) TerminateProcess(proc_, 1);
            CloseHandle(proc_);
        }
        proc_ = nullptr;
        began_ = {};
    }

    bool start() {
        const std::wstring exe = (module_dir() / L"shunti_llm.exe").wstring();
        std::wstring cmd = L"\"" + exe + L"\" --serve \"" + llm_model::file().wstring() + L"\"";
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE cr = nullptr, hw = nullptr, hr = nullptr, cw = nullptr, nul = nullptr;
        if (!CreatePipe(&cr, &hw, &sa, 0) || !CreatePipe(&hr, &cw, &sa, 0)) return false;
        SetHandleInformation(hw, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(hr, HANDLE_FLAG_INHERIT, 0);
        nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        // 渡すのはこの 3 つだけ (常駐が開いているほかのファイルやパイプは渡さない)
        HANDLE give[3] = {cr, cw, nul};
        SIZE_T n = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
        std::string buf(n, '\0');
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof si;
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = cr;
        si.StartupInfo.hStdOutput = cw;
        si.StartupInfo.hStdError = nul;
        PROCESS_INFORMATION pi{};
        bool ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n) != 0;
        if (ok) {
            ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, give, sizeof give, nullptr, nullptr) &&
                 CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi);
            DeleteProcThreadAttributeList(si.lpAttributeList);
        }
        for (HANDLE h : give) if (h) CloseHandle(h);
        if (!ok) { CloseHandle(hw); CloseHandle(hr); return false; }
        CloseHandle(pi.hThread);
        {
            std::lock_guard<std::mutex> l(p_);
            proc_ = pi.hProcess;
            in_ = hw;
            out_ = hr;
        }
        std::string b;
        llm::Hello h;
        begin(LOADING);
        ok = recv(b) && llm::get_hello(b, h) && h.ok;
        begin({});
        if (ok) status(true, h.device, h.score_ms);
        return ok;
    }

    bool exchange(llm::Request& q, llm::Reply& r) {
        q.id = ++id_;
        const std::string b = llm::put_request(q);
        const uint32_t n = uint32_t(b.size());
        std::string in;
        begin(HANG);
        const bool ok = send(&n, 4) && send(b.data(), n) && recv(in) && llm::get_reply(in, r) && r.id == q.id;
        begin({});
        return ok;
    }

    void begin(Clock::duration limit) {
        std::lock_guard<std::mutex> l(p_);
        began_ = limit.count() ? Clock::now() : Clock::time_point();
        limit_ = limit;
    }
    bool send(const void* p, DWORD n) {
        DWORD put = 0;
        return WriteFile(in_, p, n, &put, nullptr) && put == n;
    }
    bool take(char* p, DWORD n) {
        while (n) {
            DWORD got = 0;
            if (!ReadFile(out_, p, n, &got, nullptr) || !got) return false;
            p += got;
            n -= got;
        }
        return true;
    }
    bool recv(std::string& b) {
        uint32_t n = 0;
        if (!take(reinterpret_cast<char*>(&n), 4) || n > (1u << 20)) return false;
        b.resize(n);
        return take(b.data(), n);
    }

    static void status(bool ok, const std::string& device, float ms) {   // 設定の画面に見せる
        std::ofstream f(llm_model::status_file(), std::ios::binary | std::ios::trunc);
        f << (ok ? "ok" : "fail") << "\n" << device << "\n" << int(ms + 0.5f) << "\n";
    }

    std::mutex m_;                       // 下の頼みと答え
    std::condition_variable cv_, done_;
    bool on_ = false, busy_ = false, loaded_ = false;
    int fails_ = 0;
    std::optional<Job> job_;
    std::optional<u16> warm_;
    u16 doing_, warmed_ = u"\x01";
    std::unordered_map<u16, float> cache_;
    std::list<u16> order_;

    std::mutex p_;                       // プロセスと、計算を始めた時刻 (watch が見る)
    HANDLE proc_ = nullptr, in_ = nullptr, out_ = nullptr;
    Clock::time_point began_{};
    Clock::duration limit_{};
    uint32_t id_ = 0;
};

}  // namespace

Picker* configure(bool on) {
    static Client* c = nullptr;   // 閉じない (プロセスが終わるまで使う)
    std::error_code ec;
    on = on && llm_model::ready() && std::filesystem::exists(module_dir() / L"shunti_llm.exe", ec);
    if (!c && !on) return nullptr;
    if (!c) c = new Client();
    c->enable(on);
    return on ? c : nullptr;
}

}  // namespace llm_client
}  // namespace win
}  // namespace shunti
