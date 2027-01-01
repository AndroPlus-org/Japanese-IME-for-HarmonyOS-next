package com.shunti.japaneseime

/** ライブ変換で、短い言葉をかなのままにする決まり (フォークだけの機能。字数の数え方は PC 版 composer.cpp の stays_kana と同じ) */
object LiveShort {
    val LABELS = listOf("短くても変換", "2 字まで", "3 字まで", "4 字まで", "5 字まで")
    val VALUES = listOf(0, 2, 3, 4, 5)

    /** reading が max 字までか。句読点は字数に入れない (「はい。」は 2 字)。max = 0 なら、短くてもかなのままにしない */
    fun keeps(reading: String, max: Int): Boolean = max > 0 && reading.trimEnd { it in "、。，．！？!?" }.length <= max
}
