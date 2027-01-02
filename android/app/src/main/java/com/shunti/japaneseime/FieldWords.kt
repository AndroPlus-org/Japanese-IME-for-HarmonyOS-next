package com.shunti.japaneseime

/**
 * 分野別の追加辞書 (医学・歴史・アニメなど。フォークだけの機能)。表は field_words.tsv (作り方は tools/field_words)。
 * 探し方と順位の決まりは PC 版と同じもの (desktop/core/field_words.h・field_feed.h) を、JNI で呼ぶ
 */
object FieldWords {
    class Field(val key: String, val label: String, val on: Boolean)

    /** 並びは表の印のビットの順。desktop/core/field_words.h の FIELDS と同じにする (FieldWordsTest で確かめる) */
    val FIELDS = listOf(
        Field("field_med", "医学・介護", true),
        Field("field_sci", "理科・数学", true),
        Field("field_arch", "建築・土木・製造", true),
        Field("field_hist", "歴史", true),
        Field("field_it", "IT・会計・法律", true),
        Field("field_anime", "アニメ・漫画", true),
        Field("field_game", "ゲーム", true),
        Field("field_sport", "スポーツ選手", true),
        Field("field_dance", "ダンス", true),
        Field("field_vtuber", "VTuber", false),
        Field("field_person", "有名人の名前", true),
    )

    /** 使う分野の印 */
    fun mask(on: (Field) -> Boolean): Int = FIELDS.foldIndexed(0) { i, m, f -> if (on(f)) m or (1 shl i) else m }

    /** 設定の画面に出す、今の様子 */
    fun status(mask: Int): String {
        val off = FIELDS.filterIndexed { i, _ -> mask shr i and 1 == 0 }
        return when (off.size) {
            0 -> "すべての分野を使います。"
            FIELDS.size -> "どの分野も使いません。"
            else -> "使わない分野: " + off.joinToString("、") { it.label }
        }
    }
}

internal var Settings.fieldWords: Int
    get() = FieldWords.mask { prefs.getBoolean(it.key, it.on) }
    set(v) = prefs.edit().apply { FieldWords.FIELDS.forEachIndexed { i, f -> putBoolean(f.key, v shr i and 1 == 1) } }.apply()
