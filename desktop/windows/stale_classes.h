// 更新の前の DLL が残した窓のクラスの登録を消す。
// クラスの登録は、DLL が外れても消えない。動いたままのアプリに、更新した DLL が前と同じアドレスに入ると、登録し直しに失敗して、
// 窓を作ったときに前の DLL の関数のアドレスが呼ばれ、そのアプリごと落ちた (2027-01-01、更新の直後の ApplicationFrameHost.exe)。
// DLL に窓のクラスを足したら、ここにも足す
#pragma once
#include <windows.h>

namespace shunti {
namespace win {

constexpr const wchar_t* DLL_WINDOW_CLASSES[] = {
    L"shunti_ime_voice_inbox", L"ShuntiImeNewWordEdit",                          // text_service.cpp
    L"ShuntiImeCandidates", L"ShuntiImeCandidateTree", L"ShuntiImeKeyStrip",     // cand_window.cpp
    L"ShuntiImeMeaning",                                                         // meaning_window.cpp
    L"shunti_mode_tip",                                                          // mode_tip.h
    L"shunti_polish_tip", L"shunti_ime_polish",                                  // polisher.cpp
};

// この DLL がまだ 1 つも登録していないうちに、1 回だけ呼ぶ (dllmain.cpp の DllGetClassObject)
inline void drop_stale_classes(HINSTANCE inst) {
    for (const wchar_t* name : DLL_WINDOW_CLASSES) UnregisterClassW(name, inst);
}

}  // namespace win
}  // namespace shunti
