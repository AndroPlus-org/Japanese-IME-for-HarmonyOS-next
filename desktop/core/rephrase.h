// 言い換えと校正 (2026-11-28)。どちらも候補に足すだけで、1 位は変えず、選んでも学習しない
//   言い換え: 変換中の文節の自立語を類義語に替えた候補 (kkc_synonyms.tsv、Sudachi 同義語辞書から tools/make_synonyms.py で作る)
//   校正: 1 位の文にある二重敬語・慣用句の誤り・重言を直した文の候補と、その理由 (kkc_proof.tsv、手で書いた表)
#pragma once
#include <ctime>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "text.h"

namespace shunti {

class Synonyms {
public:
    // tsv = kkc_synonyms.tsv の中身 (UTF-8)。読めた語のグループの数を返す
    int load(const std::string& tsv);
    bool empty() const { return groups_.empty(); }
    // 表記 w の言い換え (w 自身と同じ語の異表記を除く)。グループの並びのまま max 個まで
    std::vector<u16> lookup(const u16& w, size_t max) const;

private:
    struct Item { u16 rep; int lex; };   // lex = グループの中の語の番号 (異表記は同じ番号)
    std::vector<std::vector<Item>> groups_;
    std::unordered_map<u16, std::vector<std::pair<int, int>>> index_;   // 表記 -> (グループ, 語の番号)
};

class Proofreader {
public:
    struct Fix { u16 text, reason; };
    int load(const std::string& tsv);
    bool empty() const { return rules_.empty(); }
    // 文 s を直した文と理由。当たった規則ごとに 1 つ (同じ文になるものはまとめる)。max 個まで
    // skip = 当てない理由 (設定でオフの「ら抜き」)
    std::vector<Fix> check(const u16& s, size_t max = 2, const u16& skip = u16()) const;

private:
    struct Rule { u16 bad, good, reason, unless; };   // unless = この字が続くときは当てない (4 列目。食べれば)
    std::vector<Rule> rules_;
};

// 文の中の「3月5日（木）」「2027年3月5日木曜日」の曜日が暦と違うとき、曜日を直した文と理由 (2027年は金曜)。
// 年が書かれていなければ、日付の候補と同じく、60 日以上前の日付は来年と見る。now = UNIX 時刻
std::vector<Proofreader::Fix> weekday_fixes(const u16& s, std::time_t now);

}  // namespace shunti
