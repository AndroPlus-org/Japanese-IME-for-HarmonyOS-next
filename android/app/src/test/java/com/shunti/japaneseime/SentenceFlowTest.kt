package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test

class SentenceFlowTest {
    @Test
    fun backspaceRemovesWholeEmoji() {
        SentenceFlow.reset()
        repeat(2) {
            SentenceFlow.feed("お疲れ様😊")
            SentenceFlow.backspace("😊".length)   // 1 回の ⌫ で消える絵文字の長さは 2
            SentenceFlow.feed("。")
        }
        SentenceFlow.feed("お疲れ様")
        assertEquals(listOf("。"), SentenceFlow.predict())
        SentenceFlow.backspace(100)   // 覚えている分より多く消したら、前の節とのつながりも忘れる
        assertEquals(emptyList<String>(), SentenceFlow.predict())
    }

    @Test
    fun sentences() {
        val reading = "ほんじつのぎじろくをおくります"
        val text = "本日の議事録を送ります"
        repeat(4) { SentenceFlow.noteSentence(reading, text) }
        SentenceFlow.keepSentences = true
        assertEquals(null, SentenceFlow.sentenceFor("ほんじつの"))   // オフの間は覚えない
        repeat(2) { SentenceFlow.noteSentence(reading, text) }
        assertEquals(null, SentenceFlow.sentenceFor("ほんじつの"))
        SentenceFlow.noteSentence(reading, text)
        assertEquals(text, SentenceFlow.sentenceFor("ほんじつの"))
        assertEquals(text, SentenceFlow.sentenceFor("ほんじつの", "がぎぐげご"))
        assertEquals(null, SentenceFlow.sentenceFor("ほんじつの", "さしすせそ"))
        assertEquals(null, SentenceFlow.sentenceFor("ほん"))   // 3 字から
        assertEquals(null, SentenceFlow.sentenceFor(reading))
        repeat(3) { SentenceFlow.noteSentence("みじかい", "短い") }
        assertEquals(null, SentenceFlow.sentenceFor("みじか"))
        for (i in 0 until 2100) SentenceFlow.noteSentence("てすとのぶん$i", "試験の文章です$i")
        assertEquals(text, SentenceFlow.sentenceFor("ほんじつの"))   // 上限を超えても、よく使う文は残る
        SentenceFlow.clear()
        assertEquals(null, SentenceFlow.sentenceFor("ほんじつの"))
        SentenceFlow.keepSentences = false
    }
}
