package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test

/** 「・」の行を改行で続ける (ListMark)。PC 版 desktop/core/list_mark.h と同じ決まり */
class ListMarkTest {
    @Test fun line() {
        assertEquals("・りんご", ListMark.line("・りんご", true))
        assertEquals("・りんご", ListMark.line("前の行\n・りんご", false))
        assertEquals("", ListMark.line("・りんご", false))      // 左が途中で切れていて、行の頭か分からない
        assertEquals("", ListMark.line("りんご・みかん", true))
        assertEquals("", ListMark.line("・りんご\n", true))
        assertEquals("", ListMark.line("", true))
    }

    @Test fun after() {
        assertEquals(0, ListMark.after("・りんご", "・りんご\n"))
        assertEquals(0, ListMark.after("・りんご", "前の行\r\n・りんご\r\n"))
        assertEquals(2, ListMark.after("・", "・りんご\n・\n"))      // 「・」だけの行は、改行ごと消して終わる
        assertEquals(3, ListMark.after("・　", "・　\n"))
        assertEquals(null, ListMark.after("・りんご", "・りんご"))   // まだ改行が入っていない
        assertEquals(null, ListMark.after("・りんご", ""))           // 送信して空になった
        assertEquals(null, ListMark.after("・りんご", "・りんご\nあ"))
        assertEquals(null, ListMark.after("・りんご", "x・りんご\n"))
    }
}
