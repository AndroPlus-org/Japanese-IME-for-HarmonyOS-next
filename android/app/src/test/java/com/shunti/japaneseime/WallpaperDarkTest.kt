package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.json.JSONObject
import java.io.File
import kotlin.math.pow

class WallpaperDarkTest {
    private val dark = JSONObject(File("src/main/assets/hmos_tables.json").readText()).getJSONObject("DARK_THEME").let { o ->
        o.keys().asSequence().associateWith { 0 }
    }
    private val t = WallpaperDark.map(dark, WallpaperDark.Tone.values().associateWith { it.fallback })

    private fun light(c: Int): Double {
        fun ch(s: Int): Double { val v = ((c ushr s) and 255) / 255.0; return if (v <= 0.03928) v / 12.92 else ((v + 0.055) / 1.055).pow(2.4) }
        return 0.2126 * ch(16) + 0.7152 * ch(8) + 0.0722 * ch(0)
    }
    private fun contrast(a: String, b: String): Double {
        val x = light(t.getValue(a)); val y = light(t.getValue(b))
        return (maxOf(x, y) + 0.05) / (minOf(x, y) + 0.05)
    }

    /** いつものダークに無い名前を足していない (名前を間違えると、その色が効かない) */
    @Test
    fun sameNames() = assertEquals(dark.keys, t.keys)

    /** 字が、載せる地の上で読める */
    @Test
    fun readable() {
        for (bg in listOf("panelBg", "keyBg", "specialBg", "accentSoft", "funcBg", "candidateBg")) assertTrue(bg, contrast("textPrimary", bg) >= 4.5)
        for (bg in listOf("panelBg", "keyBg", "specialBg")) assertTrue(bg, contrast("textSecondary", bg) >= 4.5)
        assertTrue(contrast("onAccent", "accent") >= 4.5)
        assertTrue(contrast("accentStrong", "accentSoft") >= 4.5)   // ⚙ のメニューで選んでいる項目
        assertTrue(contrast("accent", "panelBg") >= 4.5)
    }

    @Test
    fun mix() = assertEquals(0xFF808080.toInt(), WallpaperDark.mix(0xFF000000.toInt(), 0xFFFFFFFF.toInt(), 0.5f))
}
