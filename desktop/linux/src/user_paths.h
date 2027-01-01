// 設定と学習の置き場所 (Fcitx5 のアドオンと shunti-ime-dict で同じ) と、辞書の同期を 2 つのプロセスで同時にしないための鍵
#pragma once
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "../../core/dict_sync.h"

namespace shunti {
namespace fx {

inline std::filesystem::path home_dir() { return getenv("HOME") ? getenv("HOME") : "."; }

// Fcitx5 の設定の画面が書くファイル (~/.config/fcitx5/conf/shunti.conf)
inline std::filesystem::path config_file() {
    const char* x = getenv("XDG_CONFIG_HOME");
    return (x && *x ? std::filesystem::path(x) : home_dir() / ".config") / "fcitx5" / "conf" / "shunti.conf";
}

struct SyncLock {
    int fd = -1;
    bool ok = false;
    SyncLock(const std::filesystem::path& dir, int wait_ms) {
        fd = open((dir / "dict_sync.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        for (; fd >= 0; wait_ms -= 50) {
            if (flock(fd, LOCK_EX | LOCK_NB) == 0) { ok = true; break; }
            if (wait_ms <= 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    ~SyncLock() { if (fd >= 0) close(fd); }   // 閉じると外れる
    SyncLock(const SyncLock&) = delete;
    SyncLock& operator=(const SyncLock&) = delete;
};

// 同期して、結果を残す (record = false なら残さない: 選ぼうとしているファイルを試すとき)
inline dict_sync::Result sync_once(const std::filesystem::path& dir, const dict_sync::Options& op, int wait_ms, bool record = true) {
    dict_sync::Result r;
    SyncLock lock(dir, wait_ms);
    if (lock.ok) r = dict_sync::sync(op);
    else r.code = dict_sync::Code::Busy;
    if (record) dict_sync::save_status(dir, r);
    return r;
}

}  // namespace fx
}  // namespace shunti
