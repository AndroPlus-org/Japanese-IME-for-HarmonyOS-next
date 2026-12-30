// 推敲: 入力欄の文を読む・一部を置き換える。フォーカスを動かさず、欄が見えていなくても (別の画面に移っていても) 使える。
// 書き換える前に必ず中身を読み、思っていた文と同じときだけ書く。
//   - Win32 の Edit・RichEdit: 窓に直接
//   - TSF に対応した欄: ITfContext に編集の枠を頼む
//   - Chromium (Chrome・Edge・Electron のアプリ): 1 つの ITfContext を全部の入力欄で使い回し、フォーカスのある欄の中身を見せる。
//     だから ITfContext が同じでも同じ欄とは限らない (shared)。フォーカスが無い間は読み書きを断られる
#pragma once
#include <windows.h>
#include <msctf.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "../core/polish.h"

namespace shunti {
namespace win {

struct PolishField {
    HWND edit = nullptr;                      // Edit・RichEdit のとき
    Microsoft::WRL::ComPtr<ITfContext> ctx;   // それ以外
    HWND root = nullptr;                      // 欄のある一番外の窓
    std::wstring url;                         // ブラウザのページ (分かるときだけ)
    bool shared = false;                      // ほかの欄と ITfContext を使い回しているかもしれない
};

struct PolishText {
    u16 text;
    size_t sel = 0, sel_len = 0;   // 選択 (無ければ sel_len = 0 で、sel はカーソル)
    u16 newline;                   // 欄に改行が無いときに使う改行
};

enum class PolishRead { Ok, Unavailable, ReadOnly, TooLong };

constexpr size_t POLISH_FIELD_MAX = 200000;   // これより長い欄は扱わない (字数)

// 今フォーカスのある欄。ctx は TSF の入力欄 (無ければ null)
PolishField polish_current_field(ITfContext* ctx);
PolishRead polish_read(PolishField& f, TfClientId cid, PolishText& out);
// 同じ欄か。使い回しの欄は、窓とページが同じことしか分からない (呼ぶ側が文も比べる)
bool polish_same_field(const PolishField& a, const PolishField& b);

// before (今の欄の文) に、edits を順に行う。カーソルと選択は元の文字の所に残す。1 つも書けなければ false。使い回しの欄には使わない
bool polish_write(const PolishField& f, TfClientId cid, const u16& before, const std::vector<polish::Edit>& edits);
// 使い回しの欄: 1 か所だけ置き換える。カーソルは置き換えた文の後ろに移る
bool polish_write_shared(const PolishField& f, TfClientId cid, ITfCompositionSink* sink, TfGuidAtom attr, const u16& before, const polish::Edit& e);

}  // namespace win
}  // namespace shunti
