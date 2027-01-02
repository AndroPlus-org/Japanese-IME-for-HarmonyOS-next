package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test

/** 記号の候補に添える 半・全 (WidthMark) */
class WidthMarkTest {
    private fun check(mark: String, vararg s: String) = s.forEach { assertEquals(it, mark, WidthMark.of(it)) }

    @Test fun half() = check("半", "()", "[]", "{}", "<>", "｢｣", "!", "/", "~", "｡", "･", "ｰ", "!?")
    @Test fun full() = check("全", "（）", "［］", "｛｝", "＜＞", "「」", "！", "／", "～", "。", "・", "ー", "￥", "！？")

    /** 片方しか無い記号・字の混ざるもの・顔文字・英数字・長いものには添えない */
    @Test fun none() = check("", "『』", "【】", "※", "→", "‘’", "（)", "A", "１", "12", "かっこ", "^_^", "(笑)", "", "😀")
}
