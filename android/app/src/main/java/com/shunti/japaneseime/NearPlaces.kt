package com.shunti.japaneseime

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import android.location.LocationRequest
import android.os.Build
import android.os.Bundle
import android.os.CancellationSignal
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import java.util.concurrent.Executor
import java.util.function.Consumer
import kotlin.math.cos
import kotlin.math.hypot

/**
 * 近くの駅・市区町村を候補に出す (よこは → 横浜駅・横浜市。フォークだけの機能。はじめはオフ)。
 * 表は near_places.tsv (作り方は tools/near_places)。探し方の決まりは Windows 版の desktop/core/near_places.h と同じ。
 * いる場所はメモリの中だけに置き、ファイルに書かず、外へ送らない。選んでも学習・文の流れ・提案の記録に残さない
 */
object NearPlaces {
    const val KIND = 21                    // 提案の種類 (InputHandler.suggestions)
    private const val FAR_KM = 30.0        // これより遠い所は出さない
    private const val EVERY_MS = 15 * 60_000L   // 取り直す間隔
    private const val RETRY_MS = 60_000L        // 取れなかったときに、次に試すまで
    private const val KEEP_MS = 60 * 60_000L    // 取り直せないまま、この時間がたったら使わない
    private const val WAIT_MS = 30_000L

    internal class Place(val reading: String, val surface: String, val km: Double)

    @Volatile private var around: List<Place> = emptyList()   // 近い順

    // ---------------------------------------------------------------- 探す
    /** 表の行 (読み、表記、緯度、経度。1/1000 度) から、近い所だけを抜き出して覚える */
    internal fun setHere(lines: Sequence<String>, lat: Double, lng: Double) {
        val wide = cos(Math.toRadians(lat))
        around = lines.mapNotNull { line ->
            val t = line.split('\t')
            val y = t.getOrNull(2)?.toIntOrNull() ?: return@mapNotNull null
            val x = t.getOrNull(3)?.toIntOrNull() ?: return@mapNotNull null
            val km = hypot((x / 1000.0 - lng) * wide, y / 1000.0 - lat) * 111.2
            if (km <= FAR_KM) Place(t[0], t[1], km) else null
        }.sortedBy { it.km }.toList()
    }

    internal fun clear() { around = emptyList() }

    /** いちばん近い駅 (設定の画面で、どこだと思っているかを見せる) */
    fun stations(max: Int): List<String> = around.asSequence().map { it.surface }.filter { it.endsWith("駅") }.distinct().take(max).toList()

    // 打ちかけの子音の次に来るかな
    private val NEXT = mapOf(
        'k' to "かきくけこ", 's' to "さしすせそ", 't' to "たちつてとっ", 'n' to "なにぬねのん", 'h' to "はひふへほ", 'm' to "まみむめも", 'y' to "やゆよ",
        'r' to "らりるれろ", 'w' to "わを", 'g' to "がぎぐげご", 'z' to "ざじずぜぞ", 'j' to "じ", 'd' to "だぢづでど", 'b' to "ばびぶべぼ", 'p' to "ぱぴぷぺぽ",
        'c' to "ち", 'f' to "ふ",
    )

    /**
     * 読みが reading で始まる所を近い順に。短い読みはふつうの言葉の打ち始めにも当たるので、近い所だけを少なく出す。
     * 終わりの英字 (よこh) は打ちかけのローマ字
     */
    fun find(reading: String): List<String> {
        val kana = reading.trimEnd { it in 'a'..'z' }
        val n = kana.length
        if (n < 2 || around.isEmpty()) return emptyList()
        val next = if (n == reading.length) null else NEXT[reading[n]] ?: return emptyList()
        val far = if (n == 2) 15.0 else if (n == 3) 25.0 else FAR_KM
        val max = if (n == 2) 2 else 3
        val out = LinkedHashSet<String>()
        // 駅の名前を全部打ったところを先に。「駅」の無い名前 (品川) も
        if (next == null) for (p in around) {
            if (p.km > far) break
            if (!p.surface.endsWith("駅") || p.reading.length != n + 2 || !p.reading.startsWith(kana)) continue
            out.add(p.surface.dropLast(1))
            out.add(p.surface)
        }
        for (p in around) {
            if (p.km > far || out.size >= max) break
            if (!p.reading.startsWith(kana)) continue
            if (next != null && (p.reading.length <= n || p.reading[n] !in next)) continue
            out.add(p.surface)
        }
        return out.take(max)
    }

    /** 提案に出す分。初めの 3 つの候補にあるものは出さず、後ろの方にあるものは候補から外して提案の場所まで前に出す */
    fun pick(reading: String, cands: MutableList<String>): List<Pair<Int, String>> {
        val front = cands.take(3)
        val found = find(reading).filter { it !in front && !Suppressed.hidden(reading, it) }
        cands.removeAll(found.toSet())
        return found.map { KIND to it }
    }

    // ---------------------------------------------------------------- いる場所を調べる
    fun allowed(c: Context) = c.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED

    private val main by lazy { Handler(Looper.getMainLooper()) }   // 試験 (端末なし) でも読み込めるように、使うときに作る
    @Volatile private var on = false
    private var gotAt = 0L      // いる場所が分かった時 (起動からの時間)
    private var triedAt = 0L    // 調べ始めた時
    var changed: (() -> Unit)? = null   // 設定の画面の表示を直す

    /** 使う設定なら、ときどき調べ直す (キーボードを出したときに呼ぶ)。使わないなら忘れる。run = 表を読むのに使う */
    fun sync(c: Context, use: Boolean, run: Executor) {
        val app = c.applicationContext
        on = use && allowed(app)
        val now = SystemClock.elapsedRealtime()
        if (!on) {
            clear()
            gotAt = 0L
            triedAt = 0L
            return
        }
        if (gotAt != 0L && now - gotAt > KEEP_MS) { clear(); gotAt = 0L }
        if (gotAt != 0L && now - gotAt < EVERY_MS || triedAt != 0L && now - triedAt < RETRY_MS) return
        triedAt = now
        runCatching { ask(app, run) }   // 位置情報の仕組みが無い端末などでは何もしない
    }

    @SuppressLint("MissingPermission")   // sync で許可を確かめてから呼ぶ
    private fun ask(app: Context, run: Executor) {
        val m = app.getSystemService(LocationManager::class.java) ?: return
        val last = m.getProviders(true).mapNotNull { p -> runCatching { m.getLastKnownLocation(p) }.getOrNull() }.maxByOrNull { it.elapsedRealtimeNanos }
        if (last != null && age(last) < EVERY_MS) { found(app, last, run); return }
        val names = m.getProviders(true)
        // おおまかな位置の許可で使えるもの。無ければ端末の位置情報がオフ
        val usable = when {
            Build.VERSION.SDK_INT >= 31 -> listOf("fused", LocationManager.NETWORK_PROVIDER, LocationManager.GPS_PROVIDER)
            else -> listOf(LocationManager.NETWORK_PROVIDER)
        }
        val p = usable.firstOrNull { it in names } ?: return
        val got = Consumer<Location?> { l -> if (l != null) found(app, l, run) }
        if (Build.VERSION.SDK_INT >= 31) {
            val how = LocationRequest.Builder(EVERY_MS).setQuality(LocationRequest.QUALITY_LOW_POWER).setDurationMillis(WAIT_MS).build()
            m.getCurrentLocation(p, how, CancellationSignal(), app.mainExecutor, got)
        } else if (Build.VERSION.SDK_INT >= 30) {
            m.getCurrentLocation(p, CancellationSignal(), app.mainExecutor, got)
        } else {
            val l = object : LocationListener {
                override fun onLocationChanged(l: Location) = got.accept(l)
                @Deprecated("Android 10 から呼ばれない") override fun onStatusChanged(p: String?, s: Int, e: Bundle?) {}
                override fun onProviderEnabled(p: String) {}
                override fun onProviderDisabled(p: String) {}
            }
            @Suppress("DEPRECATION") m.requestSingleUpdate(p, l, Looper.getMainLooper())
            main.postDelayed({ m.removeUpdates(l) }, WAIT_MS)
        }
    }

    private fun age(l: Location) = SystemClock.elapsedRealtime() - l.elapsedRealtimeNanos / 1_000_000

    private fun found(app: Context, l: Location, run: Executor) {
        if (!on) return
        gotAt = SystemClock.elapsedRealtime() - age(l).coerceAtLeast(0L)
        val lat = l.latitude
        val lng = l.longitude
        run.execute {
            runCatching { app.assets.open("near_places.tsv").bufferedReader().useLines { setHere(it, lat, lng) } }
            if (!on) clear()   // 読んでいる間にオフにされた
            main.post { changed?.invoke() }
        }
    }

    /** 設定の画面に出す、今の様子 */
    fun status(c: Context, use: Boolean): String {
        if (!use || !allowed(c)) return ""
        val near = stations(3)
        if (near.isNotEmpty()) return "今の近くの駅: " + near.joinToString("・")
        val m = c.getSystemService(LocationManager::class.java)
        if (m == null || m.getProviders(true).none { it != LocationManager.PASSIVE_PROVIDER }) return "端末の位置情報がオフになっています"
        return if (gotAt != 0L) "近くに駅がありません" else "いる場所を調べています"
    }
}

/** 設定: 近くの駅・市区町村を候補に出す */
internal var Settings.nearPlaces: Boolean
    get() = prefs.getBoolean("near_places", false)
    set(v) = prefs.edit().putBoolean("near_places", v).apply()
