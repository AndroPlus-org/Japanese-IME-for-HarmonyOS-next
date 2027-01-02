// Linux 版の設定のうち、別の画面に分けて出すもの (「くわしい設定」と「分野別の追加辞書」と「ショートカットキー」)。Windows 版の設定の画面と同じ機能。
// 値は ShuntiConfig の中 (conf/shunti.conf の [MoreSettings]・[FieldWords]・[KeySettings]) に残す
#pragma once
#include <fcitx-config/configuration.h>
#include <fcitx-config/enum.h>
#include <fcitx-config/option.h>

#include <string>
#include <vector>

#include "../../core/field_words.h"

namespace shunti {
namespace fx {

enum class TypoLevel { Off, Weak, Normal, Strong };
FCITX_CONFIG_ENUM_NAME(TypoLevel, "直さない", "控えめ", "普通", "強め");
enum class LiveShort { Zero, One, Two, Three, Four, Five };
FCITX_CONFIG_ENUM_NAME(LiveShort, "短くても変換する", "1 字までかなのまま", "2 字までかなのまま", "3 字までかなのまま", "4 字までかなのまま", "5 字までかなのまま");
// 並びは core/datetime.cpp の date_forms の番号 (Auto が -1)
enum class DateTop { Auto, D0, D1, D2, D3, D4, D5, D6, D7, D8, D9, D10, D11, D12, D13 };
FCITX_CONFIG_ENUM_NAME(DateTop, "決めない", "2026年1月7日", "2026年1月7日(木)", "1月7日", "1月7日(木)", "1月7日(木曜日)", "1/7", "1/7(木)",
                       "2026/1/7", "2026-1-7", "令和8年1月7日", "令和8年1月7日(木)", "20260107", "260107",
                       "2026/01/07");

FCITX_CONFIGURATION(
    ShuntiMoreConfig,
    fcitx::Option<TypoLevel> typo{this, "TypoLevel", "ローマ字の打ち間違いの直し", TypoLevel::Normal};
    fcitx::Option<bool> doubtfulFirst{this, "DoubtfulFirst", "変換した後のスペースで、間違っていそうな文節から変える", true};
    fcitx::Option<bool> proofRanuki{this, "ProofRanuki", "ら抜き言葉 (食べれる → 食べられる) の直しも候補に出す", false};
    fcitx::Option<bool> oftenSentences{this, "OftenSentences", "何度も打つ文を、打ち始めで候補に出す", false};
    fcitx::Option<bool> englishSpace{this, "EnglishSpace", "英単語の間の空白を、半角で入れる (Good Morning)", true};
    fcitx::Option<LiveShort> liveShort{this, "LiveShort", "ライブ変換での短い言葉", LiveShort::Zero};
    fcitx::Option<std::string> halfSymbols{this, "HalfSymbols", "半角で入れる記号 (続けて書く。例: !?()@)", ""};
    fcitx::Option<DateTop> dateTop{this, "DateTop", "日付の候補の先頭に出す形", DateTop::Auto};
    fcitx::Option<bool> dateFullParen{this, "DateFullParen", "日付の曜日のカッコを全角 （木） にする", false};
    fcitx::Option<bool> nearPlaces{this, "NearPlaces", "近くの駅・市区町村を候補に出す (位置情報を使う)", false};
    fcitx::Option<std::string> nearFrom{this, "NearFrom", "いる場所 (横浜駅・横浜市など。空なら位置情報で調べる)", ""};);

// 分野別の追加辞書。並びと名前は core/field_words.h の FIELDS
static_assert(FIELD_COUNT == 11, "ShuntiFieldConfig と field_mask にも足す");
FCITX_CONFIGURATION(
    ShuntiFieldConfig,
    fcitx::Option<bool> f0{this, FIELDS[0].key, FIELDS[0].name, FIELDS[0].on};
    fcitx::Option<bool> f1{this, FIELDS[1].key, FIELDS[1].name, FIELDS[1].on};
    fcitx::Option<bool> f2{this, FIELDS[2].key, FIELDS[2].name, FIELDS[2].on};
    fcitx::Option<bool> f3{this, FIELDS[3].key, FIELDS[3].name, FIELDS[3].on};
    fcitx::Option<bool> f4{this, FIELDS[4].key, FIELDS[4].name, FIELDS[4].on};
    fcitx::Option<bool> f5{this, FIELDS[5].key, FIELDS[5].name, FIELDS[5].on};
    fcitx::Option<bool> f6{this, FIELDS[6].key, FIELDS[6].name, FIELDS[6].on};
    fcitx::Option<bool> f7{this, FIELDS[7].key, FIELDS[7].name, FIELDS[7].on};
    fcitx::Option<bool> f8{this, FIELDS[8].key, FIELDS[8].name, FIELDS[8].on};
    fcitx::Option<bool> f9{this, FIELDS[9].key, FIELDS[9].name, FIELDS[9].on};
    fcitx::Option<bool> f10{this, FIELDS[10].key, FIELDS[10].name, FIELDS[10].on};);
inline unsigned field_mask(const ShuntiFieldConfig& c) {
    unsigned m = 0, i = 0;
    for (bool on : {*c.f0, *c.f1, *c.f2, *c.f3, *c.f4, *c.f5, *c.f6, *c.f7, *c.f8, *c.f9, *c.f10}) m |= unsigned(on) << i++;
    return m;
}

// ショートカットキー。初めの割り当ては Windows 版の MS-IME 型と同じ (core/settings.h の build_default_shortcuts)
#define SHUNTI_KEY(member, name, label, ...)                                        \
    fcitx::KeyListOption member{this, name, label, fcitx::KeyList{__VA_ARGS__},     \
                                fcitx::KeyListConstrain({fcitx::KeyConstrainFlag::AllowModifierLess})};
using K = fcitx::Key;
FCITX_CONFIGURATION(
    ShuntiKeyConfig,
    SHUNTI_KEY(undoCommit, "UndoCommit", "確定の取り消し", K("Control+BackSpace"))
    SHUNTI_KEY(reconvert, "Reconvert", "選んだ文字の再変換", K(FcitxKey_Henkan_Mode))
    SHUNTI_KEY(romajiReconvert, "RomajiReconvert", "選んだローマ字を日本語に")
    SHUNTI_KEY(segShrink, "SegShrink", "文節を縮める (Shift+← のほか)", K("Control+K"))
    SHUNTI_KEY(segGrow, "SegGrow", "文節を伸ばす (Shift+→ のほか)", K("Control+L"))
    SHUNTI_KEY(segCommit, "SegCommit", "部分確定 (選んでいる文節まで確定)", K("Control+Down"), K("Control+N"))
    SHUNTI_KEY(confirm, "Confirm", "確定 (Enter のほか)", K("Control+M"))
    SHUNTI_KEY(cancel, "Cancel", "取り消し (Esc のほか)")
    SHUNTI_KEY(convert, "Convert", "変換・次の候補 (スペースのほか)")
    SHUNTI_KEY(prevCand, "PrevCand", "前の候補 (↑ のほか)")
    SHUNTI_KEY(hiragana, "Hiragana", "ひらがなに (F6 のほか)", K("Control+U"))
    SHUNTI_KEY(katakana, "Katakana", "カタカナに (F7 のほか)", K("Control+I"))
    SHUNTI_KEY(halfkana, "Halfkana", "半角カナに (F8 のほか)", K("Control+O"))
    SHUNTI_KEY(zenAlpha, "ZenAlpha", "全角英字に (F9 のほか)", K("Control+P"))
    SHUNTI_KEY(hanAlpha, "HanAlpha", "半角英字に (F10 のほか)", K("Control+T"))
    SHUNTI_KEY(candDelete, "CandDelete", "選んでいる候補を消す", K("Control+Delete"))
    SHUNTI_KEY(clearAll, "ClearAll", "入力を全部消す")
    SHUNTI_KEY(suggCommit, "SuggCommit", "予測の 1 つ目で確定 (Shift+Enter のほか)")
    SHUNTI_KEY(spaceFull, "SpaceFull", "全角のスペースを入れる")
    SHUNTI_KEY(spaceHalf, "SpaceHalf", "半角のスペースを入れる")
    SHUNTI_KEY(privateToggle, "PrivateToggle", "学習を一時的にオフ (切り替え)", K("Control+Shift+F10"))
    SHUNTI_KEY(modelToggle, "ModelToggle", "変換モデルの切り替え")
    SHUNTI_KEY(registerWord, "RegisterWord", "単語を登録 (選んだ文字を入れて開く)", K("Control+F7"))
    SHUNTI_KEY(openDict, "OpenDict", "ユーザー辞書を開く"));
#undef SHUNTI_KEY

// 機能の一覧。id は Windows 版の settings.json の shortcuts と同じ名前
struct ShortcutFunc { const char* id; fcitx::KeyListOption ShuntiKeyConfig::* keys; };
inline const std::vector<ShortcutFunc>& shortcut_funcs() {
    using C = ShuntiKeyConfig;
    static const std::vector<ShortcutFunc> f = {
        {"confirm", &C::confirm}, {"cancel", &C::cancel}, {"convert", &C::convert}, {"prev_cand", &C::prevCand},
        {"hiragana", &C::hiragana}, {"katakana", &C::katakana}, {"halfkana", &C::halfkana}, {"zen_alpha", &C::zenAlpha}, {"han_alpha", &C::hanAlpha},
        {"seg_shrink", &C::segShrink}, {"seg_grow", &C::segGrow}, {"seg_commit", &C::segCommit}, {"cand_delete", &C::candDelete},
        {"clear_all", &C::clearAll}, {"sugg_commit", &C::suggCommit},
        {"undo_commit", &C::undoCommit}, {"reconvert", &C::reconvert}, {"romaji_reconvert", &C::romajiReconvert},
        {"space_full", &C::spaceFull}, {"space_half", &C::spaceHalf}, {"private_toggle", &C::privateToggle}, {"model_toggle", &C::modelToggle},
        {"register_word", &C::registerWord}, {"open_dict", &C::openDict},
    };
    return f;
}

}  // namespace fx
}  // namespace shunti
