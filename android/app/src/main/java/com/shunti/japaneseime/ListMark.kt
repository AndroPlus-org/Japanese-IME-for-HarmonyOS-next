package com.shunti.japaneseime

/**
 * 「・」で始まる行で改行したら、次の行も「・」で始める。「・」だけの行で改行したら、その「・」を消して終わる。フォークだけの機能。
 * PC 版 desktop/core/list_mark.h と同じ決まり (変えるときは両方)。改行の前と後の字を見比べて決める
 */
object ListMark {
    const val MARK = "・"
    const val LOOK = 1000     // 行の頭を探す長さ
    const val TRIES = 5       // 改行が入ったかを見る回数と、その間隔
    const val WAIT_MS = 50L

    /** 設定: 「・」の行を改行で続ける */
    var Settings.listMark: Boolean
        get() = prefs.getBoolean("listMark", true)
        set(v) = prefs.edit().putBoolean("listMark", v).apply()

    private fun newline(c: Char) = c == '\n' || c == '\r' || c == '\u000B' || c == '\u2028' || c == '\u2029'

    /** left = カーソルの左の字。カーソルのある行が「・」で始まっていれば、行の頭からカーソルまで。違えば空。whole = left が文の頭から全部ある */
    fun line(left: String, whole: Boolean): String {
        val at = left.indexOfLast { newline(it) } + 1
        return if (at == 0 && !whole || !left.startsWith(MARK, at)) "" else left.substring(at)
    }

    /** 改行の後にすること: null = まだ改行が見えない、0 = 「・」を入れる、1 以上 = その字数を消す (「・」だけの行と改行) */
    fun after(before: String, left: String): Int? {
        var end = left.length
        while (end > 0 && left.length - end < 2 && newline(left[end - 1])) end--   // \r\n は 2 字
        val body = left.substring(0, end)
        if (end == left.length || before.isEmpty() || !body.endsWith(before)) return null
        if (end > before.length && !newline(body[end - before.length - 1])) return null
        return if (before.drop(1).all { it == ' ' || it == '　' }) before.length + left.length - end else 0
    }
}
