// 分野別の追加辞書の語を、変換の網 (kkc_user_*) に入れる。Windows・Linux 版 (Converter) と Android 版 (field_jni.inc) で使う。フォークだけの機能
#pragma once
#include <algorithm>
#include <string>
#include <unordered_set>

#include "../../entry/src/main/cpp/engine.h"   // converter.h を読む側の全部に、このフォルダの指定があるわけではない
#include "field_words.h"

namespace shunti {

class FieldFeed {
public:
    // kkc_user_clear の後に呼ぶ (入れた語も消えているので、次の変換で入れ直す)
    void cleared() { fed_.clear(); }
    bool any() const { return !fed_.empty(); }

    // kana に読みが出てくる語を網に入れる。打った読みに出た語だけなので、表が大きくてもメモリを使わない。一度入れた語はそのまま残す
    void feed(kkc_engine* e, const FieldWords& words, unsigned mask, const u16& kana) {
        words.each_in(kana, mask, [&](const FieldWords::Word& w) {
            if (!fed_.insert(w.reading + '\t' + w.surface).second) return;
            const u16 r = from_utf8(w.reading), s = from_utf8(w.surface);
            auto p = [](const u16& x) { return reinterpret_cast<const uint16_t*>(x.data()); };
            if (kkc_has_word(e, p(r), int(r.size()), p(s), int(s.size()))) return;
            const bool rival = w.pos < 'a';   // 同じ読みの普段の語がある
            const char pos = char(w.pos | 0x20);
            const u16 tr = pos == 'p' ? u"やまだ" : pos == 'l' ? u"とうきょう" : u"ねこ", ts = pos == 'p' ? u"山田" : pos == 'l' ? u"東京" : u"猫";
            // 普段の語より前に出ないように、代表語よりずっと高いコストにする。短い読みは、ほかの語の途中にも当たるので、さらに高く。
            // 量は、普段の文 10,394 件の 1 位の正解が減らないように決めた (tools/field_words/README.md)
            const int bonus = (rival ? -4000 : -2000) - 1000 * std::max(0, 4 - int(r.size()));
            // 読みの短い語と 1 字の語は、同じ読みの普段の語があれば、その読みだけを変換したときにだけ出す (「あとで」が「趾で」にならないように)
            const bool whole = rival && (r.size() <= 3 || s.size() == 1);
            kkc_user_add_like2(e, p(r), int(r.size()), p(s), int(s.size()), p(tr), int(tr.size()), p(ts), int(ts.size()), bonus, whole ? 1 : 0);
        });
    }

private:
    std::unordered_set<std::string> fed_;   // 入れた語 (読み TAB 表記)
};

}  // namespace shunti
