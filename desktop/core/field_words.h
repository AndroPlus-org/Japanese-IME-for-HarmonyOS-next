// 分野別の追加辞書 (医学・歴史・アニメなど)。表は desktop/data/field_words.tsv (作り方は tools/field_words)。フォークだけの機能。
// 1 行に 1 語、読みの順 (UTF-8 の字の並び): 読み、表記、分野の印 (FIELDS の順のビットを 16 進で)、品詞。
// 表はメモリに写したファイルのまま二分探索で引き、読み込まない。変換の網には、打った読みに出てくる語だけを入れる (field_feed.h)。
// Android 版も同じものを使う (android/app/src/main/cpp/field_jni.inc)
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "text.h"

namespace shunti {

struct Field { const char* key; const char* name; bool on; };   // 設定の鍵・名前・初めからオンか
// 並びは表の印のビットの順 (tools/field_words/build.py の FIELDS と同じ)。入れ替えず、後ろに足す
inline constexpr Field FIELDS[] = {
    {"field_med", "医学・介護", true},
    {"field_sci", "理科・数学", true},
    {"field_arch", "建築・土木・製造", true},
    {"field_hist", "歴史", true},
    {"field_it", "IT・会計・法律", true},
    {"field_anime", "アニメ・漫画", true},
    {"field_game", "ゲーム", true},
    {"field_sport", "スポーツ選手", true},
    {"field_dance", "ダンス", true},
    {"field_vtuber", "VTuber", false},
    {"field_person", "有名人の名前", true},
};
inline constexpr int FIELD_COUNT = int(sizeof(FIELDS) / sizeof(FIELDS[0]));
inline constexpr unsigned field_default() {
    unsigned m = 0;
    for (int i = 0; i < FIELD_COUNT; i++) if (FIELDS[i].on) m |= 1u << i;
    return m;
}

class FieldWords {
public:
    struct Word { std::string reading, surface; char pos; };   // UTF-8。pos: n 名詞・p 人名・l 地名や組織。大文字 = 同じ読みの普段の語がある

    // data = field_words.tsv の中身。この物を使うあいだ、呼ぶ側が持っておく
    void attach(const char* data, size_t size) { data_ = data; size_ = size; }
    bool ready() const { return size_ > 0; }

    // kana のどこかに読みが丸ごと出てくる語 (2 字以上の読み)。mask = 使う分野の印
    template <class F>
    void each_in(const u16& kana, unsigned mask, F f) const {
        if (!size_ || !mask) return;
        for (size_t s = 0; s + 2 <= kana.size(); s++) {
            size_t at = 0;
            for (size_t n = 2; s + n <= kana.size(); n++) {
                const std::string key = to_utf8(kana.substr(s, n));
                at = lower_bound(key, at);
                if (!starts(at, key)) break;
                for (size_t p = at; starts(p, key) && p + key.size() < size_ && data_[p + key.size()] == '\t'; p = next_line(p)) emit(p, mask, f);
            }
        }
    }

    // 読みが prefix で始まる、より長い読みの語を、読みの短い順に max 個。next = 打ちかけのローマ字に合う、続きのかな (空なら絞らない)
    std::vector<u16> completions(const u16& prefix, unsigned mask, size_t max, const std::vector<u16>& next = {}) const {
        std::vector<std::pair<size_t, u16>> found;
        if (!size_ || !mask || prefix.empty()) return {};
        const std::string key = to_utf8(prefix);
        int seen = 0;
        for (size_t p = lower_bound(key, 0); starts(p, key) && seen < 2000; p = next_line(p), seen++) {
            if (p + key.size() < size_ && data_[p + key.size()] == '\t') continue;
            emit(p, mask, [&](const Word& w) {
                const u16 r = from_utf8(w.reading);
                bool ok = next.empty();
                for (auto& x : next) ok = ok || (!x.empty() && r.compare(prefix.size(), x.size(), x) == 0);
                if (ok) found.push_back({r.size(), from_utf8(w.surface)});
            });
        }
        std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
        std::vector<u16> out;
        for (auto& [n, x] : found) {
            if (out.size() >= max) break;
            if (std::find(out.begin(), out.end(), x) == out.end()) out.push_back(x);
        }
        return out;
    }

private:
    bool starts(size_t p, const std::string& key) const { return p < size_ && size_ - p >= key.size() && std::memcmp(data_ + p, key.data(), key.size()) == 0; }
    size_t next_line(size_t p) const {
        const void* nl = std::memchr(data_ + p, '\n', size_ - p);
        return nl ? size_t(static_cast<const char*>(nl) - data_) + 1 : size_;
    }
    // from (行の頭) から後ろで、key 以上の最初の行の頭
    size_t lower_bound(const std::string& key, size_t from) const {
        size_t lo = from, hi = size_;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            while (mid > lo && data_[mid - 1] != '\n') mid--;
            const size_t n = std::min(key.size(), size_ - mid);
            const int c = std::memcmp(data_ + mid, key.data(), n);
            if (c < 0 || (c == 0 && n < key.size())) lo = next_line(mid);
            else hi = mid;
        }
        return lo;
    }
    template <class F>
    void emit(size_t p, unsigned mask, F f) const {
        const size_t stop = next_line(p);
        std::string line(data_ + p, stop - p);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1), c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c == std::string::npos || c + 1 >= line.size()) return;
        unsigned bits = 0;
        for (size_t i = b + 1; i < c; i++) {
            const char h = line[i];
            bits = bits * 16 + unsigned(h >= 'a' ? h - 'a' + 10 : h - '0');
        }
        if (bits & mask) f(Word{line.substr(0, a), line.substr(a + 1, b - a - 1), line[c + 1]});
    }

    const char* data_ = nullptr;
    size_t size_ = 0;
};

}  // namespace shunti
