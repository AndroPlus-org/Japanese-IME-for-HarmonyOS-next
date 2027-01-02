package com.shunti.japaneseime

import java.util.Locale
import kotlin.math.abs
import kotlin.math.floor

/**
 * 打ったとおりに出すもの (URL・メールアドレス) と、式の答え (1+1= → 2)。フォークだけの機能。
 * PC 版 desktop/core/typed_forms.h と同じ決まり (変えるときは両方)
 */
object TypedForms {
    private val SCHEMES = setOf("http", "https", "ftp", "ftps", "sftp", "ssh", "git", "file", "ws", "wss", "rtsp", "smb")

    private fun alnum(c: Char) = c in '0'..'9' || c in 'a'..'z' || c in 'A'..'Z'

    /** 打ったキーの並びが URL かメールアドレスか。URL は 知っている頭 + "://" から、メールアドレスは @ の前後が英数字で、後ろに . があるとき */
    fun isAddress(keys: String): Boolean {
        if (keys.any { it <= ' ' || it >= '\u007F' }) return false
        val s = keys.indexOf("://")
        if (s >= 0) return keys.substring(0, s).lowercase(Locale.ROOT) in SCHEMES
        val at = keys.indexOf('@')
        if (at <= 0 || at + 1 >= keys.length || !alnum(keys[0]) || !alnum(keys[at - 1]) || !alnum(keys[at + 1])) return false
        if (keys.substring(0, at).any { !alnum(it) && it !in "._%+-" } || keys.substring(at + 1).any { !alnum(it) && it !in ".-" }) return false
        return '.' in keys.substring(at)
    }

    /** かなのキーボードで打った並びを、英数の記号に直す (。 → .、・ → /、ー → -、全角 → 半角) */
    fun plainKeys(keys: String): String = buildString {
        for (c in keys) append(when (c) { '。' -> '.'; '、' -> ','; '・' -> '/'; 'ー' -> '-'; in '！'..'～' -> c - 0xFEE0; else -> c })
    }

    /** 打ったアドレス。keys = 打ったキー (分からなければ空)、text = 入力中の文字。アドレスでなければ null */
    fun address(keys: String, text: String): String? = if (isAddress(text)) text else plainKeys(keys).takeIf { isAddress(it) }

    /** 式の答え。at = 式の始まりの位置 */
    class Answer(val text: String, val at: Int)

    /** 読みの終わりの「式 =」の答え。式でなければ null。四則とかっこだけ */
    fun calc(reading: String): Answer? {
        val s = buildString {
            for (c in reading) append(when (c) {
                '×', '✕' -> '*'
                '÷', '・' -> '/'
                'ー', '−' -> '-'
                '。' -> '.'
                in '！'..'～' -> c - 0xFEE0
                else -> c
            })
        }
        if (s.length < 4 || s.last() != '=') return null
        val end = s.length - 1
        var at = end
        while (at > 0 && s[at - 1] in "0123456789.+-*/()") at--
        while (at < end && s[at] in ".+*/)") at++   // 前の文の記号 (・ など) は式に入れない
        if (at > 0 && s[at] == '-') at++            // 文の中の ー は長音のことがある
        val p = Parser(s, at, end)
        val v = p.sum()
        if (!p.ok || p.i != end || p.ops == 0 || v.isNaN() || v.isInfinite() || abs(v) >= 1e15) return null
        val text = if (v == floor(v)) String.format(Locale.ROOT, "%.0f", if (v == 0.0) 0.0 else v)
        else {   // 割り切れないときは小数 10 桁まで。後ろの 0 は落とす
            var t = String.format(Locale.ROOT, "%.10f", v)
            if (t.length > 17) t = t.take(maxOf(t.indexOf('.') + 5, 17))   // 誤差の出る桁は見せない
            t = t.trimEnd('0').trimEnd('.')
            if (t == "-0" || t == "0") return null
            t
        }
        return Answer(text, at)
    }

    /** 入力中の文字が式の途中で、記号 sym がその続きか (記号の一覧から選んだ = や + で、式を確定しないため) */
    fun continuesCalc(text: String, sym: String): Boolean =
        text.isNotEmpty() && sym.length == 1 && sym[0] in "+-*/=()×÷＋－−＊／＝（）" && text.any { it in '0'..'9' || it in '０'..'９' } &&
            text.all { it in '0'..'9' || it in '０'..'９' || it in ".+-*/()×÷＋－−＊／（）．" }

    private class Parser(val s: String, var i: Int, val end: Int) {
        var ok = true
        var ops = 0
        private var depth = 0

        private fun number(): Double {
            val from = i
            while (i < end && (s[i] in '0'..'9' || s[i] == '.')) i++
            val t = s.substring(from, i)
            if (t.isEmpty() || t.count { it == '.' } > 1 || t.length > 15 || t.first() == '.' || t.last() == '.') { ok = false; return 0.0 }
            return t.toDouble()
        }

        private fun factor(): Double {
            if (i < end && s[i] == '-') { i++; return -plain() }
            return plain()
        }

        private fun plain(): Double {
            if (i >= end) { ok = false; return 0.0 }
            if (s[i] != '(') return number()
            if (++depth > 20) { ok = false; return 0.0 }
            i++
            val v = sum()
            if (i >= end || s[i] != ')') { ok = false; return 0.0 }
            i++
            depth--
            return v
        }

        private fun product(): Double {
            var v = factor()
            while (ok && i < end && (s[i] == '*' || s[i] == '/')) {
                val mul = s[i++] == '*'
                val w = factor()
                ops++
                if (!mul && w == 0.0) { ok = false; return 0.0 }
                v = if (mul) v * w else v / w
            }
            return v
        }

        fun sum(): Double {
            var v = product()
            while (ok && i < end && (s[i] == '+' || s[i] == '-')) {
                val add = s[i++] == '+'
                val w = product()
                ops++
                v = if (add) v + w else v - w
            }
            return v
        }
    }

    /** 日付・時刻の候補の形 (数字の並びを 0、曜日を 曜 に置き換えたもの)。よく選ぶ形を覚えるのに使う。2027/01/02 は 2027/1/2 と分けて 0/0/0* にする */
    fun dateShape(x: String): String {
        val out = x.replace(Regex("[0-9]+"), "0").replace(Regex("(?<=[(（])[日月火水木金土]"), "曜")
        if ("/0" in x) return "$out*"
        return if (out == "0") minOf(x.length, 9).toString() else out   // 数字だけ: 20261225 と 261225 を分ける
    }
}
