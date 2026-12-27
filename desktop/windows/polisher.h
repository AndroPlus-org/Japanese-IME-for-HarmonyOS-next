// 推敲の進み具合を持つ (TextService に 1 つ)。長押しのたびに trigger を呼ぶ:
//   直した直後の欄      → 元の文に戻す
//   推敲している欄      → やめる
//   それ以外            → 選んだ所 (無ければ欄の全部) を常駐のプロセス経由で Claude に送り、返事が来たら元の欄だけを書き換える
//
// 返事を待つ間に別の画面や別の欄に移ってもよい。書き換えるのは、送ったときの欄だと確かめられたときだけ:
//   - 窓が 1 つに決まる欄 (Edit・RichEdit) と、欄ごとに ITfContext のあるアプリ: 離れたままでも書き換える
//   - ブラウザなど、フォーカスの無い欄に書けないアプリ: 元の欄に戻ったときに書き換える
//     (窓・ページ・欄の全部の文が、送ったときと同じことを確かめる)
// フォーカスは動かさない。
#pragma once
#include <windows.h>
#include <msctf.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "polish_client.h"
#include "polish_field.h"

namespace shunti {
namespace win {

class PolishTip;

class Polisher {
public:
    // TextService から借りるもの
    struct Env {
        TfClientId cid = TF_CLIENTID_NULL;
        ITfCompositionSink* sink = nullptr;
        std::function<ITfContext*()> focus;               // 今フォーカスのある入力欄 (無ければ null)
        std::function<TfGuidAtom()> attr;                 // 変換中の字の見せ方
        std::function<bool()> composing;                  // 入力の途中か (その間は書き換えない)
        std::function<bool(ITfContext*)> allowed;         // 送ってよい欄か (パスワードの欄などは false)
        std::function<bool(ITfContext*, RECT&)> caret;    // カーソルの四角 (画面の座標)
        // 送るところ (試験で差し替える)
        std::function<std::shared_ptr<polish_client::Request>(HWND, UINT, WPARAM, const u16&)> send = polish_client::send;
        std::function<void(int)> on_message;              // 知らせを出した (試験用。strings.json の番号)
    };
    explicit Polisher(Env env);
    ~Polisher();
    Polisher(const Polisher&) = delete;
    Polisher& operator=(const Polisher&) = delete;

    void trigger();            // 長押しされた。今フォーカスのある欄を見る
    void on_focus_changed();   // 別の入力欄に移った・戻った
    size_t pending() const { return jobs_.size(); }

private:
    enum class State { Waiting, Ready, Settling };   // 返事を待っている・書き換える欄を待っている・書き終えて落ち着くのを待っている
    struct Job {
        WPARAM id = 0;
        State state = State::Waiting;
        bool undo = false;
        PolishField field;
        u16 before;                      // 送ったときの欄の全部の文
        u16 target;                      // そのうち送った所
        size_t start = 0;
        u16 result;                      // target を直した文 (改行は欄に合わせてある)
        u16 after;                       // 書き換え終わった欄の全部の文
        std::vector<polish::Edit> edits;
        size_t next = 0;                 // 次に行う edits の番号
        u16 doc;                         // next の前まで行ったときの欄の文 (のはず)
        size_t caret = 0;
        unsigned focus = 0;              // 送ったとき (書き始めた後は、最後に書いたとき) のフォーカスの番号
        ULONGLONG born = 0, wrote = 0, ready = 0, tried = 0;
        std::shared_ptr<polish_client::Request> req;
        POINT tip = {};                  // 知らせの位置 (field.root の左上から)
        LONG tip_h = 0;
    };
    struct Record { PolishField field; u16 before, after; };   // 直した記録 (元に戻すため。メモリの中だけ)
    struct Message { HWND root = nullptr; POINT at = {}; LONG h = 0; std::wstring text; ULONGLONG born = 0, shown = 0; };

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l);
    void start(ITfContext* ctx);
    void on_reply(WPARAM id, polish::Reply& r);
    void poll();
    bool step(Job& j);              // 進める。終わったら true (jobs_ から外す)
    bool plan(Job& j, const u16& now, size_t at);
    bool finish(Job& j, const u16& after);
    void say(const Job& j, int id, const std::string& detail = std::string());
    void anchor(ITfContext* ctx, Job& j);
    void update_tip();
    void arm();

    Env env_;
    HWND wnd_ = nullptr;
    std::unique_ptr<PolishTip> tip_;
    std::vector<std::unique_ptr<Job>> jobs_;
    std::deque<Record> records_;
    std::deque<Message> messages_;
    WPARAM last_id_ = 0;
    unsigned focus_no_ = 0;
    ULONGLONG focus_at_ = 0;
    bool busy_ = false;   // 欄を読み書きしている間 (アプリがその中でメッセージを回すことがある)
};

}  // namespace win
}  // namespace shunti
