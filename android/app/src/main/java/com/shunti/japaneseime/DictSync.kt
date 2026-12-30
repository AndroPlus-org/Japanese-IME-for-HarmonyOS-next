package com.shunti.japaneseime

import android.content.Context
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import java.io.File
import java.io.FileNotFoundException
import java.security.MessageDigest
import java.util.concurrent.Executors

/**
 * 辞書の同期 (フォークだけの機能。Windows 版の「ほかの端末と同期」と同じファイルを使う)。
 * 利用者が Android のファイル選択で選んだ 1 つのファイル (Google ドライブなど) を通して、ユーザー辞書をほかの端末とそろえる。
 * 送り届けるのは Google ドライブなどのアプリで、このアプリは通信しない (インターネットの権限も持たない)。
 * まとめ方の決まりは desktop/core/dict_sync.h。ここは、選んだファイルを写しに読み、まとめた後で書き戻すだけ
 */
object DictSync {
    /** 結果の番号 (desktop/core/dict_sync.h の Code と同じ順) */
    enum class Code { OK, NOT_SET_UP, FILE_MISSING, FILE_UNREADABLE, FILE_BROKEN, NOT_SYNC_FILE, NEWER_FORMAT, DICT_UNREADABLE, DICT_WRITE_FAILED, FILE_WRITE_FAILED, BUSY }
    enum class Deletes { HOLD, SEND, RESTORE }
    class Result(val code: Code, val added: Int = 0, val changed: Int = 0, val removed: Int = 0, val sent: Int = 0, val held: Int = 0)

    private const val EVERY_MS = 15 * 60_000L     // 変わっていなくても、使っている間はこの間隔で見る
    private const val SOON_MS = 60_000L           // 辞書を変えた後・失敗した後はこの間隔
    private const val REPAIR_MS = 30 * 60_000L    // 壊れたままこれだけたったら、書いている途中ではない

    private val worker = Executors.newSingleThreadExecutor { r -> Thread({
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND)
        r.run()
    }, "dict-sync") }
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var running = false
    private var lastAt = 0L
    private var lastVersion = -1
    private var lastOk = false
    private var brokenAt = 0L

    private fun prefs(c: Context) = c.applicationContext.getSharedPreferences("dict_sync", Context.MODE_PRIVATE)
    fun uri(c: Context): Uri? = prefs(c).getString("uri", null)?.let(Uri::parse)
    fun name(c: Context): String = prefs(c).getString("name", "") ?: ""
    fun okAt(c: Context): Long = prefs(c).getLong("okAt", 0)
    fun lastCode(c: Context): Code = Code.values().getOrElse(prefs(c).getInt("code", 0)) { Code.OK }
    fun held(c: Context): Int = prefs(c).getInt("held", 0)
    fun autoWords(c: Context): Boolean = prefs(c).getBoolean("autoWords", false)
    fun setAutoWords(c: Context, on: Boolean) = prefs(c).edit().putBoolean("autoWords", on).apply()

    /** 同期するファイルを決める (null = やめる)。辞書と、選んでいたファイルの中身はそのまま */
    fun setFile(c: Context, u: Uri?, name: String = "") {
        val cr = c.contentResolver
        val flags = android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION or android.content.Intent.FLAG_GRANT_WRITE_URI_PERMISSION
        val old = uri(c)
        if (old != null && old != u) runCatching { cr.releasePersistableUriPermission(old, flags) }
        prefs(c).edit().apply {
            if (u == null) { remove("uri"); remove("name"); remove("code"); remove("held"); remove("okAt") }
            else putString("uri", u.toString()).putString("name", name)
        }.apply()
        brokenAt = 0
        lastAt = 0
    }

    /** キーボードを開いた・閉じたとき。変えることがありそうなときだけ、裏で同期する */
    fun auto(c: Context) {
        val app = c.applicationContext
        if (running || uri(app) == null) return
        val now = SystemClock.elapsedRealtime()
        val changed = UserDict.get(app).version != lastVersion
        val wait = if (changed || !lastOk) SOON_MS else EVERY_MS
        if (lastAt != 0L && now - lastAt < wait) return
        start(app) {}
    }

    /** 今すぐ同期。done は画面のスレッドで呼ぶ */
    fun start(c: Context, u: Uri? = uri(c), deletes: Deletes = Deletes.HOLD, repair: Boolean = false, record: Boolean = true, done: (Result) -> Unit) {
        val app = c.applicationContext
        running = true
        worker.execute {
            val r = runCatching { run(app, u, deletes, repair) }.getOrElse { Result(Code.BUSY) }
            main.post {
                running = false
                lastAt = SystemClock.elapsedRealtime()
                lastOk = r.code == Code.OK
                lastVersion = UserDict.get(app).version
                if (record && uri(app) != null) record(app, r)
                done(r)
            }
        }
    }

    fun record(c: Context, r: Result) = prefs(c).edit().putInt("code", r.code.ordinal).putInt("held", r.held).apply {
        if (r.code == Code.OK) putLong("okAt", System.currentTimeMillis())
    }.apply()

    private fun run(c: Context, u: Uri?, deletes: Deletes, askedRepair: Boolean): Result {
        if (u == null) return Result(Code.NOT_SET_UP)
        val work = File(c.filesDir, "dict_sync").apply { mkdirs() }
        val copy = File(work, "file.json")
        val dict = UserDict.get(c)
        val now = SystemClock.elapsedRealtime()
        val repair = askedRepair || (brokenAt != 0L && now - brokenAt >= REPAIR_MS)
        var added = 0; var changed = 0; var removed = 0
        try {
            repeat(3) {
                val before = read(c, u, copy).let { (hash, err) -> hash ?: return Result(err) }
                // 辞書を書き換えるのは端末の中の写しだけを相手にする短い間。その間だけ、登録などを待たせる
                val r = dict.exclusive { result(nativeSync(c.filesDir.path, copy.path, autoWords(c), repair, deletes.ordinal)) }
                if (r.code != Code.OK) {
                    brokenAt = if (r.code != Code.FILE_BROKEN) 0 else if (brokenAt == 0L) now else brokenAt
                    return r
                }
                brokenAt = 0
                added += r.added; changed += r.changed; removed += r.removed
                val all = Result(Code.OK, added, changed, removed, r.sent, r.held)
                if (hash(copy.readBytes()) == before) return all   // 送る変更が無い
                // その間にほかの端末の分が届いていたら、読み直してまとめ直す
                val check = File(work, "check.json")
                val latest = read(c, u, check).first
                check.delete()
                if (latest == before) return if (write(c, u, copy.readBytes())) all else Result(Code.FILE_WRITE_FAILED, added, changed, removed, 0, r.held)
            }
            return Result(Code.BUSY)
        } finally {
            copy.delete()
        }
    }

    private fun result(v: IntArray) = Result(Code.values().getOrElse(v[0]) { Code.BUSY }, v[1], v[2], v[3], v[4], v[5])

    private fun hash(b: ByteArray) = MessageDigest.getInstance("SHA-256").digest(b).joinToString("") { "%02x".format(it) }

    /** 選んだファイルを写しに読む。(中身のハッシュ, 読めなかった理由) */
    private fun read(c: Context, u: Uri, to: File): Pair<String?, Code> = try {
        val b = c.contentResolver.openInputStream(u)?.use { it.readBytes() }
        if (b == null) null to Code.FILE_UNREADABLE
        else { to.writeBytes(b); hash(b) to Code.OK }
    } catch (e: FileNotFoundException) { null to Code.FILE_MISSING
    } catch (e: SecurityException) { null to Code.FILE_MISSING   // ファイルを消した・使う許可が無くなった
    } catch (e: Exception) { null to Code.FILE_UNREADABLE }

    private fun write(c: Context, u: Uri, b: ByteArray): Boolean {
        for (mode in listOf("wt", "rwt", "w")) {   // 短くなった中身の後ろに前の字が残らないように、切り詰める書き方から試す
            val ok = runCatching { c.contentResolver.openOutputStream(u, mode)?.use { it.write(b); true } ?: false }
            if (ok.getOrDefault(false)) return true
        }
        return false
    }

    @JvmStatic private external fun nativeSync(dir: String, file: String, autoWords: Boolean, repair: Boolean, deletes: Int): IntArray

    init { System.loadLibrary("kkc") }
}
