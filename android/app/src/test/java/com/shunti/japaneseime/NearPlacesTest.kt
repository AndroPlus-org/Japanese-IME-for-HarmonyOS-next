package com.shunti.japaneseime

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import java.io.File

/** 表は本物 (desktop/data/near_places.tsv)。いる場所は横浜駅にする */
class NearPlacesTest {
    private val table = generateSequence(File("").absoluteFile) { it.parentFile }.map { File(it, "desktop/data/near_places.tsv") }.first { it.exists() }

    private fun here(lat: Double, lng: Double) = table.useLines { NearPlaces.setHere(it, lat, lng) }

    @Before fun fill() = here(35.466, 139.623)
    @After fun empty() = NearPlaces.clear()

    @Test
    fun byDistance() {
        assertEquals(listOf("横浜駅", "横浜市"), NearPlaces.find("よこは").take(2))
        assertEquals("横浜駅", NearPlaces.stations(3).first())
        assertFalse("札幌駅" in NearPlaces.find("さっぽろ"))
        here(43.068, 141.351)
        assertTrue("札幌駅" in NearPlaces.find("さっぽろ"))
        assertFalse("横浜駅" in NearPlaces.find("よこは"))
    }

    @Test
    fun shortReadings() {
        assertEquals(emptyList<String>(), NearPlaces.find("よ"))
        assertTrue(NearPlaces.find("しん").size <= 2)
        assertTrue(NearPlaces.find("しんよ").size <= 3)
    }

    /** 駅の名前を全部打ったら、「駅」の無い名前も */
    @Test
    fun wholeName() = assertEquals(listOf("品川", "品川駅"), NearPlaces.find("しながわ").take(2))

    /** 打ちかけのローマ字に合うものだけ */
    @Test
    fun pendingConsonant() {
        assertTrue("横浜駅" in NearPlaces.find("よこh"))
        assertEquals(emptyList<String>(), NearPlaces.find("よこn"))
    }

    /** 初めの 3 つの候補にあるものは動かさず、後ろの方にあるものは提案に移す */
    @Test
    fun pick() {
        val a = mutableListOf("横浜市", "ヨコハ", "よこは")
        assertEquals(listOf("横浜駅"), NearPlaces.pick("よこは", a).map { it.second }.filter { it.startsWith("横浜") && it.length == 3 })
        assertEquals(3, a.size)
        val b = mutableListOf("あ", "い", "う", "え", "横浜市", "お")
        assertTrue("横浜市" in NearPlaces.pick("よこは", b).map { it.second })
        assertEquals(listOf("あ", "い", "う", "え", "お"), b)
    }

    @Test
    fun off() {
        NearPlaces.clear()
        assertEquals(emptyList<String>(), NearPlaces.find("よこは"))
        assertEquals(emptyList<String>(), NearPlaces.stations(3))
    }
}
