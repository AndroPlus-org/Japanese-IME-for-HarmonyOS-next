package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class FieldWordsTest {
    private val repo = generateSequence(File("").absoluteFile) { it.parentFile }.first { File(it, "desktop/core/field_words.h").exists() }

    /** 分野の並び・名前・初めからオンかが、PC 版の一覧と同じ (ずれると、違う分野の語が出る) */
    @Test
    fun sameAsDesktop() {
        val rows = Regex("""\{"(field_\w+)", "([^"]+)", (true|false)\}""").findAll(File(repo, "desktop/core/field_words.h").readText())
        assertEquals(rows.map { it.groupValues.drop(1) }.toList(), FieldWords.FIELDS.map { listOf(it.key, it.label, it.on.toString()) })
    }

    @Test
    fun onlyVtuberStartsOff() {
        assertEquals(listOf("VTuber"), FieldWords.FIELDS.filter { !it.on }.map { it.label })
        assertEquals(0x1ff, FieldWords.mask { it.on })
        assertEquals("使わない分野: VTuber", FieldWords.status(0x1ff))
        assertEquals("すべての分野を使います。", FieldWords.status(0x3ff))
        assertEquals("どの分野も使いません。", FieldWords.status(0))
    }

    /** 表は読みの UTF-8 の順に並んでいる (二分探索で引くため)。印は分野の数に収まる */
    @Test
    fun tableIsSorted() {
        val lines = File(repo, "desktop/data/field_words.tsv").readLines()
        assertTrue(lines.size > 50_000)
        val bytes = lines.map { it.toByteArray() }
        assertTrue(bytes.zipWithNext().all { (a, b) -> java.util.Arrays.compareUnsigned(a, b) < 0 })
        assertTrue(lines.all { l -> l.split('\t').let { it.size == 4 && it[2].toInt(16) in 1..0x3ff && it[3].single() in "nplNPL" } })
    }
}
