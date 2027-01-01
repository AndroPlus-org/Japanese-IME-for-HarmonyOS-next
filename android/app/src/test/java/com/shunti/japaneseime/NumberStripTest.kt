package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 数字を入れた後の、3 桁カンマと住所の候補 (NumberStrip) */
class NumberStripTest {
    @Test fun tail() {
        assertEquals("12345", NumberStrip.tail("合計は12345"))
        assertEquals("100-0001", NumberStrip.tail("〒100-0001"))
        assertEquals("", NumberStrip.tail("3.1415"))
        assertEquals("", NumberStrip.tail("12,3456"))
        assertEquals("", NumberStrip.tail("A1234"))
        assertEquals("", NumberStrip.tail("2027/0101"))
        assertEquals("", NumberStrip.tail("1234-"))
        assertEquals("", NumberStrip.tail("りんご"))
        assertEquals("", NumberStrip.tail("1".repeat(NumberStrip.LOOK)))   // 左にまだ続いているかもしれない
    }

    @Test fun zip() {
        assertEquals("1000001", NumberStrip.zip("1000001"))
        assertEquals("1000001", NumberStrip.zip("100-0001"))
        assertEquals("", NumberStrip.zip("10-00001"))
        assertEquals("", NumberStrip.zip("10000011"))
    }

    @Test fun forms() {
        assertEquals("12,345", NumberStrip.forms("12345", emptyList()).first())
        assertEquals(listOf("1,000,001", "東京都千代田区千代田"), NumberStrip.forms("1000001", listOf("東京都千代田区千代田")).take(2))
        assertEquals(listOf("東京都千代田区千代田"), NumberStrip.forms("100-0001", listOf("東京都千代田区千代田")))
        assertEquals(emptyList<String>(), NumberStrip.forms("123", emptyList()))
    }

    @Test fun onlyItsOwnStrip() {
        val n = NumberStrip()
        assertFalse(n.shows(emptyList()))
        n.show("12345", listOf("12,345"))
        assertTrue(n.shows(listOf("12,345")))
        assertFalse(n.shows(listOf("は", "の")))
        n.clear()
        assertFalse(n.shows(listOf("12,345")))
    }
}
