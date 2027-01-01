// 「・」で始まる行で改行したら、次の行も「・」で始める。「・」だけの行で改行したら、その「・」を消して終わる。フォークだけの機能。
// スマホ版 ListMark.kt と同じ決まり (変えるときは両方)。改行はアプリが入れるので、改行の前と後の字を見比べて決める
#pragma once
#include "text.h"

namespace shunti {
namespace list_mark {

constexpr char16_t MARK = u'・';
inline bool is_newline(char16_t c) { return c == u'\n' || c == u'\r' || c == u'\v' || c == 0x2028 || c == 0x2029; }

// left = カーソルの左の字。カーソルのある行が「・」で始まっていれば、行の頭からカーソルまで。違えば空。
// whole = left が文の頭から全部ある (途中で切れていると、行の頭かどうか分からない)
inline u16 line(const u16& left, bool whole) {
    size_t at = left.size();
    while (at > 0 && !is_newline(left[at - 1])) at--;
    if ((at == 0 && !whole) || at >= left.size() || left[at] != MARK) return u16();
    return left.substr(at);
}

enum class After { Wait, Put, Erase };   // まだ改行が見えない・「・」を入れる・「・」と改行を消す

// before = 改行の前に line で取った行、left = 今のカーソルの左の字。erase = 消す字数
inline After after(const u16& before, const u16& left, size_t& erase) {
    size_t n = 0;   // 後ろの改行の数 (\r\n と、段落ごとに 2 つ数えるアプリがある)
    while (n < 2 && n < left.size() && is_newline(left[left.size() - 1 - n])) n++;
    const size_t end = left.size() - n;
    if (n == 0 || before.empty() || end < before.size() || left.compare(end - before.size(), before.size(), before) != 0) return After::Wait;
    if (end > before.size() && !is_newline(left[end - before.size() - 1])) return After::Wait;
    bool only = true;
    for (size_t i = 1; i < before.size(); i++) only = only && (before[i] == u' ' || before[i] == u'　');
    erase = only ? before.size() + n : 0;
    return only ? After::Erase : After::Put;
}

}  // namespace list_mark
}  // namespace shunti
