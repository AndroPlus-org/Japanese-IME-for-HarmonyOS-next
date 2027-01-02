package com.shunti.japaneseime

import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.text.style.RelativeSizeSpan

/** 記号の候補に、半角か全角かを小さく添える (見た目が似ていて選び分けにくい)。Windows 版 composer.cpp の width_note と同じ決まり */
object WidthMark {
    private const val HALF = "｡｢｣､･ｰ"
    private const val FULL = "。「」、・￥ー"

    /** 半角と全角の両方がある記号だけの 1〜2 字なら "半" か "全"。ほかは空 */
    fun of(s: String): String {
        if (s.length !in 1..2) return ""
        fun half(c: Char) = (c in '!'..'~' && !c.isLetterOrDigit()) || c in HALF
        fun full(c: Char) = (c in '！'..'～' && !c.isLetterOrDigit()) || c in FULL
        return if (s.all(::half)) "半" else if (s.all(::full)) "全" else ""
    }

    /** 候補に添える字: 半・全 と、紛らわしい記号の名前 (全 ハイフン)。片方だけのこともある */
    fun mark(s: String): String = listOf(of(s), SymbolNames.of(s)).filter { it.isNotEmpty() }.joinToString(" ")

    /** 読み上げ用 (－ 全角 ハイフン) */
    fun spoken(s: String): String = listOf(s, of(s).let { if (it.isEmpty()) "" else "${it}角" }, SymbolNames.of(s)).filter { it.isNotEmpty() }.joinToString(" ")

    fun label(s: String, mark: String, color: Int): CharSequence = SpannableStringBuilder(s).apply {
        append("\u2009$mark")
        setSpan(RelativeSizeSpan(0.58f), s.length, length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        setSpan(ForegroundColorSpan(color), s.length, length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
    }
}
