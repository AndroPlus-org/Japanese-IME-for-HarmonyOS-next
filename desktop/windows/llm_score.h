// 大きな AI (llama.cpp で動かす GGUF のモデル) で、文の候補の自然さを点にする。shunti_llm.exe の中身 (フォークだけの機能)。
// 点 = 文脈に続けて候補を書いたときの、候補の字の並びの対数確率 (自然対数)。文脈は全部の候補で同じなので、候補どうしの差だけを使う。
// 速さのための工夫 (Intel の内蔵 GPU での実測から。2027-01):
//  - 全部の候補で同じ先頭 (文脈と、候補の同じ書き出し) は 1 回だけ計算し、前の計算の結果も、先頭が同じ分は使い回す。文脈だけ先に計算しておける (warm)
//  - 候補の違う所の後ろは、同じ字が続くなら TAIL トークンまでしか見ない (全部見るのと正解率の差は 0.3 ポイント、計算は半分)
//  - GPU では 8 トークンずつ計算する。9〜32 トークンは何トークンでも同じ時間がかかり、8 以下の 4 倍近く遅い
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "llama.h"

#ifdef _MSC_VER
#pragma warning(disable : 4996)   // llama_batch は古い形の API だが、版を固定して使う
#endif

#define SHUNTI_LLAMA_FNS(X) \
    X(llama_model_default_params) X(llama_context_default_params) X(llama_backend_init) X(llama_model_load_from_file) X(llama_model_free) \
    X(llama_init_from_model) X(llama_free) X(llama_model_get_vocab) X(llama_vocab_n_tokens) X(llama_tokenize) X(llama_batch_init) X(llama_batch_free) \
    X(llama_decode) X(llama_get_memory) X(llama_memory_seq_rm) X(llama_memory_clear) X(llama_get_logits_ith) X(llama_log_set)

namespace shunti {
namespace llm {

struct Api {
#define X(f) decltype(&::f) f = nullptr;
    SHUNTI_LLAMA_FNS(X)
#undef X
};

constexpr int MAX_CANDS = 3;
constexpr int MAX_TOKENS = 256;   // 1 回に頼める大きさ。超える長い文は点を付けない
constexpr int GPU_STEP = 8;       // GPU で 1 度に計算するトークンの数
constexpr size_t TAIL = 2;

class Scorer {
public:
    explicit Scorer(const Api& api) : a_(api) {}
    ~Scorer() { close(); }
    Scorer(const Scorer&) = delete;
    Scorer& operator=(const Scorer&) = delete;

    // dev = 使う GPU (nullptr なら CPU)
    bool open(const char* path, ggml_backend_dev_t dev, int threads) {
        close();
        llama_model_params mp = a_.llama_model_default_params();
        ggml_backend_dev_t devs[2] = {dev, nullptr};
        mp.devices = devs;
        mp.n_gpu_layers = dev ? 999 : 0;
        model_ = a_.llama_model_load_from_file(path, mp);
        if (!model_) return false;
        llama_context_params cp = a_.llama_context_default_params();
        cp.n_ctx = 1024;
        cp.n_batch = MAX_TOKENS;
        cp.n_ubatch = dev ? GPU_STEP : MAX_TOKENS;
        cp.n_seq_max = MAX_CANDS;
        cp.n_threads = cp.n_threads_batch = threads;
        cp.kv_unified = true;   // 候補どうしで文脈の計算を分け合う
        ctx_ = a_.llama_init_from_model(model_, cp);
        if (!ctx_) { close(); return false; }
        vocab_ = a_.llama_model_get_vocab(model_);
        n_vocab_ = a_.llama_vocab_n_tokens(vocab_);
        batch_ = a_.llama_batch_init(MAX_TOKENS, 0, MAX_CANDS);
        batch_ok_ = true;
        return true;
    }

    void close() {
        if (batch_ok_) a_.llama_batch_free(batch_);
        batch_ok_ = false;
        if (ctx_) a_.llama_free(ctx_);
        if (model_) a_.llama_model_free(model_);
        ctx_ = nullptr;
        model_ = nullptr;
        kept_.clear();
    }

    double decode_ms() const { return decode_ms_; }
    int last_tokens() const { return last_tokens_; }   // 直前に計算したトークンの数 (計測用)

    // ctx・cands は UTF-8。out に候補ごとの点。false = 点を付けられなかった
    bool score(const std::string& ctx, const std::vector<std::string>& cands, std::vector<float>& out) {
        out.clear();
        if (!ctx_ || cands.size() < 2 || cands.size() > size_t(MAX_CANDS)) return false;
        const int n = int(cands.size());
        std::vector<std::vector<llama_token>> t(cands.size());
        for (int i = 0; i < n; i++)
            if (!tokenize("\n" + ctx + cands[size_t(i)], t[size_t(i)]) || t[size_t(i)].size() < 2) return false;
        size_t p = 0;   // 全部の候補で同じ先頭 (どの候補も 1 つは残す)
        while (std::all_of(t.begin(), t.end(), [&](const std::vector<llama_token>& x) { return p + 1 < x.size() && x[p] == t[0][p]; })) p++;
        if (p == 0) return false;
        // 前の計算のうち使い回せる所。先頭の最後の 1 つは、次の字の確率が要るので計算し直す
        size_t keep = 0;
        while (keep + 1 < p && keep < kept_.size() && kept_[keep] == t[0][keep]) keep++;
        // 後ろから見て同じ字が続く所は、TAIL トークンだけ残して切る
        size_t same = 0, shortest = t[0].size();
        for (auto& x : t) shortest = std::min(shortest, x.size());
        while (p + same + 1 < shortest && std::all_of(t.begin(), t.end(), [&](const std::vector<llama_token>& x) { return x[x.size() - 1 - same] == t[0][t[0].size() - 1 - same]; })) same++;
        if (same > TAIL) for (auto& x : t) x.resize(x.size() - (same - TAIL));
        size_t total = p - keep;
        for (auto& x : t) total += x.size() - p;
        if (total > size_t(MAX_TOKENS)) return false;
        keep = cut(keep);
        batch_.n_tokens = 0;
        for (size_t i = keep; i < p; i++) {   // 後で候補が減っても増えても使えるように、いつも全部の並びに入れる
            put(t[0][i], i, 0, MAX_CANDS, i + 1 == p);
        }
        const int head = batch_.n_tokens - 1;
        struct Need { int at; llama_token tok; int cand; };
        std::vector<Need> need;
        for (int s = 0; s < n; s++) {
            const auto& x = t[size_t(s)];
            need.push_back({head, x[p], s});
            for (size_t i = p; i < x.size(); i++) {
                const bool more = i + 1 < x.size();
                if (more) need.push_back({batch_.n_tokens, x[i + 1], s});
                if (more) put(x[i], i, s, 1, true);   // 最後の字の次は見ないので計算しない
            }
        }
        last_tokens_ = batch_.n_tokens;
        const auto t0 = std::chrono::steady_clock::now();
        if (!run()) return false;
        a_.llama_get_logits_ith(ctx_, batch_.n_tokens - 1);   // ここで計算の終わりを待つ
        decode_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        kept_.assign(t[0].begin(), t[0].begin() + long(p));
        out.assign(cands.size(), 0.f);
        int at = -1;
        const float* g = nullptr;
        float mx = 0, lse = 0;
        for (const Need& q : need) {
            if (q.at != at) {
                at = q.at;
                g = a_.llama_get_logits_ith(ctx_, at);
                if (!g) { out.clear(); return false; }
                mx = *std::max_element(g, g + n_vocab_);
                double sum = 0;
                for (int i = 0; i < n_vocab_; i++) if (g[i] > mx - 20.f) sum += std::exp(g[i] - mx);   // 差が 20 より大きい字は和に効かない
                lse = float(std::log(sum));
            }
            out[size_t(q.cand)] += g[q.tok] - mx - lse;
        }
        return true;
    }

    // GPU のプログラムは、1 度に計算するトークンの数ごとに初めの 1 回で作られて遅い (0.5〜2 秒)。使う数を先に 1 回ずつ計算しておく
    void prepare() {
        std::vector<llama_token> t;
        if (!ctx_ || !tokenize("\n今日は天気がいいので公園まで歩いて行きました。", t) || t.size() < size_t(GPU_STEP)) return;
        for (int n = 1; n <= GPU_STEP; n++) {
            cut(0);
            batch_.n_tokens = 0;
            for (int i = 0; i < n; i++) put(t[size_t(i)], size_t(i), 0, MAX_CANDS, true);
            if (!run()) return;
            a_.llama_get_logits_ith(ctx_, 0);
        }
        cut(0);
        kept_.clear();
    }

    // 文脈だけを先に計算しておく (打ち始めに呼ぶ。次の score が速くなる)
    void warm(const std::string& ctx) {
        std::vector<llama_token> t;
        if (!ctx_ || !tokenize("\n" + ctx, t) || t.empty() || t.size() > size_t(MAX_TOKENS)) return;
        size_t keep = 0;
        while (keep < t.size() && keep < kept_.size() && kept_[keep] == t[keep]) keep++;
        if (keep == t.size()) return;
        keep = cut(keep);
        batch_.n_tokens = 0;
        for (size_t i = keep; i < t.size(); i++) put(t[i], i, 0, MAX_CANDS, i + 1 == t.size());
        if (run()) kept_ = std::move(t);
    }

private:
    // 前の計算を、先頭の keep トークンだけ残して捨てる。返り値 = 本当に残った数
    size_t cut(size_t keep) {
        llama_memory_t mem = a_.llama_get_memory(ctx_);
        if (keep > 0 && a_.llama_memory_seq_rm(mem, -1, llama_pos(keep), -1)) return keep;
        a_.llama_memory_clear(mem, false);
        return 0;
    }
    bool run() {
        if (a_.llama_decode(ctx_, batch_) == 0) return true;
        a_.llama_memory_clear(a_.llama_get_memory(ctx_), true);
        kept_.clear();
        return false;
    }
    bool tokenize(const std::string& s, std::vector<llama_token>& out) {
        out.resize(s.size() + 8);
        const int n = a_.llama_tokenize(vocab_, s.data(), int32_t(s.size()), out.data(), int32_t(out.size()), false, false);
        if (n < 0) return false;
        out.resize(size_t(n));
        return true;
    }
    void put(llama_token tok, size_t pos, int seq0, int seqs, bool want) {
        const int i = batch_.n_tokens++;
        batch_.token[i] = tok;
        batch_.pos[i] = llama_pos(pos);
        batch_.n_seq_id[i] = seqs;
        for (int k = 0; k < seqs; k++) batch_.seq_id[i][k] = seq0 + k;
        batch_.logits[i] = want;
    }

    const Api& a_;
    llama_model* model_ = nullptr;
    llama_context* ctx_ = nullptr;
    const llama_vocab* vocab_ = nullptr;
    int n_vocab_ = 0;
    llama_batch batch_{};
    bool batch_ok_ = false;
    std::vector<llama_token> kept_;   // 今メモリに残っている、全部の候補に共通の先頭
    int last_tokens_ = 0;
    double decode_ms_ = 0;
};

}  // namespace llm
}  // namespace shunti
