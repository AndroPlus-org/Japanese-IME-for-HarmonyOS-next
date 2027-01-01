// 近くの駅・市区町村の候補 (core/near_places.h、フォークだけの機能) の Windows の部分。いる場所を Windows の位置情報で調べる。
// 常駐のプロセス (shunti_host.exe) が候補のために、設定の画面が「今の近くの駅」を見せるために使う。
// いる場所はメモリの中だけに置き、ファイルにも外にも出さない (調べるときに Windows が通信することはある)
#pragma once
#include <windows.h>

#include <winrt/Windows.Devices.Geolocation.h>
#include <winrt/Windows.Foundation.h>

#include <chrono>
#include <functional>
#include <string>

#include "../core/near_places.h"

#pragma comment(lib, "windowsapp.lib")

namespace shunti {
namespace win {
namespace near_win {

namespace geo = winrt::Windows::Devices::Geolocation;

enum class Got { Ok, Denied, Failed };   // Denied = Windows の設定で位置情報がオフか、許可されていない

// いる場所を調べる。数秒から 30 秒かかるので、画面や変換のスレッドでは呼ばない (init_apartment 済みの multi_threaded のスレッドで)
inline Got ask(double& lat, double& lng) {
    try {
        geo::Geolocator g;
        g.DesiredAccuracyInMeters(1000);   // 駅を並べるだけなので、おおまかでよい
        const auto p = g.GetGeopositionAsync(std::chrono::minutes(15), std::chrono::seconds(30)).get().Coordinate().Point().Position();
        lat = p.Latitude;
        lng = p.Longitude;
        return Got::Ok;
    } catch (const winrt::hresult_error& e) {
        return e.code() == E_ACCESSDENIED ? Got::Denied : Got::Failed;
    } catch (...) {
        return Got::Failed;
    }
}

struct Want {
    bool on = false;
    std::string from;    // 手で決めた場所の名前。空なら調べる
    bool typed = false;  // 前に見てから、打っている
};

// 常駐のプロセスのスレッド。want = 今の設定、put = 調べた場所を変換に渡す (nullptr なら忘れる)。
// 打っている間だけ、15 分おきに調べ直す。調べられなければ 5 分おきに試し、1 時間たった場所は使わない
inline void loop(const char* data, size_t size, const std::function<Want()>& want, const std::function<void(NearPlaces*)>& put) {
    constexpr ULONGLONG EVERY = 15 * 60 * 1000, RETRY = 5 * 60 * 1000, KEEP = 60 * 60 * 1000;
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    bool have = false, was_on = false, typed = false;
    std::string from;
    ULONGLONG got_at = 0, next = 0;
    auto set = [&](double lat, double lng) {
        NearPlaces p;
        p.attach(data, size);
        p.set_here(lat, lng);
        put(&p);
        have = true;
        got_at = GetTickCount64();
    };
    auto forget = [&] { if (have) put(nullptr); have = false; };
    for (;; Sleep(2000)) {
        const Want w = want();
        typed = typed || w.typed;
        if (!w.on) { forget(); was_on = false; continue; }
        if (!was_on || w.from != from) {   // オンにした・場所を変えた
            forget();
            was_on = typed = true;
            from = w.from;
            next = 0;
            double lat = 0, lng = 0;
            NearPlaces p;
            p.attach(data, size);
            if (!from.empty() && p.locate(from, lat, lng)) set(lat, lng);
        }
        if (!from.empty()) continue;
        const ULONGLONG now = GetTickCount64();
        if (have && now - got_at > KEEP) forget();
        if (!typed || now < next) continue;
        typed = false;
        double lat = 0, lng = 0;
        const bool ok = ask(lat, lng) == Got::Ok;
        next = GetTickCount64() + (ok ? EVERY : RETRY);
        if (!ok) continue;
        const Want after = want();   // 調べている間にオフにした・場所を決めたときは使わない
        typed = after.typed;
        if (after.on && after.from.empty()) set(lat, lng);
    }
}

}  // namespace near_win
}  // namespace win
}  // namespace shunti
