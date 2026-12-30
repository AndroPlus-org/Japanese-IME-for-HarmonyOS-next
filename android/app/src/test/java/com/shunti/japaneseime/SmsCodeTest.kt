package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SmsCodeTest {
    private fun code(want: String?, sms: String) = assertEquals(sms, want, SmsCode.extract(sms))

    @Test
    fun extract() {
        code("123456", "認証コードは123456です。10分以内に入力してください。")
        code("048213", "【○○銀行】ワンタイムパスワード：048213 有効期限 5分。他人に教えないでください")
        code("9921", "確認コード: 9921\n第三者には伝えないでください")
        code("482913", "G-482913 は Google の確認コードです。")
        code("123456", "Your verification code is 123-456. Don't share it.")
        code("654321", "あなたの認証番号は６５４３２１です")
        code("7731", "Your code is 7731.")
        code("4821", "Please use the code 4821 to verify your login at Instarem.")
        code("482193", "Please use the code 482193 to verify your login at Instarem.")
        code("482915", "お支払い 12000円 の確認です。認証コード 482915 を入力してください")
        code("305518", "2026年12月30日のログイン。認証コード: 305518")
        code("AB12CD", "認証コード AB12CD を入力してください")
        code("747723", "747723 is your code.\n\n@example.com #747723")
        code("123456", "認証コード:123456 詳しくは https://example.com/999888 へ")
        code("551204", "お問い合わせ 0120-123-456\n認証コード 551204")
    }

    @Test
    fun nothing() {
        code(null, "本日の配達は14時ごろの予定です")
        code(null, "ご利用金額は 12000円 です")
        code(null, "お問い合わせは 0120-123-456 まで")
    }

    @Test
    fun fields() {
        val number = 2; val phone = 3; val text = 1
        assertTrue(SmsCode.looksLikeCode(number, listOf(null, null, null)))
        assertTrue(SmsCode.looksLikeCode(phone, listOf("電話番号")))
        assertTrue(SmsCode.looksLikeCode(text, listOf("認証コード")))
        assertTrue(SmsCode.looksLikeCode(text, listOf(null, null, "otp_input")))
        assertFalse(SmsCode.looksLikeCode(text, listOf("メッセージを入力")))
        assertFalse(SmsCode.looksLikeCode(text, listOf(null)))
        assertFalse(SmsCode.looksLikeCode(0, listOf("code")))
        assertTrue(SmsCode.isPhoneNumber(listOf(null, "携帯電話番号")))
        assertTrue(SmsCode.isPhoneNumber(listOf("Phone number")))
        assertFalse(SmsCode.isPhoneNumber(listOf(null, null)))
        assertFalse(SmsCode.isPhoneNumber(listOf("電話に届いた認証コード")))
    }
}
