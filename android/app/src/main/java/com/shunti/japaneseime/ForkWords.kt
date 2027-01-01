package com.shunti.japaneseime

/**
 * 予測の語の選び方と、英字の読みで登録した語。フォークだけの機能。
 * PC 版 desktop/core/composer_fork.inc と同じ決まり (変えるときは両方)
 */
object ForkWords {
    private fun isKana(c: Char) = c in 'ぁ'..'ゖ' || c in 'ァ'..'ヺ' || c == 'ー' || c == 'ゝ' || c == 'ゞ' || c == 'ヽ' || c == 'ヾ'

    /**
     * 同じ語の書き方違いか: かな・カタカナ・送り仮名・かなに開くかどうかだけが違い、読みが同じもの (ごめんなさい と 御免なさい)。
     * 慎重 と 身長 は別の語。sameReading = a と b の両方を書ける読みがあるか、hasWord = (読み, 表記) が辞書にあるか
     */
    fun same(a: String, b: String, sameReading: (String, String) -> Boolean, hasWord: (String, String) -> Boolean): Boolean {
        if (UserDict.toHiragana(a) == UserDict.toHiragana(b)) return true
        val ka = a.filterNot { isKana(it) }
        val kb = b.filterNot { isKana(it) }
        val (few, many) = if (ka.length <= kb.length) ka to kb else kb to ka
        var n = 0
        for (c in many) if (n < few.length && c == few[n]) n++
        if (n < few.length) return false
        if (few.isEmpty()) {   // かなの語と漢字の語 (さいきん・最近) は、短いうちは両方出す
            val r = UserDict.toHiragana(if (ka.isEmpty()) a else b)
            return r.length >= 6 && hasWord(r, if (ka.isEmpty()) b else a)
        }
        return sameReading(a, b)
    }

    /** words から、前に出た語の書き方違いを除いて max 個まで */
    fun distinct(words: List<String>, max: Int, same: (String, String) -> Boolean): List<String> {
        val out = ArrayList<String>()
        for (w in words) if (out.size < max && out.none { it == w || same(it, w) }) out.add(w)
        return out
    }

    private val PARTICLES = listOf("wo" to "を", "ga" to "が", "ha" to "は", "ni" to "に", "no" to "の", "to" to "と", "de" to "で", "mo" to "も",
        "ya" to "や", "he" to "へ", "kara" to "から", "made" to "まで", "desu" to "です", "da" to "だ", "na" to "な")

    /**
     * 英字の読みで登録した語 (addr → 住所) を文の途中でも引けるように、ローマ字でかなになった形 (あっdr) でも網に入れる。
     * 後ろの助詞とつながって形の変わるもの (mtgga → mtっが) は、助詞ごと入れる。全部かなになる綴り (sakura) は、ふつうの日本語と
     * ぶつかるので入れない
     */
    fun latinForms(entries: List<UserDict.Entry>, conv: () -> JapaneseConverter): List<UserDict.Form> {
        val out = ArrayList<UserDict.Form>()
        fun kana(s: String) = TypedLatin.simulate(s, conv()).kana
        fun add(r: String, w: String) = out.add(UserDict.Form(r, w, "ねこ", "猫", bonus = LATIN_BONUS))
        for (e in entries) {
            val r = TypedForms.plainKeys(e.reading)
            if (r.length < 2 || e.pos == "abbrev" || e.pos == "kaomoji" || r.any { it !in 'a'..'z' }) continue
            val k = kana(r)
            if (k.none { it in 'a'..'z' }) continue
            add(k, e.word)
            for ((p, pk) in PARTICLES) kana(r + p).let { if (it != k + pk) add(it, e.word + pk) }
        }
        return out
    }
    private const val LATIN_BONUS = 6000   // 打ったままの英字 (addrを) より上に

    /**
     * 打ち間違いを直した形 (ありがとうござい) が途中の語なら、その続き (ありがとうございます) を 2 つまで。
     * fixed = 直した文、head = その中の直していない前の方、complete = 読みの続く語、phrases = 決まり文句 (読み, 表記)
     */
    fun typoCompletions(fixed: String, head: String, readingOf: (String) -> String, complete: (String) -> List<String>,
                        phrases: List<Pair<String, String>>, same: (String, String, String) -> Boolean): List<String> {
        val word = fixed.removePrefix(head)
        if (word.isEmpty()) return emptyList()
        val r = if (word.all { isKana(it) }) UserDict.toHiragana(word) else readingOf(word)
        if (r.length < 3) return emptyList()
        // 直した形で始まる語だけ。読みだけが同じ別の語は、直しの上に当て推量を重ねることになる
        val more = (if (r.length >= 4) phrases.filter { it.first.length > r.length && it.first.startsWith(r) }.map { it.second } else emptyList()) +
            complete(r).filter { it.startsWith(word) }
        return distinct(more, 2) { a, b -> same(r, a, b) }.map { head + it }
    }
}
