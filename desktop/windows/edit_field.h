// 昔からある入力欄 (Windows の EDIT。Windows 10 のメモ帳など) の字を、メッセージで読み書きする。
// この欄は、TSF ではカーソルの前の字を読めない。フォークだけの機能 (「・」の行の続き) で使う
#pragma once
#include <windows.h>

#include <string>

namespace edit_field {

// フォーカスのある、何行も書ける EDIT。違えば nullptr
inline HWND focused() {
    HWND h = GetFocus();
    wchar_t cls[16] = {};
    if (!h || !RealGetWindowClassW(h, cls, 16) || lstrcmpiW(cls, L"Edit") != 0) return nullptr;
    const LONG style = GetWindowLongW(h, GWL_STYLE);
    return (style & ES_MULTILINE) && !(style & (ES_PASSWORD | ES_READONLY)) ? h : nullptr;
}

// カーソルの左の字 (max 字まで)。字を選んでいる・とても長い文なら空。whole = 文の頭から全部ある
inline std::wstring left(HWND h, size_t max, bool& whole) {
    DWORD from = 0, to = 0;
    SendMessageW(h, EM_GETSEL, WPARAM(&from), LPARAM(&to));
    const int n = GetWindowTextLengthW(h);
    if (from != to || n <= 0 || n > 1000000) return std::wstring();
    std::wstring s(size_t(n) + 1, L'\0');
    s.resize(size_t(GetWindowTextW(h, s.data(), n + 1)));
    if (to > s.size()) return std::wstring();
    s.resize(to);
    whole = s.size() <= max;
    return whole ? s : s.substr(s.size() - max);
}

// カーソルの左の erase 字を消して、put を入れる (元に戻す操作で戻せる)
inline void replace(HWND h, size_t erase, const wchar_t* put) {
    DWORD from = 0, to = 0;
    SendMessageW(h, EM_GETSEL, WPARAM(&from), LPARAM(&to));
    if (from != to || to < erase) return;
    if (erase) SendMessageW(h, EM_SETSEL, to - erase, to);
    SendMessageW(h, EM_REPLACESEL, TRUE, LPARAM(put));
}

}  // namespace edit_field
