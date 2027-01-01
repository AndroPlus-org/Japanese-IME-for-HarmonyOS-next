package com.shunti.japaneseime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ForkWordsTest {
    private val table = JSONObject(java.io.File("src/main/assets/hmos_tables.json").readText()).getJSONObject("ROMAJI_TABLE")
        .let { t -> t.keys().asSequence().associateWith { t.getString(it) } }
    private fun conv() = JapaneseConverter(table)
    private fun same(a: String, b: String, reading: Boolean) = ForkWords.same(a, b, { _, _ -> reading }, { _, _ -> true })

    @Test
    fun sameWord() {
        assertTrue(same("ごめんなさい", "ゴメンナサイ", false))
        assertTrue(same("ごめんなさい", "御免なさい", false))
        assertTrue(same("受付", "受け付け", true))
        assertFalse(same("慎重", "身長", true))
        assertFalse(same("最近", "さいきん", true))   // 短い語は、かなも漢字も出す
        assertEquals(listOf("慎重", "身長"), ForkWords.distinct(listOf("慎重", "身長", "慎重"), 3) { a, b -> same(a, b, true) })
    }

    @Test
    fun latin() {
        val f = ForkWords.latinForms(listOf("addr" to "住所", "mtg" to "打ち合わせ", "sakura" to "さくら", "あど" to "アド").map { UserDict.Entry(it.first, it.second) }, ::conv)
            .associate { it.reading to it.surface }
        assertEquals("住所", f["あっdr"])
        assertEquals("打ち合わせ", f["mtg"])
        assertEquals("打ち合わせが", f["mtっが"])
        assertTrue(f.keys.all { k -> k.any { it in 'a'..'z' } })
    }

    @Test
    fun typo() {
        val words = mapOf("ありがとうござい" to listOf("ありがとうございます", "有難うございます", "ありがとうございました"), "すまーと" to listOf("スマートフォン", "スマート"))
        fun f(fixed: String, head: String = "") = ForkWords.typoCompletions(fixed, head, { "すまーと" }, { words[it].orEmpty() }, emptyList()) { _, _, _ -> false }
        assertEquals(listOf("ありがとうございます", "ありがとうございました"), f("ありがとうござい"))
        assertEquals(listOf("新しいスマートフォン", "新しいスマート"), f("新しいスマート", "新しい"))
        assertEquals(emptyList<String>(), f("はい"))
    }

    @Test
    fun nextKana() {
        val c = conv()
        assertEquals("", c.nextKana())
        c.processKey("f")
        assertTrue('ふ' in c.nextKana() && 'っ' in c.nextKana() && 'か' !in c.nextKana())
        c.reset()
        c.processKey("n")
        assertTrue('ん' in c.nextKana() && 'な' in c.nextKana())
    }
}
