package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** ライブ変換で、短い言葉をかなのままにする決まり (LiveShort) */
class LiveShortTest {
    @Test fun off() = assertFalse(LiveShort.keeps("あ", 0))
    @Test fun length() { assertTrue(LiveShort.keeps("たろう", 3)); assertFalse(LiveShort.keeps("たろうは", 3)) }
    @Test fun punctuation() { assertTrue(LiveShort.keeps("はい。", 2)); assertTrue(LiveShort.keeps("えっ！？", 2)); assertFalse(LiveShort.keeps("はい。え", 2)) }
    @Test fun choices() { assertEquals(LiveShort.LABELS.size, LiveShort.VALUES.size); assertEquals(0, LiveShort.VALUES[0]) }
}
