// 変換の 1 位と 2 位のどちらが自然かを、外の大きな AI に聞く窓口 (フォークだけの機能)。Windows 版は shunti_llm.exe に聞く (windows/llm_client.h)。
#pragma once
#include <chrono>

#include "text.h"

namespace shunti {

class Picker {
public:
    virtual ~Picker() = default;
    // 左の文脈を先に知らせる (打ち始め)。次の ask が速くなる
    virtual void warm(const u16& ctx) = 0;
    // 文脈 ctx の続きとして、b が a よりどれだけ自然か (対数確率の差、自然対数) を diff に入れて true。
    // 答えがまだ無ければ裏で計算を始め、until まで待つ。間に合わない・使えないときは false
    virtual bool ask(const u16& ctx, const u16& a, const u16& b, std::chrono::steady_clock::time_point until, float& diff) = 0;
    // 計算している途中か (少し後に ask すれば答えがある)
    virtual bool busy() = 0;
};

}  // namespace shunti
