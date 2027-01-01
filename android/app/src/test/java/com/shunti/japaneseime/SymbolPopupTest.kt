package com.shunti.japaneseime

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 長押しで浮かべる記号 (SymbolPopup)。1dp = 1 ピクセル、幅 360 のキーボード */
class SymbolPopupTest {
    private fun key(left: Float, top: Float) = SymbolPopup("@", left, top, left + 36, top + 50, 1f)

    @Test fun aboveTheKey() = assertArrayEquals(floatArrayOf(68f, 46f, 112f, 96f), key(72f, 100f).place(360f), 0.01f)

    @Test fun staysInsideTheKeyboard() {
        assertArrayEquals(floatArrayOf(0f, 46f, 44f, 96f), key(0f, 100f).place(360f), 0.01f)
        assertArrayEquals(floatArrayOf(316f, 46f, 360f, 96f), key(324f, 100f).place(360f), 0.01f)
        assertArrayEquals(floatArrayOf(68f, 0f, 112f, 50f), key(72f, 10f).place(360f), 0.01f)
    }

    /** 指のぶれや、浮かんだ記号の上では続ける。隣のキーの真ん中・下の段まで動いたらやめる */
    @Test fun cancelsOutside() {
        val p = key(72f, 100f)
        for ((x, y) in listOf(90f to 125f, 70f to 125f, 112f to 130f, 90f to 60f, 90f to 155f)) assertTrue("$x,$y", p.keeps(x, y, 360f))
        for ((x, y) in listOf(126f to 125f, 54f to 125f, 90f to 175f, 90f to 30f)) assertFalse("$x,$y", p.keeps(x, y, 360f))
    }
}
