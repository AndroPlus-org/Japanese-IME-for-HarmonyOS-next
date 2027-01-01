// Linux 版で、打つのとは別に動くもの: 辞書の同期 (別のスレッド)・いる場所 (GeoClue)・クリップボードへの書き込み
#pragma once
#include <fcitx-utils/dbus/bus.h>
#include <fcitx-utils/event.h>

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace shunti {
namespace fx {

// 辞書の同期 (core/dict_sync.h)。決まりは Windows 版 (windows/dict_sync_win.h) と同じ: 5 秒ごとに大きさと時刻だけを見て、
// 変わって落ち着いたら同期する。変わらなくても 10 分に 1 回、失敗したら 1 分おき。
// 同期ファイルを読むのを打つ側に待たせないように別のスレッドで動かし、この端末の辞書を書き換える間だけ busy を取る
class DictSync {
public:
    DictSync(std::filesystem::path dir, std::recursive_mutex& busy);
    ~DictSync();

private:
    void loop();
    bool sleep(int ms);   // 終わるときは false
    std::filesystem::path dir_;
    std::recursive_mutex& busy_;
    std::mutex m_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::thread thread_;
};

// いる場所を GeoClue (Linux の位置情報の仕組み、システムの DBus) で調べる。打っている間だけ、15 分おきに調べ直す。
// 調べられなければ 5 分おきに試し、1 時間たった場所は使わない。場所はメモリの中だけに置く
class NearWatch {
public:
    using Put = std::function<void(const double* lat_lng)>;   // 場所 (nullptr なら忘れる)
    NearWatch(fcitx::EventLoop& loop, Put put) : loop_(loop), put_(std::move(put)) {}
    void typed();   // 打つたびに呼ぶ
    void stop();    // オフにした・場所を手で決めた

private:
    void ask();
    void call(fcitx::dbus::Message& m, std::function<void(fcitx::dbus::Message&)> ok);
    void read(const std::string& location);
    void done(bool ok);
    fcitx::EventLoop& loop_;
    Put put_;
    std::unique_ptr<fcitx::dbus::Bus> bus_;
    std::vector<std::unique_ptr<fcitx::dbus::Slot>> slots_;
    std::string client_;
    double at_[2] = {0, 0};
    bool asking_ = false, have_ = false;
    long long next_ = 0, got_at_ = 0, asked_at_ = 0;   // ミリ秒 (動き始めてからの時計)
};

// クリップボードの中身を text にする。Fcitx5 には入れる口が無いので、wl-copy・xclip・xsel のうちあるものを使う。無ければ false
bool set_clipboard(const std::string& text);

}  // namespace fx
}  // namespace shunti
