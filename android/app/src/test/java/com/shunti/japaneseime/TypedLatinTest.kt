package com.shunti.japaneseime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File

/** 打った英字の候補 (TypedLatin) */
class TypedLatinTest {
    private val table = JSONObject(File("src/main/assets/hmos_tables.json").readText()).getJSONObject("ROMAJI_TABLE").let { t ->
        t.keys().asSequence().associateWith { t.getString(it) }
    }

    private fun keys(raw: String, kana: String, from: Int = 0, to: Int = kana.length) =
        TypedLatin.keys(raw, TypedLatin.simulate(raw, JapaneseConverter(table)), kana, from, to)

    @Test fun keysOfWholeReading() {
        assertEquals("ime", keys("ime", "いめ"))
        assertEquals("zoom", keys("zoom", "ぞおm"))
        assertEquals("", keys("ime", "いま"))              // 打ったとおりの読みでない
        assertEquals("", keys("ime-ji", "いめーじ"))        // 英字だけではない
        assertEquals("", keys("a", "あ"))
        assertEquals("", keys("kyouhaiitenkidesu", "きょうはいいてんきです"))
    }

    @Test fun keysOfClause() {
        assertEquals("ime", keys("nihongoimewotukau", "にほんごいめをつかう", 4, 6))
        assertEquals("api", keys("konoapi", "このあぴ", 2, 4))
        assertEquals("", keys("shaime", "しゃいめ", 1, 4))   // しゃ の途中
        assertEquals("", keys("shaime", "しゃいめ", 0, 1))
        assertEquals("ime", keys("shaime", "しゃいめ", 2, 4))
        assertEquals("itta", keys("ittaime", "いったいめ", 0, 3))
    }

    @Test fun forms() {
        assertEquals(listOf("IME", "ime"), TypedLatin.forms("ime", ""))
        assertEquals(listOf("API", "api"), TypedLatin.forms("api", "API"))
        assertEquals(listOf("OpenAI", "OPENAI", "openai"), TypedLatin.forms("openai", "OpenAI"))
        assertEquals(listOf("nihongoime"), TypedLatin.forms("nihongoime", ""))
    }

    private fun added(cands: List<String>, keys: String, word: String = "", tail: String = "") =
        cands.toMutableList().also { TypedLatin.add(it, keys, word, tail) }

    @Test fun places() {
        assertEquals(listOf("イメ", "位目", "いめ", "IME", "ime", "猪目"), added(listOf("イメ", "位目", "いめ", "猪目"), "ime"))
        assertEquals(listOf("猫", "ネコ", "ねこ", "NEKO", "neko"), added(listOf("猫", "ネコ", "ねこ"), "neko"))
        assertEquals(listOf("オペ内", "OpenAI", "OPENAI", "openai", "おぺない"), added(listOf("オペ内", "おぺない"), "openai", "OpenAI"))
        assertEquals(listOf("イメを", "いめを", "IMEを", "imeを"), added(listOf("イメを", "いめを"), "ime", tail = "を"))
        assertEquals(listOf("アピ", "API", "api"), added(listOf("アピ", "API"), "api", "API"))
    }

    /** 文の中では、カタカナになった語だけを英字にする */
    @Test fun inSentence() {
        fun path(vararg w: Pair<Int, String>) = w.joinToString("\u0001") { "${it.first}\u0001${it.second}" }
        fun pick(raw: String, kana: String, vararg p: String) = TypedLatin.inSentence(p.toList()) { a, b -> keys(raw, kana, a, b) }?.let { it.before + "|" + it.keys + "|" + it.after }
        assertEquals("日本語|ime|", pick("nihongoime", "にほんごいめ", path(4 to "日本語", 6 to "名"), path(4 to "日本語", 6 to "イメ")))
        assertEquals("日本語|ime|を使う", pick("nihongoimewotukau", "にほんごいめをつかう", path(4 to "日本語", 6 to "イメ", 7 to "を", 10 to "使う")))
        assertEquals(null, pick("nihongowotukau", "にほんごをつかう", path(4 to "日本語", 5 to "を", 8 to "使う")))
        assertEquals(null, pick("ime", "いめ", path(2 to "イメ")))                       // 読み全体の方で出ている
        assertEquals(null, pick("konpyuutawokau", "こんぴゅーたをかう", path(6 to "コンピュータ", 7 to "を", 9 to "買う")))   // 打ったキーが合わない
    }

    /** 1 度選ぶと 2 番目、2 度選ぶと 1 番目に出て、文の中の変換でも使う語になる */
    @Test fun learnedAfterChosen() {
        val f = File.createTempFile("learned", ".json").also { it.delete() }
        val l = Learning(f)
        val c = added(listOf("イメ", "位目", "いめ", "猪目"), "ime")
        l.recordChoice("いめ", "IME", "")
        assertEquals("IME", l.applyLearnedOrder("いめ", c)[1])
        l.recordChoice("いめ", "IME", "")
        assertEquals("IME", l.applyLearnedOrder("いめ", c)[0])
        assertEquals(listOf("いめ" to "IME"), l.strongForms().map { it.reading to it.surface })
        f.delete()
    }

    /** 文節で「IMEを」を選んでも、助詞を除いた語として覚える */
    @Test fun learnedFromClause() {
        val f = File.createTempFile("learned", ".json").also { it.delete() }
        val l = Learning(f)
        repeat(2) { l.recordChoice("いめを", "IMEを", "日本語") }
        assertEquals(listOf("いめ" to "IME"), l.strongForms().map { it.reading to it.surface })
        f.delete()
    }
}
