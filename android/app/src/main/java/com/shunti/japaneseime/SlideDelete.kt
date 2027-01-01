package com.shunti.japaneseime

import android.animation.ValueAnimator
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.os.Handler
import android.os.Looper
import android.view.MotionEvent
import android.view.View
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.roundToInt

/**
 * ⌫ を左へスライドして、消す範囲を選ぶ (フォークだけの機能)。右へ戻すと範囲が減り、指を離すとまとめて消す。
 * 押し続けたときも、1 字ずつ消す代わりに範囲を伸ばしていく (消しすぎても、離す前なら右へ戻せる)。
 * 範囲を選べない入力欄 (カーソルの前の字を読めない欄) では、今までどおり押し続けると 1 字ずつ消す。
 *
 * キーボードの View は、⌫ に触れた指をこのクラスに渡す (touch) のと、最後に重ねて描く (draw) だけ。
 */
class SlideDelete(private val v: View, private val h: InputHandler, private val haptic: () -> Unit) {

    /** ⌫ のある所: key = キーの見えている形、left と right = 目盛りの両端、radius = 角の丸み、text = 字の大きさ */
    class Spot(val key: RectF, val left: Float, val right: Float, val radius: Float, val text: Float)

    /** PRESSED = 押しただけ、RANGE = 範囲を選んでいる、REPEAT = 1 字ずつ消している (範囲を選べない欄) */
    private enum class Phase { NONE, PRESSED, RANGE, REPEAT }

    private val dp = v.resources.displayMetrics.density
    private val timers = Handler(Looper.getMainLooper())
    private val range = SlideRange(PER_CHAR * dp)
    private var phase = Phase.NONE
    private var spot: Spot? = null
    private var finger = -1
    private var startX = 0f
    private var startY = 0f
    private var x = 0f
    private var slid = false      // 指をずらした (ずらした後は、止めていても範囲を伸ばさない)
    private var atEdge = false    // 目盛りの左の端まで来た (押さえている間、範囲を伸ばし続ける)
    private var blocked = false   // この欄では範囲を選べない
    private var shown = false     // 範囲を 1 度は見せられた
    private var growing = 0       // 続けて伸ばした (消した) 回数
    private var hapticAt = 0L

    // ---------------------------------------------------------------- 操作
    /** ⌫ の指を受け取ったら true。release = ほかの指で押しているキーを確定する、spotAt = その位置が ⌫ ならその形 */
    fun touch(e: MotionEvent, release: (MotionEvent) -> Unit, spotAt: (Float, Float) -> Spot?): Boolean {
        val i = e.actionIndex
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                finish(true)   // 2 本目の指が触れたら、前の指の分はその時点で決める (ほかのキーと同じ)
                val s = (if (h.settings.slideDelete) spotAt(e.getX(i), e.getY(i)) else null) ?: return false
                if (e.actionMasked == MotionEvent.ACTION_POINTER_DOWN) release(e)
                begin(s, e.getPointerId(i), e.getX(i), e.getY(i))
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                if (phase == Phase.NONE) return false
                val p = e.findPointerIndex(finger)
                if (p >= 0) moved(e.getX(p), e.getY(p))
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                if (phase == Phase.NONE) return false
                if (e.getPointerId(i) == finger) finish(true)   // 離すときの指のぶれで範囲が変わらないように、位置は見ない
                return true
            }
            MotionEvent.ACTION_CANCEL -> finish(false)
        }
        return false
    }

    private fun begin(s: Spot, id: Int, px: Float, py: Float) {
        phase = Phase.PRESSED
        if (open == 0f || spot?.left != s.left) capX = s.key.centerX()
        spot = s
        finger = id
        startX = px
        startY = py
        x = px
        slid = false
        atEdge = false
        blocked = false
        shown = false
        growing = 0
        haptic()
        again(HOLD_MS)
        redraw()
    }

    private fun moved(px: Float, py: Float) {
        val s = spot ?: return
        x = px
        val left = startX - px
        if (phase == Phase.PRESSED && !blocked && left > SLOP * dp && left > abs(py - startY)) enter(byHold = false)
        if (phase != Phase.RANGE) return
        if (!slid && abs(left) > SLOP * dp) {
            slid = true
            timers.removeCallbacks(tick)
            range.slide()
        }
        if (slid) {
            if (range.move(left, maxOf(8 * dp, (s.right - startX) * 0.8f)) && show()) {
                val now = System.currentTimeMillis()
                if (now - hapticAt >= HAPTIC_GAP) { hapticAt = now; haptic() }
            }
            val edge = px <= s.left + EDGE * dp
            if (edge != atEdge) {
                atEdge = edge
                growing = 0
                if (edge) again(EDGE_MS) else timers.removeCallbacks(tick)
            }
        }
        redraw()
    }

    /** 範囲を選び始める。byHold = 指をずらさずに押し続けた */
    private fun enter(byHold: Boolean) {
        val choosing = h.inputState == InputHandler.InputState.SELECTING || h.inputState == InputHandler.InputState.BUNSETSU
        val max = if (blocked) 0 else h.startDeleteRange()
        if (max == 0) {
            blocked = true
            if (byHold) repeatOne()
            return
        }
        timers.removeCallbacks(tick)
        phase = Phase.RANGE
        range.start(max)
        if (!byHold) return
        haptic()
        // 少し長めに押して離しただけでも 1 字は消えるように、1 字から始める (候補を選んでいたときは、読みに戻すのが 1 回分)
        if (!choosing && range.grow(atEdge = false) && !show()) return
        again(GROW_MS)
    }

    /** いまの範囲を入力欄に出す。選べない欄だったら、1 字ずつ消す動きに替える */
    private fun show(): Boolean {
        if (h.showDeleteRange(range.count)) {
            if (range.count > 0) shown = true
            return true
        }
        timers.removeCallbacks(tick)
        blocked = true
        if (shown) return false   // 途中で、ほかの指で候補を確定した・キーボードが閉じた: 指を離しても何も消さない
        phase = Phase.PRESSED
        if (slid) again(HOLD_MS) else repeatOne()
        return false
    }

    private fun repeatOne() {
        phase = Phase.REPEAT
        h.handleBackspace()
        again(wait(growing++))
    }

    private val tick = Runnable {
        when {
            phase == Phase.NONE -> {}
            !v.isShown -> finish(false)   // 押している間にキーボードが閉じた
            phase == Phase.PRESSED -> enter(byHold = true)
            phase == Phase.REPEAT -> repeatOne()
            range.grow(atEdge) && show() -> again(wait(growing++))
        }
        redraw()
    }

    private fun again(ms: Long) {
        timers.removeCallbacks(tick)
        timers.postDelayed(tick, ms)
    }

    private fun finish(delete: Boolean) {
        val p = phase
        if (p == Phase.NONE) return
        phase = Phase.NONE
        finger = -1
        timers.removeCallbacks(tick)
        if (p == Phase.RANGE) h.endDeleteRange(delete) else if (p == Phase.PRESSED && delete) h.handleBackspace()
        redraw()
    }

    // ---------------------------------------------------------------- 表示
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeCap = Paint.Cap.ROUND }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; typeface = JpFont.get(v.context) }
    private val r = RectF()
    private var open = 0f      // 目盛りの出具合 (0 = 出ていない、1 = 出きった)
    private var capX = 0f      // ⌫ のキーを描く位置 (指を少し遅れて追う)
    private var frameAt = 0L   // 前に描いた時刻 (0 = 動いていない)

    private fun redraw() = v.postInvalidateOnAnimation()

    /** 1 画面ぶん進める。残りの差を、経った時間に応じて詰める (画面の更新の速さが違っても、同じ速さで動く)。まだ動くなら true */
    private fun advance(s: Spot): Boolean {
        val now = System.nanoTime()
        val dt = if (frameAt == 0L) 16f else ((now - frameAt) / 1e6f).coerceIn(1f, 48f)
        val half = s.key.width() / 2
        val inRange = phase == Phase.RANGE
        val openTo = if (inRange) 1f else 0f
        val capTo = if (inRange) (s.key.centerX() + x - startX).coerceIn(s.left + 3 * dp + half, s.right - 3 * dp - half) else s.key.centerX()
        val still = !ValueAnimator.areAnimatorsEnabled()   // 端末の設定でアニメーションを切っている
        open = ease(open, openTo, dt, if (still) 0f else OPEN_MS, 0.004f)
        capX = ease(capX, capTo, dt, if (still) 0f else if (inRange) FOLLOW_MS else OPEN_MS, 0.25f)
        val moving = open != openTo || capX != capTo
        frameAt = if (moving) now else 0L
        return moving
    }

    fun draw(canvas: Canvas, theme: Map<String, Int>) {
        val s = spot ?: return
        val moving = advance(s)
        if (phase == Phase.NONE && !moving) { spot = null; return }
        val panel = theme.getValue("panelBg")
        val top = s.key.top - 3 * dp
        val bottom = s.key.bottom + 3 * dp
        fill.color = panel
        canvas.drawRect(s.key.left - 1, top, s.key.right + 1, bottom, fill)   // 下に描いてある ⌫ を隠す (capX の位置に描き直すので、2 つ見えないように)
        if (open > 0f) {
            // その段のキーを薄くして、目盛りの帯を出す
            fill.alpha = (255 * open).roundToInt()
            canvas.drawRect(s.left, top, s.right, bottom, fill)
            fill.color = theme.getValue("specialBg")
            fill.alpha = (255 * open).roundToInt()
            r.set(s.left + 3 * dp, s.key.top, s.right - 3 * dp, s.key.bottom)
            canvas.drawRoundRect(r, s.radius, s.radius, fill)
            drawMarks(canvas, s, theme)
        }
        // ⌫ のキー。目盛りが出るにつれて強調色にする
        fill.color = WallpaperDark.mix(theme.getValue(if (phase == Phase.NONE) "specialBg" else "funcBg"), theme.getValue("accent"), open)
        r.set(s.key)
        r.offset(capX - s.key.centerX(), 0f)
        WallpaperDark.drawKey(canvas, r, s.radius, dp, fill, false)
        text.textSize = s.text
        text.color = WallpaperDark.mix(theme.getValue("textPrimary"), theme.getValue("onAccent"), open)
        canvas.drawText("⌫", capX, s.key.centerY() - (text.descent() + text.ascent()) / 2, text)
        if (moving) redraw()
    }

    /** 目盛り: ⌫ に近いほど長くする。選んだ範囲 (⌫ から元の位置まで) は強調色 */
    private fun drawMarks(canvas: Canvas, s: Spot, theme: Map<String, Int>) {
        val gap = PER_CHAR * dp
        val home = s.key.centerX()
        val soft = theme.getValue("textSecondary")
        val strong = theme.getValue("accent")
        line.strokeWidth = 1.5f * dp
        var mx = home - gap * ((home - s.left - 12 * dp) / gap).toInt()
        while (mx < s.right - 10 * dp) {
            val near = (mx - capX) / (2.6f * gap)
            val len = (5 + 7 * exp(-near * near)) * dp
            val on = mx > capX && mx <= home
            line.color = if (on) strong else soft
            line.alpha = ((if (on) 255 else 150) * open * open).roundToInt()   // キーの字が薄れてから出す
            canvas.drawLine(mx, s.key.centerY() - len, mx, s.key.centerY() + len, line)
            mx += gap
        }
    }

    companion object {
        private const val PER_CHAR = 16f       // 1 字ぶんの指の動き (dp)
        private const val SLOP = 10f           // これだけ動いたらスライド (dp)
        private const val EDGE = 14f           // 左の端とみなす幅 (dp)
        private const val HOLD_MS = 300L       // 押し続けて目盛りが出るまで
        private const val GROW_MS = 350L       // 目盛りが出てから、範囲が伸び始めるまで (この間にスライドを始められる)
        private const val EDGE_MS = 150L
        private const val HAPTIC_GAP = 25L
        private const val OPEN_MS = 60f        // 目盛りの出入りと、⌫ が元の位置へ戻る速さ
        private const val FOLLOW_MS = 14f      // ⌫ が指を追う速さ

        /** n 回目の後、次に伸ばす (消す) までの間。続けるほど速く */
        internal fun wait(n: Int): Long = if (n < 8) 90 else if (n < 30) 50 else 30

        /** from を to に近づける。残りの差は ms ごとに約 1/3 になる。差が near より小さければ to にする */
        internal fun ease(from: Float, to: Float, dt: Float, ms: Float, near: Float): Float {
            if (ms <= 0f || abs(to - from) < near) return to
            return to + (from - to) * exp(-dt / ms)
        }
    }
}

/** 指の位置から消す字数を決める計算 (SlideDelete)。perChar = 1 字ぶんの指の動き */
class SlideRange(private val perChar: Float) {
    var count = 0
        private set
    private var max = 0
    private var held = 0         // 押し続けて伸ばした字数 (指の元の位置での字数)
    private var per = perChar
    private var grewAtEdge = false

    fun start(max: Int) {
        this.max = max
        count = 0
        held = 0
        per = perChar
        grewAtEdge = false
    }

    /** 1 字伸ばす。もう伸ばせなければ false */
    fun grow(atEdge: Boolean): Boolean {
        if (count >= max) return false
        count++
        if (atEdge) grewAtEdge = true else held = count
        return true
    }

    /** 指をずらし始めた。押しただけの 1 字は数えず、元の位置に戻せば何も消さないようにする */
    fun slide() {
        if (held <= 1) held = 0
    }

    /** left = 元の位置から左へ動いた長さ (右なら負)、room = 右へ動かせる長さ。字数が変わったら true */
    fun move(left: Float, room: Float): Boolean {
        if (grewAtEdge) {   // 左の端で伸ばした分も、指を元の位置へ戻すまでの間に均等に減らす
            if (left > 0 && count > held) per = left / (count - held)
            grewAtEdge = false
        }
        val at = if (left >= 0) held + left / per else held * (1 + left / room)
        if (abs(at - count) < STAY) return false   // 境目で指が震えても、行ったり来たりしないように
        val n = at.roundToInt().coerceIn(0, max)
        if (n == count) return false
        count = n
        return true
    }

    companion object {
        private const val STAY = 0.6f

        /**
         * カーソルの前の字 before のうち、選べる範囲。ウェブページの欄では今の行 (段落) の中だけにする。WordPress のブロックエディタは
         * 本文全体が 1 つの欄で、選択がほかのブロックまで届くとブロックの選択に切り替わり、カーソルが消えて打てなくなる
         */
        fun reach(before: String, web: Boolean): String = if (web) before.substringAfterLast('\n') else before
    }
}

/** ⌫ をスライドして消す範囲を選ぶ (既定はオフ) */
internal var Settings.slideDelete: Boolean
    get() = prefs.getBoolean("slideDelete", false)
    set(v) = prefs.edit().putBoolean("slideDelete", v).apply()
