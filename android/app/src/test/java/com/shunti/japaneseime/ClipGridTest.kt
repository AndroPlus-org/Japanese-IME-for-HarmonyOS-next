package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ClipGridTest {
    @Test
    fun columns() {
        assertEquals(2, ClipGrid.columns(280f))    // 片手・フローティング
        assertEquals(2, ClipGrid.columns(360f))
        assertEquals(2, ClipGrid.columns(411f))    // スマホ
        assertEquals(3, ClipGrid.columns(600f))
        assertEquals(5, ClipGrid.columns(915f))    // スマホの横向き
    }

    /** いちばん短い列へ順に置く。同じ高さなら左から (新しいものが左上) */
    @Test
    fun place() {
        assertEquals(listOf(0 to 0f, 1 to 0f, 1 to 46f, 0 to 106f), ClipGrid.place(listOf(100f, 40f, 80f, 40f), 2, 6f))
        assertEquals(emptyList<Pair<Int, Float>>(), ClipGrid.place(emptyList(), 2, 6f))
    }

    @Test
    fun excerpt() {
        assertEquals("買い物\n牛乳\n卵", ClipGrid.excerpt("\n  買い物\n\n   牛乳  \r\n卵\n"))
        assertTrue(ClipGrid.excerpt("あ".repeat(100_000)).length <= 300)
    }
}
