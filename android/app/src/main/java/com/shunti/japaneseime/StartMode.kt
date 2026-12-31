package com.shunti.japaneseime

import android.view.inputmethod.EditorInfo as E

/** キーボードを開いたときのモード (設定 startMode) */
object StartMode {
    const val FIELD = 0   // 入力欄に合わせる
    const val KANA = 1    // 日本語
    const val ALPHA = 2   // 英字

    val PASSWORDS = setOf(E.TYPE_TEXT_VARIATION_PASSWORD, E.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD, E.TYPE_TEXT_VARIATION_WEB_PASSWORD)
    private val ALPHA_ONLY = PASSWORDS + setOf(E.TYPE_TEXT_VARIATION_EMAIL_ADDRESS, E.TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS)

    /** 英字で始める欄か (数字の欄は別)。アドレス欄は検索にも使うので、設定で日本語にもできる */
    fun alpha(cls: Int, variation: Int, mode: Int): Boolean {
        val text = cls == E.TYPE_CLASS_TEXT
        return when {
            text && variation in ALPHA_ONLY -> true
            mode == FIELD -> text && variation == E.TYPE_TEXT_VARIATION_URI
            else -> mode == ALPHA
        }
    }
}
