// 大きな AI のプロセス (shunti_llm.exe) に、変換の 1 位と 2 位のどちらが自然かを聞く (フォークだけの機能。常駐の shunti_host.exe だけが使う)。
#pragma once
#include "../core/picker.h"

namespace shunti {
namespace win {
namespace llm_client {

// 設定のオン・オフを伝える。返り値 = 変換エンジンに渡す窓口 (オフ・モデルを受け取っていない・部品が無いときは nullptr)
Picker* configure(bool on);

}  // namespace llm_client
}  // namespace win
}  // namespace shunti
