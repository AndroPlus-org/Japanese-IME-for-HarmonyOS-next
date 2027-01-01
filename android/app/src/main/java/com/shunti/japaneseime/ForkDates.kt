package com.shunti.japaneseime

import java.util.Calendar
import kotlin.math.abs

/**
 * 日付・時刻の候補に、このフォークの版だけの分を足したもの。DateTimePredictor は HarmonyOS 版と同じ中身を保つので、ここで包む。
 * 足すもの: おととし・さらいげつ・せんせんしゅう など、12:30 → 12時30分、12/25 → 12月25日。
 * 年の無い日付は、今日にいちばん近い年にする。PC 版 desktop/core/datetime.cpp と同じ決まり
 */
object ForkDates {
    const val SHAPE_KEY = "\u0001"   // 提案を選んだ回数の表で、日付の形を数える分の頭

    private val YEARS = mapOf("おととし" to -2, "いっさくねん" to -2)
    private val MONTHS = mapOf("さらいげつ" to 2, "せんせんげつ" to -2)
    private val WEEKS = mapOf("さらいしゅう" to 2, "せんせんしゅう" to -2)
    private val CLOCK = Regex("([0-9]{1,2}):([0-9]{2})")
    private val SLASH = Regex("([0-9]{1,2})/([0-9]{1,2})")

    private fun day(y: Int, m: Int, d: Int): Calendar = Calendar.getInstance().apply { clear(); set(y, m - 1, d) }
    private fun exists(y: Int, m: Int, d: Int) = m in 1..12 && d in 1..day(y, m, 1).getActualMaximum(Calendar.DAY_OF_MONTH)

    /** 年の無い日付の年: 今日に近い順 (同じ近さなら先の方)。無い日付なら空 */
    fun nearestYears(now: Calendar, m: Int, d: Int): List<Int> {
        val y = now.get(Calendar.YEAR)
        val today = day(y, now.get(Calendar.MONTH) + 1, now.get(Calendar.DAY_OF_MONTH)).timeInMillis
        return listOf(y, y + 1, y - 1).filter { exists(it, m, d) }.sortedBy { abs(day(it, m, d).timeInMillis - today) }
    }

    fun predict(reading: String, now: Calendar): List<String> {
        val y = now.get(Calendar.YEAR)
        YEARS[reading]?.let { off -> return DateTimePredictor.yearForms(y + off) }
        MONTHS[reading]?.let { off ->
            val t = day(y, now.get(Calendar.MONTH) + 1 + off, 1)
            return listOf("${t.get(Calendar.YEAR)}年${t.get(Calendar.MONTH) + 1}月", "${t.get(Calendar.MONTH) + 1}月")
        }
        val monday = now.get(Calendar.DAY_OF_MONTH) - (now.get(Calendar.DAY_OF_WEEK) + 5) % 7
        val m0 = now.get(Calendar.MONTH) + 1
        WEEKS[reading]?.let { return DateTimePredictor.weekRangeForms(day(y, m0, monday + it * 7)) }
        if (reading.startsWith("せんせんしゅう")) {
            val w = DateTimePredictor.weekdayOf(reading.removePrefix("せんせんしゅう").removePrefix("の"))
            if (w >= 0) return DateTimePredictor.dateForms(day(y, m0, monday + (w + 6) % 7 - 14))
        }
        val half = reading.map { if (it in '！'..'～') it - 0xFEE0 else it }.joinToString("")
        CLOCK.matchEntire(half)?.let { return clockForms(it.groupValues[1].toInt(), it.groupValues[2].toInt()) }
        SLASH.matchEntire(half)?.let {
            val (m, d) = it.destructured
            val year = nearestYears(now, m.toInt(), d.toInt()).firstOrNull() ?: return emptyList()
            return DateTimePredictor.dateForms(day(year, m.toInt(), d.toInt()))
        }
        DateTimePredictor.parseMonthDay(reading)?.takeIf { it.year == null }?.let { md ->
            val years = nearestYears(now, md.month, md.day)
            if (years.isEmpty()) return emptyList()
            // その次に近い年の曜日も (12月25日(土) の後ろに)
            return DateTimePredictor.dateDowForms(years[0], md.month, md.day) +
                (years.getOrNull(1)?.let { o -> DateTimePredictor.dateDowForms(o, md.month, md.day).filter { '年' in it } } ?: emptyList())
        }
        return DateTimePredictor.predict(reading, now)
    }

    private fun clockForms(h: Int, m: Int): List<String> {
        if (h > 24 || m > 59 || h == 24 && m > 0) return emptyList()
        val mm = if (m == 0) "" else "${m}分"
        return listOfNotNull("${h}時$mm", if (h < 24) "${if (h < 12) "午前" else "午後"}${h % 12}時$mm" else null, if (m == 30) "${h}時半" else null)
    }

    /** 日付だけの読みか (12がつ25にち・2026ねん12がつ25にち・れいわ8ねん)。1 つの文節にまとめるのに使う */
    fun isDateReading(reading: String): Boolean {
        if (DateTimePredictor.parseMonthDay(reading) != null) return true
        if (!reading.endsWith("ねん")) return false
        val body = reading.dropLast(2)
        val era = listOf("れいわ", "へいせい", "しょうわ").firstOrNull { body.startsWith(it) } ?: return false
        return body.removePrefix(era).let { it == "がん" || DateTimePredictor.parseNumber(it) in 1..99 }
    }

    /**
     * 月と日で分かれた文節を 1 つにまとめる (12がつ|25にちに → 12がつ25にちに)。segs = 読み、surfs = 表記、tails = 終わりの付属語の読み。
     * まとめたら true
     */
    fun merge(segs: MutableList<String>, surfs: MutableList<String>, tails: MutableList<String>): Boolean {
        var any = false
        var i = 0
        while (i + 1 < segs.size) {
            var reading = segs[i]
            var surface = surfs[i]
            for (j in i + 1..minOf(i + 3, segs.size - 1)) {
                // 文節の読みのうち、日付になるいちばん長い頭。残りは同じかなで終わる付属語
                val k = (segs[j].length downTo 1).firstOrNull { isDateReading(reading + segs[j].take(it)) }
                reading += segs[j]
                surface += surfs[j]
                val rest = if (k == null) continue else segs[j].drop(k)
                if (surfs[j].length <= rest.length || !surfs[j].endsWith(rest)) continue
                segs[i] = reading
                surfs[i] = surface
                tails[i] = rest
                for (n in j downTo i + 1) { segs.removeAt(n); surfs.removeAt(n); tails.removeAt(n) }
                any = true
                break
            }
            i++
        }
        return any
    }
}
