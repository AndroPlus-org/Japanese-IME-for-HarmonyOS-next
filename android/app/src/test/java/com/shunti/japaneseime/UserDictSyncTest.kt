package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File

class UserDictSyncTest {
    @Test
    fun rereadsWhatTheSyncWrote() {
        val f = File.createTempFile("userdict", ".json").apply { delete() }
        val d = UserDict.openForTest(f)
        d.add("ねこ", "猫", "noun", "")
        val v = d.version
        d.exclusive { }
        assertEquals(v, d.version)   // 変わっていなければ、変換の網に入れ直さない
        // desktop/core/dict_sync.h が書く形
        d.exclusive { f.writeText("[\n  {\"r\":\"ねこ\",\"w\":\"猫\",\"p\":\"noun\",\"g\":\"\"},\n  {\"r\":\"いぬ\",\"w\":\"犬\",\"p\":\"noun\",\"g\":\"\",\"k\":\"動物\"}\n]\n") }
        assertEquals(v + 1, d.version)
        assertEquals(listOf("犬"), d.lookup("いぬ"))
        assertEquals("動物", d.list().last().pack)
        f.delete()
    }
}
