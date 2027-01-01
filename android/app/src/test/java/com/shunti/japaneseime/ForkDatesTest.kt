package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Calendar

class ForkDatesTest {
    private val now = Calendar.getInstance().apply { clear(); set(2027, 0, 1, 9, 5) }   // 2027-01-01 (金)
    private fun p(r: String) = ForkDates.predict(r, now)

    @Test
    fun words() {
        assertEquals(listOf("2025年", "令和7年"), p("おととし"))
        assertEquals("2027年3月", p("さらいげつ")[0])
        assertEquals("2026年11月", p("せんせんげつ")[0])
        assertEquals("1月11日〜1月17日", p("さらいしゅう")[0])
        assertEquals("12月14日〜12月20日", p("せんせんしゅう")[0])
        assertEquals("2026年12月16日", p("せんせんしゅうのすいようび")[0])
    }

    @Test
    fun clock() {
        assertEquals(listOf("12時30分", "午後0時30分", "12時半"), p("12:30"))
        assertEquals(listOf("9時", "午前9時"), p("９：００"))
        assertEquals(emptyList<String>(), p("25:00"))
    }

    @Test
    fun nearestYear() {
        val x = p("12がつ25にち")   // 年が変わってすぐは、先月の方が近い
        assertEquals("12月25日(金)", x[0])
        assertTrue("2026年12月25日(金)" in x && "2027年12月25日(土)" in x)
        assertEquals("2026年12月25日", p("12/25")[0])
        assertEquals(listOf(2028), ForkDates.nearestYears(now, 2, 29))
        assertEquals(emptyList<String>(), p("2/30"))
        assertEquals("2030年1月5日(土)", p("2030ねん1がつ5にち").last())
    }

    @Test
    fun sameAsBefore() {
        for (r in listOf("きょう", "らいしゅう", "げつようび", "20261018", "れいわ8ねん", "さくら")) assertEquals(r, DateTimePredictor.predict(r, now), p(r))
    }

    @Test
    fun merging() {
        fun m(vararg w: Triple<String, String, String>): String {
            val (a, b, c) = Triple(w.map { it.first }.toMutableList(), w.map { it.second }.toMutableList(), w.map { it.third }.toMutableList())
            ForkDates.merge(a, b, c)
            return a.indices.joinToString("|") { "${a[it]}:${b[it]}:${c[it]}" }
        }
        val dec = Triple("12がつ", "12月", "")
        assertEquals("12がつ25にち:12月25日:", m(dec, Triple("25にち", "25日", "")))
        assertEquals("12がつ25にちに:12月25日に:に|かいぎ:会議:", m(dec, Triple("25にちに", "25日に", "に"), Triple("かいぎ", "会議", "")))
        assertEquals("2026ねん12がつ25にち:2026年12月25日:", m(Triple("2026ねん", "2026年", ""), dec, Triple("25にち", "25日", "")))
        assertEquals("12がつ:12月:|かいぎ:会議:", m(dec, Triple("かいぎ", "会議", "")))
        assertFalse(ForkDates.isDateReading("2026ねん"))
        assertTrue(ForkDates.isDateReading("れいわ8ねん"))
    }
}
