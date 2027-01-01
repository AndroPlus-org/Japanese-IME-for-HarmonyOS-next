package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** ⌫ のスライド: 指の位置と消す字数 (1 字 = 16) */
class SlideDeleteTest {
    private fun range(max: Int = 100) = SlideRange(16f).apply { start(max) }
    private fun SlideRange.at(left: Float): Int { move(left, 40f); return count }

    @Test fun 左へずらすと増え_右へ戻すと減る() {
        val r = range()
        r.slide()
        assertEquals(1, r.at(10f))   // スライドとみなす長さで、すぐ 1 字
        assertEquals(5, r.at(80f))
        assertEquals(2, r.at(32f))
        assertEquals(0, r.at(0f))
        assertEquals(0, r.at(-30f))
    }

    @Test fun カーソルの前の字数より多くは選ばない() {
        val r = range(3)
        r.slide()
        assertEquals(3, r.at(400f))
        assertFalse(r.grow(atEdge = true))
        assertEquals(1, r.at(16f))
    }

    @Test fun 境目で指が震えても変わらない() {
        val r = range()
        r.slide()
        assertEquals(2, r.at(32f))
        assertFalse(r.move(41f, 40f))   // 2.56 字
        assertFalse(r.move(39f, 40f))
        assertTrue(r.move(42f, 40f))    // 2.63 字
        assertFalse(r.move(39f, 40f))
    }

    @Test fun 押し続けて伸ばした分も_右へずらすと戻る() {
        val r = range()
        repeat(20) { r.grow(atEdge = false) }
        r.slide()
        assertEquals(22, r.at(32f))
        assertEquals(20, r.at(0f))
        assertEquals(10, r.at(-20f))
        assertEquals(0, r.at(-40f))
    }

    @Test fun 押しただけの1字は_スライドを始めたら数えない() {
        val r = range()
        r.grow(atEdge = false)
        assertEquals(1, r.count)
        r.slide()
        assertEquals(3, r.at(48f))
        assertEquals(0, r.at(0f))
    }

    @Test fun 左の端で伸ばした分は_元の位置へ戻すまでに均等に減る() {
        val r = range()
        r.slide()
        assertEquals(20, r.at(320f))
        repeat(20) { r.grow(atEdge = true) }
        assertEquals(40, r.at(320f))   // 端にいる間は飛ばない
        assertEquals(20, r.at(160f))
        assertEquals(0, r.at(0f))
    }

    @Test fun 動きは_画面の更新の速さによらない() {
        fun run(dt: Float): Float { var v = 0f; var t = 0f; while (t < 48f) { v = SlideDelete.ease(v, 1f, dt, 45f, 0f); t += dt }; return v }
        assertEquals(run(16f), run(8f), 0.001f)
        assertEquals(1f, SlideDelete.ease(0.999f, 1f, 8f, 45f, 0.004f), 0f)
        assertEquals(1f, SlideDelete.ease(0f, 1f, 8f, 0f, 0.004f), 0f)   // 端末のアニメーションがオフ
    }

    @Test fun ウェブページの欄では_今の段落の頭までしか選ばない() {
        assertEquals("二つ目", SlideRange.reach("一つ目\n\n二つ目", web = true))
        assertEquals("", SlideRange.reach("一つ目\n\n", web = true))   // 段落の頭: 選ばずに、⌫ 1 回分だけ
        assertEquals("一つ目", SlideRange.reach("一つ目", web = true))
        assertEquals("一つ目\n二つ目", SlideRange.reach("一つ目\n二つ目", web = false))
    }
}
