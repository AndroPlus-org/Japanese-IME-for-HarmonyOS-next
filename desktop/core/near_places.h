// 近くの駅・市区町村の候補 (よこは → 横浜駅・横浜市)。表は desktop/data/near_places.tsv (作り方は tools/near_places)。
// 1 行に 1 か所: 読み、表記、緯度、経度 (1/1000 度)。Android 版の NearPlaces.kt と同じ決まり。
// いる場所はこの物の中 (メモリ) だけに持つ。windows.h が near を別の意味で使うので、名前に near だけの語は使わない
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "text.h"

namespace shunti {

class NearPlaces {
public:
    static constexpr int KIND = 21;          // 提案の種類 (Composer の live_sugg_kinds_)
    static constexpr double FAR_KM = 30;     // これより遠い所は出さない

    // data = near_places.tsv の中身。この物を使うあいだ、呼ぶ側が持っておく
    void attach(const char* data, size_t size) { data_ = data; size_ = size; }
    bool ready() const { return !around_.empty(); }

    void clear() { around_.clear(); }

    // いる場所を決める。近い所だけを抜き出して、近い順に持っておく
    void set_here(double lat, double lng) {
        around_.clear();
        each_line([&](const Line& l) {
            const double km = distance(lat, lng, l.lat, l.lng);
            if (km <= FAR_KM) around_.push_back({from_utf8(std::string(l.reading, l.nr)), from_utf8(std::string(l.surface, l.ns)), km});
        });
        std::stable_sort(around_.begin(), around_.end(), [](const Place& a, const Place& b) { return a.km < b.km; });
    }

    // 名前 (横浜駅・横浜市。駅は「駅」が無くてもよい) の場所。同じ名前がいくつかあれば、表で先にあるもの。無ければ false
    bool locate(const std::string& name, double& lat, double& lng) const {
        bool found = false, station = false;
        if (name.empty()) return false;
        each_line([&](const Line& l) {
            if (found) return;
            const std::string s(l.surface, l.ns);
            const bool same = s == name;
            if (!same && (station || s != name + "駅")) return;
            lat = l.lat;
            lng = l.lng;
            (same ? found : station) = true;
        });
        return found || station;
    }

    // 近い駅の名前 (設定の画面で、どこだと思っているかを見せる)
    std::vector<u16> stations(size_t max) const {
        std::vector<u16> out;
        for (auto& p : around_) {
            if (out.size() >= max) break;
            if (p.surface.back() == u'駅' && std::find(out.begin(), out.end(), p.surface) == out.end()) out.push_back(p.surface);
        }
        return out;
    }

    // 読みが reading で始まる所を近い順に。短い読みはふつうの言葉の打ち始めにも当たるので、近い所だけを少なく出す。
    // next = 打ちかけのローマ字に合う、続きのかな (空なら絞らない)
    std::vector<u16> find(const u16& reading, const std::vector<u16>& next = {}) const {
        std::vector<u16> out;
        const size_t n = reading.size();
        if (n < 2) return out;
        const double far_km = n == 2 ? 15 : n == 3 ? 25 : FAR_KM;
        const size_t max = n == 2 ? 2 : 3;
        auto add = [&](const u16& x) { if (out.size() < max && std::find(out.begin(), out.end(), x) == out.end()) out.push_back(x); };
        // 駅の名前を全部打ったところを先に。「駅」の無い名前 (品川) も
        if (next.empty())
            for (auto& p : around_) {
                if (p.km > far_km) break;
                if (p.surface.back() != u'駅' || p.reading.size() != n + 2 || p.reading.compare(0, n, reading) != 0) continue;
                add(p.surface.substr(0, p.surface.size() - 1));
                add(p.surface);
            }
        for (auto& p : around_) {
            if (p.km > far_km || out.size() >= max) break;
            if (p.reading.compare(0, n, reading) != 0) continue;
            if (!next.empty() && std::none_of(next.begin(), next.end(), [&](const u16& x) { return !x.empty() && p.reading.compare(n, x.size(), x) == 0; })) continue;
            add(p.surface);
        }
        return out;
    }

private:
    struct Place { u16 reading, surface; double km; };
    struct Line { const char *reading, *surface; size_t nr, ns; double lat, lng; };

    static double distance(double lat1, double lng1, double lat2, double lng2) {   // 近い所だけなので平面で足りる
        const double rad = 3.14159265358979 / 180;
        return std::hypot((lng2 - lng1) * std::cos(lat1 * rad), lat2 - lat1) * 111.2;
    }

    template <class F>
    void each_line(F f) const {
        const char *p = data_, *end = data_ + size_;
        while (p < end) {
            const void* nl = std::memchr(p, '\n', size_t(end - p));
            const char* stop = nl ? static_cast<const char*>(nl) : end;
            const char* tab[3];
            const char* q = p;
            int n = 0;
            for (; n < 3; n++) {
                tab[n] = static_cast<const char*>(std::memchr(q, '\t', size_t(stop - q)));
                if (!tab[n]) break;
                q = tab[n] + 1;
            }
            if (n == 3 && tab[0] > p && tab[1] > tab[0] + 1)
                f(Line{p, tab[0] + 1, size_t(tab[0] - p), size_t(tab[1] - tab[0] - 1),
                       std::atoi(std::string(tab[1] + 1, tab[2]).c_str()) / 1000.0, std::atoi(std::string(tab[2] + 1, stop).c_str()) / 1000.0});
            p = stop + 1;
        }
    }

    const char* data_ = nullptr;
    size_t size_ = 0;
    std::vector<Place> around_;
};

}  // namespace shunti
