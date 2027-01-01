package com.shunti.japaneseime

import org.json.JSONObject
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** 確定の取り消しで、打ったキーも一緒に戻せるか (CommitUndo) */
class CommitUndoTest {
    private val table = JSONObject(File("src/main/assets/hmos_tables.json").readText()).getJSONObject("ROMAJI_TABLE").let { t ->
        t.keys().asSequence().associateWith { t.getString(it) }
    }

    private fun fit(reading: String, keys: String?) = CommitUndo(reading, keys, emptyList()).keysFit(JapaneseConverter(table))

    @Test fun wholeReading() {
        assertTrue(fit("にほんごいめ", "nihongoime"))
        assertTrue(fit("ほん", "hon"))               // 語末の n は ん
        assertTrue(fit("きょう", "きょう"))           // フリック: かなをそのまま控えている
    }

    @Test fun partOrRewritten() {
        assertFalse(fit("きょうは", "kyouhaame"))     // 範囲を分けて確定した前の方
        assertFalse(fit("あめ", "kyouhaame"))         // その残り
        assertFalse(fit("がっこう", null))            // 途中を書き換えた
    }
}
