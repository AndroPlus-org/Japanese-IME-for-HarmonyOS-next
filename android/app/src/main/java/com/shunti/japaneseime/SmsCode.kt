package com.shunti.japaneseime

import android.app.Activity
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.InputType
import android.view.inputmethod.EditorInfo
import android.widget.Toast
import com.google.android.gms.auth.api.phone.SmsRetriever
import com.google.android.gms.common.api.ApiException
import com.google.android.gms.common.api.CommonStatusCodes
import com.google.android.gms.common.api.Status
import java.text.Normalizer

/**
 * SMS で届いた認証コードを入れる (フォークだけの機能。はじめはオフ)。Google Play 開発者サービスの SMS User Consent API を使う。
 * SMS を読む権限は持たない。使う人が Google の確認の画面で許可した 1 通だけが渡され、コードを取り出したら本文は捨てる。
 *
 * 数字・電話番号・コードらしい欄に入ると、5 分だけ待ってもらう → 届いたら候補の帯に札を出す → 押すと確認の画面 → 許可すると欄に入れる
 */
internal class SmsCode(private val c: Context, private val changed: () -> Unit) {
    private val main = Handler(Looper.getMainLooper())
    private var since = 0L          // 待ってもらい始めた時刻 (0 = 待っていない)
    private var consent: Intent? = null   // 届いた SMS の、確認の画面
    private var showable = false     // いまの欄に札を出してよいか

    /** 帯に出す札。無ければ null */
    val label: String? get() = when {
        !showable -> null
        code != null -> "コード $code"
        consent != null -> "認証コードを入れる"
        else -> null
    }

    private val expire = Runnable {
        if (since != 0L) note("5 分の間に、受け取れる SMS は届きませんでした")
        stop()
        changed()
    }

    /** 設定の画面に出す、最後の待ち受けの結果 (時刻と結果だけ。SMS の中身は書かない) */
    private fun note(s: String) { Settings(c).smsStatus = android.text.format.DateFormat.format("M/d H:mm", System.currentTimeMillis()).toString() + "  " + s }

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context, i: Intent) {
            if (i.action != SmsRetriever.SMS_RETRIEVED_ACTION || since == 0L) return
            val status = extra<Status>(i.extras, SmsRetriever.EXTRA_STATUS) ?: return
            val next = extra<Intent>(i.extras, SmsRetriever.EXTRA_CONSENT_INTENT)
            stop()
            // 開くのは Google の確認の画面だけ (よそのアプリの画面を、このアプリの名前で開かされないように)
            if (status.statusCode == CommonStatusCodes.SUCCESS && next != null && next.resolveActivity(c.packageManager)?.packageName == GMS) {
                consent = next
                note("SMS が届き、札を出しました")
                main.postDelayed(expire, WAIT_MS)
            } else note("合図は届きましたが、使えませんでした (番号 ${status.statusCode})")
            changed()
        }
    }

    /**
     * 欄にカーソルが入った。コードを入れそうな欄なら待ち始める。キーボードが出る前に呼ぶ
     * (コードの欄にアプリが自動でカーソルを入れると、キーボードより先に SMS が届くことがある)
     */
    fun onFocus(info: EditorInfo?, on: Boolean) {
        val names = listOf(info?.hintText, info?.label, info?.fieldName)
        val wait = on && info != null && looksLikeCode(info.inputType, names)
        showable = wait && !isPhoneNumber(names)   // 電話番号の欄では待つだけ (番号の欄にコードを入れない)
        if (!on) { stop(); code = null; return }
        if (wait && consent == null && (since == 0L || SystemClock.elapsedRealtime() - since > WAIT_MS - RENEW_MS)) listen()
    }

    /** キーボードが出た。許可してもらったコードがあれば入れる。insert = そのまま入れる (学習しない) */
    fun onShown(info: EditorInfo?, insert: (String) -> Unit) {
        val got = code
        if (got != null && SystemClock.elapsedRealtime() - codeAt > KEEP_MS) code = null
        // 許可してもらって、元の欄に戻ってきた
        else if (got != null && showable && info?.packageName == target) { code = null; insert(got) }
    }

    private fun listen() {
        stop()
        val f = IntentFilter(SmsRetriever.SMS_RETRIEVED_ACTION)
        // 送れるのは Google Play 開発者サービスだけ (SEND_PERMISSION)
        if (Build.VERSION.SDK_INT >= 33) c.registerReceiver(receiver, f, SmsRetriever.SEND_PERMISSION, null, Context.RECEIVER_EXPORTED)
        else @Suppress("UnspecifiedRegisterReceiverFlag") c.registerReceiver(receiver, f, SmsRetriever.SEND_PERMISSION, null)
        since = SystemClock.elapsedRealtime()
        main.postDelayed(expire, WAIT_MS)
        note("待っています (5 分)")
        // 開発者サービスの無い端末などでは失敗する。札は出さず、理由を設定の画面に出す
        val failed = { e: Throwable -> stop(); note("待ち受けを頼めませんでした (" + ((e as? ApiException)?.let { "番号 ${it.statusCode}" } ?: e.javaClass.simpleName) + ")") }
        runCatching { SmsRetriever.getClient(c).startSmsUserConsent(null).addOnFailureListener { failed(it) } }.onFailure { failed(it) }
    }

    fun stop() {
        main.removeCallbacks(expire)
        if (since != 0L) runCatching { c.unregisterReceiver(receiver) }
        since = 0L
        consent = null
    }

    /** 札を押した */
    fun onTap(app: String?, insert: (String) -> Unit) {
        code?.let { code = null; insert(it); changed(); return }
        val i = consent ?: return
        stop()
        target = app
        c.startActivity(Intent(c, SmsConsentActivity::class.java).putExtra(CONSENT, i).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        changed()
    }

    companion object {
        const val CONSENT = "consent"
        private const val GMS = "com.google.android.gms"
        private const val WAIT_MS = 5 * 60_000L    // API が待つ長さ
        private const val RENEW_MS = 60_000L       // 残りがこれより短ければ、待ち直してもらう
        private const val KEEP_MS = 2 * 60_000L    // 欄に入れられなかったコードを持っておく長さ

        // 確認の画面 (同じプロセス) から受け取ったコード。保存はしない
        private var code: String? = null
        private var codeAt = 0L
        private var target: String? = null

        fun received(s: String) { code = s; codeAt = SystemClock.elapsedRealtime() }

        internal inline fun <reified T : android.os.Parcelable> extra(b: Bundle?, k: String): T? =
            if (Build.VERSION.SDK_INT >= 33) b?.getParcelable(k, T::class.java) else @Suppress("DEPRECATION") (b?.getParcelable(k) as? T)

        private val WORDS = Regex("認証|確認|ワンタイム|コード|検証|暗証|code|otp|one.?time|verif|2fa|mfa|\\bpin\\b", RegexOption.IGNORE_CASE)

        /** コードを入れそうな欄か。電話番号の欄も入れる (送信を頼む欄。その直後に届くので、ここから待つ) */
        fun looksLikeCode(inputType: Int, names: List<CharSequence?>): Boolean {
            val cls = inputType and InputType.TYPE_MASK_CLASS
            if (cls == InputType.TYPE_CLASS_NUMBER || cls == InputType.TYPE_CLASS_PHONE) return true
            return cls == InputType.TYPE_CLASS_TEXT && names.any { it != null && WORDS.containsMatchIn(it) }
        }

        private val PHONE = Regex("電話|携帯|phone|mobile|\\btel\\b", RegexOption.IGNORE_CASE)
        fun isPhoneNumber(names: List<CharSequence?>) = names.any { it != null && PHONE.containsMatchIn(it) && !WORDS.containsMatchIn(it) }

        private val NEAR = Regex("認証|確認|コード|番号|ワンタイム|パスワード|暗証|code|otp|pin|password", RegexOption.IGNORE_CASE)

        /** 本文からコードを取り出す。無ければ null */
        fun extract(message: String): String? {
            val m = Normalizer.normalize(message, Normalizer.Form.NFKC)
            // ウェブ向けの決まった形: 最後の行が「@サイト #コード」
            Regex("(?m)^@\\S+ #([A-Za-z0-9]{4,10})\\b").find(m)?.let { return it.groupValues[1] }
            val s = m.replace(Regex("https?://\\S+|\\b\\w[\\w.-]*\\.(?:com|jp|net|org)\\S*"), " ")
            class Hit(val text: String, val score: Int)
            val hits = ArrayList<Hit>()
            fun near(from: Int, to: Int) = NEAR.containsMatchIn(s.substring(maxOf(0, from - 24), from)) || NEAR.containsMatchIn(s.substring(to, minOf(s.length, to + 12)))
            for (r in Regex("(?<![0-9A-Za-z.,-])(?:\\d{4,8}|\\d{3}[- ]\\d{3})(?![0-9A-Za-z-]|[.,]\\d)|(?<=\\bG-)\\d{6}\\b").findAll(s)) {
                val d = r.value.filter { it.isDigit() }
                val after = s.substring(r.range.last + 1).trimStart()
                var p = if (near(r.range.first, r.range.last + 1)) 10 else 0
                if (d.length == 6) p += 3
                if (Regex("^(?:円|分|年|月|日|時|件|名|ポイント|yen|min|JPY)").containsMatchIn(after)) p -= 20
                hits.add(Hit(d, p))
            }
            // 英字まじり (AB12CD など) は、コードを表す言葉の近くのものだけ
            for (r in Regex("(?<![0-9A-Za-z-])(?=[A-Z]*\\d)(?=\\d*[A-Z])[A-Z0-9]{4,10}(?![0-9A-Za-z-])").findAll(s))
                if (near(r.range.first, r.range.last + 1)) hits.add(Hit(r.value, 8))
            return hits.filter { it.score >= 0 }.maxByOrNull { it.score }?.text   // 同じ点なら先に出たもの
        }
    }
}

/** 設定: SMS の認証コードを入れる */
internal var Settings.smsCode: Boolean
    get() = prefs.getBoolean("smsCode", false)
    set(v) = prefs.edit().putBoolean("smsCode", v).apply()

/** 最後の待ち受けの結果 (設定の画面に出す) */
internal var Settings.smsStatus: String
    get() = prefs.getString("smsStatus", "") ?: ""
    set(v) = prefs.edit().putString("smsStatus", v).apply()

internal fun Settings.showSmsStatus(v: android.widget.TextView) {
    v.text = "最後の待ち受け: " + smsStatus.ifEmpty { "まだありません" }
    v.visibility = if (smsCode) android.view.View.VISIBLE else android.view.View.GONE
}

/** 設定の画面に戻るたび・そのページを開くたびに、最後の待ち受けの結果を出し直す */
internal fun Settings.keepSmsStatus(v: android.widget.TextView) {
    showSmsStatus(v)
    val focus = android.view.ViewTreeObserver.OnWindowFocusChangeListener { if (it) showSmsStatus(v) }
    v.addOnAttachStateChangeListener(object : android.view.View.OnAttachStateChangeListener {
        override fun onViewAttachedToWindow(x: android.view.View) { showSmsStatus(v); v.viewTreeObserver.addOnWindowFocusChangeListener(focus) }
        override fun onViewDetachedFromWindow(x: android.view.View) { v.viewTreeObserver.removeOnWindowFocusChangeListener(focus) }
    })
}

/** Google の確認の画面を開いて、許可された 1 通を受け取るだけの透明な画面 */
class SmsConsentActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (savedInstanceState != null) return   // 画面の作り直し: 開いてある確認の画面の結果を待つ
        val i = SmsCode.extra<Intent>(intent.extras, SmsCode.CONSENT)
        @Suppress("DEPRECATION")
        if (i == null || runCatching { startActivityForResult(i, 1) }.isFailure) finish()
    }

    @Deprecated("Activity の結果 (この画面は androidx を使っていない)")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val message = data?.getStringExtra(SmsRetriever.EXTRA_SMS_MESSAGE)
        if (resultCode == RESULT_OK && message != null) {
            val code = SmsCode.extract(message)
            if (code != null) SmsCode.received(code)
            else Toast.makeText(this, "SMS の中に認証コードが見つかりませんでした", Toast.LENGTH_SHORT).show()
        }
        finish()
    }
}
