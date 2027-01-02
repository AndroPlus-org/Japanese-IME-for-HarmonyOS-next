// 打ったとおりに出すもの (URL・メールアドレス) と、式の答え (1+1= → 2)。フォークだけの機能。
// スマホ版 TypedForms.kt と同じ決まり (変えるときは両方)
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "text.h"

namespace shunti {

// 打ったキーの並びが URL かメールアドレスか。URL は 知っている頭 + "://" から、メールアドレスは @ の前後が英数字で、後ろに . があるとき
inline bool is_address(const u16& keys) {
    auto alnum = [](char16_t c) { return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); };
    for (char16_t c : keys) if (c <= 0x20 || c >= 0x7F) return false;
    const size_t s = keys.find(u"://");
    if (s != u16::npos) {
        u16 head = keys.substr(0, s);
        for (char16_t& c : head) if (c >= u'A' && c <= u'Z') c = char16_t(c + 32);
        for (const char16_t* k : {u"http", u"https", u"ftp", u"ftps", u"sftp", u"ssh", u"git", u"file", u"ws", u"wss", u"rtsp", u"smb"})
            if (head == k) return true;
        return false;
    }
    const size_t at = keys.find(u'@');
    if (at == u16::npos || at == 0 || at + 1 >= keys.size() || !alnum(keys[0]) || !alnum(keys[at - 1]) || !alnum(keys[at + 1])) return false;
    for (size_t i = 0; i < at; i++) if (!alnum(keys[i]) && u16(u"._%+-").find(keys[i]) == u16::npos) return false;
    for (size_t i = at + 1; i < keys.size(); i++) if (!alnum(keys[i]) && u16(u".-").find(keys[i]) == u16::npos) return false;
    return keys.find(u'.', at) != u16::npos;
}

// 読みの終わりの「式 =」の答え。at = 式の始まりの位置。式でなければ空。四則とかっこだけ
inline u16 calc_answer(const u16& reading, size_t& at) {
    u16 s = to_halfwidth_ascii(reading);
    for (char16_t& c : s) {
        if (c == u'×' || c == u'✕') c = u'*';
        else if (c == u'÷' || c == u'・') c = u'/';
        else if (c == u'ー' || c == u'−' || c == u'－') c = u'-';
        else if (c == u'。') c = u'.';
    }
    if (s.size() < 4 || s.size() != reading.size() || s.back() != u'=') return u16();
    const size_t end = s.size() - 1;
    at = end;
    while (at > 0 && u16(u"0123456789.+-*/()").find(s[at - 1]) != u16::npos) at--;
    while (at < end && u16(u".+*/)").find(s[at]) != u16::npos) at++;   // 前の文の記号 (・ など) は式に入れない
    if (at > 0 && s[at] == u'-') at++;                                  // 文の中の ー は長音のことがある
    struct Parser {
        const u16& s;
        size_t i, end;
        bool ok = true;
        int ops = 0, depth = 0;
        double number() {
            std::string t;
            int dots = 0;
            while (i < end && ((s[i] >= u'0' && s[i] <= u'9') || s[i] == u'.')) { dots += s[i] == u'.'; t += char(s[i++]); }
            if (t.empty() || dots > 1 || t.size() > 15 || t.front() == '.' || t.back() == '.') { ok = false; return 0; }
            double v = 0, unit = 1;
            bool frac = false;
            for (char c : t) {
                if (c == '.') { frac = true; continue; }
                v = v * 10 + (c - '0');
                if (frac) unit *= 10;
            }
            return v / unit;
        }
        double factor() {
            if (i < end && s[i] == u'-') { i++; return -factor_plain(); }
            return factor_plain();
        }
        double factor_plain() {
            if (i >= end) { ok = false; return 0; }
            if (s[i] != u'(') return number();
            if (++depth > 20) { ok = false; return 0; }
            i++;
            const double v = sum();
            if (i >= end || s[i] != u')') { ok = false; return 0; }
            i++;
            depth--;
            return v;
        }
        double product() {
            double v = factor();
            while (ok && i < end && (s[i] == u'*' || s[i] == u'/')) {
                const bool mul = s[i++] == u'*';
                const double w = factor();
                ops++;
                if (!mul && w == 0) { ok = false; return 0; }
                v = mul ? v * w : v / w;
            }
            return v;
        }
        double sum() {
            double v = product();
            while (ok && i < end && (s[i] == u'+' || s[i] == u'-')) {
                const bool add = s[i++] == u'+';
                const double w = product();
                ops++;
                v = add ? v + w : v - w;
            }
            return v;
        }
    } p{s, at, end};
    double v = p.sum();
    if (!p.ok || p.i != end || p.ops == 0 || !std::isfinite(v) || std::fabs(v) >= 1e15) return u16();
    char buf[64];
    if (v == std::floor(v)) std::snprintf(buf, sizeof buf, "%.0f", v == 0 ? 0.0 : v);
    else {   // 割り切れないときは小数 10 桁まで。後ろの 0 は落とす
        std::snprintf(buf, sizeof buf, "%.10f", v);
        std::string t = buf;
        if (t.size() > 17 && t.find('.') != std::string::npos) t.resize(std::max(t.find('.') + 5, size_t(17)));   // 誤差の出る桁は見せない
        while (!t.empty() && t.back() == '0') t.pop_back();
        if (!t.empty() && t.back() == '.') t.pop_back();
        if (t == "-0" || t == "0") return u16();
        std::snprintf(buf, sizeof buf, "%s", t.c_str());
    }
    u16 out;
    for (const char* c = buf; *c; c++) out += char16_t(*c);
    return out;
}

// 日付・時刻の候補の形 (数字の並びを 0、曜日を 曜 に置き換えたもの)。よく選ぶ形を覚えるのに使う。
// 月・日を 2 桁にそろえた 2027/01/02 は、2027/1/2 と分けて 0/0/0* にする
inline u16 date_shape(const u16& x) {
    u16 out;
    size_t digits = 0;
    for (size_t i = 0; i < x.size(); i++) {
        if (x[i] >= u'0' && x[i] <= u'9') {
            digits++;
            if (i == 0 || x[i - 1] < u'0' || x[i - 1] > u'9') out += u'0';
            continue;
        }
        const bool day = u16(u"日月火水木金土").find(x[i]) != u16::npos && i > 0 && (x[i - 1] == u'(' || x[i - 1] == u'（');
        out += day ? u'曜' : x[i];
    }
    if (out == u"0") out += char16_t(u'0' + std::min<size_t>(digits, 9));   // 数字だけ: 20261225 と 261225 を分ける
    if (x.find(u"/0") != u16::npos) out += u'*';
    return out;
}

}  // namespace shunti
