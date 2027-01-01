package com.shunti.japaneseime

import org.json.JSONObject
import java.io.File

/**
 * 文の流れの予測 (HarmonyOS 版 SentenceFlow と同じ。ユーザー 2026-10-13: 「お疲れ様です」を出したら「。」、続けて「本日の進捗報告です。」)。
 * 入力欄に出た文字を句読点・改行・送信で区切った節の並びとして覚え、節 -> 句読点・節 -> 次の節 の流れのうち 2 回以上あったものを、
 * 確定の後の帯に出す。端末の中 (filesDir/flow.json) だけに保存する。
 */
object SentenceFlow {
    private const val BOUNDARY = "。．！？!?、，\n"
    private const val MAX_CLAUSE = 40
    private const val MAX_KEYS = 10000   // 以前は 1500 (2026-10-24)
    private const val MIN_COUNT = 2
    private const val MAX_CONT = 24   // 続きとして覚える節の長さ

    private val table = HashMap<String, HashMap<String, Int>>()   // "P" + 節 -> 句読点、"N" + 節 -> 次の節
    private var buf = StringBuilder()
    private var prev = ""
    private var file: File? = null
    private var dirty = false

    @Synchronized
    fun init(context: android.content.Context) {
        if (file != null) return
        val f = File(context.filesDir, "flow.json")
        file = f
        if (f.exists()) runCatching {
            val o = JSONObject(f.readText())
            for (k in o.keys()) {
                val m = HashMap<String, Int>()
                val v = o.getJSONObject(k)
                for (x in v.keys()) m[x] = v.getInt(x)
                table[k] = m
            }
        }.onFailure { table.clear(); keepBroken(f) }
    }

    fun save() {
        if (!dirty) return
        val f = file ?: return
        val o = JSONObject()
        for ((k, m) in table) o.put(k, JSONObject().apply { for ((x, n) in m) put(x, n) })
        dirty = !writeAtomic(f, o.toString())   // 書けなければ次の機会にもう一度
    }

    fun clear() {
        table.clear()
        dirty = true
        save()
        reset()
    }

    /** 別の欄に移った・カーソルを動かした: 途中の節はつながらない */
    fun reset() {
        buf = StringBuilder()
        prev = ""
    }

    /** 送信・改行: 文が終わった (句読点は無い) */
    fun boundary() {
        close("")
        prev = ""
    }

    /** 確定した文字を消した。n は消した長さ (絵文字は 1 字でも 2 以上) */
    fun backspace(n: Int = 1) {
        if (buf.length >= n) buf.setLength(buf.length - n) else reset()
    }

    /** 入力欄に文字が出た (どの経路の確定でも) */
    fun feed(text: String) {
        for (ch in text) {
            if (ch in BOUNDARY) {
                close(if (ch == '\n') "" else ch.toString())
            } else {
                buf.append(ch)
                if (buf.length > MAX_CLAUSE * 2) buf = StringBuilder(buf.takeLast(MAX_CLAUSE * 2))
            }
        }
    }

    private fun close(punct: String) {
        val c = buf.toString().trim()
        buf = StringBuilder()
        if (c.isEmpty() || c.length > MAX_CLAUSE) {
            if (c.length > MAX_CLAUSE) prev = ""
            return
        }
        if (punct.isNotEmpty()) bump("P$c", punct)
        if (keepClauses && c.length in 2..MAX_CONT) bump("C$c", "")   // 節そのもの (途中まで打ったときの続きに。continuations)
        if (prev.isNotEmpty()) bump("N$prev", c)
        prev = c
        dirty = true
    }

    private fun bump(key: String, v: String) {
        val m = table.getOrPut(key) {
            if (table.size >= MAX_KEYS) table.minByOrNull { e -> e.value.values.sum() }?.key?.let { table.remove(it) }
            HashMap()
        }
        m[v] = (m[v] ?: 0) + 1
    }

    private fun top(key: String, n: Int): List<String> =
        table[key]?.entries?.filter { it.value >= MIN_COUNT }?.sortedByDescending { it.value }?.take(n)?.map { it.key } ?: emptyList()

    /** 何度も確定した文を覚えるか (設定「何度も打つ文を頭の読みから出す」。初めはオフ) */
    var keepSentences = false

    /** 確定した文を数える ("O" + 読み -> 文)。6〜40 字の文だけ、2000 文まで (PC 版 flow.cpp の note_sentence と同じ) */
    @Synchronized
    fun noteSentence(reading: String, text: String) {
        if (!keepSentences || reading.length !in SENTENCE_MIN..SENTENCE_MAX * 3 || text.length !in SENTENCE_MIN..SENTENCE_MAX) return
        if ((reading + text).any { it < ' ' } || reading.any { it in 'a'..'z' || it in 'A'..'Z' }) return   // ローマ字が残った打ち間違い
        val key = "O$reading"
        if (key !in table) {   // 上限に来たら、いちばん使っていない文を 1 つ捨てる
            val kept = table.entries.filter { it.key.startsWith("O") }
            if (kept.size >= MAX_SENTENCES) kept.minByOrNull { it.value.values.sum() }?.let { table.remove(it.key) }
        }
        bump(key, text)
        dirty = true
    }

    /** 読みが prefix で始まり、3 回以上確定した文のうち、いちばん多いもの。無ければ null。next = 続きのかな (空なら絞らない) */
    @Synchronized
    fun sentenceFor(prefix: String, next: String = ""): String? {
        if (!keepSentences || prefix.length < SENTENCE_HEAD) return null
        val key = "O$prefix"
        return table.entries.filter { it.key.length > key.length && it.key.startsWith(key) && (next.isEmpty() || it.key[key.length] in next) }
            .flatMap { it.value.entries }.filter { it.value >= SENTENCE_COUNT }.maxByOrNull { it.value }?.key
    }
    private const val SENTENCE_MIN = 6
    private const val SENTENCE_MAX = 40
    private const val SENTENCE_HEAD = 3
    private const val SENTENCE_COUNT = 3
    private const val MAX_SENTENCES = 2000

    /** 節そのものも覚えるか (設定「確定した後に続きを出す」がオフなら覚えない) */
    var keepClauses = true

    /** いまの節の、カーソルの前まで */
    @Synchronized
    fun current(): String = buf.toString().trimStart()

    /** 前に 2 回以上打った節のうち、いまの節で始まるものの残り: 「今」→「から帰る」 */
    fun continuations(n: Int = 3): List<String> {
        val cur = "C" + current()
        if (cur.length < 2) return emptyList()
        return table.entries.filter { it.key.length > cur.length && it.key.startsWith(cur) }
            .map { it.key.substring(cur.length) to it.value.values.sum() }
            .filter { it.second >= MIN_COUNT }.sortedByDescending { it.second }.take(n).map { it.first }
    }

    /** 確定の後の帯に出す続き (先頭ほど確か) */
    fun predict(): List<String> {
        val cur = buf.toString().trim()
        if (cur.isNotEmpty()) return top("P$cur", 2)
        if (prev.isEmpty()) return emptyList()
        return top("N$prev", 3).map { nx -> nx + (top("P$nx", 1).firstOrNull() ?: "") }
    }
}
