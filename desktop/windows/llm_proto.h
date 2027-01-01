// 変換の常駐 (shunti_host.exe) と、大きな AI のプロセス (shunti_llm.exe) のやりとりの形 (フォークだけの機能)。
// 標準入力・標準出力に [u32 長さ][中身]。初めに shunti_llm.exe が Hello を 1 つ返し、そのあとは Request に Reply を 1 つずつ返す。字は UTF-8。
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace shunti {
namespace llm {

struct Hello { bool ok = false, gpu = false; std::string device; float load_ms = 0, score_ms = 0; };   // score_ms = 短い文の 2 つの候補に点を付ける時間
struct Request { uint32_t id = 0; std::string ctx; std::vector<std::string> cands; };
struct Reply { uint32_t id = 0; bool ok = false; float ms = 0; std::vector<float> scores; };

struct Put {
    std::string b;
    template <class T> Put& raw(const T& v) { b.append(reinterpret_cast<const char*>(&v), sizeof v); return *this; }
    Put& str(const std::string& s) { raw(uint32_t(s.size())); b += s; return *this; }
};
struct Get {
    const std::string& b;
    size_t at = 0;
    bool ok = true;
    explicit Get(const std::string& s) : b(s) {}
    template <class T> T raw() { T v{}; if (!ok || b.size() - at < sizeof v) { ok = false; return v; } memcpy(&v, b.data() + at, sizeof v); at += sizeof v; return v; }
    std::string str() { const uint32_t n = raw<uint32_t>(); if (!ok || b.size() - at < n) { ok = false; return {}; } at += n; return b.substr(at - n, n); }
};

inline std::string put_hello(const Hello& h) { Put p; p.raw(uint8_t(h.ok)).raw(uint8_t(h.gpu)).str(h.device).raw(h.load_ms).raw(h.score_ms); return p.b; }
inline bool get_hello(const std::string& b, Hello& h) {
    Get g(b); h.ok = g.raw<uint8_t>() != 0; h.gpu = g.raw<uint8_t>() != 0; h.device = g.str(); h.load_ms = g.raw<float>(); h.score_ms = g.raw<float>(); return g.ok;
}
inline std::string put_request(const Request& q) { Put p; p.raw(q.id).str(q.ctx).raw(uint8_t(q.cands.size())); for (auto& c : q.cands) p.str(c); return p.b; }
inline bool get_request(const std::string& b, Request& q) {
    Get g(b); q.id = g.raw<uint32_t>(); q.ctx = g.str(); q.cands.resize(g.raw<uint8_t>()); for (auto& c : q.cands) c = g.str(); return g.ok;
}
inline std::string put_reply(const Reply& r) { Put p; p.raw(r.id).raw(uint8_t(r.ok)).raw(r.ms).raw(uint8_t(r.scores.size())); for (float x : r.scores) p.raw(x); return p.b; }
inline bool get_reply(const std::string& b, Reply& r) {
    Get g(b); r.id = g.raw<uint32_t>(); r.ok = g.raw<uint8_t>() != 0; r.ms = g.raw<float>(); r.scores.resize(g.raw<uint8_t>()); for (float& x : r.scores) x = g.raw<float>(); return g.ok;
}

}  // namespace llm
}  // namespace shunti
