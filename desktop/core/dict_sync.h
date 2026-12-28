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
// メモリ: どのファイルも丸ごと JSON の木にせず、1 語ずつ読む。持つのは控えの表だけで、同期ファイルは控えと違う語だけを持つ。
// 辞書は、書き換えるときだけ読み込む。前に見たときから何も変わっていなければ、ファイルの中身のハッシュだけを見て終わる (Options::memo)。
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
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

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
    // ここから下は同期の間だけ使う
    bool synced = false;   // 同期ファイルにも同じ物がある
    bool held = false;     // 削除を伝えるのを待っている
    bool add = false;      // この端末の辞書に足す
    uint8_t mark = 0;      // 辞書を何回目に読んだときに見たか (0 = 辞書に無い。同じ語が 2 行あるとき、先の行を見分ける)
    bool same(const Rec& o) const { return n == o.n && alive == o.alive && pos == o.pos && group == o.group && pack == o.pack; }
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
// 控えのファイルに書く中身が変わったかを見る
inline std::string state_digest(const Table& t) {
    Hash h;
    for (auto& [k, r] : t) { h.put(k, r); h.put(r.here ? "h" : "", '\n'); }
    return h.hex() + ":" + std::to_string(t.size());
}

// 控えのファイルだけが持つもの
struct Local {
    bool held = false;      // 確かめを待っている削除がある
    std::string restored;   // 前回の同期までに見た、バックアップから戻した印の時刻
};

// local があれば控えのファイル (この端末の辞書にあるかの印も書く)
inline std::string to_json(const Table& t, const Local* local = nullptr) {
    std::string o = "{\"shunti_dict_sync\":" + std::to_string(FORMAT) + ",\n";
    if (local) o += (local->held ? "\"held\":true,\n" : "") + (local->restored.empty() ? "" : "\"restored\":" + json::quote(local->restored) + ",\n");
    else o += "\"note\":" + json::quote("shunti IME の辞書の同期ファイルです。手で書き換えないでください") + ",\n";
    o += "\"words\":[";
    o.reserve(o.size() + t.size() * 110 + 64);
    bool first = true;
    for (auto& [k, r] : t) {
        o += first ? "\n" : ",\n";
        first = false;
        o += "{\"r\":" + json::quote(k.first) + ",\"w\":" + json::quote(k.second);
        if (r.alive) {
            o += ",\"p\":" + json::quote(r.pos);
            if (!r.group.empty()) o += ",\"g\":" + json::quote(r.group);
            if (!r.pack.empty()) o += ",\"k\":" + json::quote(r.pack);
        }
        o += ",\"n\":" + std::to_string(r.n);
        if (!r.alive) o += ",\"x\":1";
        if (local && r.here) o += ",\"h\":1";
        o += "}";
    }
    return o + "\n],\"sum\":\"" + checksum(t) + "\"}\n";
}

// 1 語ずつ f(Key&&, Rec&&) に渡す。sum が合うかは呼ぶ側が確かめる (Ok でなければ、渡した語は捨てること)
template <class F> Code scan(const std::string& s, std::string& sum, Local* local, F f) {
    sum = checksum(Table());
    // 0 バイトは、作られたばかりのファイル (スマホのファイル選択で作ったときなど)
    if (s.find_first_not_of(" \t\r\n") == std::string::npos) return Code::Ok;
    if (s.find_first_not_of('\0') == std::string::npos) return Code::FileBroken;   // 書いている途中で電源が落ちた
    if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) return scan(s.substr(3), sum, local, f);
    if (s.substr(0, 256).find("\"shunti_dict_sync\"") == std::string::npos) return Code::NotSyncFile;
    double ver = -1;
    bool words = false, bad = false;
    sum.clear();
    json::Parser p(s);
    const bool ok = p.each_member([&](const std::string& name) {
        if (name == "words" && !words && p.array_here()) {
            words = true;
            return p.each_item([&](const json::Value& o) {
                const json::Value* n = o.type == json::Value::Object ? o.get("n") : nullptr;
                Key k = n ? Key{o.get_str("r"), o.get_str("w")} : Key();
                if (!n || n->type != json::Value::Number || !(n->num >= 1 && n->num <= MAX_N) || k.first.empty() || k.second.empty()) { bad = true; return; }
                Rec r;
                r.n = int(n->num);
                r.alive = o.get("x") == nullptr;
                if (r.alive) { r.pos = o.get_str("p", "noun"); r.group = o.get_str("g"); r.pack = o.get_str("k"); }
                r.here = o.get("h") != nullptr;
                f(std::move(k), std::move(r));
            });
        }
        json::Value v;
        if (!p.value_here(v)) return false;
        if (name == "shunti_dict_sync" && v.type == json::Value::Number) ver = v.num;
        else if (name == "sum" && v.type == json::Value::String) sum = v.str;
        else if (local && name == "held") local->held = true;
        else if (local && name == "restored") local->restored = v.str;
        return true;
    }) && p.at_end();
    if (!ok) return Code::FileBroken;
    if (ver < 0) return Code::NotSyncFile;
    if (ver > FORMAT) return Code::NewerFormat;
    return words && !bad ? Code::Ok : Code::FileBroken;
}

inline Code from_json(const std::string& s, Table& out, Local* local = nullptr) {
    out.clear();
    std::string sum;
    Code c = scan(s, sum, local, [&](Key&& k, Rec&& r) { out.insert_or_assign(out.end(), std::move(k), std::move(r)); });
    if (c == Code::Ok && sum != checksum(out)) c = Code::FileBroken;
    if (c != Code::Ok) out.clear();
    return c;
}

// 同期ファイルの中身を、表を作らずに確かめる。語が並び順でなければ (このアプリは必ず並べて書く)、並べ直した形に s を替える
inline Code check_shared(std::string& s) {
    Hash h;
    Key last;
    std::string sum;
    bool sorted = true;
    const Code c = scan(s, sum, nullptr, [&](Key&& k, Rec&& r) {
        sorted = sorted && last < k;
        h.put(k, r);
        last = std::move(k);
    });
    if (c != Code::Ok) return c;
    if (sorted) return sum == h.hex() ? Code::Ok : Code::FileBroken;
    Table t;
    const Code c2 = from_json(s, t);
    if (c2 == Code::Ok) s = to_json(t);
    return c2;
}

// 辞書 (userdict.json) を 1 語ずつ f(Key&&, 品詞, 活用, パック) に渡す。読み方は UserDict と同じ。JSON の配列でなければ false
template <class F> bool each_word(const std::string& s, F f) {
    json::Parser p(s);
    return p.each_item([&](const json::Value& o) {
        if (o.type != json::Value::Object) return;
        Key k{to_utf8(from_utf8(o.get_str("r"))), to_utf8(from_utf8(o.get_str("w")))};
        if (!k.first.empty() && !k.second.empty()) f(std::move(k), Name(o.get_str("p", "noun")), Name(o.get_str("g")), Name(o.get_str("k")));
    }) && p.at_end();
}

inline bool read_whole(const fs::path& p, std::string& out) {   // read_file と違い、読む間に写しを作らない
    out.clear();
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff n = f.tellg();
    if (n < 0) return false;
    out.resize(size_t(n));
    f.seekg(0);
    f.read(&out[0], std::streamsize(n));
    const bool ok = std::streamoff(f.gcount()) == n && !f.bad();
    return ok && f.peek() == std::char_traits<char>::eof() && !f.bad();   // 読んでいる間に大きさが変わったら、読めなかったことにする
}
inline std::string hash_of(const std::string& s) { Hash h; h.bytes(s.data(), s.size()); return h.hex() + ":" + std::to_string(s.size()); }
// ファイルの中身のハッシュ (少しずつ読む)。読めなければ空、無ければ "-"
inline std::string hash_file(const fs::path& p) {
    std::error_code ec;
    if (fs::status(p, ec).type() == fs::file_type::not_found) return "-";
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::string();
    Hash h;
    size_t n = 0;
    std::vector<char> b(1 << 16);
    while (f.read(b.data(), std::streamsize(b.size())) || f.gcount() > 0) { h.bytes(b.data(), size_t(f.gcount())); n += size_t(f.gcount()); }
    return f.bad() ? std::string() : h.hex() + ":" + std::to_string(n);
}

inline Code read_shared(const fs::path& p, std::string& bytes) {
    bytes.clear();
    std::error_code ec;
    const auto st = fs::status(p, ec);   // リンクなら先を見る
    if (st.type() == fs::file_type::not_found) return Code::FileMissing;
    if (ec || !fs::is_regular_file(st)) return Code::FileUnreadable;
    const auto n = fs::file_size(p, ec);
    if (ec) return Code::FileUnreadable;
    if (n > MAX_BYTES) return Code::NotSyncFile;
    return read_whole(p, bytes) ? Code::Ok : Code::FileUnreadable;
}

// 同期ファイルは、別名に書いて置き換えるのではなく、そのまま上書きする。置き換えると、リンクが普通のファイルに変わったり、
// Drive で別のファイルとして扱われて、ほかの端末で選んだファイルとのつながりが切れたりするため。
// 書いている途中を読まれても、sum が合わないのでマージされない
inline bool write_shared(const fs::path& p, const std::string& data) {
#ifdef _WIN32
    FILE* f = _wfopen(p.c_str(), L"wb");
#else
    FILE* f = fopen(p.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fflush(f) == 0 && ok;
    return fclose(f) == 0 && ok;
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
    r.stamp = std::to_string(mark.time_since_epoch().count());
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
        return dict + " " + state + " " + file + " " + (e ? "-" : std::to_string(mark.time_since_epoch().count())) + (op.auto_words ? " auto" : "");
    };
    const bool plain = !op.repair && op.deletes == Options::Deletes::Hold;
    if (op.memo && plain && !op.memo->empty() && *op.memo == memo_of(hash_file(op.dict), hash_file(op.state), hash_file(op.file))) return res;
    if (op.memo) op.memo->clear();
    for (int attempt = 0; attempt < 5; attempt++) {
        const std::string mark0 = memo_of("d", "s", "f");   // 読み始める前の、戻した印の時刻
        // 1. 同期ファイル
        std::string bytes;
        bool missing = false;
        Code c = read_shared(op.file, bytes);
        if (c == Code::FileMissing && op.create) { missing = true; c = Code::Ok; }
        const std::string file_hash = missing ? "-" : hash_of(bytes);
        const bool blank = bytes.empty();
        if (c == Code::Ok) c = check_shared(bytes);
        if (c == Code::FileBroken && op.repair) { bytes.clear(); c = Code::Ok; }
        if (c != Code::Ok) return fail(c);

        // 2. この端末の辞書と、前回の控え
        // ファイルが無い・壊れていた (退避した) なら、語が減ったのは利用者が消したからではない
        std::string text;
        bool dict_exists = fs::exists(op.dict, ec);
        if ((dict_exists || ec) && !read_whole(op.dict, text)) return fail(Code::DictUnreadable);
        const std::string dict_hash = dict_exists ? hash_of(text) : "-";
        if (dict_exists) {
            size_t n = 0;
            if (!each_word(text, [&](Key&&, Name, Name, Name) { n++; })) {
                keep_broken(op.dict);
                if (fs::exists(op.dict, ec)) return fail(Code::DictUnreadable);
                dict_exists = false;
            } else if (!n && text.size() > 8) return fail(Code::DictUnreadable);   // 空の辞書は [ ] だけ
        }
        if (!dict_exists) text = "[]";
        Table state;
        Local was;
        std::string state_hash = "-";
        {
            std::string s;
            const Code sc = read_shared(op.state, s);
            if (sc == Code::FileUnreadable) return fail(Code::Busy);   // 控えなしで進めると、消した語が戻る
            if (sc == Code::Ok) state_hash = hash_of(s);
            if (sc == Code::Ok && from_json(s, state, &was) != Code::Ok) { was = Local(); keep_broken(op.state); state_hash.clear(); }
        }
        const std::string before = state_digest(state);
        const Restore back = restored_since(op, was.restored);
        if (back.writing) return fail(Code::Busy);
        // バックアップから戻した辞書: 初めて同期する端末と同じに扱う。戻した語も、同期ファイルにある語も残す
        if (back.now) for (auto& [k, r] : state) r.here = false;

        // 同期ファイルの語のうち、控えと同じ物は控えに印を付けるだけにし、違う物だけを remote に持つ
        Table remote;
        {
            std::string sum;
            scan(bytes, sum, nullptr, [&](Key&& k, Rec&& r) {
                r.here = false;
                const auto it = state.find(k);
                if (it != state.end() && it->second.same(r)) it->second.synced = true;
                else remote.insert_or_assign(std::move(k), std::move(r));
            });
            std::string().swap(bytes);
        }
        // 控えの語を書き換える。同期ファイルにあった形は remote に残し、辞書で見た印は引き継ぐ
        auto change = [&](Table::iterator it, Rec r) {
            Rec& now = it->second;
            if (now.synced) { Rec old = now; old.here = false; remote[it->first] = old; }
            r.synced = false; r.held = now.held; r.mark = now.mark;
            now = r;
        };

        // 3. 前回から変わった所を控えに入れる
        struct Outside { bool keep; uint8_t mark; };
        std::map<Key, Outside> outside;   // 控えに無いか、控えと別に扱う語。keep = 同期しない (自動で覚えた語)
        bool differs = false;             // 辞書の側を同期の側に合わせる語があるか
        each_word(text, [&](Key&& k, Name pos, Name group, Name pack) {
            const auto it = state.find(k);
            if ((it != state.end() && it->second.mark) || outside.count(k)) return;   // 同じ語が 2 行あれば、先の行だけを見る
            const bool skip = !op.auto_words && pack == Name(AUTO_PACK);
            auto rec = [&](int n) {
                Rec r;
                r.n = std::min(n, MAX_N); r.alive = true; r.pos = pos; r.group = group; r.pack = pack;
                return r;
            };
            if (it == state.end()) {
                const auto rm = remote.find(k);
                if (rm != remote.end() && rm->second.alive) { differs = true; outside[std::move(k)] = {false, 1}; return; }   // もう同期されている語: 同期の側の品詞などに合わせる
                if (skip) { outside[std::move(k)] = {true, 1}; return; }
                // ほかの端末で消された語でも、この端末がその知らせを受けていなければ残す (初めて同期する端末の語を黙って消さない)
                Rec r = rec(rm == remote.end() ? 1 : rm->second.n + 1);
                r.mark = 1;
                state.emplace(std::move(k), r);
                return;
            }
            Rec& r = it->second;
            r.mark = 1;
            if (!r.alive) {
                if (skip) { outside[std::move(k)] = {true, 1}; return; }
                change(it, rec(r.n + 1));   // 消した後に登録し直した
                return;
            }
            if (r.pos == pos && r.group == group && r.pack == pack) return;
            if (back.now || (!r.here && skip)) { differs = true; return; }   // 同期の側の品詞などに合わせる
            change(it, rec(r.n + 1));
        });
        size_t here = 0, gone = 0;
        auto is_gone = [](const Rec& r) { return r.alive && r.here && !r.mark; };
        for (auto& [k, r] : state) { here += r.alive && r.here; gone += is_gone(r); }
        const bool many = was.held || (gone >= HOLD_MIN && gone * 2 > here);
        for (auto it = state.begin(); gone && it != state.end(); ++it) {
            Rec& r = it->second;
            if (!is_gone(r)) continue;
            if (!dict_exists || op.deletes == Options::Deletes::Restore) r.here = false;   // 下で辞書に戻る
            else if (many && op.deletes == Options::Deletes::Hold) r.held = true;
            else { Rec x; x.n = std::min(r.n + 1, MAX_N); change(it, x); }
        }

        // 4. マージ
        for (auto& [k, r] : remote) {
            const auto it = state.find(k);
            if (it == state.end()) {
                const auto o = outside.find(k);
                state.emplace(k, r).first->second.mark = o == outside.end() ? 0 : o->second.mark;
            } else if (r.newer_than(it->second)) {
                Rec x = r;
                x.here = it->second.here; x.held = it->second.held; x.mark = it->second.mark;
                it->second = x;
                differs = true;
            }
        }

        // 5. 辞書に入れる変更を数える
        // 辞書の 1 行をどうするか。pass = 何回目に読んでいるか (2 から)
        enum class Row { Keep, Drop, Update };
        bool first = false;   // 同じ語が 2 行あれば、先の行だけを数えて直す
        auto row = [&](const Key& k, const Name& pos, const Name& group, const Name& pack, uint8_t pass, const Rec*& r) {
            const auto it = state.find(k);
            const auto o = outside.find(k);
            r = nullptr;
            if (it == state.end() || (o != outside.end() && o->second.keep)) return Row::Keep;
            first = it->second.mark != pass;
            it->second.mark = pass;
            r = &it->second;
            if (!r->alive) return Row::Drop;
            return first && !(pos == r->pos && group == r->group && pack == r->pack) ? Row::Update : Row::Keep;
        };
        Result now;
        if (differs)
            each_word(text, [&](Key&& k, Name pos, Name group, Name pack) {
                const Rec* r;
                const Row x = row(k, pos, group, pack, 2, r);
                now.removed += x == Row::Drop && first;
                now.changed += x == Row::Update;
            });
        std::string().swap(text);
        for (auto& [k, r] : state) {
            if (!r.alive) { r.here = false; continue; }
            if (r.held) { r.here = true; now.held++; continue; }
            if (!r.mark) {
                if (!op.auto_words && r.pack == Name(AUTO_PACK)) { r.here = false; continue; }   // ほかの端末が自動で覚えた語は受け取らない
                r.add = true;
                now.added++;
            }
            r.here = true;
        }

        // 6. 書く順は 辞書 → 控え → 同期ファイル。途中で止まっても、入れていない語を「消した」と取り違えない
        bool quiet = attempt == 0;   // どのファイルも書かなかった
        if (now.added || now.changed || now.removed) {
            quiet = false;
            backup_dict(op.dict, op.backup);
            UserDict d(op.dict);
            d.refresh();
            const uint32_t ver = d.version();
            if (!d.loaded() || hash_file(op.dict) != dict_hash) {   // 読んだ後に登録・削除があった: 読み直してやり直す
                if (attempt == 4 && !d.loaded()) return fail(Code::DictUnreadable);
                continue;
            }
            // 今の並びのまま。新しい語は後ろへ
            auto edit = [&](std::vector<UserDict::Entry>& es) {
                size_t n = 0;
                for (size_t i = 0; i < es.size(); i++) {
                    UserDict::Entry& e = es[i];
                    const Rec* r;
                    const Row x = row(Key{to_utf8(e.reading), to_utf8(e.word)}, e.pos, e.group, e.pack, 3, r);
                    if (x == Row::Drop) continue;
                    if (x == Row::Update) { e.pos = r->pos; e.group = r->group; e.pack = r->pack; }
                    if (n != i) es[n] = std::move(e);
                    n++;
                }
                es.resize(n);
                es.reserve(n + size_t(now.added));
                for (auto& [k, r] : state) if (r.add) es.push_back({from_utf8(k.first), from_utf8(k.second), r.pos, r.group, r.pack});
            };
            UserDict::Replace rep = UserDict::Replace::Failed;
            auto write = [&] { rep = d.edit_all(edit, ver); };
            if (op.locked) op.locked(write); else write();
            if (rep == UserDict::Replace::Changed) continue;   // その間に登録・削除があった: 読み直してやり直す
            if (rep != UserDict::Replace::Ok) return fail(Code::DictWriteFailed);
            res.added += now.added; res.changed += now.changed; res.removed += now.removed;
        }
        res.held = now.held;
        const Local is{now.held > 0, back.stamp};
        if (state_digest(state) != before || was.held != is.held || was.restored != is.restored) {
            quiet = false;
            if (!write_file_atomic(op.state, to_json(state, &is))) return fail(Code::DictWriteFailed);
        }
        int sent = 0;   // 同期ファイルに無いか、違っている語。控えは同期ファイルの語を全部含むので、0 なら同じ
        for (auto& [k, r] : state) {
            if (r.synced) continue;
            const auto it = remote.find(k);
            if (it == remote.end() || !it->second.same(r)) sent++;
        }
        if (!sent && !missing && !blank && !op.repair) {
            if (op.memo && plain && quiet && !res.held && mark0 == memo_of("d", "s", "f")) *op.memo = memo_of(dict_hash, state_hash, file_hash);
            return res;
        }
        if (hash_file(op.file) != file_hash) continue;   // その間に Drive などが書き換えた
        if (missing) fs::create_directories(op.file.parent_path(), ec);
        if (!write_shared(op.file, to_json(state))) return fail(Code::FileWriteFailed);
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
