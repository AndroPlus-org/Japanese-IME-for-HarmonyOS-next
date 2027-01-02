package com.shunti.japaneseime

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 記号の候補に添える名前 (SymbolNames) */
class SymbolNamesTest {
    private fun check(name: String, vararg s: String) = s.forEach { assertEquals(it, name, SymbolNames.of(it)) }

    @Test fun lines() {
        check("長音", "ー", "ｰ")
        check("ハイフン", "－", "-", "‐")
        check("ダッシュ", "―", "――")
        check("波ダッシュ", "～", "〜")
    }

    @Test fun circles() {
        check("丸", "○")
        check("漢数字ゼロ", "〇")
        check("二重丸", "◎")
    }

    /** 見れば分かる記号・名前の違う記号の組・字の混ざるもの・長いものには添えない */
    @Test fun none() = check("", "", "＋", "（）", "＜＞", "ー-", "ーーー", "〇時", "丸", "一", "A", "😀")

    /** 候補に添える字。半角・全角と名前の片方だけのこともある */
    @Test fun mark() {
        assertEquals("全 長音", WidthMark.mark("ー"))
        assertEquals("全 ハイフン", WidthMark.mark("－"))
        assertEquals("半 ハイフン", WidthMark.mark("-"))
        assertEquals("ダッシュ", WidthMark.mark("―"))
        assertEquals("全", WidthMark.mark("！"))
        assertEquals("", WidthMark.mark("→"))
    }

    @Test fun spoken() {
        assertEquals("－ 全角 ハイフン", WidthMark.spoken("－"))
        assertEquals("― ダッシュ", WidthMark.spoken("―"))
        assertEquals("! 半角", WidthMark.spoken("!"))
    }

    /** Windows 版の表 (desktop/core/symbol_names.h) に、同じ記号が同じ名前で入っている */
    @Test fun sameAsDesktop() {
        val src = generateSequence(File("").absoluteFile) { it.parentFile }.map { File(it, "desktop/core/symbol_names.h") }.first { it.exists() }
        val rows = Regex("""^ {4}\{u"(.+)", u"(.+)"},$""", RegexOption.MULTILINE).findAll(src.readText())
        val desktop = HashMap<Char, String>()
        for (m in rows) for (c in m.groupValues[1].replace("\\\"", "\"").replace("\\\\", "\\")) desktop[c] = m.groupValues[2]
        assertTrue("${desktop.size}", desktop.size > 80)
        for ((marks, name) in SymbolNames.ALL) for (c in marks) assertEquals("$c", name, desktop[c])
    }
}
