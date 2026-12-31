// 英語の予測 (Git → GitHub) に使う英単語の一覧 (desktop/data/english_words.tsv、作り方は tools/english_words)。
// 1 行に 1 語、よく使う順。行を足す・消す・並べ替えるだけで直せる。小さいので表は組み立てず、置いた場所のまま頭から探す
#pragma once
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include "text.h"

namespace shunti {
namespace english {

inline bool is_up(char16_t c) { return c >= u'A' && c <= u'Z'; }
inline bool is_low(char16_t c) { return c >= u'a' && c <= u'z'; }
inline bool is_alnum(char16_t c) { return is_up(c) || is_low(c) || (c >= u'0' && c <= u'9'); }
inline char16_t lower(char16_t c) { return is_up(c) ? char16_t(c + 32) : c; }
inline u16 lower(u16 s) { for (auto& c : s) c = lower(c); return s; }
inline bool is_word(const u16& s) {
    if (s.empty() || !(is_up(s[0]) || is_low(s[0]))) return false;
    for (char16_t c : s) if (!is_alnum(c)) return false;
    return true;
}

// 小文字だけの語は、打った大文字に合わせる (Dev → Development、DEV → DEVELOPMENT)。大文字の混ざる語 (GitHub) はそのまま
inline u16 match_case(u16 word, const u16& typed) {
    for (char16_t c : word) if (is_up(c)) return word;
    if (word.empty() || typed.size() < 2 || !is_up(typed[0])) return word;
    bool all = true;
    for (char16_t c : typed) all = all && !is_low(c);
    if (all) { for (auto& c : word) if (is_low(c)) c = char16_t(c - 32); }
    else if (is_low(word[0])) word[0] = char16_t(word[0] - 32);
    return word;
}

}  // namespace english

class EnglishWords {
public:
    bool enabled = true;   // 設定「英単語の続きを予測する」

    // data = english_words.tsv の中身。この物を使うあいだ、呼ぶ側が持っておく
    void attach(const char* data, size_t size) { data_ = data; size_ = size; }
    bool ready() const { return enabled && size_ > 0; }

    // key (小文字) で始まり、key より長い語を、よく使う順に max 個まで。上から top_lines 行だけを見る (0 = 全部)
    std::vector<u16> find(const u16& key, size_t max, size_t top_lines = 0) const {
        std::vector<u16> out;
        if (key.empty()) return out;
        const char *p = data_, *end = data_ + size_;
        for (size_t line = 0; p < end && out.size() < max && (!top_lines || line < top_lines); line++) {
            const char* w = p;
            const void* nl = std::memchr(p, '\n', size_t(end - p));
            p = nl ? static_cast<const char*>(nl) : end;
            size_t n = size_t(p - w);
            if (p < end) p++;
            if (n && w[n - 1] == '\r') n--;
            if (n <= key.size()) continue;
            size_t i = 0;
            while (i < key.size() && english::lower(char16_t(static_cast<unsigned char>(w[i]))) == key[i]) i++;
            if (i == key.size()) out.emplace_back(w, w + n);   // 中身は ASCII だけ
        }
        return out;
    }

    // key (小文字) と同じ綴りの語があるか
    bool has(const u16& key) const {
        const char *p = data_, *end = data_ + size_;
        while (!key.empty() && p < end) {
            const char* w = p;
            const void* nl = std::memchr(p, '\n', size_t(end - p));
            p = nl ? static_cast<const char*>(nl) : end;
            size_t n = size_t(p - w);
            if (p < end) p++;
            if (n && w[n - 1] == '\r') n--;
            if (n != key.size()) continue;
            size_t i = 0;
            while (i < n && english::lower(char16_t(static_cast<unsigned char>(w[i]))) == key[i]) i++;
            if (i == n) return true;
        }
        return false;
    }

private:
    const char* data_ = nullptr;
    size_t size_ = 0;
};

}  // namespace shunti
