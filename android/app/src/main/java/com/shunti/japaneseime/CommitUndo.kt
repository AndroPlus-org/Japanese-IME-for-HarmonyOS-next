package com.shunti.japaneseime

/**
 * 確定の取り消し (フォークだけの機能)。取消キーで確定した字を消すとき、打った読みに戻して、候補を選び直せるようにする。
 * 確定のたびに、打ったものをここに控える。入力中と同じで、端末の記憶の中だけに置き、欄が変わると捨てる
 */
class CommitUndo(
    /** 確定した分の読み (打ったとおり。押し間違いを直す前の形) */
    val reading: String,
    /** 打ったキーの並び。途中を書き換えていて分からなければ null */
    val keys: String?,
    /** 打ったキーの隣のキー (TouchFix) */
    val touch: List<TouchFix.Alt>,
) {
    /** 打ったキーが、この読みの分だけか (範囲を分けて確定すると、ほかの分も混ざっている)。違えば、打ったキーは使えない */
    fun keysFit(conv: JapaneseConverter): Boolean = keys != null && TypedLatin.simulate(keys, conv).kana == reading
}
