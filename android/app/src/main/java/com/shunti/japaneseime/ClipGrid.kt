package com.shunti.japaneseime

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapShader
import android.graphics.Canvas
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.graphics.Shader
import android.os.Build
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.text.TextUtils
import android.util.LruCache
import android.view.MotionEvent
import android.view.VelocityTracker
import android.view.View
import android.view.ViewConfiguration
import android.widget.OverScroller
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import kotlin.math.abs

/**
 * ⚙ のメニューのクリップボードの履歴を、カードにして 2 列以上に並べる (フォークだけの機能)。
 * 文のカードは中身に合わせた高さ (4 行まで)、画像・動画は絵をカードいっぱいに出す。
 * 並べ方と字の折り返しは、履歴か幅が変わったときだけ作る。絵は裏で読む (動かしている間に描画を待たせない)。
 */
class ClipGrid(private val view: View, private val loadThumb: (ClipStore.Clip) -> Bitmap?) {

    /** box は一覧の左上からの位置 */
    class Cell(val clip: ClipStore.Clip, val box: RectF, val body: StaticLayout?, val foot: String)

    private val dp = view.resources.displayMetrics.density
    private val face = JpFont.get(view.context)
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
    private val bodyText = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { typeface = face; textSize = 13 * dp }
    private val footText = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { typeface = face; textSize = 10 * dp }
    private val rect = RectF()
    private val path = Path()

    private var cells: List<Cell> = emptyList()
    private var cardW = 0f   // カードの幅。box.width() は置いた位置で端数が変わるので、比べるのには使わない
    private val shaders = LruCache<Long, Shader>(24)
    private val asked = HashSet<Long>()   // 絵を読んでいる途中のもの。読めなかったものも残して、何度も読みに行かない

    var height = 0f
        private set

    fun layout(clips: List<ClipStore.Clip>, width: Float) {
        val cols = columns(width / dp)
        val cw = (width - 2 * SIDE * dp - (cols - 1) * GAP * dp) / cols
        val old = if (cw == cardW) cells.associateBy { it.clip.id } else emptyMap()
        if (cw != cardW) shaders.evictAll()
        cardW = cw
        val made = clips.map { c ->
            val foot = foot(c)
            val body = if (c.kind == 1 || c.kind == 2) null
                else old[c.id]?.takeIf { it.clip === c }?.body ?: body(c, cw - 2 * PAD * dp)
            val h = if (body == null) cw * MEDIA_RATIO else body.height + 2 * PAD * dp + if (foot.isEmpty()) 0f else FOOT * dp
            Cell(c, RectF(0f, 0f, cw, maxOf(h, MIN_H * dp)), body, foot)
        }
        val at = place(made.map { it.box.height() }, cols, GAP * dp)
        for ((i, c) in made.withIndex()) c.box.offsetTo(SIDE * dp + at[i].first * (cw + GAP * dp), at[i].second)
        cells = made
        height = made.maxOfOrNull { it.box.bottom } ?: 0f
    }

    /** x・y は一覧の左上からの位置 */
    fun at(x: Float, y: Float): Cell? = cells.firstOrNull { it.box.contains(x, y) }

    /** 一覧の左上を縦 top に置いて、画面の from から to までに見えるカードだけを描く */
    fun draw(canvas: Canvas, theme: Map<String, Int>, top: Float, from: Float, to: Float, pressed: Long?) {
        for (c in cells) {
            if (c.box.bottom + top < from || c.box.top + top > to) continue
            canvas.save()
            canvas.translate(c.box.left, c.box.top + top)
            drawCell(canvas, theme, c, c.clip.id == pressed)
            canvas.restore()
        }
    }

    private fun drawCell(canvas: Canvas, theme: Map<String, Int>, c: Cell, pressed: Boolean) {
        val w = c.box.width()
        val h = c.box.height()
        val r = 10 * dp
        rect.set(0f, 0f, w, h)
        paint.color = theme.getValue(if (pressed) "funcBg" else if (c.clip.pinned) "accentSoft" else "keyBg")
        canvas.drawRoundRect(rect, r, r, paint)
        if (c.body != null) {
            bodyText.color = theme.getValue("textPrimary")
            canvas.save()
            canvas.translate(PAD * dp, PAD * dp)
            c.body.draw(canvas)
            canvas.restore()
            if (c.foot.isNotEmpty()) {
                footText.color = theme.getValue(if (c.clip.pinned) "accentStrong" else "textSecondary")
                canvas.drawText(c.foot, PAD * dp, h - PAD * dp, footText)
            }
            return
        }
        val s = shader(c)
        if (s != null) {
            paint.color = 0xFF000000.toInt()
            paint.shader = s
            canvas.drawRoundRect(rect, r, r, paint)
            paint.shader = null
        }
        if (c.clip.kind == 2) playMark(canvas, w / 2, h / 2, minOf(w, h) * 0.18f)
        // 絵の左下に、固定・動画の長さ (絵が読めないときは種類も)
        val tag = listOf(if (s == null) KINDS[c.clip.kind] else "", c.foot).filter { it.isNotEmpty() }.joinToString("  ")
        if (tag.isNotEmpty()) {
            rect.set(6 * dp, h - 22 * dp, 6 * dp + footText.measureText(tag) + 12 * dp, h - 6 * dp)
            paint.color = 0x99000000.toInt()
            canvas.drawRoundRect(rect, 8 * dp, 8 * dp, paint)
            footText.color = 0xFFFFFFFF.toInt()
            canvas.drawText(tag, rect.left + 6 * dp, rect.centerY() - (footText.descent() + footText.ascent()) / 2, footText)
        }
        if (pressed) {
            rect.set(0f, 0f, w, h)
            paint.color = 0x40000000
            canvas.drawRoundRect(rect, r, r, paint)
        }
    }

    /** カードいっぱいに切り抜いた絵。まだ無ければ裏で読み始めて null */
    private fun shader(c: Cell): Shader? {
        val id = c.clip.id
        shaders.get(id)?.let { return it }
        if (!asked.add(id)) return null
        val w = cardW
        val h = c.box.height()
        loader.execute {
            val b = runCatching { loadThumb(c.clip) }.getOrNull() ?: return@execute
            b.prepareToDraw()
            val k = maxOf(w / b.width, h / b.height)
            val s = BitmapShader(b, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP).apply {
                setLocalMatrix(Matrix().apply { setScale(k, k); postTranslate((w - b.width * k) / 2, (h - b.height * k) / 2) })
            }
            view.post {
                asked.remove(id)
                if (w == cardW) shaders.put(id, s)   // 読んでいる間に幅が変わったら読み直す
                view.invalidate()
            }
        }
        return null
    }

    private fun playMark(canvas: Canvas, x: Float, y: Float, r: Float) {
        paint.color = 0x99000000.toInt()
        canvas.drawCircle(x, y, r, paint)
        paint.color = 0xFFFFFFFF.toInt()
        path.rewind()
        path.moveTo(x - r * 0.35f, y - r * 0.5f)
        path.lineTo(x + r * 0.55f, y)
        path.lineTo(x - r * 0.35f, y + r * 0.5f)
        path.close()
        canvas.drawPath(path, paint)
    }

    private fun body(c: ClipStore.Clip, width: Float): StaticLayout {
        val s = if (c.kind == 0) excerpt(c.text) else c.name.ifEmpty { KINDS[3] }
        return StaticLayout.Builder.obtain(s, 0, s.length, bodyText, width.toInt().coerceAtLeast(1))
            .setAlignment(Layout.Alignment.ALIGN_NORMAL).setIncludePad(false).setLineSpacing(2 * dp, 1f)
            .setMaxLines(LINES).setEllipsize(TextUtils.TruncateAt.END).build()
    }

    companion object {
        private const val SIDE = 6f       // 画面の端との間 (dp)
        private const val GAP = 6f        // カードの間
        private const val PAD = 10f       // カードの中の余白
        private const val FOOT = 16f      // 下の小さい字の高さ
        private const val MIN_H = 38f
        private const val LINES = 4
        private const val MEDIA_RATIO = 0.6f
        private val KINDS = listOf("", "画像", "動画", "ファイル")

        // 絵を読む 1 本 (使わない間は止まる)。クリップボードの写しを取る方とは分ける (大きな動画の写しを待たない)
        private val loader = ThreadPoolExecutor(0, 1, 5, TimeUnit.SECONDS, LinkedBlockingQueue())

        /** 列の数。スマホの縦は 2 列、広い画面では 160dp ごとに増やす */
        internal fun columns(widthDp: Float): Int = maxOf(2, ((widthDp - 2 * SIDE + GAP) / (160 + GAP)).toInt())

        /** 高さの違うカードを、いちばん短い列へ順に置く。返すのは (列, 上の位置) */
        internal fun place(heights: List<Float>, cols: Int, gap: Float): List<Pair<Int, Float>> {
            val end = FloatArray(cols)
            return heights.map { h ->
                val c = end.indices.minByOrNull { end[it] } ?: 0
                (c to end[c]).also { end[c] += h + gap }
            }
        }

        /** カードに出す頭の部分。長い文は全部を折り返すと遅いので切り、空の行は詰める */
        internal fun excerpt(s: String): String = s.take(2000).trim().replace(Regex("\\s*\\n\\s*"), "\n").take(300)

        private fun foot(c: ClipStore.Clip): String = listOf(
            if (c.pinned) "固定" else "",
            if (c.kind == 2) (c.durMs / 1000).let { "%d:%02d".format(it / 60, it % 60) } else "",
            if (c.kind == 3) (c.size / 1024.0).let { if (it < 1024) "${it.toInt()} KB" else "%.1f MB".format(it / 1024) } else "",
        ).filter { it.isNotEmpty() }.joinToString("  ")
    }
}

/** 指に付いて縦に動き、離した後も勢いで流れるスクロール。view は computeScroll から step() を呼ぶ */
class FlingScroll(private val view: View, context: Context) {
    var pos = 0f
        private set
    var max = 0f
        set(v) { field = maxOf(0f, v); pos = pos.coerceIn(0f, field) }
    var dragging = false
        private set
    val moving get() = dragging || !scroller.isFinished

    private val conf = ViewConfiguration.get(context)
    private val scroller = OverScroller(context)
    private var tracker: VelocityTracker? = null
    private var finger = 0
    private var lastY = 0f

    /** 指が触れた。流れている途中なら止めて true (その指は、止めただけで何も押さない) */
    fun down(e: MotionEvent): Boolean {
        val stopped = !scroller.isFinished
        scroller.forceFinished(true)
        tracker?.recycle()
        tracker = VelocityTracker.obtain().also { it.addMovement(e) }
        finger = e.getPointerId(0)
        lastY = e.y
        dragging = false
        return stopped
    }

    /** 動かし始めたとき (押すのをやめるとき) だけ true */
    fun move(e: MotionEvent): Boolean {
        tracker?.addMovement(e)
        val i = e.findPointerIndex(finger)
        if (i < 0 || max <= 0f) return false
        val d = lastY - e.getY(i)
        var started = false
        if (!dragging) {
            val slop = conf.scaledTouchSlop
            if (abs(d) <= slop) return false
            dragging = true
            started = true
            lastY -= if (d > 0) slop else -slop   // 動き始めに、遊びの分だけ跳ばないように
        }
        pos = (pos + lastY - e.getY(i)).coerceIn(0f, max)
        lastY = e.getY(i)
        view.postInvalidateOnAnimation()
        return started
    }

    /** 2 本目の指で続けて動かしても跳ばないように、残った指へ移る */
    fun pointerUp(e: MotionEvent) {
        tracker?.addMovement(e)
        if (e.getPointerId(e.actionIndex) != finger) return
        val i = if (e.actionIndex == 0) 1 else 0
        finger = e.getPointerId(i)
        lastY = e.getY(i)
    }

    fun up(e: MotionEvent) {
        val t = tracker
        if (dragging && t != null) {
            t.addMovement(e)
            t.computeCurrentVelocity(1000, conf.scaledMaximumFlingVelocity.toFloat())
            val v = t.getYVelocity(finger)
            if (abs(v) > conf.scaledMinimumFlingVelocity) scroller.fling(0, pos.toInt(), 0, -v.toInt(), 0, 0, 0, max.toInt())
        }
        cancel()
        view.postInvalidateOnAnimation()
    }

    fun cancel() {
        tracker?.recycle()
        tracker = null
        dragging = false
    }

    fun step() {
        if (!scroller.computeScrollOffset()) return
        pos = scroller.currY.toFloat().coerceIn(0f, max)
        if (Build.VERSION.SDK_INT >= 35) view.setFrameContentVelocity(abs(scroller.currVelocity))   // 画面の書き換えを速いままにする
        view.postInvalidateOnAnimation()
    }

    fun toTop() {
        scroller.forceFinished(true)
        pos = 0f
    }
}
