package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 提案の並び (Brackets.orderSuggestions) */
class BracketsTest {
    private val kakko = Brackets.variants("かっこ")

    /** 「かっこ」でエンジンが返す提案の並び。辞書に無い組と、候補の方に入っていた組は後ろに足される */
    private val engine = listOf("()", "[]", "{}", "<>", "（）", "〔〕", "［］", "〘〙", "〚〛", "｛｝", "〈〉", "《》", "«»", "‹›").map { 7 to it } + (4 to "Kacco")
    private val all = engine + kakko.filter { b -> engine.none { it.second == b } }.map { 7 to it }

    @Test fun everyPairIsShown() {
        val out = Brackets.orderSuggestions(kakko, all, emptyMap()).map { it.second }
        assertEquals(listOf("（）", "()", "「」", "『』", "【】"), out.take(5))
        assertTrue(out.containsAll(kakko))
        assertEquals("Kacco", out.last())
    }

    @Test fun oftenChosenComesFirst() {
        val out = Brackets.orderSuggestions(kakko, all, mapOf("『』" to 3, "【】" to 1)).map { it.second }
        assertEquals(listOf("『』", "【】", "（）", "()", "「」"), out.take(5))
    }

    /** 括弧でない提案は、今までどおり種類ごと・来た順で 12 個まで */
    @Test fun othersKeepOrderAndLimit() {
        val list = (1..15).map { (if (it % 2 == 0) 6 else 2) to "x$it" }
        val out = Brackets.orderSuggestions(emptyList(), list, emptyMap())
        assertEquals((list.filter { it.first == 2 } + list.filter { it.first == 6 }).take(12), out)
    }
}
