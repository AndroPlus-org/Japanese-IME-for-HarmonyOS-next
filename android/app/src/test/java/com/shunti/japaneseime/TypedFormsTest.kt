package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TypedFormsTest {
    @Test
    fun addresses() {
        for (s in listOf("https://example.com/a?b=1", "taro.yamada@example.com", "a-b@example.co.jp")) assertEquals(s, TypedForms.address(s, "x"))
        assertEquals("http://example.com", TypedForms.address("http：・・example。com", "ｈっtp"))   // かなのキーの記号
        assertEquals("taro@example.com", TypedForms.address("", "taro@example.com"))
        for (s in listOf("sakura", "a@b", "http", "あ@example.com", "abc://x", "3/4")) assertFalse(s, TypedForms.isAddress(s))
    }

    @Test
    fun calc() {
        for ((q, a) in listOf("1+1=" to "2", "1＋1＝" to "2", "2+3*4=" to "14", "(2+3)×4=" to "20", "10÷4=" to "2.5", "1/3=" to "0.3333333333", "3ー5=" to "-2"))
            assertEquals(q, a, TypedForms.calc(q)?.text)
        for (q in listOf("5=", "1/0=", "1+=", "=", "1+1", "ごうけい=")) assertNull(q, TypedForms.calc(q))
        val mid = TypedForms.calc("ごうけいは100+200=")!!
        assertEquals("300", mid.text)
        assertEquals(5, mid.at)
    }

    @Test
    fun calcSymbols() {
        assertTrue(TypedForms.continuesCalc("1+1", "="))
        assertTrue(TypedForms.continuesCalc("12", "×"))
        assertFalse(TypedForms.continuesCalc("12がつ", "="))
        assertFalse(TypedForms.continuesCalc("", "("))
        assertFalse(TypedForms.continuesCalc("12", "！"))
    }

    @Test
    fun shapes() {
        assertEquals("0/0(曜)", TypedForms.dateShape("12/25(金)"))
        assertEquals("0年0月0日", TypedForms.dateShape("2026年12月25日"))
        assertEquals("8", TypedForms.dateShape("20261225"))
        assertEquals("0/0/0", TypedForms.dateShape("2027/1/2"))
        assertEquals("0/0/0*", TypedForms.dateShape("2027/01/02"))
        assertEquals("0/0/0*", TypedForms.dateShape("2027/12/05"))
    }
}
