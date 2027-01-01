package com.shunti.japaneseime

/**
 * 隣のキーの押し間違いを、押した位置と文から直す (してかた → してから)。
 *
 * キーの境目の近くを押したときだけ、隣のキーを控えておく。変換のとき、隣のキーだったことにした読みも変換して、文としてはっきり自然なら
 * そちらを 1 位にする。隣のキーの中心から遠いほど、はっきり良くないと選ばない。位置は入力中だけ覚え、保存も学習もしない
 */
object TouchFix {
    /** 打ったキーの at 番目は、ch だったかもしれない。cost = 押した位置が、打ったキーより ch からどれだけ外れているか (0 = 同じくらい) */
    class Alt(val at: Int, val ch: Char, val cost: Float)

    /** キーの中心から、キーの幅・高さを 1 として横に dx・縦に dy ずれた所を押したときの外れ具合 (指のずれを正規分布とみたもの) */
    fun off(dx: Float, dy: Float): Float = ((dx / SPREAD_X) * (dx / SPREAD_X) + (dy / SPREAD_Y) * (dy / SPREAD_Y)) / 2

    /** 押した位置に近い、ほかのキー。typed = 打ったキーの off、others = ほかのキーの字とその off */
    fun near(typed: Float, others: List<Pair<Char, Float>>): List<Pair<Char, Float>> =
        others.map { it.first to maxOf(0f, it.second - typed) }.filter { it.second < FAR }.groupBy { it.first }.map { (c, l) -> c to l.minOf { it.second } }

    /**
     * 読み full (入力中の全体) の from 字目からの読みを作り直す材料。raw = 打ったキー、pending = まだかなに決まっていないローマ字、
     * alts = 今の入力で控えた隣のキーの全部
     */
    class Job(private val raw: String, private val full: String, private val from: Int, private val pending: String,
              val alts: List<Alt>, private val converter: () -> JapaneseConverter) {
        /** 打ったとおりにかなにすると、入力中の読みになるか (途中を消した・書き換えたら合わない) */
        val valid: Boolean = plain(raw) == full

        private fun plain(keys: String): String? {
            val conv = converter()
            val s = TypedLatin.simulate(keys, conv, flush = false)
            return s.kana.takeIf { conv.pending() == pending }
        }

        /** 選んだ隣のキーに替えた読み。前の方が変わる・かなにならないなら null */
        fun reading(swaps: List<Alt>): String? {
            val kana = plain(keys(swaps)) ?: return null
            if (kana.length <= from || !kana.startsWith(full.substring(0, from))) return null
            return kana.substring(from).takeIf { k -> k != full.substring(from) && k.none { it in 'a'..'z' || it in 'A'..'Z' } }
        }

        fun keys(swaps: List<Alt>): String = StringBuilder(raw).apply { for (a in swaps) setCharAt(a.at, a.ch) }.toString()

        /** 試す順 (境目に近い順に TRIES 個まで)。もう選んだキーの分は除く */
        fun tests(chosen: List<Alt>): List<Alt> = alts.sortedBy { it.cost }.take(TRIES).filter { a -> chosen.none { it.at == a.at } }
    }

    class Found<R>(val swaps: List<Alt>, val reading: String, val result: R, val cost: Double)

    /**
     * 打ったとおりの変換のコスト base より、はっきり良くなる替え方を探す。start = 前に選んだ替え方 (まだ良ければ引き継ぐ)、
     * tests = 1 つずつ足して試すキー、convert = 読みを変換して (結果, コスト) を返す (変換できなければ null)
     */
    fun <R> search(job: Job, base: Double, start: List<Alt>, tests: List<Alt>, convert: (String) -> Pair<R, Double>?): Found<R>? {
        var best: Found<R>? = null
        var line = base
        fun attempt(swaps: List<Alt>) {
            val reading = job.reading(swaps) ?: return
            val (r, cost) = convert(reading) ?: return
            val total = cost + swaps.sumOf { it.cost.toDouble() * WEIGHT + MARGIN }
            if (total < line) {
                best = Found(swaps, reading, r, cost)
                line = total
            }
        }
        if (start.isNotEmpty()) attempt(start)
        for (a in tests) best?.swaps.orEmpty().let { cur -> if (cur.none { it.at == a.at }) attempt(cur + a) }
        return best
    }

    // 値は、ずれの大きさを 3 段階に変えて 1596 文を打たせた試験で決めた (PR の説明)
    private const val SPREAD_X = 0.25f
    private const val SPREAD_Y = 0.22f
    private const val FAR = 4f
    private const val TRIES = 4
    private const val WEIGHT = 1500.0
    private const val MARGIN = 2000.0
}
