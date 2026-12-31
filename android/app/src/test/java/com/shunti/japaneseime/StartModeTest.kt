package com.shunti.japaneseime

import android.view.inputmethod.EditorInfo as E
import org.junit.Assert.assertEquals
import org.junit.Test

/** キーボードを開いたときのモード (StartMode.alpha) */
class StartModeTest {
    private val modes = listOf(StartMode.FIELD, StartMode.KANA, StartMode.ALPHA)

    private fun check(cls: Int, variation: Int, vararg alpha: Boolean) =
        assertEquals("$cls/$variation", alpha.toList(), modes.map { StartMode.alpha(cls, variation, it) })

    @Test fun plainText() {
        for (v in listOf(E.TYPE_TEXT_VARIATION_NORMAL, E.TYPE_TEXT_VARIATION_WEB_EDIT_TEXT, E.TYPE_TEXT_VARIATION_SHORT_MESSAGE))
            check(E.TYPE_CLASS_TEXT, v, false, false, true)
    }

    @Test fun addressBar() = check(E.TYPE_CLASS_TEXT, E.TYPE_TEXT_VARIATION_URI, true, false, true)

    @Test fun mailAndPasswordAreAlwaysAlpha() {
        for (v in listOf(E.TYPE_TEXT_VARIATION_EMAIL_ADDRESS, E.TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS, E.TYPE_TEXT_VARIATION_PASSWORD, E.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD, E.TYPE_TEXT_VARIATION_WEB_PASSWORD))
            check(E.TYPE_CLASS_TEXT, v, true, true, true)
    }

    /** 種類を言わない欄 (端末のソフトなど) */
    @Test fun unknownField() = check(0, 0, false, false, true)
}
