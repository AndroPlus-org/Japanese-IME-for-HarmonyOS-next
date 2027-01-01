package com.shunti.japaneseime

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.text.Layout
import android.text.StaticLayout
import android.text.TextUtils
import android.text.TextPaint
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration

/**
 * キーボードの上の ⚙ から開くメニュー (キーボードの場所に出す)。
 * 上: 片手 (左・右)・フローティング・テーマ・辞書に登録・アプリの設定・キーボードの切替・閉じる
 * 下: クリップボードの履歴 (文・画像・動画。タップで貼り付け・長押しで大きく見る)。カードの並べ方は ClipGrid。
 * 上へ動かすとボタンも一緒に隠れて、キーボードの高さいっぱいに履歴が出る (見出しは上に残る)。描画も当たり判定も自前。
 */
@SuppressLint("ViewConstructor")
class MenuView(context: Context, private val host: Host, private val haptic: () -> Unit) : View(context) {

    interface Host {
        val oneHanded: String        // "off" / "left" / "right"
        val floating: Boolean
        val themeLabel: String
        val clipHistory: List<ClipStore.Clip>
        fun toggleOneHanded(side: String)
        fun toggleFloating()
        val canSplit: Boolean        // 左右に分けられる広さの画面か
        val split: Boolean
        fun toggleSplit()
        fun cycleTheme()
        fun openApp(section: String?)
        fun showImePicker()
        fun pasteClip(c: ClipStore.Clip)
        fun clipThumb(c: ClipStore.Clip): Bitmap?
        fun clipPreview(c: ClipStore.Clip): Bitmap?
        fun toggleClipPin(c: ClipStore.Clip)
        fun removeClip(c: ClipStore.Clip)
        fun clearClips()
        fun closeMenu()
    }

    var theme: Map<String, Int> = emptyMap()
        set(v) { field = v; invalidate() }
    var totalH = 0f

    private val dp = resources.displayMetrics.density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { typeface = JpFont.get(context) }
    private var hits: List<Pair<RectF, () -> Unit>> = emptyList()
    private var pressed: RectF? = null

    // 履歴の一覧と、その動き
    private val grid = ClipGrid(this) { host.clipThumb(it) }
    private val scroll = FlingScroll(this, context)
    private var clips: List<ClipStore.Clip> = emptyList()
    private var stale = true       // 履歴が変わったので並べ直す
    private var laidW = 0
    private val headTop = 6 * dp + 2 * TILE_H * dp + 6 * dp   // 見出しの位置 (動かす前)
    private val headH = 28 * dp
    private var pressedClip: ClipGrid.Cell? = null
    private var longFired = false
    private var stopped = false    // 流れているのを止めただけの指
    private val longPress = Runnable {
        val c = pressedClip ?: return@Runnable
        longFired = true
        haptic()
        pressedClip = null
        openPreview(c.clip, c.box.centerY() + gridTop())
    }

    private fun gridTop() = headTop + headH - scroll.pos

    /** 履歴が変わった・開いた: 次に描くときに並べ直す */
    fun refresh() {
        stale = true
        invalidate()
    }

    private fun sync() {
        if (!stale && laidW == width) return
        clips = host.clipHistory
        grid.layout(clips, width.toFloat())
        scroll.max = headTop + headH + grid.height + 6 * dp - height
        stale = false
        laidW = width
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        stale = true
    }

    override fun computeScroll() = scroll.step()

    /** 長押しで開いた大きな見本 (null なら履歴の一覧) */
    private var preview: ClipStore.Clip? = null
    private var previewBmp: Bitmap? = null

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        setMeasuredDimension(MeasureSpec.getSize(widthMeasureSpec), totalH.toInt())
    }

    override fun onDraw(canvas: Canvas) {
        paint.color = theme.getValue("panelBg")
        canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), paint)
        sync()
        val out = ArrayList<Pair<RectF, () -> Unit>>()
        if (scroll.pos < headTop) drawTiles(canvas, out)
        drawClips(canvas, out)
        preview?.let {   // 長押しのポップアップ: 一覧の上に重ねる (画面は替えない)。外を押すと閉じる
            out.clear()
            drawPopup(canvas, it, out)
        }
        hits = out
    }

    private fun drawTiles(canvas: Canvas, out: ArrayList<Pair<RectF, () -> Unit>>) {
        val tiles = listOf(
            Triple("片手 (左)", host.oneHanded == "left") { host.toggleOneHanded("left") },
            Triple("片手 (右)", host.oneHanded == "right") { host.toggleOneHanded("right") },
            Triple("フローティング", host.floating) { host.toggleFloating() },
            Triple("テーマ: ${host.themeLabel}", false) { host.cycleTheme() },
            Triple("辞書に登録", false) { host.openApp("dict") },
            Triple("アプリの設定", false) { host.openApp(null) },
            Triple("キーボード切替", false) { host.showImePicker() },
            Triple("閉じる", false) { host.closeMenu() },
        ) + (if (host.canSplit) listOf(Triple("左右に分ける", host.split) { host.toggleSplit() }) else emptyList())
        val cols = if (tiles.size > 8) 5 else 4
        val tw = (width - 8 * dp) / cols
        val th = TILE_H * dp
        for ((i, t) in tiles.withIndex()) {
            val l = 4 * dp + (i % cols) * tw
            val top = 6 * dp + (i / cols) * th - scroll.pos
            val r = RectF(l + 3 * dp, top + 3 * dp, l + tw - 3 * dp, top + th - 3 * dp)
            paint.color = theme.getValue(if (r == pressed) "funcBg" else if (t.second) "accentSoft" else "specialBg")
            canvas.drawRoundRect(r, 8 * dp, 8 * dp, paint)
            label(canvas, t.first, r, 13f, if (t.second) "accentStrong" else "textPrimary", center = true)
            out.add(r to t.third)
        }
    }

    /** クリップボード: 見出しと「固定以外を消す」(動かしても上に残る)、その下にカードの一覧 */
    private fun drawClips(canvas: Canvas, out: ArrayList<Pair<RectF, () -> Unit>>) {
        val y = maxOf(0f, headTop - scroll.pos)
        val listTop = y + headH
        canvas.save()
        canvas.clipRect(0f, listTop, width.toFloat(), height.toFloat())
        grid.draw(canvas, theme, gridTop(), listTop, height.toFloat(), pressedClip?.clip?.id)
        canvas.restore()
        val clear = clips.any { !it.pinned }
        val right = if (clear) width - 96 * dp else width.toFloat()
        text.textAlign = Paint.Align.LEFT
        text.textSize = 13 * dp
        text.color = theme.getValue("textPrimary")
        canvas.drawText("クリップボード", 10 * dp, y + 18 * dp, text)
        val x = 10 * dp + text.measureText("クリップボード") + 8 * dp
        text.textSize = 11 * dp
        text.color = theme.getValue("textSecondary")
        val hint = "長押しで拡大・固定・消去"
        if (clips.isNotEmpty() && x + text.measureText(hint) < right) canvas.drawText(hint, x, y + 18 * dp, text)
        if (clear) {
            val r = RectF(right, y + 1 * dp, width - 6 * dp, y + 25 * dp)
            paint.color = theme.getValue(if (r == pressed) "funcBg" else "specialBg")
            canvas.drawRoundRect(r, 8 * dp, 8 * dp, paint)
            label(canvas, "固定以外を消す", r, 11f, "textSecondary", center = true)
            out.add(r to { host.clearClips() })
        }
        if (clips.isEmpty()) {
            text.textSize = 12 * dp
            text.color = theme.getValue("textSecondary")
            text.textAlign = Paint.Align.LEFT
            canvas.drawText("コピーした文・画像・動画がここに出ます", 10 * dp, listTop + 18 * dp, text)
        }
        if (scroll.moving && scroll.max > 0f) {   // 動かしている間だけ、今の位置を右端に出す
            val room = height - listTop
            val len = maxOf(24 * dp, room * height / (height + scroll.max))
            val top = listTop + (room - len) * scroll.pos / scroll.max
            paint.color = theme.getValue("textSecondary")
            canvas.drawRoundRect(RectF(width - 4 * dp, top, width - 1.5f * dp, top + len), 2 * dp, 2 * dp, paint)
        }
    }

    private fun rowLabel(c: ClipStore.Clip): String = when (c.kind) {
        0 -> c.text.replace('\n', ' ')
        1 -> "画像" + sizeText(c)
        2 -> "動画  " + dur(c.durMs) + sizeText(c)
        else -> c.name.ifEmpty { "ファイル" } + sizeText(c)
    }

    private fun sizeText(c: ClipStore.Clip): String {
        val kb = c.size / 1024.0
        return "  " + if (kb < 1024) "${kb.toInt()} KB" else String.format("%.1f MB", kb / 1024)
    }

    private fun dur(ms: Long): String {
        val s = ms / 1000
        return "%d:%02d".format(s / 60, s % 60)
    }

    private var popupAt = 0f   // 長押しした行の縦の真ん中 (ポップアップをその近くに出す)

    private fun openPreview(c: ClipStore.Clip, at: Float) {
        popupAt = at
        preview = c
        previewBmp = host.clipPreview(c)
        invalidate()
    }

    /**
     * 長押しのポップアップ: 行の近くに、見本 (画像・動画は絵、文は数行) と 貼り付け・固定・消去 を出す。
     * 後ろを暗くして、外を押したら閉じる (ユーザー 2026-11-05: 画面を替えずにポップアップで)
     */
    private fun drawPopup(canvas: Canvas, c: ClipStore.Clip, out: ArrayList<Pair<RectF, () -> Unit>>) {
        paint.color = 0x66000000
        canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), paint)
        out.add(RectF(0f, 0f, width.toFloat(), height.toFloat()) to { closePreview() })   // 外 (後ろに足したカードの当たりが先に効く)
        val btnH = 40 * dp
        val pad = 8 * dp
        val bmp = previewBmp
        val maxBody = height * 0.55f
        val cw = minOf(width - 24 * dp, 360 * dp)
        // 見本の高さ
        val bodyH: Float
        var lay: StaticLayout? = null
        if (c.kind != 0 && bmp != null) {
            bodyH = minOf(maxBody, (cw - 2 * pad) * bmp.height / bmp.width)
        } else {
            text.textSize = 14 * dp
            text.textAlign = Paint.Align.LEFT
            val body = if (c.kind == 0) c.text else rowLabel(c)
            val l = StaticLayout.Builder.obtain(body, 0, body.length, text, (cw - 2 * pad).toInt())
                .setAlignment(Layout.Alignment.ALIGN_NORMAL).setMaxLines(maxOf(1, (maxBody / (19 * dp)).toInt()))
                .setEllipsize(TextUtils.TruncateAt.END).build()
            lay = l
            bodyH = l.height.toFloat()
        }
        val infoH = if (c.kind != 0) 16 * dp else 0f
        val ch = pad + bodyH + infoH + pad + btnH + pad
        val left = (width - cw) / 2
        val top = (popupAt - ch / 2).coerceIn(6 * dp, maxOf(6 * dp, height - ch - 6 * dp))
        val card = RectF(left, top, left + cw, top + ch)
        paint.color = theme.getValue("panelBg")
        canvas.drawRoundRect(card, 12 * dp, 12 * dp, paint)
        val area = RectF(card.left + pad, card.top + pad, card.right - pad, card.top + pad + bodyH)
        if (lay != null) {
            text.color = theme.getValue("textPrimary")
            canvas.save()
            canvas.translate(area.left, area.top)
            lay.draw(canvas)
            canvas.restore()
        } else if (bmp != null) {
            val r = minOf(area.width() / bmp.width, area.height() / bmp.height)
            val w = bmp.width * r
            val h = bmp.height * r
            val dst = RectF(area.centerX() - w / 2, area.top, area.centerX() + w / 2, area.top + h)
            canvas.drawBitmap(bmp, null, dst, paint)
            if (c.kind == 2) playMark(canvas, dst)
        }
        if (c.kind != 0) label(canvas, rowLabel(c), RectF(area.left, area.bottom, area.right, area.bottom + infoH), 11f, "textSecondary", center = true)
        val btns = listOf(
            "貼り付け" to { closePreview(); host.pasteClip(c) },
            "固定" to { host.toggleClipPin(c); closePreview() },   // 固定しているときは色が付く (押すと外れる)
            "消去" to { host.removeClip(c); closePreview() },
        )
        val by = card.bottom - pad - btnH
        val bw = (cw - 2 * pad) / btns.size
        for ((i, b) in btns.withIndex()) {
            val r = RectF(card.left + pad + i * bw + 3 * dp, by, card.left + pad + (i + 1) * bw - 3 * dp, by + btnH)
            val on = i == 0 || (i == 1 && c.pinned)
            paint.color = theme.getValue(if (r == pressed) "funcBg" else if (on) "accentSoft" else "specialBg")
            canvas.drawRoundRect(r, 8 * dp, 8 * dp, paint)
            label(canvas, b.first, r, 13f, if (on) "accentStrong" else "textPrimary", center = true)
            out.add(0, r to b.second)   // ボタンの当たりを外より先に
        }
        out.add(btns.size, card to {})   // カードの中の空いた所を押しても閉じない
    }

    private fun closePreview() {
        preview = null
        previewBmp = null
        invalidate()
    }

    /** 動画の印 (▶ を丸の中に) */
    private fun playMark(canvas: Canvas, box: RectF) {
        val rad = minOf(box.width(), box.height()) * 0.18f
        paint.color = 0x99000000.toInt()
        canvas.drawCircle(box.centerX(), box.centerY(), rad, paint)
        paint.color = 0xFFFFFFFF.toInt()
        val p = Path().apply {
            moveTo(box.centerX() - rad * 0.35f, box.centerY() - rad * 0.5f)
            lineTo(box.centerX() + rad * 0.55f, box.centerY())
            lineTo(box.centerX() - rad * 0.35f, box.centerY() + rad * 0.5f)
            close()
        }
        canvas.drawPath(p, paint)
    }

    private fun label(canvas: Canvas, s: String, r: RectF, sp: Float, color: String, center: Boolean) {
        text.textSize = sp * dp
        text.color = theme.getValue(color)
        text.textAlign = if (center) Paint.Align.CENTER else Paint.Align.LEFT
        // ボタンの字は、入り切るまで小さくする (それでも入らなければ … で切る)
        if (center) while (text.measureText(s) > r.width() - 8 * dp && text.textSize > 9 * dp) text.textSize -= dp
        val t = TextUtils.ellipsize(s, text, r.width() - 8 * dp, TextUtils.TruncateAt.END).toString()
        canvas.drawText(t, if (center) r.centerX() else r.left, r.centerY() - (text.descent() + text.ascent()) / 2, text)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                longFired = false
                stopped = scroll.down(e)
                if (!stopped) {
                    pressed = hits.firstOrNull { it.first.contains(e.x, e.y) }?.first
                    if (pressed != null) haptic() else pressedClip = clipAt(e)   // カードは、動かすだけのときに震えないよう離したときに
                    if (pressedClip != null) postDelayed(longPress, ViewConfiguration.getLongPressTimeout().toLong())
                }
                invalidate()
            }
            MotionEvent.ACTION_MOVE -> if (preview == null && scroll.move(e)) release()   // 動かし始めたら、押したのをやめる
            MotionEvent.ACTION_POINTER_UP -> scroll.pointerUp(e)
            MotionEvent.ACTION_UP -> {
                val tap = !scroll.dragging && !longFired && !stopped
                val hit = if (tap) hits.firstOrNull { it.first.contains(e.x, e.y) && it.first == pressed } else null
                val clip = if (tap && hit == null) clipAt(e)?.takeIf { it.clip.id == pressedClip?.clip?.id } else null
                scroll.up(e)
                release()
                hit?.second?.invoke()
                if (clip != null) {
                    haptic()
                    host.pasteClip(clip.clip)
                }
            }
            MotionEvent.ACTION_CANCEL -> {
                scroll.cancel()
                release()
            }
        }
        return true
    }

    private fun clipAt(e: MotionEvent): ClipGrid.Cell? =
        if (preview != null || e.y < maxOf(0f, headTop - scroll.pos) + headH) null else grid.at(e.x, e.y - gridTop())

    private fun release() {
        removeCallbacks(longPress)
        pressed = null
        pressedClip = null
        invalidate()
    }

    /** メニューを開き直したら一覧の頭から */
    fun reset() {
        preview = null
        previewBmp = null
        scroll.toTop()
        refresh()
    }

    private companion object {
        const val TILE_H = 46f   // 上のボタンの 1 段の高さ (dp)
    }
}
