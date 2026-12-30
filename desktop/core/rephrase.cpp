#include "rephrase.h"

#include <sstream>

namespace shunti {

static std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> out;
    size_t a = 0;
    while (true) {
        size_t b = s.find(d, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}

int Synonyms::load(const std::string& tsv) {
    groups_.clear();
    index_.clear();
    std::istringstream in(tsv);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const int g = int(groups_.size());
        std::vector<Item> items;
        int lex = 0;
        for (auto& t : split(line, '\t')) {
            if (t.empty()) continue;
            const bool key = t[0] != '!';
            auto forms = split(key ? t : t.substr(1), '=');
            if (forms.empty() || forms[0].empty()) continue;
            items.push_back({from_utf8(forms[0]), lex});
            if (key)
                for (auto& f : forms)
                    if (!f.empty()) index_[from_utf8(f)].push_back({g, lex});
            lex++;
        }
        if (items.size() >= 2) groups_.push_back(std::move(items));
        else
            for (auto& kv : index_)   // 使わないグループを指した索引を外す (めったに無い)
                for (size_t i = kv.second.size(); i-- > 0;)
                    if (kv.second[i].first == g) kv.second.erase(kv.second.begin() + long(i));
    }
    return int(groups_.size());
}

std::vector<u16> Synonyms::lookup(const u16& w, size_t max) const {
    std::vector<u16> out;
    auto it = index_.find(w);
    if (it == index_.end()) return out;
    for (auto& [g, lex] : it->second) {
        for (auto& item : groups_[size_t(g)]) {
            if (out.size() >= max) return out;
            if (item.lex == lex || item.rep == w) continue;
            bool dup = false;
            for (auto& x : out) dup = dup || x == item.rep;
            if (!dup) out.push_back(item.rep);
        }
    }
    return out;
}

int Proofreader::load(const std::string& tsv) {
    rules_.clear();
    std::istringstream in(tsv);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto f = split(line, '\t');
        if (f.size() < 3 || f[0].empty() || f[0] == f[1]) continue;
        rules_.push_back({from_utf8(f[0]), from_utf8(f[1]), from_utf8(f[2]), f.size() > 3 ? from_utf8(f[3]) : u16()});
    }
    return int(rules_.size());
}

std::vector<Proofreader::Fix> Proofreader::check(const u16& s, size_t max, const u16& skip) const {
    std::vector<Fix> out;
    for (auto& r : rules_) {
        if (out.size() >= max) break;
        if (!skip.empty() && r.reason == skip) continue;
        u16 t = s;
        for (size_t at = t.find(r.bad); at != u16::npos;) {   // 同じ誤りが文に 2 つあれば両方直す
            const size_t next = at + r.bad.size();
            if (!r.unless.empty() && t.compare(next, r.unless.size(), r.unless) == 0) { at = t.find(r.bad, next); continue; }
            t.replace(at, r.bad.size(), r.good);
            at = t.find(r.bad, at + r.good.size());
        }
        if (t == s) continue;
        bool dup = false;
        for (auto& x : out) dup = dup || x.text == t;
        if (!dup) out.push_back({t, r.reason});
    }
    return out;
}

namespace {

// at から数を読む (半角・全角・漢数字。三十一・二十・〇)。読めた字数を返す (0 = 数でない)
size_t read_number(const u16& s, size_t at, int& v) {
    v = 0;
    size_t i = at;
    while (i < s.size() && i - at < 4) {
        const char16_t c = s[i];
        const int d = c >= u'0' && c <= u'9' ? c - u'0' : c >= u'０' && c <= u'９' ? c - u'０' : -1;
        if (d < 0) break;
        v = v * 10 + d;
        i++;
    }
    if (i > at) return i - at;
    static const u16 K = u"〇一二三四五六七八九";
    bool ten = false;
    int one = 0;
    for (; i < s.size() && i - at < 4; i++) {
        const size_t k = K.find(s[i]);
        if (s[i] == u'十') { v = (one ? one : 1) * 10; one = 0; ten = true; }
        else if (k != u16::npos) one = ten || one == 0 ? int(k) : one * 10 + int(k);
        else break;
    }
    v += one;
    return i - at;
}

int64_t day_number(int y, int m, int d) {   // 1970-01-01 = 0
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

}  // namespace

std::vector<Proofreader::Fix> weekday_fixes(const u16& s, std::time_t now) {
    static const u16 DOW = u"日月火水木金土";
    std::vector<Proofreader::Fix> out;
    for (size_t g = s.find(u'月'); g != u16::npos; g = s.find(u'月', g + 1)) {
        // 月の前の数 (と、その前の 2027年)
        size_t a = g;
        int mo = 0, day = 0, year = 0;
        for (size_t b = g; b > 0 && g - b < 3; b--) { int v; if (read_number(s, b - 1, v) == g - b + 1) { a = b - 1; mo = v; } else break; }
        if (a == g || mo < 1 || mo > 12) continue;
        if (a > 0 && s[a - 1] == u'年')
            for (size_t b = a - 1; b > 0 && a - b <= 4; b--) { int v; if (read_number(s, b - 1, v) == a - b) year = v; else break; }
        if (a > 0 && s[a - 1] == u'年' && (year < 1900 || year > 2100)) continue;   // 令和 9年 など
        const size_t n = read_number(s, g + 1, day);
        size_t p = g + 1 + n;
        static const int LAST[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if (n == 0 || day < 1 || day > LAST[mo - 1] || p >= s.size() || s[p] != u'日') continue;
        p++;
        // （木）・(木曜日)・木曜日・の木曜日
        if (p < s.size() && s[p] == u'の') p++;
        const bool paren = p < s.size() && (s[p] == u'（' || s[p] == u'(');
        if (paren) p++;
        if (p + 1 >= s.size()) continue;
        const size_t w = DOW.find(s[p]);
        if (w == u16::npos || !(s[p + 1] == u'曜' || (paren && (s[p + 1] == u'）' || s[p + 1] == u')')))) continue;
        if (!year) {
            std::tm lt{};
#ifdef _WIN32
            localtime_s(&lt, &now);
#else
            localtime_r(&now, &lt);
#endif
            year = lt.tm_year + 1900;
            if (day_number(year, lt.tm_mon + 1, lt.tm_mday) - day_number(year, mo, day) >= 60) year++;
        }
        if (mo == 2 && day == 29 && !(year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))) continue;
        const size_t right = size_t(((day_number(year, mo, day) + 4) % 7 + 7) % 7);   // 1970-01-01 は木曜
        if (right == w) continue;
        u16 t = s;
        t[p] = DOW[right];
        out.push_back({t, from_utf8(std::to_string(year)) + u"年は" + DOW[right] + u"曜"});
    }
    return out;
}

}  // namespace shunti
