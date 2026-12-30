// ユーザー辞書の同期。利用者が選んだ 1 つのファイル (Google ドライブなどの同期フォルダの中) を、各端末がマージする。
// このアプリは通信も認証もしない。ファイルを運ぶのは、利用者が入れている Drive などのアプリ。
//
// 辞書の本体は今までどおり userdict.json。そのほかに 2 つのファイルを使う。
//   同期ファイル   … 端末どうしの受け渡し。語ごとの「変更の番号」と「消した」という記録を持つ
//   dict_sync_state.json … 前回の同期の結果 (この端末だけの控え)。今の辞書と比べて、追加・変更・削除を見つける
//
// マージの決まり: 同じ語 (読みと単語) は、番号の大きい方を採る。同じ番号なら、消した記録より残す方、次に品詞などの字の順。
// どの端末も全部の語の控えを持つので、古い写しを読んだり、ほかの端末の分を上書きしたりしても、次の同期で元に戻る。
// 時計は使わない (端末の時計がずれていても同じ結果になる)。
// バックアップから辞書を戻したときは、無くなった語を「消した」と見なさない (戻した後に登録した語が、全部の端末から消えるため)。
//
// 同期ファイルの形 (UTF-8 の JSON、1 語 1 行)。sum は中身の確かめ (書きかけや壊れたファイルをマージしない):
//   {"shunti_dict_sync":1, "note":"…", "words":[
//     {"r":"読み","w":"単語","p":"noun","g":"","k":"パック","n":1},     n = 変更の番号
//     {"r":"読み","w":"単語","n":2,"x":1}                              x = 消した
//   ],"sum":"16 進 16 桁"}
//   sum = 全部の語を並び順に「r TAB w TAB p TAB g TAB k TAB n TAB x LF」とつないだ UTF-8 の FNV-1a 64 ビット (x は 0 か 1)
//
// メモリ: どのファイルも丸ごと読み込まず、1 語ずつ読みながら書く。控えと同期ファイルは語の順に並んでいるので、頭から突き合わせる。
// 覚えておくのは、控えの語ごとに 16 バイトの目印 (Slot) だけ。前回から変わった語が多いときは、作業用のファイルに分けて並べ替える (Changes)。
// 前に見たときから何も変わっていなければ、ファイルの中身のハッシュだけを見て終わる (Options::memo)。
//
// ヘッダーだけにしてあるのは、ビルドのファイルの一覧を変えずに済むように。
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "backup.h"
#include "json.h"
#include "store.h"
#include "text.h"

namespace shunti {
namespace dict_sync {

namespace fs = std::filesystem;

constexpr int FORMAT = 1;
constexpr int MAX_N = 1000000000;
constexpr uintmax_t MAX_BYTES = 64u << 20;
constexpr const char* AUTO_PACK = "未知語";   // 自動で覚えた語のパック (unknown_words.h の UNKNOWN_WORD_PACK と同じ)
// 一度にこの数以上、しかも同期している語の半分より多くが消えていたら、ほかの端末に伝える前に確かめる
constexpr size_t HOLD_MIN = 20;
constexpr size_t KEEP_BACKUPS = 7;

using Key = std::pair<std::string, std::string>;   // 読み, 単語 (UTF-8)

// 品詞・活用・パックの名前。同じ字の物は 1 つだけ持つ (種類は少ないのに、語ごとに持つと表の半分を占める)
class Name {
public:
    Name() : p_(intern(std::string())) {}
    Name(const std::string& s) : p_(intern(s)) {}
    Name(const char* s) : p_(intern(s)) {}
    operator const std::string&() const { return *p_; }
    bool empty() const { return p_->empty(); }
    bool operator==(const Name& o) const { return p_ == o.p_; }
    bool operator<(const Name& o) const { return *p_ < *o.p_; }

private:
    static const std::string* intern(const std::string& s) {
        static std::mutex m;
        static std::set<std::string> all;
        std::lock_guard<std::mutex> g(m);
        return &*all.insert(s).first;
    }
    const std::string* p_;
};

struct Rec {
    int n = 0;
    bool alive = false;
    Name pos, group, pack;
    bool here = false;   // 控えだけが持つ: 前回の同期の後、この端末の辞書にあった
    bool same_word(const Rec& o) const { return pos == o.pos && group == o.group && pack == o.pack; }
    bool same(const Rec& o) const { return n == o.n && alive == o.alive && same_word(o); }
    bool newer_than(const Rec& o) const {
        return std::tie(o.n, o.alive, o.pos, o.group, o.pack) < std::tie(n, alive, pos, group, pack);
    }
};
using Table = std::map<Key, Rec>;

inline bool same_table(const Table& a, const Table& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](auto& x, auto& y) { return x.first == y.first && x.second.same(y.second); });
}

enum class Code {
    Ok,
    NotSetUp,        // 同期ファイルを選んでいない
    FileMissing,     // 同期ファイルが無い (Drive が動いていない・消した・移した)
    FileUnreadable,  // 読めない
    FileBroken,      // 書きかけか、壊れている
    NotSyncFile,     // 同期ファイルではない (中身には触らない)
    NewerFormat,     // 新しい版の shunti IME が作った形
    DictUnreadable,  // この端末の辞書を読めない
    DictWriteFailed,
    FileWriteFailed,
    Busy,            // ほかで書き換え中。後でやり直す
};

struct Result {
    Code code = Code::Ok;
    int added = 0, changed = 0, removed = 0;   // この端末の辞書に入れた変更
    int sent = 0;                              // 同期ファイルに入れた変更
    int held = 0;                              // 確かめを待っている削除の数
};

struct Options {
    fs::path dict;    // userdict.json
    fs::path state;   // dict_sync_state.json
    fs::path file;    // 同期ファイル
    fs::path backup;  // 辞書を書き換える前の控えを置くフォルダ (空なら残さない)
    fs::path restored;   // バックアップから戻す直前に書かれるファイル。これが新しくなっていたら、辞書は戻された物 (無くてもよい)
    bool auto_words = false;   // 自動で覚えた語 (未知語パック) も同期する
    bool create = false;       // 同期ファイルが無ければ作る
    bool repair = false;       // 壊れていたら、この端末の控えから作り直す
    enum class Deletes { Hold, Send, Restore } deletes = Deletes::Hold;   // 大量の削除: 待つ・伝える・消さずに戻す
    std::string* memo = nullptr;   // 何も変えることが無かったときの、ファイルの中身の控え。同じなら次は何も読み込まずに終わる (呼ぶ側が持つ)
    std::function<void(const std::function<void()>&)> locked;   // 辞書を書き換える間だけ、ほかの処理を待たせる (無ければそのまま)
};

// ---------------------------------------------------------------- 同期ファイルと控えの読み書き

struct Hash {   // FNV-1a 64 ビット
    uint64_t h = 14695981039346656037ull;
    void bytes(const char* s, size_t n) { for (size_t i = 0; i < n; i++) { h ^= uint8_t(s[i]); h *= 1099511628211ull; } }
    void put(const std::string& s, char end) { bytes(s.data(), s.size()); bytes(&end, 1); }
    void put(const Key& k, const Rec& r) {
        put(k.first, '\t'); put(k.second, '\t'); put(r.pos, '\t'); put(r.group, '\t'); put(r.pack, '\t');
        put(std::to_string(r.n), '\t'); put(r.alive ? "0" : "1", '\n');
    }
    std::string hex() const {
        char b[20];
        snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
        return b;
    }
};

inline std::string checksum(const Table& t) {
    Hash h;
    for (auto& [k, r] : t) h.put(k, r);
    return h.hex();
}
// 控えのファイルだけが持つもの
struct Local {
    bool held = false;      // 確かめを待っている削除がある
    std::string restored;   // 前回の同期までに見た、バックアップから戻した印の時刻
};

// 同期ファイルと控えの 1 語。local = 控えのファイル (この端末の辞書にあるかの印も書く)
inline std::string table_row(const Key& k, const Rec& r, bool local) {
    std::string o = "{\"r\":" + json::quote(k.first) + ",\"w\":" + json::quote(k.second);
    if (r.alive) {
        o += ",\"p\":" + json::quote(r.pos);
        if (!r.group.empty()) o += ",\"g\":" + json::quote(r.group);
        if (!r.pack.empty()) o += ",\"k\":" + json::quote(r.pack);
    }
    o += ",\"n\":" + std::to_string(r.n);
    if (!r.alive) o += ",\"x\":1";
    if (local && r.here) o += ",\"h\":1";
    return o + "}";
}
// 辞書 (userdict.json) の 1 語。UserDict の保存と同じ形
inline std::string dict_row(const Key& k, const Rec& r) {
    return "  {\"r\":" + json::quote(k.first) + ",\"w\":" + json::quote(k.second) + ",\"p\":" + json::quote(r.pos) + ",\"g\":" + json::quote(r.group) +
           (r.pack.empty() ? std::string() : ",\"k\":" + json::quote(r.pack)) + "}";
}

// 同期ファイルか控えを、語の順に 1 語ずつ書く。put は o << 文字列 の形で受ける物なら何でもよい
template <class O> class TableOut {
public:
    TableOut(O& o, bool local) : o_(o), local_(local) {
        o_ << "{\"shunti_dict_sync\":" + std::to_string(FORMAT) + ",\n";
        if (!local) o_ << "\"note\":" + json::quote("shunti IME の辞書の同期ファイルです。手で書き換えないでください") + ",\n";
        o_ << std::string("\"words\":[");
    }
    void put(const Key& k, const Rec& r) {
        o_ << (n_++ ? ",\n" : "\n") + table_row(k, r, local_);
        sum_.put(k, r);
    }
    void end(const Local& local = Local()) {
        std::string s = "\n],";
        if (local.held) s += "\"held\":true,";
        if (!local.restored.empty()) s += "\"restored\":" + json::quote(local.restored) + ",";
        o_ << s + "\"sum\":\"" + sum_.hex() + "\"}\n";
    }

private:
    O& o_;
    bool local_;
    size_t n_ = 0;
    Hash sum_;
};
struct TextOut { std::string s; TextOut& operator<<(const std::string& t) { s += t; return *this; } };
inline std::string to_json(const Table& t) {
    TextOut o;
    TableOut<TextOut> w(o, false);
    for (auto& [k, r] : t) w.put(k, r);
    w.end();
    return std::move(o.s);
}

// JSON を少しずつ読む。大きい配列と一番外の {} だけを 1 つずつ取り出し、中の値は json::Parser で読む
class Stream {
public:
    explicit Stream(const fs::path& p, size_t window = 1 << 14) : in_(p, std::ios::binary), file_(true), window_(window) { bad_ = !in_; }
    explicit Stream(std::string s) : buf_(std::move(s)) {}
    bool bad() const { return bad_; }   // ファイルを読めなかった (形が違うのではなく)

    // 配列: open_array の後、item が false になるまで読む。最後まで読めたなら closed
    bool open_array() { closed_ = false; first_ = true; return open('['); }
    bool item(json::Value& v) {
        if (first_ ? open(']') : !open(',')) { closed_ = first_ || open(']'); return false; }
        first_ = false;
        return value(v);
    }
    bool closed() const { return closed_; }
    template <class F> bool each_item(F f) {
        if (!open_array()) return false;
        for (json::Value v; item(v); ) f(v);
        return closed_;
    }
    // {}: 名前ごとに f(名前) を呼ぶ (f の中で value か each_item を呼んで値を読む)
    template <class F> bool each_member(F f) {
        if (!open('{')) return false;
        if (open('}')) return true;
        for (;;) {
            json::Value k;
            if (!value(k) || k.type != json::Value::String || !open(':') || !f(k.str)) return false;
            if (open('}')) return true;
            if (!open(',')) return false;
        }
    }
    bool value(json::Value& v) {
        v = json::Value();
        return take() && json::Parser(raw_).parse(v);
    }
    bool array_here() { return space() == '['; }
    bool at_end() { return space() < 0 && !bad_; }
    std::string head(size_t n) { while (buf_.size() - i_ < n && fill()) {} return buf_.substr(i_, n); }
    void skip(size_t n) { i_ += n; }
    void skip_bom() { while (head(3) == "\xEF\xBB\xBF") skip(3); }

private:
    bool fill() {
        if (!file_ || bad_) return false;
        buf_.erase(0, i_);
        i_ = 0;
        const size_t had = buf_.size();
        buf_.resize(had + window_);
        in_.read(&buf_[had], std::streamsize(window_));
        buf_.resize(had + size_t(in_.gcount()));
        bad_ = in_.bad();
        return buf_.size() > had;
    }
    int peek() { return i_ < buf_.size() || fill() ? uint8_t(buf_[i_]) : -1; }
    int space() {
        int c;
        while ((c = peek()) == ' ' || c == '\t' || c == '\n' || c == '\r') i_++;
        return c;
    }
    bool open(char c) {
        if (space() != uint8_t(c)) return false;
        i_++;
        return true;
    }
    // 値 1 つ分の字を raw_ に取り出す (正しい形かは json::Parser が見る)
    bool take() {
        raw_.clear();
        int c = space(), depth = 0;
        const bool nested = c == '{' || c == '[';
        bool quoted = false, escaped = false;
        for (; c >= 0; c = peek()) {
            if (!nested && !quoted && !raw_.empty() && (c == ',' || c == ':' || c == ']' || c == '}' || c == ' ' || c == '\t' || c == '\n' || c == '\r')) break;
            raw_.push_back(char(c));
            i_++;
            if (escaped) escaped = false;
            else if (quoted && c == '\\') escaped = true;
            else if (c == '"') { quoted = !quoted; if (!quoted && !nested) break; }
            else if (!quoted && (c == '{' || c == '[')) depth++;
            else if (!quoted && (c == '}' || c == ']') && --depth == 0) break;
        }
        return !raw_.empty();
    }

    std::ifstream in_;
    bool file_ = false, bad_ = false, first_ = true, closed_ = false;
    size_t window_ = 0, i_ = 0;
    std::string buf_, raw_;
};

inline bool read_row(const json::Value& o, Key& k, Rec& r) {
    const json::Value* n = o.type == json::Value::Object ? o.get("n") : nullptr;
    if (!n || n->type != json::Value::Number || !(n->num >= 1 && n->num <= MAX_N)) return false;
    k = Key{o.get_str("r"), o.get_str("w")};
    r = Rec();
    r.n = int(n->num);
    r.alive = o.get("x") == nullptr;
    if (r.alive) { r.pos = o.get_str("p", "noun"); r.group = o.get_str("g"); r.pack = o.get_str("k"); }
    r.here = o.get("h") != nullptr;
    return !k.first.empty() && !k.second.empty();
}

// 同期ファイルか控えを、1 語ずつ f(Key&&, Rec&&) に渡す。sum が合うかは呼ぶ側が確かめる (Ok でなければ、渡した語は捨てること)
template <class F> Code scan(Stream& s, std::string& sum, Local* local, F f) {
    sum = checksum(Table());
    s.skip_bom();
    if (s.head(256).find("\"shunti_dict_sync\"") == std::string::npos) {
        // 空のファイルは、作られたばかりのファイル (スマホのファイル選択で作ったときなど)。0 が並ぶのは、書いている途中で電源が落ちた物
        if (s.at_end()) return Code::Ok;
        for (std::string b; !(b = s.head(256)).empty(); s.skip(b.size())) if (b.find_first_not_of('\0') != std::string::npos) return Code::NotSyncFile;
        return Code::FileBroken;
    }
    double ver = -1;
    bool words = false, bad = false;
    sum.clear();
    const bool ok = s.each_member([&](const std::string& name) {
        if (name == "words" && !words && s.array_here()) {
            words = true;
            return s.each_item([&](const json::Value& o) {
                Key k;
                Rec r;
                if (read_row(o, k, r)) f(std::move(k), std::move(r));
                else bad = true;
            });
        }
        json::Value v;
        if (!s.value(v)) return false;
        if (name == "shunti_dict_sync" && v.type == json::Value::Number) ver = v.num;
        else if (name == "sum" && v.type == json::Value::String) sum = v.str;
        else if (local && name == "held") local->held = true;
        else if (local && name == "restored") local->restored = v.str;
        return true;
    }) && s.at_end();
    if (!ok) return Code::FileBroken;
    if (ver < 0) return Code::NotSyncFile;
    if (ver > FORMAT) return Code::NewerFormat;
    return words && !bad ? Code::Ok : Code::FileBroken;
}

inline Code read_table(Stream& s, Table& out) {
    out.clear();
    std::string sum;
    Code c = scan(s, sum, nullptr, [&](Key&& k, Rec&& r) { out.insert_or_assign(out.end(), std::move(k), std::move(r)); });
    if (c == Code::Ok && sum != checksum(out)) c = Code::FileBroken;
    if (c != Code::Ok) out.clear();
    return c;
}
inline Code from_json(const std::string& s, Table& out) { Stream in(s); return read_table(in, out); }

// 確かめ終わった同期ファイルか控えを、頭から 1 語ずつ取り出す
class TableIn {
public:
    Key k;
    Rec r;
    bool more = false;   // k と r に語がある
    explicit TableIn(const fs::path& p) : used_(!p.empty()), s_(p) {   // p が空なら、語が無いファイルと同じ
        if (!used_ || s_.bad()) return;
        s_.skip_bom();
        s_.each_member([&](const std::string& name) {   // words の頭で止める
            json::Value v;
            return name == "words" && s_.array_here() ? !(more = s_.open_array()) : s_.value(v);
        });
        if (more) next();
    }
    void next() { json::Value v; more = s_.item(v) && read_row(v, k, r); }
    bool bad() const { return used_ && s_.bad(); }

private:
    bool used_;
    Stream s_;
};

// 書き出すファイル。close(true) はディスクへ書き切る (電源が落ちたときに、空のファイルへ置き換わらないように)
class FileOut {
public:
    explicit FileOut(const fs::path& p) {
#ifdef _WIN32
        f_ = _wfopen(p.c_str(), L"wb");
#else
        f_ = fopen(p.c_str(), "wb");
#endif
        ok_ = f_ != nullptr;
    }
    ~FileOut() { close(false); }
    FileOut(const FileOut&) = delete;
    FileOut& operator=(const FileOut&) = delete;
    FileOut& operator<<(const std::string& s) { write(s.data(), s.size()); return *this; }
    void write(const char* s, size_t n) { ok_ = ok_ && fwrite(s, 1, n, f_) == n; }
    bool close(bool sync) {
        if (!f_) return ok_;
        ok_ = fflush(f_) == 0 && ok_;
#ifdef _WIN32
        if (sync) ok_ = _commit(_fileno(f_)) == 0 && ok_;
#else
        if (sync) ok_ = fsync(fileno(f_)) == 0 && ok_;
#endif
        ok_ = fclose(f_) == 0 && ok_;
        f_ = nullptr;
        return ok_;
    }

private:
    FILE* f_ = nullptr;
    bool ok_ = false;
};

// 書き終えたファイルを、名前を替えて置き換える。時刻は必ず進める (write_file_atomic と同じ)
inline bool replace_file(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    const auto before = fs::last_write_time(to, ec);
    const bool had = !ec;
    fs::rename(from, to, ec);
    if (ec) return false;
    if (had && fs::last_write_time(to, ec) <= before && !ec) fs::last_write_time(to, before + std::chrono::milliseconds(1), ec);
    return true;
}

// ファイルの中身を少しずつ読んで f(字, 数) に渡し、中身のハッシュを返す。読めなければ空、無ければ "-"
template <class F> std::string read_through(const fs::path& p, F f) {
    std::error_code ec;
    if (fs::status(p, ec).type() == fs::file_type::not_found) return "-";
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return std::string();
    const std::streamoff size = in.tellg();
    in.seekg(0);
    Hash h;
    std::streamoff n = 0;
    std::vector<char> b(1 << 16);
    while (in.read(b.data(), std::streamsize(b.size())) || in.gcount() > 0) {
        h.bytes(b.data(), size_t(in.gcount()));
        f(b.data(), size_t(in.gcount()));
        n += in.gcount();
    }
    // 読んでいる間に大きさが変わったら、読めなかったことにする
    return in.bad() || size < 0 || n != size ? std::string() : h.hex() + ":" + std::to_string(n);
}
inline std::string hash_file(const fs::path& p) { return read_through(p, [](const char*, size_t) {}); }

// 同期ファイルを作業用のファイルに写す。後の処理は写しだけを見る (Drive が途中で書き換えても混ざらない。Drive のファイルを長く開かない)
inline Code copy_shared(const fs::path& p, const fs::path& to, std::string& hash) {
    std::error_code ec;
    const auto st = fs::status(p, ec);   // リンクなら先を見る
    if (st.type() == fs::file_type::not_found) return Code::FileMissing;
    if (ec || !fs::is_regular_file(st)) return Code::FileUnreadable;
    const auto n = fs::file_size(p, ec);
    if (ec) return Code::FileUnreadable;
    if (n > MAX_BYTES) return Code::NotSyncFile;
    FileOut out(to);
    hash = read_through(p, [&](const char* s, size_t k) { out.write(s, k); });
    if (hash.empty() || hash == "-") return Code::FileUnreadable;
    return out.close(false) ? Code::Ok : Code::DictWriteFailed;
}

// 同期ファイルは、別名に書いて置き換えるのではなく、そのまま上書きする。置き換えると、リンクが普通のファイルに変わったり、
// Drive で別のファイルとして扱われて、ほかの端末で選んだファイルとのつながりが切れたりするため。
// 書いている途中を読まれても、sum が合わないのでマージされない
inline bool write_shared(const fs::path& from, const fs::path& to) {
    FileOut out(to);
    const std::string h = read_through(from, [&](const char* s, size_t n) { out.write(s, n); });
    return out.close(false) && !h.empty() && h != "-";
}

// 辞書を書き換える前の控え。1 日 1 つ (その日の最初の変更の前)、新しい方から 7 つ残す
inline void backup_dict(const fs::path& dict, const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::exists(dict, ec)) return;
    fs::create_directories(dir, ec);
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char name[40];
    std::strftime(name, sizeof name, "userdict-%Y%m%d.json", &tm);
    if (fs::exists(dir / name, ec)) return;
    fs::copy_file(dict, dir / name, ec);
    std::vector<fs::path> all;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = to_utf8(it->path().filename().u16string());
        if (n.size() == 22 && n.compare(0, 9, "userdict-") == 0) all.push_back(it->path());
    }
    std::sort(all.begin(), all.end());
    for (size_t i = 0; i + KEEP_BACKUPS < all.size(); i++) fs::remove(all[i], ec);
}

// ---------------------------------------------------------------- 同期

struct Restore { std::string stamp; bool now = false, writing = false; };   // 印の時刻・前回の同期の後に戻した・戻している途中

inline Restore restored_since(const Options& op, const std::string& seen) {
    Restore r;
    std::error_code ec;
    if (op.restored.empty()) return r;
    const auto mark = fs::last_write_time(op.restored, ec);
    if (ec) { r.stamp = seen; return r; }
    r.stamp = std::to_string(static_cast<long long>(mark.time_since_epoch().count()));
    if (r.stamp == seen) return r;
    // 印の時刻を控えていない: 同期を始めたときか、この仕組みの無い版の控え。控えより新しい印だけを見る
    if (seen.empty()) {
        const auto st = fs::last_write_time(op.state, ec);
        if (ec || mark <= st) return r;
    }
    // 印を書いてから辞書を書くまでの間は待つ。1 分たっても辞書が古いままなら、途中で止まったと見て進める
    const auto dict = fs::last_write_time(op.dict, ec);
    if ((ec || dict < mark) && fs::file_time_type::clock::now() - mark < std::chrono::minutes(1)) r.writing = true;
    r.now = true;
    return r;
}

// 作業用のファイル (控えと同じフォルダ)。終わったら消す
class Work {
public:
    explicit Work(const fs::path& base) : base_(base) {}
    ~Work() { std::error_code ec; for (auto& p : made_) fs::remove(p, ec); }
    Work(const Work&) = delete;
    Work& operator=(const Work&) = delete;
    fs::path path(const std::string& name) {
        fs::path p = base_;
        p += ".work-" + name;
        if (std::find(made_.begin(), made_.end(), p) == made_.end()) made_.push_back(p);
        return p;
    }

private:
    fs::path base_;
    std::vector<fs::path> made_;
};

// 控えの語の目印。語は 64 ビットのハッシュで見分ける (10 万語でも、違う語が重なるのは 10 億回に 1 回より少ない)
struct Slot {
    enum : unsigned { Alive = 1, Here = 2, InDict = 4, Edited = 8 };   // 登録されている・前回の辞書にあった・今の辞書にある・この端末で直した
    uint64_t key;
    uint64_t word : 56, flags : 8;   // word = 品詞・活用・パックのハッシュ
};
inline uint64_t key_hash(const Key& k) { Hash h; h.put(k.first, '\t'); h.put(k.second, '\n'); return h.h; }
inline uint64_t word_hash(const Rec& r) {
    Hash h;
    h.put(r.pos, '\t'); h.put(r.group, '\t'); h.put(r.pack, '\n');
    return h.h >> 8;
}
template <class T> T* find_key(std::vector<T>& v, uint64_t key) {   // key の順に並べてある表から探す
    const auto it = std::lower_bound(v.begin(), v.end(), key, [](const T& a, uint64_t b) { return a.key < b; });
    return it != v.end() && it->key == key ? &*it : nullptr;
}
template <class T> void sort_keys(std::vector<T>& v) { std::sort(v.begin(), v.end(), [](const T& a, const T& b) { return a.key < b.key; }); }

// 辞書の 1 語。語として読めなければ false。読み方は UserDict と同じ
inline bool read_word(const json::Value& o, Key& k, Rec& r) {
    if (o.type != json::Value::Object) return false;
    k = Key{to_utf8(from_utf8(o.get_str("r"))), to_utf8(from_utf8(o.get_str("w")))};
    r = Rec();
    r.alive = true;
    r.pos = o.get_str("p", "noun"); r.group = o.get_str("g"); r.pack = o.get_str("k");
    return !k.first.empty() && !k.second.empty();
}

// 辞書の語のうち、控えと違う物。辞書は登録した順なので、語の順に並べ直して取り出す。
// limit 語ごとに作業用のファイルへ移すので、初めての同期で全部の語が入っても、持つのは limit 語まで
class Changes {
public:
    Changes(Work& work, size_t limit) : work_(work), limit_(limit) {}
    void clear() { mem_.clear(); runs_.clear(); ok_ = true; }
    void add(Key&& k, const Rec& r) {   // 同じ語が 2 行あれば、先の行だけを見る
        mem_.emplace(std::move(k), r);
        if (mem_.size() < limit_) return;
        runs_.push_back(work_.path("run" + std::to_string(runs_.size())));
        FileOut out(runs_.back());
        out << std::string("[");
        bool first = true;
        for (auto& [k2, r2] : mem_) { out << (first ? "\n" : ",\n") + dict_row(k2, r2); first = false; }
        out << std::string("]");
        ok_ = out.close(false) && ok_;
        mem_.clear();
    }
    void start() {
        for (auto& p : runs_) {
            in_.push_back(std::make_unique<Run>(p));
            if (in_.back()->s.open_array()) in_.back()->next();
        }
        at_ = mem_.begin();
        pick();
    }
    const Key* key() const { return best_ ? &best_->k : at_ != mem_.end() ? &at_->first : nullptr; }
    const Rec& rec() const { return best_ ? best_->r : at_->second; }
    void next() {
        const Key k = *key();
        for (auto& r : in_) if (r->more && r->k == k) r->next();
        if (at_ != mem_.end() && at_->first == k) ++at_;
        pick();
    }
    bool ok() const { for (auto& r : in_) if (r->s.bad() || (!r->more && !r->s.closed())) return false; return ok_; }

private:
    struct Run {
        Stream s;
        Key k;
        Rec r;
        bool more = false;
        explicit Run(const fs::path& p) : s(p, 1 << 12) {}
        void next() { json::Value v; more = s.item(v) && read_word(v, k, r); }
    };
    void pick() {   // 一番前の語。同じ語なら、先に読んだ方
        best_ = nullptr;
        for (auto& r : in_) if (r->more && (!best_ || r->k < best_->k)) best_ = r.get();
        if (best_ && at_ != mem_.end() && at_->first < best_->k) best_ = nullptr;
    }
    Work& work_;
    size_t limit_;
    Table mem_;
    Table::const_iterator at_;
    std::vector<fs::path> runs_;
    std::vector<std::unique_ptr<Run>> in_;
    const Run* best_ = nullptr;
    bool ok_ = true;
};

// 同期ファイルか控えを全部読んで確かめ、語の順に f(Key, Rec) に渡す。語の順でなければ (このアプリは必ず並べて書く)、
// 並べ直した物を作業用のファイルに書いて p を替え、start を呼んで初めから渡し直す
template <class S, class F> Code check_table(fs::path& p, const fs::path& sorted_copy, Local* local, S start, F f) {
    for (bool again = false;; again = true) {
        start();
        Hash h;
        Key last;
        std::string sum;
        bool sorted = true;
        Code c;
        {
            Stream s(p);
            c = scan(s, sum, local, [&](Key&& k, Rec&& r) {
                sorted = sorted && last < k;
                h.put(k, r);
                f(k, r);
                last = std::move(k);
            });
            if (s.bad()) return Code::FileUnreadable;
        }
        if (c != Code::Ok) return c;
        if (sorted) return sum == h.hex() ? Code::Ok : Code::FileBroken;
        if (again) return Code::FileBroken;
        Table t;
        {
            Stream s(p);
            if ((c = read_table(s, t)) != Code::Ok) return c;
        }
        FileOut out(sorted_copy);
        TableOut<FileOut> w(out, true);
        for (auto& [k, r] : t) w.put(k, r);
        w.end(local ? *local : Local());
        if (!out.close(false)) return Code::DictWriteFailed;
        p = sorted_copy;
    }
}

inline Result sync(const Options& op) {
    Result res;
    auto fail = [&](Code c) { res.code = c; return res; };
    if (op.file.empty()) return fail(Code::NotSetUp);
    std::error_code ec;
    // 前に「変えることが無い」と分かったときと、どのファイルの中身も同じなら、読み込まずに終わる
    auto memo_of = [&](const std::string& dict, const std::string& state, const std::string& file) {
        if (dict.empty() || state.empty() || file.empty()) return std::string();
        std::error_code e;
        const auto mark = op.restored.empty() ? fs::file_time_type::min() : fs::last_write_time(op.restored, e);
        return dict + " " + state + " " + file + " " + (e ? "-" : std::to_string(static_cast<long long>(mark.time_since_epoch().count()))) + (op.auto_words ? " auto" : "");
    };
    const bool plain = !op.repair && op.deletes == Options::Deletes::Hold;
    if (op.memo && plain && !op.memo->empty() && *op.memo == memo_of(hash_file(op.dict), hash_file(op.state), hash_file(op.file))) return res;
    if (op.memo) op.memo->clear();
    fs::create_directories(op.state.parent_path(), ec);
    for (int attempt = 0; attempt < 5; attempt++) {
        Work work(op.state);
        const std::string mark0 = memo_of("d", "s", "f");   // 読み始める前の、戻した印の時刻
        // 1. 同期ファイル
        fs::path shared = work.path("file");
        std::string file_hash = "-";
        Code c = copy_shared(op.file, shared, file_hash);
        const bool missing = c == Code::FileMissing && op.create, blank = c == Code::Ok && fs::file_size(shared, ec) == 0;
        if (missing) { shared.clear(); c = Code::Ok; }
        else if (c == Code::Ok) c = check_table(shared, work.path("file-sorted"), nullptr, [] {}, [](const Key&, const Rec&) {});
        if (blank || (c == Code::FileBroken && op.repair)) { shared.clear(); c = Code::Ok; }
        if (c != Code::Ok) return fail(c);

        // 2. この端末の辞書の写しと、前回の控え
        const fs::path dict = work.path("dict");
        std::string dict_hash;
        {
            FileOut out(dict);
            dict_hash = read_through(op.dict, [&](const char* s, size_t n) { out.write(s, n); });
            if (dict_hash.empty()) return fail(Code::DictUnreadable);
            if (!out.close(false)) return fail(Code::DictWriteFailed);
        }
        bool dict_exists = dict_hash != "-";   // ファイルが無い・壊れていた (退避した) なら、語が減ったのは利用者が消したからではない
        const uintmax_t dict_bytes = dict_exists ? fs::file_size(dict, ec) : 0;
        std::vector<Slot> slots;
        Local was;
        fs::path state = op.state;
        std::string state_hash = hash_file(op.state);
        if (state_hash.empty()) return fail(Code::Busy);   // 控えなしで進めると、消した語が戻る
        Hash before;
        auto forget = [&] { slots.clear(); before = Hash(); };
        if (state_hash == "-") state.clear();
        else {
            slots.reserve(size_t(fs::file_size(op.state, ec) / 64 + 1));
            c = check_table(state, work.path("state-sorted"), &was, forget, [&](const Key& k, const Rec& r) {
                Slot s;
                s.key = key_hash(k);
                s.word = r.alive ? word_hash(r) : 0;
                s.flags = (r.alive ? Slot::Alive : 0u) | (r.here ? Slot::Here : 0u);
                slots.push_back(s);
                before.put(k, r);
                before.put(r.here ? "h" : "", '\n');
            });
            if (c == Code::FileUnreadable || c == Code::DictWriteFailed) return fail(Code::Busy);
            if (c != Code::Ok) { was = Local(); forget(); keep_broken(op.state); state.clear(); state_hash.clear(); }
        }
        sort_keys(slots);
        const Restore back = restored_since(op, was.restored);
        if (back.writing) return fail(Code::Busy);
        // バックアップから戻した辞書: 初めて同期する端末と同じに扱う。戻した語も、同期ファイルにある語も残す
        if (back.now) for (Slot& s : slots) s.flags = s.flags & ~unsigned(Slot::Here);

        // 3. 辞書を読み、控えと同じ語には印を付け、違う語は並べ直す
        const Name auto_pack(AUTO_PACK);
        auto skip = [&](const Rec& r) { return !op.auto_words && r.pack == auto_pack; };   // 同期しない語 (自動で覚えた語)
        Changes changes(work, size_t(std::max<uintmax_t>(1024, dict_bytes / 3000)));
        if (dict_exists) {
            Stream s(dict);
            size_t n = 0;
            const bool ok = s.each_item([&](const json::Value& o) {
                Key k;
                Rec r;
                if (!read_word(o, k, r)) return;
                n++;
                Slot* q = find_key(slots, key_hash(k));
                if (q) {
                    if (q->flags & Slot::InDict) return;   // 同じ語が 2 行あれば、先の行だけを見る
                    q->flags = q->flags | Slot::InDict;
                    if ((q->flags & Slot::Alive) && q->word == word_hash(r)) return;
                    // 同期の側の品詞などに合わせるときは、直したことにしない
                    if ((q->flags & Slot::Alive) && !back.now && ((q->flags & Slot::Here) || !skip(r))) q->flags = q->flags | Slot::Edited;
                }
                changes.add(std::move(k), r);
            }) && s.at_end();
            if (s.bad()) return fail(Code::DictUnreadable);
            if (!ok) {
                keep_broken(op.dict);
                if (fs::exists(op.dict, ec)) return fail(Code::DictUnreadable);
                if (restored_since(op, was.restored).writing) return fail(Code::Busy);   // バックアップから戻している途中なら、書き終わるのを待つ
                dict_exists = false;
                dict_hash = "-";
                changes.clear();
                for (Slot& q : slots) q.flags = q.flags & ~unsigned(Slot::InDict | Slot::Edited);
            } else if (!n && dict_bytes > 8) return fail(Code::DictUnreadable);   // 空の辞書は [ ] だけ
        }
        size_t here = 0, gone = 0;
        for (const Slot& s : slots) {
            const bool was_here = (s.flags & Slot::Alive) && (s.flags & Slot::Here);
            here += was_here && !(s.flags & Slot::Edited);
            gone += was_here && !(s.flags & Slot::InDict);
        }
        const bool many = was.held || (gone >= HOLD_MIN && gone * 2 > here);

        // 4. 控え・同期ファイル・辞書の変更を、語の順に突き合わせてマージする
        struct Fix { uint64_t key; Rec rec; bool done; };   // 辞書の行を消す (rec.alive でない) か、書き換える
        std::vector<Fix> fixes;
        Result now;
        int sent = 0;   // 同期ファイルに無いか、違っている語
        Hash after;
        size_t before_n = slots.size(), after_n = 0;
        const fs::path new_state = work.path("state"), new_shared = work.path("file-new"), adds = work.path("adds");
        {
            TableIn a(state), b(shared);
            changes.start();
            FileOut out_a(new_state), out_b(new_shared), out_adds(adds);
            TableOut<FileOut> put_a(out_a, true), put_b(out_b, false);
            for (;;) {
                const Key* first = changes.key();
                if (a.more && (!first || a.k < *first)) first = &a.k;
                if (b.more && (!first || b.k < *first)) first = &b.k;
                if (!first) break;
                const Key k = *first;
                const bool A = a.more && a.k == k, B = b.more && b.k == k, M = changes.key() && *changes.key() == k;
                const Slot* q = A ? find_key(slots, key_hash(k)) : nullptr;
                const unsigned flags = q ? unsigned(q->flags) : 0u;
                const bool in_dict = M || (flags & Slot::InDict);
                const Rec mine = M ? changes.rec() : a.r;   // 辞書の中身 (in_dict のときだけ使う)
                Rec r;                  // マージした結果
                bool have = A, keep = false, held = false;   // keep = この端末だけの語 (辞書の行に触らない)
                if (A) r = a.r;
                auto edited = [&](int n) { r = mine; r.n = std::min(n, MAX_N); have = true; };
                if (M && !A) {
                    // もう同期されている語なら、同期の側の品詞などに合わせる。ほかの端末で消された語でも、
                    // この端末がその知らせを受けていなければ残す (初めて同期する端末の語を黙って消さない)
                    if (B && b.r.alive) {}
                    else if (skip(mine)) keep = true;
                    else edited(B ? b.r.n + 1 : 1);
                } else if (M && !a.r.alive) {
                    if (skip(mine)) keep = true;
                    else edited(a.r.n + 1);   // 消した後に登録し直した
                } else if (M) {
                    if (flags & Slot::Edited) edited(a.r.n + 1);
                } else if (A && a.r.alive && (flags & Slot::Here) && !in_dict) {   // 辞書から消えた
                    if (!dict_exists || op.deletes == Options::Deletes::Restore) {}   // 下で辞書に戻る
                    else if (many && op.deletes == Options::Deletes::Hold) held = true;
                    else { r = Rec(); r.n = std::min(a.r.n + 1, MAX_N); }
                }
                if (B && (!have || b.r.newer_than(r))) { r = b.r; have = true; }
                if (have) {
                    r.here = r.alive;
                    if (r.alive && held) now.held++;
                    else if (r.alive && !in_dict) {
                        if (skip(r)) r.here = false;   // ほかの端末が自動で覚えた語は受け取らない
                        else { out_adds << ",\n" + dict_row(k, r); now.added++; }
                    } else if (in_dict && !keep && (!r.alive || !r.same_word(mine))) {
                        fixes.push_back({key_hash(k), r, false});
                        (r.alive ? now.changed : now.removed)++;
                    }
                    sent += !(B && b.r.same(r));
                    put_a.put(k, r);
                    put_b.put(k, r);
                    after.put(k, r);
                    after.put(r.here ? "h" : "", '\n');
                    after_n++;
                }
                if (A) a.next();
                if (B) b.next();
                if (M) changes.next();
            }
            put_a.end({now.held > 0, back.stamp});
            put_b.end();
            if (a.bad() || b.bad() || !changes.ok()) return fail(Code::Busy);
            if (!out_a.close(true) || !out_b.close(false) || !out_adds.close(false)) return fail(Code::DictWriteFailed);
        }
        std::vector<Slot>().swap(slots);
        changes.clear();
        if (memo_of("d", "s", "f") != mark0) continue;   // その間にバックアップから戻された: 読み直してやり直す

        // 5. 書く順は 辞書 → 控え → 同期ファイル。途中で止まっても、入れていない語を「消した」と取り違えない
        bool quiet = attempt == 0;   // どのファイルも書かなかった
        if (now.added || now.changed || now.removed) {
            quiet = false;
            sort_keys(fixes);
            // 今の並びのまま。新しい語は後ろへ
            const fs::path new_dict = work.path("dict-new");
            size_t rows = 0;
            FileOut out(new_dict);
            out << std::string("[\n");
            if (dict_exists) {
                Stream s(dict);
                const bool ok = s.each_item([&](const json::Value& o) {
                    Key k;
                    Rec r;
                    if (!read_word(o, k, r)) return;
                    if (Fix* f = find_key(fixes, key_hash(k))) {
                        if (!f->rec.alive) return;
                        if (!f->done) r = f->rec;   // 同じ語が 2 行あれば、先の行だけを直す
                        f->done = true;
                    }
                    out << (rows++ ? ",\n" : "") + dict_row(k, r);
                });
                if (!ok) return fail(Code::DictUnreadable);
            }
            size_t cut = rows ? 0 : 2;   // 前に行が無ければ、初めの「,」と改行を除く
            if (read_through(adds, [&](const char* s, size_t n) { const size_t x = std::min(cut, n); cut -= x; out.write(s + x, n - x); }).empty()) return fail(Code::DictWriteFailed);
            out << std::string(rows || now.added ? "\n]\n" : "]\n");
            if (!out.close(true)) return fail(Code::DictWriteFailed);
            backup_dict(op.dict, op.backup);
            bool same = false, ok = false;
            auto write = [&] {
                same = hash_file(op.dict) == dict_hash;   // 読んだ後に登録・削除があれば、読み直してやり直す
                ok = same && replace_file(new_dict, op.dict);
            };
            if (op.locked) op.locked(write); else write();
            if (!same) continue;
            if (!ok) return fail(Code::DictWriteFailed);
            res.added += now.added; res.changed += now.changed; res.removed += now.removed;
        }
        res.held = now.held;
        if (after.h != before.h || after_n != before_n || was.held != (now.held > 0) || was.restored != back.stamp) {
            quiet = false;
            if (!replace_file(new_state, op.state)) return fail(Code::DictWriteFailed);
        }
        if (!sent && !missing && !blank && !op.repair) {
            if (op.memo && plain && quiet && !res.held && mark0 == memo_of("d", "s", "f")) *op.memo = memo_of(dict_hash, state_hash, file_hash);
            return res;
        }
        if (hash_file(op.file) != file_hash) continue;   // その間に Drive などが書き換えた
        if (missing) fs::create_directories(op.file.parent_path(), ec);
        if (!write_shared(new_shared, op.file)) return fail(Code::FileWriteFailed);
        res.sent = sent;
        return res;
    }
    return fail(Code::Busy);
}

// ---------------------------------------------------------------- 端末ごとの設定 (dict_sync.json) と、最後の同期の結果 (dict_sync_status.json)
// settings.json に入れないのは、ファイルの場所が端末ごとに違うため

struct Config { std::string file; bool auto_words = false; };   // file: 同期ファイルの場所 (UTF-8)。空 = 同期しない

inline fs::path config_path(const fs::path& dir) { return dir / "dict_sync.json"; }

inline Config load_config(const fs::path& dir) {
    Config c;
    std::string s;
    json::Value v;
    if (!read_file(config_path(dir), s) || !json::Parser(s).parse(v) || v.type != json::Value::Object) return c;
    c.file = v.get_str("file");
    if (const json::Value* a = v.get("auto_words")) c.auto_words = a->type == json::Value::Bool && a->b;
    return c;
}
inline bool save_config(const fs::path& dir, const Config& c) {
    return write_file_atomic(config_path(dir), "{\n  \"file\": " + json::quote(c.file) + ",\n  \"auto_words\": " + (c.auto_words ? "true" : "false") + "\n}\n");
}

inline Options options_for(const fs::path& dir, const Config& c) {
    Options o;
    o.dict = dir / "userdict.json";
    o.state = dir / "dict_sync_state.json";
    o.backup = dir / "userdict_backup";
    o.restored = dir / BACKUP_BEFORE;
    if (!c.file.empty()) o.file = fs::path(from_utf8(c.file));
    o.auto_words = c.auto_words;
    return o;
}

struct Status { bool any = false; Code code = Code::Ok; int held = 0; long long at = 0, ok_at = 0; };   // 時刻は 1970 年からの秒

inline Status load_status(const fs::path& dir) {
    Status st;
    std::string s;
    json::Value v;
    if (!read_file(dir / "dict_sync_status.json", s) || !json::Parser(s).parse(v) || v.type != json::Value::Object) return st;
    auto num = [&](const char* k) { const json::Value* x = v.get(k); return x && x->type == json::Value::Number ? static_cast<long long>(x->num) : 0; };
    st.any = true;
    st.code = Code(std::clamp(num("code"), 0ll, static_cast<long long>(Code::Busy)));
    st.held = int(num("held"));
    st.at = num("at");
    st.ok_at = num("ok_at");
    return st;
}
inline void save_status(const fs::path& dir, const Result& r) {
    const long long now = static_cast<long long>(std::time(nullptr));
    const long long ok_at = r.code == Code::Ok ? now : load_status(dir).ok_at;
    write_file_atomic(dir / "dict_sync_status.json", "{\"code\":" + std::to_string(int(r.code)) + ",\"held\":" + std::to_string(r.held) +
                      ",\"at\":" + std::to_string(now) + ",\"ok_at\":" + std::to_string(ok_at) + "}\n");
}

}  // namespace dict_sync
}  // namespace shunti
