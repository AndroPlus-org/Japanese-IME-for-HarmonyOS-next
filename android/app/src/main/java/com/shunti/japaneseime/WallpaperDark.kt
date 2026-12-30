package com.shunti.japaneseime

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.os.Build
import android.view.View
import android.widget.RadioButton
import android.widget.RadioGroup

/**
 * もう 1 つのダークテーマ「ダーク (壁紙の色)」(フォークだけの機能)。端末の配色 (壁紙から決まる色。Android 12 以降) を使い、
 * キーの角を丸く、間を少し広くする。設定の値は「ダーク」(theme = 2) のまま、印 (wallpaperDark) を足して見分ける
 */
object WallpaperDark {
    /** いま使っているか。キーの形を決めるのに使う (キーボードを作るときに KkcIme が入れる) */
    @Volatile var on = false
        private set

    /** 端末の配色から取る色。値は、配色の無い端末 (Android 11 まで) での色 */
    enum class Tone(val fallback: Int, val api34: String, val api31: String) {
        PANEL(0xFF1C1F29.toInt(), "system_surface_container_dark", "system_neutral1_900"),
        KEY(0xFF363943.toInt(), "system_surface_bright_dark", "system_neutral1_800"),
        SPECIAL(0xFF444465.toInt(), "system_secondary_container_dark", "system_accent2_700"),
        POPUP(0xFF32343F.toInt(), "system_surface_container_highest_dark", "system_neutral1_800"),
        TEXT(0xFFE0E2EF.toInt(), "system_on_surface_dark", "system_neutral1_100"),
        TEXT2(0xFFC3C6D6.toInt(), "system_on_surface_variant_dark", "system_neutral2_200"),
        ACCENT(0xFFB3C5FF.toInt(), "system_primary_dark", "system_accent1_200"),
        ON_ACCENT(0xFF002B75.toInt(), "system_on_primary_dark", "system_accent1_800"),
    }

    @android.annotation.SuppressLint("DiscouragedApi")
    private fun color(c: Context, t: Tone): Int {
        val names = if (Build.VERSION.SDK_INT >= 34) listOf(t.api34, t.api31) else if (Build.VERSION.SDK_INT >= 31) listOf(t.api31) else emptyList()
        for (n in names) {
            val id = c.resources.getIdentifier(n, "color", "android")
            if (id != 0) runCatching { return c.getColor(id) }
        }
        return t.fallback
    }

    private fun palette(c: Context) = Tone.values().associateWith { color(c, it) }

    /** dark = いつものダークの色。使うなら端末の配色に替えて返す */
    fun theme(c: Context, s: Settings, dark: Map<String, Int>): Map<String, Int> {
        on = s.wallpaperDark
        return if (on) map(dark, palette(c)) else dark
    }

    /** 変わったらキーボードを作り直す印 (設定と、壁紙で変わる色) */
    fun key(c: Context, s: Settings): String = if (s.wallpaperDark) palette(c).values.joinToString(",") else ""

    /** 設定の画面での名前 */
    val label get() = if (Build.VERSION.SDK_INT >= 31) "ダーク (壁紙の色)" else "ダーク (青)"

    /** ⚙ のメニューの「テーマ」を押すたびに: 端末 → ライト → ダーク → 壁紙の色 → 端末 */
    fun next(s: Settings) {
        if (s.theme == 2 && !s.wallpaperDark) s.wallpaperDark = true else s.theme = (s.theme + 1) % 3
    }

    /** 設定の「テーマ」の選択肢 (g) に足す */
    fun addChoice(g: RadioGroup, s: Settings, room: Int, changed: () -> Unit) {
        g.addView(RadioButton(g.context).apply {
            id = View.generateViewId()
            text = label
            isChecked = s.wallpaperDark
            (g.getChildAt(0) as? RadioButton)?.let { setPadding(it.paddingLeft, 0, it.paddingRight, 0) }
            setOnClickListener { s.wallpaperDark = true; changed() }
        })
        val free = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED)
        val need = (0 until g.childCount).sumOf { g.getChildAt(it).measure(free, free); g.getChildAt(it).measuredWidth }
        g.orientation = if (need <= room) RadioGroup.HORIZONTAL else RadioGroup.VERTICAL
    }

    internal fun map(dark: Map<String, Int>, p: Map<Tone, Int>): Map<String, Int> {
        fun t(x: Tone) = p.getValue(x)
        return dark + mapOf(
            "panelBg" to t(Tone.PANEL), "previewBg" to t(Tone.PANEL), "cardBg" to t(Tone.POPUP), "candidateBg" to t(Tone.POPUP),
            "keyBg" to t(Tone.KEY), "specialBg" to t(Tone.SPECIAL),
            "accentSoft" to mix(t(Tone.KEY), t(Tone.ACCENT), 0.16f),   // 押している字のキー・選んでいる項目
            "funcBg" to mix(t(Tone.SPECIAL), t(Tone.TEXT), 0.12f),     // 押している ⇧ などのキー
            "accent" to t(Tone.ACCENT), "accentStrong" to t(Tone.ACCENT), "onAccent" to t(Tone.ON_ACCENT),
            "textPrimary" to t(Tone.TEXT), "textSecondary" to t(Tone.TEXT2), "divider" to t(Tone.KEY),
        )
    }

    internal fun mix(a: Int, b: Int, k: Float): Int {
        fun ch(s: Int) = (((a ushr s) and 255) * (1 - k) + ((b ushr s) and 255) * k + 0.5f).toInt()
        return (255 shl 24) or (ch(16) shl 16) or (ch(8) shl 8) or ch(0)
    }

    /** キーの地を描く。radius = いつもの角の丸み、pill = 両端を丸くするキー (あA1・確定)。r は描いた大きさに縮める */
    fun drawKey(canvas: Canvas, r: RectF, radius: Float, dp: Float, paint: Paint, pill: Boolean) {
        if (!on) { canvas.drawRoundRect(r, radius, radius, paint); return }
        r.inset(1.2f * dp, 1.5f * dp)
        val short = minOf(r.width(), r.height())
        val c = if (pill) short / 2 else minOf(11 * dp, short * 0.28f)
        canvas.drawRoundRect(r, c, c, paint)
    }
}

/** 「ダーク (壁紙の色)」を選んでいるか。ほかのテーマを選ぶと消える (Settings.theme) */
internal var Settings.wallpaperDark: Boolean
    get() = theme == 2 && prefs.getBoolean("wallpaperDark", false)
    set(v) { if (v) theme = 2; prefs.edit().putBoolean("wallpaperDark", v).apply() }
