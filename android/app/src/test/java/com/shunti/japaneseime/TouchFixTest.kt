package com.shunti.japaneseime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** 隣のキーの押し間違いの直し (TouchFix) */
class TouchFixTest {
    private val table = JSONObject(File("src/main/assets/hmos_tables.json").readText()).getJSONObject("ROMAJI_TABLE").let { t ->
        t.keys().asSequence().associateWith { t.getString(it) }
    }

    private fun job(raw: String, full: String, alts: List<TouchFix.Alt>, from: Int = 0, pending: String = "") =
        TouchFix.Job(raw, full, from, pending, alts) { JapaneseConverter(table) }

    /** 真ん中を押したら控えない。境目の近くだけ、その側の隣を控える */
    @Test fun nearOnlyAtTheEdge() {
        fun at(dx: Float) = TouchFix.near(TouchFix.off(dx, 0f), listOf('r' to TouchFix.off(dx + 1, 0f), 'y' to TouchFix.off(dx - 1, 0f)))
        assertEquals(emptyList<Pair<Char, Float>>(), at(0f))
        assertEquals(emptyList<Pair<Char, Float>>(), at(-0.2f))
        assertEquals(listOf('r'), at(-0.4f).map { it.first })
        assertEquals(listOf('y'), at(0.45f).map { it.first })
        assertTrue(at(-0.49f)[0].second < at(-0.35f)[0].second)   // 境目に近いほど軽い
    }

    private val ra = TouchFix.Alt(7, 'r', 0.5f)   // shitekata の t

    @Test fun readings() {
        assertEquals("してから", job("shitekata", "してかた", listOf(ra)).reading(listOf(ra)))
        assertTrue(job("shitekata", "してかた", listOf(ra)).valid)
        assertFalse(job("shitekata", "してか", listOf(ra)).valid)                       // 途中を消した
        assertEquals("から", job("shitekata", "してかた", listOf(ra), from = 2).reading(listOf(ra)))   // 前の方は固定
        assertNull(job("shitekata", "してかた", listOf(ra), from = 4).reading(listOf(ra)))
        assertNull(job("ka", "か", emptyList()).reading(listOf(TouchFix.Alt(1, 's', 0f))))   // かなにならない
        assertEquals("してから", job("shitekatak", "してかた", listOf(ra), pending = "k").reading(listOf(ra)))   // 打ちかけがあっても
    }

    private fun search(alts: List<TouchFix.Alt>, costs: Map<String, Double>, start: List<TouchFix.Alt> = emptyList()): String? {
        val j = job("shitekata", "してかた", alts)
        return TouchFix.search(j, costs.getValue("してかた"), start, j.tests(start)) { k -> costs[k]?.let { k to it } }?.reading
    }

    @Test fun fixesOnlyWhenClearlyBetter() {
        assertEquals("してから", search(listOf(ra), mapOf("してかた" to 4604.0, "してから" to 66.0)))
        assertNull(search(listOf(ra), mapOf("してかた" to 4604.0, "してから" to 3000.0)))
        assertNull(search(listOf(TouchFix.Alt(7, 'r', 3f)), mapOf("してかた" to 4604.0, "してから" to 66.0)))   // 境目から遠い
        assertEquals("してから", search(listOf(ra), mapOf("してかた" to 4604.0, "してから" to 66.0), start = listOf(ra)))
        assertNull(search(listOf(ra), mapOf("してかた" to 0.0, "してから" to 66.0), start = listOf(ra)))   // 前に選んだ直しも、良くなくなればやめる
    }

    /** 2 か所の押し間違いは、1 つずつ足して直す */
    @Test fun twoSlips() {
        val g = TouchFix.Alt(5, 'g', 0.2f)   // k → g は隣でないが、組み合わせの試験なので
        val costs = mapOf("してかた" to 9000.0, "してがた" to 6000.0, "してから" to 8000.0, "してがら" to 1000.0)
        assertEquals("してがら", search(listOf(ra, g), costs))
    }
}
