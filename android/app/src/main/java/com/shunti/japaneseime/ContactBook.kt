package com.shunti.japaneseime

import android.Manifest
import android.content.ContentResolver
import android.content.Context
import android.content.pm.PackageManager
import android.database.ContentObserver
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.ContactsContract
import android.provider.ContactsContract.CommonDataKinds.Email
import android.provider.ContactsContract.CommonDataKinds.Nickname
import android.provider.ContactsContract.CommonDataKinds.StructuredName
import java.text.Normalizer
import java.util.concurrent.Executor

/**
 * 連絡先の名前とメールアドレスを候補に出す (フォークだけの機能。はじめはオフ)。
 * 読んだ内容はメモリの中だけに置き、ファイルには書かない。選んでも学習・文の流れ・提案の記録に残さない。
 * 名前は、打った読み (ふりがな) のほか、変換の候補に姓・名があるか (山田) でも探す。ふりがなの無い連絡先が多いため
 */
object ContactBook {
    const val KIND = 20            // 提案の種類 (InputHandler.suggestions)
    private const val MAX_ROWS = 20_000
    private const val MAX_OUT = 6
    private const val KEEP_MS = 30 * 60_000L

    class Person(
        val full: String, val family: String = "", val given: String = "", val nick: String = "",
        val rFamily: String = "", val rGiven: String = "", val emails: List<String> = emptyList(), val me: Boolean = false,
    ) {
        internal val rFull = rFamily + rGiven
        internal val names = listOf(full, squeeze(full), family, given, nick).filter { it.isNotEmpty() }.toHashSet()
        internal val latin = listOf(full, family, given, nick).filter { s -> s.isNotEmpty() && s.all { it.code < 128 } }.map { it.lowercase() }
        internal fun shown() = if (full.any { it.code >= 128 }) squeeze(full) else full
    }

    @Volatile private var people: List<Person> = emptyList()
    val size get() = people.size
    val hasMe get() = people.any { it.me }

    internal fun set(p: List<Person>) { people = p.sortedByDescending { it.me } }   // 自分を先に

    // ---------------------------------------------------------------- 探す
    /** 打っている読みと変換の候補に合う人の、名前とメールアドレス */
    fun suggest(reading: String, cands: List<String>): List<Pair<Int, String>> {
        if (people.isEmpty() || reading.length < 2) return emptyList()
        val r = kana(reading)
        val top = cands.take(8).toHashSet()
        val hit = people.map { it to score(it, r, top) }.filter { it.second > 0 }.sortedByDescending { it.second }.take(MAX_OUT)
        val out = LinkedHashSet<String>()
        for ((p, _) in hit) {
            if (p.shown() != cands.firstOrNull() && p.shown().isNotEmpty()) out.add(p.shown())
            out.addAll(p.emails.take(2))
        }
        return out.take(MAX_OUT).map { KIND to it }
    }

    private fun score(p: Person, r: String, top: Set<String>): Int {
        val s = when {
            p.rFull.isNotEmpty() && r == p.rFull -> 6
            r == p.rFamily || r == p.rGiven -> 5
            p.names.any { it in top } -> 4
            p.rFamily.isNotEmpty() && r.length > p.rFamily.length && p.rFull.startsWith(r) -> 3   // やまだた
            p.latin.any { it == r } -> 5
            else -> 0
        }
        return if (s > 0 && p.me) s + 1 else s
    }

    private val TOKEN = Regex("(?:^|[^A-Za-z0-9._%+@-])([A-Za-z0-9._%+-]{2,}@?[A-Za-z0-9.-]*)$")

    /** 打った英字 (2 字から) で始まるメールアドレス。自分のものが先 */
    fun emailsFrom(keys: String): List<String> {
        if (people.isEmpty() || keys.length < 2) return emptyList()
        return people.asSequence().flatMap { it.emails }.filter { it.length > keys.length && it.startsWith(keys, ignoreCase = true) }.distinct().take(4).toList()
    }

    /** 入力欄に英字で打っているメールアドレスの続き。before = カーソルの前の字。残りの字 → 全体 */
    fun emailRest(before: String): Map<String, String> {
        if (people.isEmpty()) return emptyMap()
        val t = (TOKEN.find(before) ?: return emptyMap()).groupValues[1]
        return emailsFrom(t).associateBy { it.substring(t.length) }
    }

    /**
     * 変換中の候補に足す分。keys = 打ったキー (ローマ字で「ほ」と打っても ho で探す)。
     * 2 字だけのときはふつうの言葉の打ち始めにも当たるので、2 つまでにして、ほかの提案の後ろに置く
     */
    fun withContacts(reading: String, cands: List<String>, keys: String, others: List<Pair<Int, String>>): List<Pair<Int, String>> {
        val named = suggest(reading, cands)
        val mails = emailsFrom(keys).map { KIND to it }
        return (if (keys.length > 2) named + mails + others else named + others + mails.take(2)).distinct()
    }

    /** 自分のメールアドレス (メールアドレスの欄に入ったときに出す) */
    fun mine(): List<String> = people.filter { it.me }.flatMap { it.emails }.distinct().take(3)

    // ---------------------------------------------------------------- 読む
    fun allowed(c: Context) = c.checkSelfPermission(Manifest.permission.READ_CONTACTS) == PackageManager.PERMISSION_GRANTED

    @Volatile private var loadedAt = 0L
    @Volatile private var dirty = true
    private var observer: ContentObserver? = null

    /** 使う設定なら読んでおく (変わったか、30 分たったら読み直す)。使わないなら忘れる。run = 裏で動かす */
    fun sync(c: Context, on: Boolean, run: Executor) {
        val app = c.applicationContext
        if (!on || !allowed(app)) {
            observer?.let { app.contentResolver.unregisterContentObserver(it) }
            observer = null
            people = emptyList()
            loadedAt = 0L
            dirty = true
            return
        }
        if (observer == null) runCatching {
            val o = object : ContentObserver(Handler(Looper.getMainLooper())) { override fun onChange(self: Boolean) { dirty = true } }
            app.contentResolver.registerContentObserver(ContactsContract.Contacts.CONTENT_URI, true, o)
            observer = o
        }
        val now = SystemClock.elapsedRealtime()
        if (!dirty && loadedAt != 0L && now - loadedAt < KEEP_MS) return
        dirty = false
        loadedAt = now
        run.execute {
            val read = runCatching {
                val r = app.contentResolver
                read(r, Uri.withAppendedPath(ContactsContract.Profile.CONTENT_URI, ContactsContract.Contacts.Data.CONTENT_DIRECTORY), true) +
                    read(r, ContactsContract.Data.CONTENT_URI, false)
            }
            // 読んでいる間にオフにされていたら入れない
            if (loadedAt != 0L) read.onSuccess { set(it) }.onFailure { loadedAt = 0L }
        }
    }

    private fun read(r: ContentResolver, uri: Uri, me: Boolean): List<Person> {
        class B { var full = ""; var family = ""; var given = ""; var nick = ""; var rf = ""; var rg = ""; val mails = LinkedHashSet<String>() }
        val by = LinkedHashMap<Long, B>()
        val cols = arrayOf(ContactsContract.Data.CONTACT_ID, ContactsContract.Data.MIMETYPE, ContactsContract.Data.DATA1,
            StructuredName.FAMILY_NAME, StructuredName.GIVEN_NAME, StructuredName.PHONETIC_FAMILY_NAME, StructuredName.PHONETIC_GIVEN_NAME)
        val where = ContactsContract.Data.MIMETYPE + " IN (?,?,?)"
        val kinds = arrayOf(StructuredName.CONTENT_ITEM_TYPE, Email.CONTENT_ITEM_TYPE, Nickname.CONTENT_ITEM_TYPE)
        r.query(uri, cols, where, kinds, null)?.use { q ->
            var n = 0
            while (q.moveToNext() && n++ < MAX_ROWS) {
                val b = by.getOrPut(if (me) 0L else q.getLong(0)) { B() }
                fun s(i: Int) = q.getString(i)?.trim() ?: ""
                when (q.getString(1)) {
                    StructuredName.CONTENT_ITEM_TYPE -> if (b.full.isEmpty() || b.rf.isEmpty() && s(5).isNotEmpty()) {
                        b.full = s(2); b.family = s(3); b.given = s(4); b.rf = kana(s(5)); b.rg = kana(s(6))
                    }
                    Email.CONTENT_ITEM_TYPE -> if ('@' in s(2)) b.mails.add(s(2))
                    Nickname.CONTENT_ITEM_TYPE -> if (b.nick.isEmpty()) b.nick = s(2)
                }
            }
        }
        return by.values.filter { it.full.isNotEmpty() || it.mails.isNotEmpty() }
            .map { Person(it.full, it.family, it.given, it.nick, it.rf, it.rg, it.mails.toList(), me) }
    }

    /** ふりがなをひらがなにそろえる (カタカナ・半角カタカナ・間の空白) */
    internal fun kana(s: String): String = UserDict.toHiragana(Normalizer.normalize(s, Normalizer.Form.NFKC)).lowercase().filter { !it.isWhitespace() }

    /** 「山田 太郎」→「山田太郎」 */
    internal fun squeeze(s: String) = if (s.any { it.code >= 128 }) s.filter { !it.isWhitespace() } else s
}

/** 設定: 連絡先の名前とメールアドレスを候補に出す */
internal var Settings.contacts: Boolean
    get() = prefs.getBoolean("contacts", false)
    set(v) = prefs.edit().putBoolean("contacts", v).apply()
