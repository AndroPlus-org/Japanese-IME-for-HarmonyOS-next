package com.shunti.japaneseime

/** 長押しした字のキーの上に浮かべる記号 (KeySymbols)。指を離すと入り、キーの外へずらすとやめる。大きさはピクセル、dp = 1dp のピクセル数 */
class SymbolPopup(val symbol: String, private val left: Float, private val top: Float, private val right: Float, private val bottom: Float, private val dp: Float) {
    /** 浮かべる所: 左・上・右・下。キーより少し大きく、キーのすぐ上に。キーボードの上と横の端からは出さない */
    fun place(viewWidth: Float): FloatArray {
        val w = (right - left) + 2 * GROW * dp
        val h = bottom - top
        val l = ((left + right) / 2 - w / 2).coerceIn(0f, maxOf(0f, viewWidth - w))
        val t = maxOf(0f, top - h - GAP * dp)
        return floatArrayOf(l, t, l + w, t + h)
    }

    /** 指がまだキーか浮かべた記号の上にあるか。押している指のぶれでは外れないように、まわりに少し余裕を持たせる */
    fun keeps(x: Float, y: Float, viewWidth: Float): Boolean {
        val p = place(viewWidth)
        val m = SLACK * dp
        fun within(l: Float, t: Float, r: Float, b: Float) = x >= l - m && x <= r + m && y >= t - m && y <= b + m
        return within(left, top, right, bottom) || within(p[0], p[1], p[2], p[3])
    }

    private companion object {
        const val GROW = 4f
        const val GAP = 4f
        const val SLACK = 10f
    }
}
