package com.shunti.japaneseime

/**
 * ローマ字で打ったキーを、英字のまま候補に出す (いめ → IME・ime)。辞書に無い略語や、かなに読めてしまう英単語も、ここから選べる。
 * 選ぶと、ほかの候補と同じように覚える
 */
object TypedLatin {
    /** キーの並びをかなにした読みと、読みの字ごとの「その字までのキーの数」 */
    class Sim(val kana: String, val ends: List<Int>)

    /** flush = false なら、まだかなに決まらない終わりのローマ字は conv に残す */
    fun simulate(raw: CharSequence, conv: JapaneseConverter, flush: Boolean = true): Sim {
        val sim = StringBuilder()
        val ends = ArrayList<Int>()
        var k = 0
        for (ch in raw) {
            val lk = ch.lowercaseChar()
            if (lk in 'a'..'z' || lk == '-' || lk == '\'') {
                k++
                val r = conv.processKey(ch.toString())
                val end = if (conv.pending().isEmpty()) k else k - 1
                for (c in r.committed) { sim.append(c); ends.add(end) }
            } else {
                for (c in conv.flushPending()) { sim.append(c); ends.add(k) }
                k++
                sim.append(ch); ends.add(k)
            }
        }
        if (flush) for (c in conv.flushPending()) { sim.append(c); ends.add(k) }
        return Sim(sim.toString(), ends)
    }

    /** 読み kana の from 字目から to 字目の前までを打った英字。打ったとおりの読みでない・キーの途中で切れる・英字 2〜12 字でないなら空 */
    fun keys(raw: String, sim: Sim, kana: String, from: Int, to: Int): String {
        if (sim.kana != kana || from < 0 || from >= to || to > kana.length) return ""
        val ks = if (from == 0) 0 else sim.ends[from - 1]
        val ke = sim.ends[to - 1]
        if (from > 0 && sim.ends[from] == ks || to < kana.length && sim.ends[to] == ke) return ""   // しゃ の途中
        return raw.substring(ks, ke).takeIf { it.length in 2..MAX && it.all { c -> c in 'a'..'z' || c in 'A'..'Z' } } ?: ""
    }

    /** 出す書き方: 辞書の書き方 (OpenAI)、全部大文字 (長い綴りでは出さない)、打ったまま。word = 辞書の書き方 (無ければ空) */
    fun forms(keys: String, word: String): List<String> =
        if (keys.isEmpty()) emptyList() else listOfNotNull(word.ifEmpty { null }, keys.uppercase().takeIf { keys.length <= MAX_UPPER }, keys).distinct()

    /**
     * 候補に入れる。1 位がカタカナだけ (イメ・アピ) なら、当てはまる日本語が弱いので 4 番目から。大文字が途中にある辞書の語 (OpenAI) は、
     * 日本語の読みとぶつからないので 2 番目から (PC 版と同じ)。ほかは後ろに。tail = 後ろに付ける付属語 (を・の)
     */
    fun add(cands: MutableList<String>, keys: String, word: String, tail: String = "") {
        val top = cands.firstOrNull()?.removeSuffix(tail) ?: return
        var at = when {
            word.drop(1).any { it in 'A'..'Z' } && word.any { it in 'a'..'z' } -> 1
            top.isNotEmpty() && top.all { it in 'ァ'..'ヺ' || it == 'ー' } -> 3
            else -> cands.size
        }.coerceAtMost(cands.size)
        for (f in forms(keys, word)) if (f + tail !in cands) cands.add(at++, f + tail)
    }

    private const val MAX = 12
    private const val MAX_UPPER = 6
}
