package com.shunti.japaneseime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import java.io.File

/** 英語の予測と、英単語の後の空白 (EnglishWords) */
class EnglishWordsTest {
    private val conv = JSONObject(File("src/main/assets/hmos_tables.json").readText()).getJSONObject("ROMAJI_TABLE").let { t ->
        JapaneseConverter(t.keys().asSequence().associateWith { t.getString(it) })
    }

    @Before fun load() = EnglishWords.set("YouTube\nGitHub\nUpdate\ngood\nand\nmake\ntime\nkawaii\nDevelopment\nkeyboard\nkeyboards\niPhone\nAndroid\nnot\nMaker\r\n".toByteArray())

    private fun words(keys: String, top: String, afterWord: Boolean = false) =
        EnglishWords.suggest(keys, top, afterWord, conv).filter { it.words.isNotEmpty() }.map { it.at to it.words }

    @Test fun capitalStart() {
        assertEquals(listOf(1 to listOf("GitHub")), words("Git", "Git"))
        assertEquals(listOf(1 to listOf("今日はGitHub")), words("kyouhaGit", "今日はGit"))
        assertEquals(listOf(1 to listOf("KEYBOARD", "KEYBOARDS")), words("KEYB", "KEYB"))
        assertEquals(listOf(1 to listOf("Keyboard", "Keyboards")), words("Keyb", "Keyb"))
        assertEquals(emptyList<Any>(), words("Gi", "Gi"))
        assertEquals(emptyList<Any>(), words("Git", "義"))      // 1 位の終わりが、打った英字でない
    }

    @Test fun lowerCase() {
        assertEquals(listOf(0 to listOf("update", "Update")), words("update", "うp立て"))   // 一覧が Update でも、打ったとおりを先に
        assertEquals(listOf(1 to listOf("good", "Good")), words("good", "ごお"))
        assertEquals(listOf(3 to listOf("make"), 4 to listOf("Maker")), words("make", "負け"))
        assertEquals(listOf(3 to listOf("not", "Not")), words("not", "の"))
        assertEquals(listOf(3 to listOf("GitHub")), words("gith", "ぎ"))
        assertEquals(listOf(1 to listOf("Android")), words("andr", "あんd"))
        assertEquals(listOf(1 to listOf("time", "Time")), words("time", "血眼", afterWord = true))
        assertEquals(emptyList<Any>(), words("kawa", "川"))      // かなに読める語の続きは出さない
        assertEquals(emptyList<Any>(), words("keyboard", "け").filter { "keyboards" in it.second })
    }

    private fun commit(keys: String, text: String, live: String? = null) = EnglishWords.toCommit(keys, text, live, conv)

    @Test fun space() {
        assertEquals("Good", commit("Good", "Good"))
        assertEquals("Zzz", commit("Zzz", "Zzz"))                // 大文字から打てば、一覧に無い語でも
        assertEquals("", commit("kyouhaGood", "きょうはGood"))
        assertEquals("good", commit("good", "ごおd"))
        assertEquals("update", commit("update", "うpだて"))
        assertEquals("iPhone", commit("iphone", "いpほね"))
        assertEquals("Goods", commit("goods", "ごおds", "Goods"))   // 入力欄に見えている形のまま
        assertEquals("", commit("make", "まけ"))                  // かなに読めるつづりは、変換する
        assertEquals("", commit("kyou", "きょう", "今日"))
        assertEquals("", commit("kyoud", "きょうd", "今日d"))     // 一覧に無い
    }

    @Test fun capitalForms() {
        val s = listOf(4 to "update", 4 to "UPDATE", 7 to "☀", 4 to "iPhone", 4 to "happy birthday")
        assertEquals(listOf("update", "Update", "UPDATE", "☀", "iPhone", "happy birthday", "Happy birthday"), EnglishWords.withCapital(s).map { it.second })
        assertEquals(2, EnglishWords.withCapital(listOf(4 to "update", 4 to "Update")).size)
    }

    @Test fun realList() {
        val f = File("../../desktop/data/english_words.tsv")
        if (!f.exists()) return
        EnglishWords.set(f.readBytes())
        assertEquals("GitHub", EnglishWords.spelling("github"))
        assertEquals("", EnglishWords.spelling("githubx"))
        assertTrue("GitHub" in words("Git", "Git").single().second)
    }
}
