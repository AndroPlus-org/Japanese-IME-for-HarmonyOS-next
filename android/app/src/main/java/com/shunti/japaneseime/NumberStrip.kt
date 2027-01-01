package com.shunti.japaneseime

/**
 * 数字は打つとすぐ入力欄に入る。入れた後で、3 桁カンマ (12,345) や郵便番号の住所を帯に出し、押すと打った数字と入れ替える。
 * フォークだけの機能
 */
class NumberStrip {
    /** 入れ替える前の字と、帯に出している形 */
    var old = ""
        private set
    private var shown: List<String> = emptyList()

    fun clear() {
        old = ""
        shown = emptyList()
    }

    fun show(number: String, forms: List<String>): List<String> {
        old = number
        shown = forms
        return forms
    }

    /** いま帯に出ているのが、この数字の候補か */
    fun shows(strip: List<String>) = shown.isNotEmpty() && strip == shown

    companion object {
        const val LOOK = 24   // カーソルの左を見る長さ
        private val ZIP = Regex("""\d{3}-?\d{4}""")
        private fun digit(c: Char) = c in '0'..'9'

        /** カーソルの左の終わりにある、数字と - の並び。小数 (3.1415)・カンマつき (1,2345)・英字に続く番号 (A1234)・日付 (2027/0101) の一部なら空 */
        fun tail(left: String): String {
            var at = left.length
            while (at > 0 && (digit(left[at - 1]) || left[at - 1] == '-')) at--
            val s = left.substring(at)
            val before = left.getOrNull(at - 1)
            if (s.isEmpty() || !digit(s.last()) || s.length >= LOOK) return ""
            if (before != null && (before in ".,/:" || before in 'a'..'z' || before in 'A'..'Z')) return ""
            return s
        }

        /** 郵便番号の 7 桁。違えば空 */
        fun zip(s: String): String = if (ZIP.matches(s)) s.replace("-", "") else ""

        /** 帯に出す形。数字の書き換えの 1 つ目 (12,345) の後ろに住所、その後ろに残りの書き方 (1万2345) */
        fun forms(s: String, address: List<String>): List<String> {
            val n = NumberFormatter.predict(s)
            return (n.take(1) + address + n.drop(1)).distinct()
        }
    }
}
