package com.shunti.japaneseime

import android.content.res.AssetManager

/**
 * 英単語の一覧 (assets/english_words.tsv。1 行に 1 語、よく使う順) を使う、英語の予測と空白。フォークだけの機能。
 * 一覧も決まりも PC 版 desktop/core/english_words.h・Composer::add_english と同じ
 */
object EnglishWords {
    /** 設定: 英単語の続きを予測する */
    var Settings.englishPredict: Boolean
        get() = prefs.getBoolean("englishPredict", true)
        set(v) = prefs.edit().putBoolean("englishPredict", v).apply()

    /** 設定: 英単語の後の空白キーで、半角の空白を入れる */
    var Settings.englishSpace: Boolean
        get() = prefs.getBoolean("englishSpace", true)
        set(v) = prefs.edit().putBoolean("englishSpace", v).apply()

    private const val MIN_KEYS = 3
    private const val MIN_WEAK = 4     // ローマ字としても読めるつづりは、この字数から
    private const val TOP_WEAK = 3000  // そのとき見る行数 (よく使う語だけ)

    private var data = ByteArray(0)   // 一覧の中身をそのまま (94KB)。表は組み立てず、頭から探す

    @Synchronized
    fun load(am: AssetManager) {
        if (data.isEmpty()) runCatching { set(am.open("english_words.tsv").use { it.readBytes() }) }
    }

    internal fun set(bytes: ByteArray) { data = bytes }

    fun lower(c: Char) = if (c in 'A'..'Z') c + 32 else c
    fun lower(s: String) = String(CharArray(s.length) { lower(s[it]) })
    fun latin(c: Char) = c in 'a'..'z' || c in 'A'..'Z'
    private fun alnum(c: Char) = latin(c) || c in '0'..'9'
    fun isWord(s: String) = s.isNotEmpty() && latin(s[0]) && s.all { alnum(it) }
    fun capital(s: String) = s.replaceFirstChar { if (it in 'a'..'z') it - 32 else it }
    private fun camel(w: String) = w.drop(1).any { it in 'A'..'Z' } && w.any { it in 'a'..'z' }

    /** 行を頭から順に、つづりが key (小文字) で始まる語だけ渡す。use が false を返したら終わり */
    private inline fun scan(key: String, lines: Int, use: (String) -> Boolean) {
        var p = 0
        var line = 0
        while (p < data.size && line < lines) {
            var e = p
            while (e < data.size && data[e] != '\n'.code.toByte()) e++
            var n = e - p
            if (n > 0 && data[e - 1] == '\r'.code.toByte()) n--
            if (n >= key.length) {
                var i = 0
                while (i < key.length && lower(data[p + i].toInt().toChar()) == key[i]) i++
                if (i == key.length && !use(String(data, p, n, Charsets.US_ASCII))) return
            }
            p = e + 1
            line++
        }
    }

    /** 一覧にある語なら、その書き方 (github → GitHub)。無ければ空。lines = 上から見る行数 */
    fun spelling(key: String, lines: Int = Int.MAX_VALUE): String {
        if (key.isNotEmpty()) scan(key, lines) { if (it.length == key.length) return it else true }
        return ""
    }

    /** 小文字で打った語の書き方。大文字が途中にある語 (GitHub・iPhone) は一覧のとおり、ほかは打ったまま (Update の行でも update) */
    private fun asTyped(keys: String, listed: String) = if (camel(listed)) listed else keys

    /** 打ったキーを頭からローマ字として読んで、かなにならない英字が出なければ、終わりの打ちかけ。出たら null */
    private fun romajiRest(keys: String, conv: JapaneseConverter): String? {
        conv.reset()
        for (c in keys) if (conv.processKey(c.toString()).committed.any { alnum(it) }) return null
        return conv.pending()
    }

    /** 全部かなに読めるか (kawaii・time) */
    fun readsAsKana(keys: String, conv: JapaneseConverter) = romajiRest(keys, conv).let { it == "" || it == "n" }

    /** かなにならない英字が途中に残るか (update・apple)。終わりの打ちかけ (takes) は数えない */
    fun notRomaji(keys: String, conv: JapaneseConverter) = romajiRest(keys, conv) == null

    /** 打った大文字に合わせる (Dev → Development、DEV → DEVELOPMENT)。大文字の混ざる語 (GitHub) はそのまま */
    fun matchCase(word: String, typed: String): String = when {
        word.any { it in 'A'..'Z' } || typed.length < 2 || typed[0] !in 'A'..'Z' -> word
        typed.none { it in 'a'..'z' } -> word.uppercase(java.util.Locale.ROOT)
        else -> capital(word)
    }

    /** typed で始まる続きの語を max 個まで。weak = ローマ字の打ちかけかもしれない (よく使う語だけ) */
    private fun find(typed: String, max: Int, weak: Boolean, conv: JapaneseConverter): List<String> {
        val key = lower(typed)
        val small = typed.none { it in 'A'..'Z' }
        val out = ArrayList<String>()
        scan(key, if (weak) TOP_WEAK else Int.MAX_VALUE) { w ->
            val k = lower(w)
            val skip = k.length <= key.length || k == key + "s" ||   // 1 字足すだけの複数形は、打つ方が早い
                small && !camel(w) && readsAsKana(k, conv) ||      // かなに読める語 (kawaii) は日本語
                out.any { lower(it) == k }
            if (!skip) out.add(matchCase(w, typed))
            out.size < max
        }
        return out
    }

    /** 候補に足す語と、その位置 */
    class Add(val at: Int, val words: List<String>)

    /**
     * 打っている英単語の候補。keys = 打ったキーの全部、top = 今の 1 位、afterWord = 前が英単語と空白 (good の後の time)
     *   - 大文字から打った所 (Git・今日はGit): 3 字から、1 位のすぐ後ろに、続きの語を 2 つまで
     *   - 小文字だけで、ローマ字として読めない (andr): 同じ。打ち終わった語 (update) は 1 位に
     *   - 日本語の打ちかけとも読める (gith): 4 字から、よく使う語を 4 番目に 1 つ。打ち終わった語 (good) は 2 番目に
     *   - 全部かなに読める (make): よく使う語だけ、4 番目に
     */
    fun suggest(keys: String, top: String, afterWord: Boolean, conv: JapaneseConverter): List<Add> {
        if (data.isEmpty() || keys.length < 2) return emptyList()
        val from = keys.indices.firstOrNull { i -> keys[i] in 'A'..'Z' && (i until keys.length).all { alnum(keys[it]) } } ?: -1
        if (from >= 0) {
            val typed = keys.substring(from)
            if (typed.length < MIN_KEYS || !top.endsWith(typed, ignoreCase = true)) return emptyList()
            val before = top.dropLast(typed.length)
            return listOf(Add(1, find(typed, 2, false, conv).map { before + it }))
        }
        if (!isWord(keys) || keys.any { it in '0'..'9' }) return emptyList()
        val out = ArrayList<Add>()
        val sure = top == keys || notRomaji(keys, conv)
        val whole = spelling(keys)
        if (whole.isNotEmpty() && (keys.length >= MIN_KEYS || afterWord)) {
            val word = asTyped(keys, whole)
            val both = listOf(word, capital(word)).distinct()
            if (sure || afterWord) out.add(Add(if (sure && halfKana(top)) 0 else 1, both))   // うp立て → update
            else if (readsAsKana(keys, conv)) {
                if (keys.length >= MIN_WEAK && whole == keys && spelling(keys, TOP_WEAK).isNotEmpty()) out.add(Add(3, listOf(keys)))
            } else out.add(Add(if (keys.length >= MIN_WEAK) 1 else 3, both))   // 3 字は「のt…」の打ちかけかもしれない
        }
        if (sure && keys.length >= MIN_KEYS) out.add(Add(if (out.isEmpty()) 1 else 2, find(keys, 2, false, conv)))
        else if (!sure && keys.length >= MIN_WEAK) out.add(Add(if (out.any { it.at == 3 }) 4 else 3, find(keys, 1, true, conv)))
        return out
    }

    /** かなや漢字に、英字の小文字が混ざった形 (うp立て) か */
    private fun halfKana(s: String) = s.any { it in 'a'..'z' } && s.any { it >= '\u3000' }

    /**
     * 空白キーで、変換せずに英単語として確定してよいなら、その語。違えば空。
     * keys = 打ったキーの全部、text = 入力中の字、live = ライブ変換で入力欄に見えている形 (無ければ null)
     */
    fun toCommit(keys: String, text: String, live: String?, conv: JapaneseConverter): String {
        if (!isWord(keys)) return ""
        val shown = live?.takeIf { it.equals(keys, ignoreCase = true) }   // 見えている形 (iPhone) のまま
        if (keys[0] in 'A'..'Z') return if (text == keys) shown ?: keys else ""   // 大文字から打つと、英字のまま入っている
        if (keys.length < 2 || readsAsKana(keys, conv)) return ""
        return shown ?: spelling(keys).let { if (it.isEmpty()) "" else asTyped(keys, it) }
    }

    /** カタカナの語の英語 (種類 4: update) の後ろに、先頭だけ大文字の形 (Update) を足す */
    fun withCapital(sugg: List<Pair<Int, String>>): List<Pair<Int, String>> {
        val out = ArrayList<Pair<Int, String>>()
        for (s in sugg) {
            out.add(s)
            if (s.first != 4 || s.second.any { it !in 'a'..'z' && it != ' ' }) continue
            val x = capital(s.second)
            if (sugg.none { it.second == x }) out.add(4 to x)
        }
        return out
    }
}
