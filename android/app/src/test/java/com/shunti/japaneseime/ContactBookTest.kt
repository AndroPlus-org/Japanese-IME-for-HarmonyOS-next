package com.shunti.japaneseime

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class ContactBookTest {
    private val people = listOf(
        ContactBook.Person("山田 太郎", "山田", "太郎", "", "やまだ", "たろう", listOf("taro.y@example.com")),
        ContactBook.Person("佐藤花子", "佐藤", "花子", "", "", "", listOf("hanako@example.jp", "hana@example.com", "h3@example.com")),   // ふりがな無し
        ContactBook.Person("John Smith", "Smith", "John", "", "", "", listOf("john@example.org")),
        ContactBook.Person("自分名前", "自分", "名前", "", "じぶん", "なまえ", listOf("me@example.com"), me = true),
    )

    @Before fun fill() = ContactBook.set(people)
    @After fun empty() = ContactBook.set(emptyList())

    private fun s(r: String, vararg c: String) = ContactBook.suggest(r, c.toList()).map { it.second }

    @Test
    fun byReading() {
        assertEquals(listOf("山田太郎", "taro.y@example.com"), s("やまだ", "山田"))
        assertEquals(listOf("山田太郎", "taro.y@example.com"), s("やまだた", "山田田"))
        assertEquals(listOf("taro.y@example.com"), s("やまだたろう", "山田太郎"))   // もう 1 番目にある名前は出さない
        assertEquals(emptyList<String>(), s("やま", "山"))
        assertEquals(emptyList<String>(), s("や", "や"))
    }

    /** ふりがなが無くても、変換の候補に姓か名があれば出す。メールアドレスは 1 人 2 つまで */
    @Test
    fun byCandidate() {
        assertEquals(listOf("佐藤花子", "hanako@example.jp", "hana@example.com"), s("さとう", "佐藤", "砂糖"))
        assertEquals(emptyList<String>(), s("さとう", "砂糖"))
    }

    @Test
    fun mails() {
        assertEquals(mapOf("o.y@example.com" to "taro.y@example.com"), ContactBook.emailRest("宛先: tar"))
        assertEquals(mapOf("@example.jp" to "hanako@example.jp"), ContactBook.emailRest("hanako"))
        assertEquals(mapOf("example.com" to "me@example.com"), ContactBook.emailRest("me@"))
        assertEquals(mapOf("ro.y@example.com" to "taro.y@example.com"), ContactBook.emailRest("Ta"))   // 2 字から
        assertEquals(emptyMap<String, String>(), ContactBook.emailRest("t"))
        assertEquals(emptyMap<String, String>(), ContactBook.emailRest("xx@tar"))
        assertEquals(listOf("me@example.com"), ContactBook.mine())
    }

    /** ローマ字で打っている間は、読み (は) ではなく打ったキー (ha) でメールアドレスを探す */
    @Test
    fun mailsByKeys() {
        val other = listOf(1 to "直し")
        fun t(r: String, keys: String) = ContactBook.withContacts(r, listOf("葉"), keys, other).map { it.second }
        assertEquals(listOf("直し", "hanako@example.jp", "hana@example.com"), t("は", "ha"))
        assertEquals(listOf("hanako@example.jp", "hana@example.com", "直し"), t("はn", "han"))
        assertEquals(listOf("直し"), t("は", "h"))
        assertEquals(listOf("直し"), t("は", ""))
        assertEquals(listOf("直し"), t("は", "は"))   // フリック
    }

    @Test
    fun kana() {
        assertEquals("やまだたろう", ContactBook.kana("ﾔﾏﾀﾞ タロウ"))
        assertEquals("山田太郎", ContactBook.squeeze("山田　太郎"))
        assertTrue(ContactBook.hasMe)
    }
}
