package com.shunti.japaneseime

import android.graphics.Color
import android.os.SystemClock
import android.text.SpannableString
import android.text.Spanned
import android.text.style.BackgroundColorSpan
import android.text.style.StrikethroughSpan
import android.view.KeyEvent
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import java.text.BreakIterator
import java.util.Calendar

/**
 * 入力の状態と操作 (HarmonyOS 版 ime/KeyboardController.ets の InputHandler の、AI 変換で使う部分の移植)。
 * 関数名と状態の決まりは向こうと同じ。向こうとの違い:
 *  - 辞書を使う機能 (ハイブリッド変換・予測変換・文節の編集) は持たない。変換は AI 変換だけ (+ ユーザー辞書)
 *  - 文脈は確定した文のかわりに、入力欄のカーソルの左をそのまま読む (Android では読めるので)
 *  - SELECTING (空白で候補を選んでいる) の間は、選んでいる候補を入力欄に出す
 */
class InputHandler(
    private val host: Host,
    private val tables: Tables,
    private val learning: Learning,
    val settings: Settings,
    private val userDict: UserDict,
) {

    interface Host {
        val ic: InputConnection?
        val editorInfo: EditorInfo?
        val ai: AiConverter?
        fun render()          // 候補の帯とキーの表示を出し直す
        fun post(r: () -> Unit)   // いまの処理が終わってから r を呼ぶ
        fun postDelayed(ms: Long, r: () -> Unit)   // ms ミリ秒の後に r を呼ぶ
        fun learningChanged()   // 学習が変わった: 2 回以上選んだ語を変換の網に入れ直す
        fun saveUnknownWords()
        fun saveUnknownWordsNow()
        fun toast(message: String)
    }

    /** BUNSETSU = 文節ごとに選ぶ (HarmonyOS 版と同じ。読み全体を AI 変換した 1 位の語の区切りで分ける) */
    enum class InputState { IDLE, COMPOSING, SELECTING, BUNSETSU }
    enum class InputMode { HIRAGANA, ALPHANUMERIC }
    enum class SubMode { KANA, NUMERIC, SYMBOL, EMOJI, MENU }

    var inputState = InputState.IDLE
        private set
    var inputMode = InputMode.HIRAGANA
        private set
    var subMode = SubMode.KANA
    var composingText = ""
        private set
    var candidates: List<String> = emptyList()
        private set
    var inferredCandidates: List<String> = emptyList()
        private set
    var quasiCandidates: List<String> = emptyList()
        private set
    var pendingInferred: UnknownWordLearner.PendingProposal? = null
        private set
    var pendingEditActive: Boolean = false
        private set
    var pendingEditTarget: String = "reading"
        private set
    var pendingEditReading: String = ""
        private set
    var pendingEditSurface: String = ""
        private set
    private var pendingToken = 0L
    private var composingWatermark = ""
    var selectedCandidateIndex = 0
        private set
    var typoTop = ""   // 1 位にした打ち間違いの直し (候補の帯で “ ” で囲む)
    private var afterEmoji: List<String> = emptyList()   // 1 位の文の語に当たる絵文字・顔文字 (確定の後の帯に)
    var predictions: List<String> = emptyList()   // 確定のあとに出す候補 (絵文字)
        private set
    /** 提案 (種類, 確定する文)。設定「提案を分けて表示する」のとき、候補の帯の上の行に出す */
    var suggestions: List<Pair<Int, String>> = emptyList()
        private set
    var suggestionExtraFrom: Int = 0
        private set
    var suggestionExtraAfter: Int = 0
        private set
    private val glyphPaint = android.graphics.Paint()
    private val glyphOk = HashMap<Int, Boolean>()   // 字ごとの控え (候補の文全体で控えると、打つたびに増え続ける)
    /** この端末のフォントで出せる字か (豆腐にならないか)。変体仮名は Android 15 から出る端末がある */
    private fun renderable(s: String): Boolean {
        var i = 0
        while (i < s.length) {
            val cp = s.codePointAt(i)
            if ((cp in 0x1B000..0x1B16F || cp in 0x13000..0x1345F || cp in 0x1F000..0x1F0FF) &&
                !glyphOk.getOrPut(cp) { glyphPaint.hasGlyph(String(Character.toChars(cp))) }) return false
            i += Character.charCount(cp)
        }
        return true
    }

    private var conversionEnd = 0                  // 0 = 読みの全体を変換。それ以外は先頭からこの字数だけ
    private var ctx = ""                           // 変換の文脈 (入力を始めたときのカーソルの左 + その後に確定した分)
    private val composingUndoStack = ArrayList<String>()
    private val romaji = JapaneseConverter(tables.ROMAJI_TABLE)   // QWERTY でかなを打つとき
    // 打ったキー (QWERTY・GODAN のローマ字、フリックのかなはその字のまま)。エンジンに渡して英字の打ち分けに使う (PC と同じ、2026-10-24)。
    // 途中を書き換えたら (消す・小゛゜) 使えない
    private val rawKeys = StringBuilder()
    private var alphaRun = false   // 大文字で始めた英字の続き (かなにしない)
    private var keysValid = true

    /** 読み kana に合う打ったキーの並び (読みの字ごとの「その字までのキーの数」つき)。読みに英字が残るときだけ (PC の prime_keys と同じ) */
    fun keysFor(kana: String): Pair<String, IntArray>? {
        if (!keysValid || rawKeys.isEmpty() || kana.none { it in 'a'..'z' || it in 'A'..'Z' }) return null
        val sim = TypedLatin.simulate(rawKeys, JapaneseConverter(tables.ROMAJI_TABLE))
        val s = sim.kana
        val span = sim.ends
        val off = when {
            s.startsWith(kana) -> 0
            s.endsWith(kana) -> s.length - kana.length
            else -> return null
        }
        val ks = if (off == 0) 0 else span[off - 1]
        val ke = span[off + kana.length - 1]
        return rawKeys.substring(ks, ke) to IntArray(kana.length) { span[off + it] - ks }
    }

    // 境目の近くを押したキーの、隣のキー (TouchFix)
    private val touchAlts = ArrayList<TouchFix.Alt>()

    /** 入力中の読みの終わりの kana を、隣のキーに替えて試す材料。境目の近くを押していない・途中を書き換えたなら null */
    fun touchFor(kana: String): TouchFix.Job? {
        if (touchAlts.isEmpty() || !keysValid || !settings.touchFix || isRangeShrunk() || !composingText.endsWith(kana) || kana.length > TOUCH_MAX) return null
        return TouchFix.Job(rawKeys.toString(), composingText, composingText.length - kana.length, romaji.pending(),
            touchAlts.toList()) { JapaneseConverter(tables.ROMAJI_TABLE) }.takeIf { it.valid }
    }

    /** 1 位が押し間違いを直した文なら、読みも直した方に替える (文節に分けるとき、直した読みで分けるため) */
    private fun adoptTouchFix() {
        val swaps = host.ai?.fixedSwaps(composingText).orEmpty()
        if (swaps.isEmpty() || typoTop.isEmpty() || candidates.firstOrNull() != typoTop) return
        val job = touchFor(composingText) ?: return
        val reading = job.reading(swaps) ?: return
        val keys = job.keys(swaps)
        rawKeys.setLength(0)
        rawKeys.append(keys)
        composingText = reading
        touchAlts.clear()
    }

    /** 読み kana の from 字目から to 字目の前までを、打った英字のまま候補に足す (いめ → IME・ime)。tail = その後ろの付属語 */
    private fun addTypedLatin(cands: MutableList<String>, kana: String, from: Int, to: Int, tail: String = "") {
        val keys = typedKeys(kana)?.invoke(from, to) ?: return
        if (keys.isNotEmpty()) TypedLatin.add(cands, keys, host.ai?.latinWord(keys.lowercase()) ?: "", tail)
    }

    /** 読み kana の区間を打った英字を返す関数。打ったキーが分からなければ null */
    private fun typedKeys(kana: String): ((Int, Int) -> String)? {
        if (!keysValid || rawKeys.length < 2) return null
        val raw = rawKeys.toString()
        val sim = TypedLatin.simulate(raw, JapaneseConverter(tables.ROMAJI_TABLE))
        return { from, to -> TypedLatin.keys(raw, sim, kana, from, to) }
    }

    /**
     * 文の中の語を打った英字にした候補 (日本語イメ → 日本語IME) を足す。1 位が打ち間違いの直し (“日本語名”) なら、打ったとおりでは
     * 日本語になりにくい文なので 4 番目から。辞書に大文字の書き方のある語 (API) も同じ。ほかは後ろに
     */
    private fun addLatinInSentence(cands: MutableList<String>, target: String) {
        val ai = host.ai ?: return
        val keysAt = typedKeys(composingText) ?: return
        val found = ai.latinInSentence(target, keysAt)
        val typo = ai.suggestions.firstOrNull { it.first == 8 }?.second
        var at = if (ai.latinKnown || typo != null && ai.fixedReading(target, typo) == null) minOf(3, cands.size) else cands.size
        for (c in found) if (c !in cands) cands.add(at++, c)
    }

    /** まだかなに決まっていないローマ字 (QWERTY) */
    val pendingRomaji get() = romaji.pending()

    // kind: 0 入れた・1 消した・2 カーソルを動かした (at = 動かす前の位置)。t は続けて消した分をまとめるための時刻
    private class HostOp(val kind: Int, var text: String, var at: Int, var t: Long = System.currentTimeMillis()) {
        var learn: Learning.Undo? = null   // この確定で学習に足す前の値 (取消で戻す)
        var typed: CommitUndo? = null      // 変換の確定なら、打ったもの (取消で変換中に戻す)
    }
    private val hostUndoStack = ArrayList<HostOp>()
    private var revived: String? = null   // 取消キーで確定から戻した読み (もう一度押すと消す)

    init {
        UnknownWordLearner.hasWord = { r, s -> host.ai?.hasWord(r, s) ?: false }
        UnknownWordLearner.onKnownAssembly = { r, s ->
            learning.recordChoice(r, s, null, -1)
            saveLearningSoon()
        }
        UnknownWordLearner.onRegister = { pairs ->
            if (pairs.isNotEmpty() && userDict.addMissing(pairs, UnknownWordLearner.UNKNOWN_PACK) > 0) {
                host.learningChanged()
            }
        }
        UnknownWordLearner.registerLearnedWords()
        UnknownWordLearner.onInferred = { _, _ ->
            host.saveUnknownWords()
            val p = UnknownWordLearner.pendingProposal()
            if (p != null) {
                pendingInferred = p
                pendingEditActive = false
                val token = ++pendingToken
                host.postDelayed(PENDING_INFER_MS) {
                    if (token == pendingToken && !pendingEditActive && pendingInferred != null) {
                        cancelPendingInferred()
                    }
                }
                host.post { host.render() }
            }
        }
    }

    private fun clearPendingInferredState() {
        pendingInferred = null
        pendingEditActive = false
        pendingEditTarget = "reading"
        pendingEditReading = ""
        pendingEditSurface = ""
        pendingToken++
    }

    private fun dismissPendingInferred() {
        if (pendingEditActive || pendingInferred == null) return
        UnknownWordLearner.cancelPending()
        clearPendingInferredState()
        host.post { host.render() }
    }

    fun cancelPendingInferred() {
        UnknownWordLearner.cancelPending()
        clearPendingInferredState()
        host.render()
    }

    fun confirmPendingInferred() {
        if (!UnknownWordLearner.confirmPending()) {
            clearPendingInferredState()
            host.render()
            return
        }
        clearPendingInferredState()
        host.saveUnknownWords()
        host.render()
    }

    fun beginPendingInferredEdit() {
        val p = pendingInferred ?: return
        pendingEditReading = p.reading
        pendingEditSurface = p.surface
        pendingEditTarget = "reading"
        pendingEditActive = true
        pendingToken++
        host.render()
    }

    fun selectPendingEditTarget(target: String) {
        if (!pendingEditActive) return
        pendingEditTarget = if (target == "surface") "surface" else "reading"
        host.render()
    }

    fun confirmPendingInferredEdit() {
        if (!pendingEditActive) return
        val reading = pendingEditReading.trim()
        val surface = pendingEditSurface.trim()
        if (reading.isEmpty() || surface.isEmpty()) {
            host.toast("読みと単語を入れてください")
            return
        }
        if (!UnknownWordLearner.confirmPending(reading, surface)) {
            clearPendingInferredState()
            host.render()
            return
        }
        clearPendingInferredState()
        host.saveUnknownWords()
        host.render()
    }

    fun backspacePendingEdit() {
        if (!pendingEditActive) return
        if (pendingEditTarget == "reading") {
            if (pendingEditReading.isNotEmpty()) pendingEditReading = pendingEditReading.dropLast(1)
        } else {
            if (pendingEditSurface.isNotEmpty()) pendingEditSurface = pendingEditSurface.dropLast(1)
        }
        host.render()
    }

    private fun resetPendingInferred() {
        UnknownWordLearner.cancelPending()
        clearPendingInferredState()
    }

    // ---------------------------------------------------------------- 入力欄の出入り
    /** 数字の入力欄 (電話番号・数値) か。数字はそのまま入れる (変換の候補を出さない) */
    private var numericField = false
    private var passwordField = false   // 伏せ字の欄。打った字のとおりに入れる (括弧を組にしない)
    private var kanaField = false       // 読みの欄。ライブ変換をせず、かなのまま入れる
    private var privateField = false    // パスワードの欄と、アプリが学習しないよう指定した欄。打った文を端末に残さない
    private var fieldKind = 0           // 入力の種類 (class + variation)
    private var startedWith = StartMode.FIELD   // 今の欄を始めたときの「開いたときのモード」の設定

    fun onInputStart(ei: EditorInfo?, restarting: Boolean) {
        val cls = (ei?.inputType ?: 0) and EditorInfo.TYPE_MASK_CLASS
        val variation = (ei?.inputType ?: 0) and EditorInfo.TYPE_MASK_VARIATION
        passwordField = (cls == EditorInfo.TYPE_CLASS_TEXT && variation in StartMode.PASSWORDS) ||
            (cls == EditorInfo.TYPE_CLASS_NUMBER && variation == EditorInfo.TYPE_NUMBER_VARIATION_PASSWORD)
        kanaField = ei?.privateImeOptions?.split(',')?.contains(KANA_FIELD) == true
        privateField = passwordField || kanaField || ((ei?.imeOptions ?: 0) and EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING) != 0
        val sameKind = (cls or variation) == fieldKind
        fieldKind = cls or variation
        val sameStart = settings.startMode == startedWith   // 設定を変えたら、開いている試し打ちの欄にもすぐ効かせる
        startedWith = settings.startMode
        // ブラウザはページの中の欄の移動も restartInput で来る。種類が同じなら同じ欄として続ける (回転など)
        if (restarting && sameKind && sameStart) {
            // やり直しの後に未確定の範囲が残っているかは分からない (範囲だけ消えて字が残る入力欄がある)
            fieldComposing = false
            if (inputState != InputState.IDLE) fieldHadComposing = true
            host.post { checkAfterRestart(retry = true) }
            return
        }
        resetPendingInferred()
        SentenceFlow.reset()   // 別の欄に移った: 途中の節はつながらない
        if (restarting) host.ic?.finishComposingText()   // 種類だけ変わった欄でも、未確定の字は見えているまま残す
        resetComposition(touchField = !restarting)
        numericField = false
        predictions = emptyList()
        hostUndoStack.clear()
        when {
            cls == EditorInfo.TYPE_CLASS_NUMBER || cls == EditorInfo.TYPE_CLASS_PHONE || cls == EditorInfo.TYPE_CLASS_DATETIME -> {
                inputMode = InputMode.ALPHANUMERIC
                subMode = SubMode.NUMERIC
                numericField = true
            }
            StartMode.alpha(cls, variation, settings.startMode) -> {
                inputMode = InputMode.ALPHANUMERIC
                subMode = SubMode.KANA
            }
            else -> {
                inputMode = InputMode.HIRAGANA
                subMode = SubMode.KANA
            }
        }
        host.render()
    }

    /** 空のメールアドレスの欄に入ったら、自分のメールアドレスを出す (連絡先の「自分の情報」。フォークだけの機能) */
    fun offerMyMail(ei: EditorInfo?) {
        val v = (ei?.inputType ?: 0) and EditorInfo.TYPE_MASK_VARIATION
        if ((ei?.inputType ?: 0) and EditorInfo.TYPE_MASK_CLASS != EditorInfo.TYPE_CLASS_TEXT) return
        if (v != EditorInfo.TYPE_TEXT_VARIATION_EMAIL_ADDRESS && v != EditorInfo.TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS) return
        val mine = ContactBook.mine()
        if (mine.isEmpty() || inputState != InputState.IDLE || predictions.isNotEmpty() || !host.ic?.getTextBeforeCursor(1, 0).isNullOrEmpty()) return
        predictions = mine
        host.render()
    }

    // ---------------------------------------------------------------- ⌫ のスライド (フォークだけの機能。SlideDelete)
    /**
     * 消す範囲を選んでいる途中の状態。text = カーソルの前の字 (入力中は読み)、cuts[n] = 後ろから n 字ぶんの長さ
     * (絵文字の合成列なども 1 字)、at = カーソルの位置 (入力中は -1)
     */
    private class DeleteRange(val text: String, val cuts: IntArray, val at: Int) { var count = 0; var checked = false }
    private var deleteRange: DeleteRange? = null

    private fun typedShown() = composingText + romaji.pending()

    /** ウェブページの中の入力欄か */
    private fun webField() = fieldKind == EditorInfo.TYPE_CLASS_TEXT or EditorInfo.TYPE_TEXT_VARIATION_WEB_EDIT_TEXT

    /** 範囲を選び始める。選べる字数を返す (0 = この欄では選べない) */
    fun startDeleteRange(): Int {
        deleteRange = null
        dropIfTaken()
        if (pendingEditActive && inputState == InputState.IDLE) return 0   // 覚える語の欄を直している
        dismissPendingInferred()
        if (inputState == InputState.SELECTING || inputState == InputState.BUNSETSU) handleBackspace()   // 読みに戻す
        if (inputState != InputState.IDLE) {
            val t = typedShown()
            deleteRange = DeleteRange(t, IntArray(t.length + 1) { it }, -1)
            return t.length
        }
        val ic = host.ic ?: return 0
        if (!ic.getSelectedText(0).isNullOrEmpty()) return 0   // 選んである字は、今までどおりそれだけを消す
        val seen = ic.getTextBeforeCursor(DELETE_RANGE_MAX, 0)?.toString() ?: return 0
        val at = cursor() ?: return 0
        val before = SlideRange.reach(seen, webField())
        if (before.isEmpty() || at < seen.length) return 0
        val bi = BreakIterator.getCharacterInstance()
        bi.setText(before)
        val cuts = arrayListOf(0)
        bi.last()
        while (true) {
            val p = bi.previous()
            if (p == BreakIterator.DONE) break
            cuts.add(before.length - p)
        }
        deleteRange = DeleteRange(before, cuts.toIntArray(), at)
        return cuts.size - 1
    }

    /** 後ろから n 字を、消す範囲として見せる (確定した字は選択、入力中の字は打ち消し線)。見せられなければ false */
    fun showDeleteRange(n: Int): Boolean {
        val r = deleteRange ?: return false
        val ic = host.ic
        if (ic == null || (r.at < 0) != (inputState == InputState.COMPOSING) || (r.at < 0 && typedShown() != r.text)) {
            deleteRange = null   // 選んでいる間に、確定した・欄が変わった
            return false
        }
        r.count = n
        if (r.at < 0) {
            if (!reclaimComposing()) {
                deleteRange = null
                dropComposing()
                return false
            }
            val s = SpannableString(r.text)
            if (n > 0) for (span in listOf(StrikethroughSpan(), BackgroundColorSpan(DELETE_BG))) {
                s.setSpan(span, r.text.length - n, r.text.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            }
            lastComposingEdit = SystemClock.uptimeMillis()
            composingShown = r.text
            ic.setComposingText(s, 1)
            return true
        }
        ic.setSelection(r.at - r.cuts[n], r.at)
        if (n > 0 && !r.checked) {   // 初めの 1 回だけ、本当に選べたかを確かめる
            r.checked = true
            if (ic.getSelectedText(0)?.toString() != r.text.takeLast(r.cuts[n])) {
                ic.setSelection(r.at, r.at)
                deleteRange = null
                return false
            }
        }
        return true
    }

    /** 範囲を選び終えた。delete = 消す (false は元に戻すだけ)。確定した字を消した分は、取消キー 1 回で戻る */
    fun endDeleteRange(delete: Boolean) {
        val r = deleteRange ?: return
        deleteRange = null
        if (r.at < 0) {
            if (inputState != InputState.COMPOSING || typedShown() != r.text) return
            if (!delete || r.count == 0) {
                showComposing()
                return
            }
            for (i in 1 until r.count) {   // 最後の 1 字は handleBackspace が消して、候補を出し直す
                if (romaji.pending().isNotEmpty()) {
                    romaji.backspace()
                    if (rawKeys.isNotEmpty()) rawKeys.setLength(rawKeys.length - 1)
                } else {
                    keysValid = false
                    composingUndoStack.add(composingText.takeLast(1))
                    composingText = composingText.dropLast(1)
                }
                noteDeletedTailIfFrozen(composingText, romaji.pending())
            }
            handleBackspace()
            return
        }
        val ic = host.ic ?: return
        if (r.count == 0) return
        if (!delete) {
            ic.setSelection(r.at, r.at)
            return
        }
        val gone = r.text.takeLast(r.cuts[r.count])
        val chosen = ic.getSelectedText(0)?.toString() == gone
        ic.beginBatchEdit()
        if (chosen && webField()) {   // commitText("") だと、段落を丸ごと選んだとき、WordPress のブロックエディタで字が消えずにカーソルが前の段落へ飛んだ
            ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DEL))
            ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_DEL))
        } else if (chosen) {
            ic.commitText("", 1)
        } else {   // 選択が外れていた: 同じ字がカーソルの前にあるときだけ消す
            ic.setSelection(r.at, r.at)
            if (ic.getTextBeforeCursor(gone.length, 0)?.toString() != gone) {
                ic.endBatchEdit()
                return
            }
            ic.deleteSurroundingText(gone.length, 0)
        }
        ic.endBatchEdit()
        pushHostOp(false, gone, r.at - gone.length)
        // ここから下は、1 字ずつ消したとき (deleteBeforeCursorRaw) と同じ後始末
        repeat(gone.length) { SentenceFlow.backspace() }
        for (i in 1..r.count) {
            retype?.let { t -> if (t.erased) retype = null else { t.chars -= r.cuts[i] - r.cuts[i - 1]; if (t.chars <= 0) t.erased = true } }
        }
        for (i in 1..r.count) if (!UnknownWordLearner.truncate()) { UnknownWordLearner.abandonRun(); break }
        predictions = emptyList()
        host.render()
    }

    fun onInputStop() {
        resetComposition(touchField = false)   // 字は標準の処理が確定した。ここで消すと、範囲を付け直して消してしまう
        endUnknownWordRun()
        resetPendingInferred()
        host.saveUnknownWordsNow()
        learning.save()
        SentenceFlow.save()
    }

    /**
     * キーボードだけを隠したとき (入力欄は続いている)。Android の標準の処理は入力中の文字をそのまま入力欄に確定するので、
     * その前に見えているとおりに自分で確定して、入力中の状態を空にする。
     * (空にしないと読みが残ったまま、次に打った字を足して入力中に出し直し「かに」+「かにあ」と二重になる)
     */
    fun onViewHidden() = commitShown()

    /** 入力中・選択中の残りを、いま見えている形で確定する (キーボードを閉じたとき・貼り付けの前) */
    fun commitShown() {
        endDeleteRange(false)
        if (inputState == InputState.SELECTING || inputState == InputState.BUNSETSU) commitTopCandidate()   // 選んでいる候補 (+ 範囲の外の残りのかな) が見えている
        if (inputState == InputState.COMPOSING) {
            if (showsLive()) commitTopCandidate() else commitRaw()   // Enter と同じく見えている変換で
        }
    }

    enum class Variant { HANDAKU, SMALL }

    // ---------------------------------------------------------------- 入力欄の変化
    private var fieldComposing = false      // 入力欄が最後に知らせた未確定の範囲があるか
    private var fieldHadComposing = false   // 入力中に未確定の範囲を知らせてきた (知らせない入力欄では何もしないため)
    private var fieldCheckPending = false
    private var lastComposingEdit = 0L
    private var composingShown = ""         // 最後に入力欄へ書いた未確定の字

    /**
     * 入力欄の未確定の範囲が変わった (onUpdateSelection)。入力中なのに範囲が無くなったら、アプリが未確定の字を
     * 引き取った (送信ボタンで送って欄を空にしたなど) ので、入力中の状態と候補を捨てる。
     * 欄の読み取りは、それより前に送った書き込みの処理の後に動くので、自分の編集の遅れた通知でも誤らない。待たずに読む
     * (待つ間に変換の結果が届くと、アプリが空にした欄へ書き戻してしまう)
     */
    fun onFieldComposing(start: Int, end: Int) {
        fieldComposing = start >= 0 && end > start
        if (inputState == InputState.IDLE) {
            fieldHadComposing = false
        } else if (fieldComposing) {
            fieldHadComposing = true
        } else if (fieldHadComposing) {
            if (composingGone()) dropComposing() else scheduleFieldCheck(FIELD_CHECK_MS)
        }
    }

    /** 最後に書いた未確定の字がカーソルの前に無い。読めないときは false (今のまま) */
    private fun composingGone(): Boolean {
        if (composingShown.isEmpty()) return false
        val before = host.ic?.getTextBeforeCursor(composingShown.length, 0)?.toString() ?: return false
        return before != composingShown
    }

    private fun scheduleFieldCheck(ms: Long) {
        if (fieldCheckPending) return
        fieldCheckPending = true
        host.postDelayed(ms) {
            fieldCheckPending = false
            if (inputState != InputState.IDLE && fieldHadComposing && !fieldComposing) {
                val wait = lastComposingEdit + FIELD_CHECK_MS - SystemClock.uptimeMillis()
                if (wait > 0) {
                    scheduleFieldCheck(wait)   // 自分が書いた直後: その通知を待つ
                } else if (composingGone()) {
                    dropComposing()            // 字が残っていれば入力を続ける (範囲は reclaimComposing が付け直す)
                }
            }
        }
    }

    /**
     * 未確定の範囲だけが消えて字が欄に残ると、次の書き込みはカーソルの位置に足され「かに」+「かにあ」と二重になる。
     * 字がカーソルの前にそのままあれば、書き込む前に範囲を付け直す (範囲が残っていても同じ所を指すだけ)。
     * 範囲が無く字も無ければ、アプリが引き取った: false を返す (呼ぶ側は書き込まない)。読めないときは今のまま
     */
    private fun reclaimComposing(): Boolean {
        if (!fieldHadComposing || fieldComposing || composingShown.isEmpty()) return true
        val ic = host.ic ?: return true
        val before = ic.getTextBeforeCursor(composingShown.length, 0)?.toString() ?: return true
        if (before != composingShown) return false
        val at = cursor()
        if (at == null || !ic.setComposingRegion(at - composingShown.length, at)) ic.deleteSurroundingText(composingShown.length, 0)
        fieldComposing = true   // 次の通知が来るまで付け直さない (消して書き直す経路で、字が無いと誤らないように)
        return true
    }

    /** キーと確定の入口: アプリが字を引き取っていたら入力中の状態を捨てて true (古い読みを足したり、送った文を書き戻したりしない) */
    private fun dropIfTaken(): Boolean {
        if (inputState == InputState.IDLE || reclaimComposing()) return false
        dropComposing()
        return true
    }

    /**
     * 入力のやり直し (restartInput) の後、未確定の字が欄に残っているかを読む。Discord は送信のとき未確定の範囲の通知を
     * 送らず、やり直しだけが来る。待つと帯が残って見えるのですぐ読み、まだ残っていればもう 1 回だけ読む。読めないときは今のまま
     */
    private fun checkAfterRestart(retry: Boolean) {
        if (inputState == InputState.IDLE || composingShown.isEmpty()) return
        val before = host.ic?.getTextBeforeCursor(composingShown.length, 0)?.toString() ?: return
        if (before != composingShown) {
            dropComposing()
        } else if (retry) {
            host.postDelayed(RESTART_RETRY_MS) { checkAfterRestart(retry = false) }
        }
    }

    private fun dropComposing() {
        predictions = emptyList()
        resetComposition(touchField = false)
    }

    // ---------------------------------------------------------------- キー
    /** かな・数字のキー (フリックのかなキー、数字パッド) */
    fun handleDirectKana(kana: String) {
        dropIfTaken()
        dismissPendingInferred()
        // 英字 (と数字の入力欄の数字) は、入力中の文字があれば足して一緒に変換する (ぱちんこ + CR -> パチンコCR)。
        // 無ければそのまま入れる。数字パッドの数字は入力中の文字として組み立てる (2000 -> 2,000・二千)
        val direct = (inputMode == InputMode.ALPHANUMERIC && subMode != SubMode.NUMERIC) || numericField
        if (direct && composingText.isEmpty() && !(settings.alphaConvert && !numericField)) {
            commitPending()
            insertText(kana)
            return
        }
        if (inputState == InputState.SELECTING || inputState == InputState.BUNSETSU) commitTopCandidate()
        beginIfIdle()
        composingText += romaji.flushPending() + kana
        rawKeys.append(kana)
        alphaRun = false
        inputState = InputState.COMPOSING
        conversionEnd = 0
        afterTyped()
    }

    /**
     * 句読点のキー (、。！？… と英数の , . など)。何も打っていない時は、設定「句読点を入力中の文字にする」がオンなら入力中の文字に
     * (続けて打った字と一緒に変換・確定する。issue #88)、オフなら前と同じくすぐ確定する
     */
    fun handlePunctKey(p: String) {
        if (inputState == InputState.IDLE && !settings.punctComposing) insertText(p) else handleDirectKana(p)
    }

    /** 入力を始めるとき: 文脈 (カーソルの左) を読み、確定の後の帯を消す */
    private fun beginIfIdle() {
        if (composingText.isEmpty() && romaji.pending().isEmpty()) {
            ctx = host.ic?.getTextBeforeCursor(40, 0)?.toString() ?: ""
            rawKeys.setLength(0)   // 新しい入力: 打ったキーも始めから
            touchAlts.clear()
            keysValid = true
            alphaRun = false
            predictions = emptyList()
            revived = null
        }
    }

    /**
     * QWERTY のキー。英数モードでは打った字をそのまま入れる。かなモードではローマ字をかなにする
     * (HarmonyOS 版 handleKeyPress と同じ: かなに決まった分を読みに足し、決まらない分は pendingRomaji に残す)
     */
    fun handleKeyPress(key: String, near: List<Pair<Char, Float>> = emptyList()) {
        dropIfTaken()
        dismissPendingInferred()
        if (inputMode == InputMode.ALPHANUMERIC) {
            // 入力中の文字があれば英字も足して一緒に変換する (ぱちんこ + CR -> パチンコCR)。無ければそのまま入れる (英文)
            if (composingText.isEmpty() && !settings.alphaConvert) {
                commitPending()
                insertText(key)
                return
            }
            if (inputState == InputState.SELECTING || inputState == InputState.BUNSETSU) commitTopCandidate()
            beginIfIdle()
            composingText += romaji.flushPending() + key   // 打ちかけのローマ字は英字の前に
            inputState = InputState.COMPOSING
            conversionEnd = 0
            afterTyped()
            return
        }
        if (inputState == InputState.SELECTING || inputState == InputState.BUNSETSU) {
            commitTopCandidate()
            if (key.length == 1 && key[0] in 'A'..'Z' && afterEnglish()) insertText(" ")   // 今日はGood 空白 Morning
        }
        beginIfIdle()
        // 大文字: そこから英字のまま (PC 版の caps_alpha と同じ。小文字の続きも英字、空白・記号・かなで終わる。2026-10-24)
        if (key.length == 1 && (key[0] in 'A'..'Z' || (alphaRun && (key[0] in 'a'..'z' || key[0] in '0'..'9')))) {
            composingText += romaji.flushPending() + key
            rawKeys.append(key)
            alphaRun = true
            inputState = InputState.COMPOSING
            conversionEnd = 0
            afterTyped()
            return
        }
        alphaRun = false
        // ローマ字にならずに英字のまま読みに残った子音 (「kq」の k・打ち間違いを消した後の「p」): 続けて打ったキーとつながる綴りなら、
        // 溜めている分に戻してつなぐ (p + a → ぱ、t + t → っt)。PC 版 Composer::type_char と同じ (ユーザー 2026-11-11
        // 「子音が次の文字を打たれた時点で子音としてのフラグを失ってただのアルファベットになってる」)
        if (romaji.pending().isEmpty() && key.length == 1 && key[0] in 'a'..'z') {
            val c = key[0]
            var n = 0
            while (n < 3 && composingText.length > n && composingText[composingText.length - 1 - n] in 'a'..'z') n++
            while (n > 0) {
                val back = composingText.takeLast(n)
                val sokuon = n == 1 && back[0] == c && c != 'n' && c !in "aiueo"
                if (romaji.isPrefix(back + c) || sokuon) {
                    composingText = composingText.dropLast(n)
                    romaji.unread(back)
                    if (conversionEnd > composingText.length) conversionEnd = 0
                    break
                }
                n--
            }
        }
        val r = romaji.processKey(key)
        for ((c, cost) in near) touchAlts.add(TouchFix.Alt(rawKeys.length, c, cost))
        rawKeys.append(key)
        composingText += r.committed
        inputState = if (composingText.isNotEmpty() || r.pending.isNotEmpty()) InputState.COMPOSING else InputState.IDLE
        conversionEnd = 0
        afterTyped()
    }

    /** 打ちかけのローマ字を読みに足す (語末の n は ん) */
    private fun flushRomaji(): Boolean {
        val p = romaji.flushPending()
        if (p.isEmpty()) return false
        composingText += p
        return true
    }

    /** 小゛゜ キー: 最後の 1 文字を順に切り替える */
    fun handleVariantCycle() {
        if (dropIfTaken()) return
        dismissPendingInferred()
        keysValid = false
        if (inputState != InputState.COMPOSING || composingText.isEmpty()) return
        val next = tables.VARIANT_CYCLE[composingText.takeLast(1)] ?: return
        composingText = composingText.dropLast(1) + next
        updateCandidates()
    }

    /**
     * 小゛゜ キーのフリック: 上 (゜) は半濁点、下 (小) は小さい字に、その場でする (ユーザー 2026-11-26「フリックで半濁点が打てない」。
     * 前はどの向きも切り替えを 1 つ進めるだけで、上に払っても「は」が「ば」になった)。もうその形なら元の字に戻す。その形が無い字では何もしない
     */
    fun handleVariantTo(kind: Variant) {
        if (dropIfTaken()) return
        dismissPendingInferred()
        keysValid = false
        if (inputState != InputState.COMPOSING || composingText.isEmpty()) return
        val last = composingText.takeLast(1)
        val next = variantTarget(last, kind, tables.VARIANT_CYCLE) ?: return
        composingText = composingText.dropLast(1) + next
        updateCandidates()
    }

    fun handleSpaceKey() {
        if (dropIfTaken()) return
        dismissPendingInferred()
        flushLiveNow()
        if (commitEnglishWord()) return   // 英単語なら、変換せずに半角の空白を続ける (フォークだけの機能)
        if (inputState == InputState.BUNSETSU) {   // 今の文節の候補を順に
            if (candidates.isEmpty()) return
            selectedCandidateIndex = (selectedCandidateIndex + 1) % candidates.size
            bChosen[bCur] = candidates[selectedCandidateIndex]
            showComposing()
            host.render()
            return
        }
        alphaRun = false
        if (inputState == InputState.COMPOSING && flushRomaji()) updateCandidates()
        if (inputState == InputState.IDLE || composingText.isEmpty()) {
            val full = inputMode != InputMode.ALPHANUMERIC && !afterEnglish()
            insertText(if (full) "　" else " ")
            if (full) endUnknownWordRun()
            return
        }
        if (inputState == InputState.COMPOSING && bunsetsuAvailable) {   // 空白キーの「変換」は「文節」に (ユーザー 2026-11-05)
            toggleBunsetsu()
            return
        }
        if (inputState == InputState.COMPOSING) {
            if (candidates.isEmpty()) return
            inputState = InputState.SELECTING
            selectedCandidateIndex = 0
        } else {
            selectedCandidateIndex = (selectedCandidateIndex + 1) % maxOf(1, candidates.size)
        }
        showComposing()
        host.render()
    }

    fun handleBackspace() {
        if (dropIfTaken()) return
        if (pendingEditActive && inputState == InputState.IDLE && composingText.isEmpty()) {
            backspacePendingEdit()
            return
        }
        dismissPendingInferred()
        when (inputState) {
            InputState.IDLE -> {
                deleteBeforeCursor()
                if (!UnknownWordLearner.truncate()) UnknownWordLearner.abandonRun()
            }
            InputState.BUNSETSU -> leaveBunsetsu()
            InputState.SELECTING -> {
                inputState = InputState.COMPOSING
                showComposing()
                host.render()
            }
            InputState.COMPOSING -> {
                if (romaji.pending().isNotEmpty()) {
                    romaji.backspace()
                    if (rawKeys.isNotEmpty()) rawKeys.setLength(rawKeys.length - 1)
                    touchAlts.removeAll { it.at >= rawKeys.length }
                } else if (composingText.isNotEmpty()) {
                    keysValid = false
                    composingUndoStack.add(composingText.takeLast(1))
                    composingText = composingText.dropLast(1)
                }
                if (conversionEnd > composingText.length) conversionEnd = 0
                noteDeletedTailIfFrozen(composingText, romaji.pending())
                if (composingText.isEmpty() && romaji.pending().isEmpty()) {
                    inputState = InputState.IDLE
                    reclaimComposing()
                    composingShown = ""
                    host.ic?.setComposingText("", 1)
                    host.ic?.finishComposingText()
                    if (composingWatermark.isNotEmpty()) {
                        UnknownWordLearner.noteAbandonedReading(composingWatermark)
                        composingWatermark = ""
                    }
                    candidates = emptyList()
                    inferredCandidates = emptyList()
                    quasiCandidates = emptyList()
                    host.render()
                    return
                }
                updateCandidates()
            }
        }
    }

    fun handleEnterKey() {
        if (dropIfTaken()) return   // 「確定」のキーが、そのまま送信にならないように
        dismissPendingInferred()
        flushLiveNow()
        when (inputState) {
            InputState.SELECTING, InputState.BUNSETSU -> commitTopCandidate()
            InputState.COMPOSING -> if (showsLive()) commitTopCandidate() else commitRaw(confirm = true)   // ライブ変換は見えている変換で確定
            InputState.IDLE -> {
                if (pendingEditActive) {
                    confirmPendingInferredEdit()
                    return
                }
                val ic = host.ic ?: return
                val action = enterAction()
                val listLine = if (action == null) listLine() else ""
                if (action != null) {
                    ic.performEditorAction(action)
                } else if (multiLine()) {
                    // 複数行の欄: 改行の字を入れる (Enter のキーを送っても改行しない欄があった。ユーザー 2026-10-23)
                    ic.commitText("\n", 1)
                } else {
                    ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ENTER))
                    ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_ENTER))
                }
                SentenceFlow.boundary()   // 送信・改行で文が終わった
                endUnknownWordRun()
                predictions = emptyList()
                host.render()
                if (listLine.isNotEmpty()) continueList(listLine, ListMark.TRIES)   // 「・」の行の続き (フォークだけの機能)
            }
        }
    }

    private fun multiLine(): Boolean =
        ((host.editorInfo?.inputType ?: 0) and android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE) != 0

    /** Enter で行う動作 (送信・検索など)。null なら改行。複数行の欄では、送信・検索・移動のはっきりした指定のときだけ動作にし、
     *  ほかの指定 (完了・次へ) は改行にする (メモ帳などで Enter が改行にならなかった) */
    private fun enterAction(): Int? {
        val ei = host.editorInfo ?: return null
        if ((ei.imeOptions and EditorInfo.IME_FLAG_NO_ENTER_ACTION) != 0) return null
        val action = ei.imeOptions and EditorInfo.IME_MASK_ACTION
        if (action == EditorInfo.IME_ACTION_NONE || action == EditorInfo.IME_ACTION_UNSPECIFIED) return null
        if (multiLine() && action != EditorInfo.IME_ACTION_SEND && action != EditorInfo.IME_ACTION_SEARCH && action != EditorInfo.IME_ACTION_GO) return null
        return action
    }

    /** 確定キーの表示 (入力中は「確定」、そうでなければ入力欄の指定に合わせる) */
    fun enterLabel(): String {
        if (inputState != InputState.IDLE) return "確定"
        return when (enterAction()) {
            EditorInfo.IME_ACTION_SEND -> "送信"
            EditorInfo.IME_ACTION_SEARCH -> "検索"
            EditorInfo.IME_ACTION_GO -> "移動"
            EditorInfo.IME_ACTION_NEXT -> "次へ"
            EditorInfo.IME_ACTION_DONE -> "完了"
            else -> "改行"
        }
    }

    /** かなのまま確定。confirm = Enter で確定した: その読みに学習があれば、かなも 1 回分数える (PC の confirm と同じ) */
    fun commitRaw(confirm: Boolean = false) {
        if (dropIfTaken()) return
        flushRomaji()
        if (pendingEditActive) {
            if (composingText.isNotEmpty()) insertText(composingText)
            resetComposition()
            return
        }
        if (composingText.isNotEmpty()) keepTyped(composingText) {
            insertLearned(if (confirm && !privateField && !(settings.liveDisplay && staysKana())) learning.confirmKana(composingText, ctx) else null, composingText, composingText)
        }
        endUnknownWordRun()
        resetComposition()
    }

    // 確定した直後に全部消して、10 秒以内に同じ読みで別の表記を確定したら、前の表記は間違いだった (PC 版と同じ。
    // ユーザー 2026-11-06。PC の入力ログで 23 件中 22 件が 10 秒以内)。同じ表記を打ち直したときは何もしない
    private class Retype(val reading: String, val surface: String, val left: String, var chars: Int, val at: Long) { var erased = false }
    private var retype: Retype? = null

    /**
     * text を確定する。undo = 学習の前の値: 取消キーで学習も戻せるように、入れた字の記録に付ける。
     * reading = 確定した文の読み (打ち直しの判定に使う。部分の確定は null)
     */
    private fun insertLearned(undo0: Learning.Undo?, text: String, reading: String? = null) {
        val r = retype
        val demoted = if (reading != null && r != null && r.erased && !privateField && SystemClock.uptimeMillis() - r.at <= RETYPE_MS &&
            reading == r.reading && text != r.surface) learning.demote(r.reading, r.surface, r.left) else null
        val undo = learning.join(demoted, undo0)
        val last = hostUndoStack.lastOrNull()
        val left = ctx
        insertText(text)
        if (reading != null && reading.isNotEmpty() && text.isNotEmpty()) retype = Retype(reading, text, left, text.length, SystemClock.uptimeMillis())
        if (undo == null) return
        hostUndoStack.lastOrNull()?.takeIf { it !== last }?.learn = undo
        saveLearningSoon()
    }

    private var learningSavePending = false

    /** 確定が続く間もプロセスが落ちると学習が消えるので、少し待ってまとめて書く */
    private fun saveLearningSoon() {
        host.learningChanged()
        if (learningSavePending) return
        learningSavePending = true
        host.postDelayed(LEARNING_SAVE_MS) {
            learningSavePending = false
            learning.save()
        }
    }

    /** 候補の帯をタップ */
    private var contactRest: Map<String, String> = emptyMap()   // 連絡先のメールアドレスの、残りの字 → 全体

    /** 確定の後の帯に見せる字。連絡先のメールアドレスは、入れるのは残りの字でも、どれか分かるように全体を見せる */
    fun predictionLabel(s: String) = if (predictions == lastEmailStrip) contactRest[s] ?: s else s

    /** 変換中に打った英字 (連絡先のメールアドレスを探す)。英字のまま入れているならその字、ローマ字なら打ったキー。分からなければ空 */
    private fun typedLetters(): String = when {
        conversionEnd != 0 -> ""
        composingText.all { it.code in 0x21..0x7e } -> composingText + romaji.pending()
        keysValid && inputMode != InputMode.ALPHANUMERIC -> rawKeys.toString().replace('。', '.')
        else -> ""
    }

    /** 連絡先の名前・メールアドレス、近くの駅・市区町村を入れる (フォークだけの機能)。学習にも文の流れにも残さない */
    private fun insertContact(text: String) {
        val (_, tail) = splitAtConversionEnd(composingText)
        val keep = privateField
        privateField = true
        keepTyped(conversionTarget()) { insertText(text, raw = true) }
        privateField = keep
        SentenceFlow.reset()
        ctx += text
        suggestions = emptyList()
        if (tail.isNotEmpty()) continueWithTail(tail) else resetComposition()
    }

    /** 提案を選んだ: その文で確定する (打ったとおりの変換ではないので学習しない) */
    fun commitSuggestion(index: Int) {
        if (dropIfTaken()) return
        dismissPendingInferred()
        if (livePending) return   // 待っている間の提案は今の読みと合わない (PC 版と同じ)
        val sg = suggestions.getOrNull(index) ?: return
        if (sg.first == ContactBook.KIND || sg.first == NearPlaces.KIND) { insertContact(sg.second); return }
        if (!privateField) settings.recordSuggestUse(sg.second)
        noteDateUse(conversionTarget(), sg.second)
        // 気分の絵文字・顔文字 (6) は絵文字だけが来る: いま見えている 1 位の後ろに足す
        val text = if (sg.first == 6) (candidates.firstOrNull() ?: "") + sg.second else sg.second
        val (_, tail) = splitAtConversionEnd(composingText)
        keepTyped(conversionTarget()) { insertText(text) }
        ctx += text
        suggestions = emptyList()
        if (tail.isNotEmpty()) {
            continueWithTail(tail)
            return
        }
        resetComposition()
    }

    /**
     * 候補の長押しの「候補から削除」(HarmonyOS 版 suppressCandidate と同じ)。その読みでその表記を出さないようにし、
     * 学習の記録と、自分で登録した語からも外す。消した表記を返す (断ったら空)
     */
    fun suppressCandidate(index: Int, expected: String, ctx: android.content.Context): String {
        val at = if (expected.isNotEmpty()) candidates.indexOf(expected) else index
        if (at < 0 || at >= candidates.size) return ""
        val surface = candidates[at]
        val bunsetsu = inputState == InputState.BUNSETSU
        val reading = if (bunsetsu) bSegs.getOrNull(bCur) ?: "" else conversionTarget()
        if (reading.isEmpty() || surface.isEmpty()) return ""
        if (!Suppressed.suppress(ctx, reading, surface)) return ""
        learning.forgetChoice(reading, surface)
        learning.save()
        UnknownWordLearner.forget(reading, surface)
        host.saveUnknownWords()
        val removed = userDict.list().filter { it.reading == reading && it.word == surface }
        removed.forEach { userDict.remove(it) }
        if (removed.isNotEmpty()) host.learningChanged()
        if (bunsetsu) {
            // 文節の今の表記は候補の一覧とは別に持っているので、それを消したら残った候補の先頭に替える
            if (bChosen[bCur] == surface) {
                val left = Suppressed.filter(reading, bunsetsuCandidates(bCur).filter { it != surface })
                bChosen[bCur] = left.firstOrNull() ?: reading
            }
            showBunsetsu()
        } else {
            selectedCandidateIndex = 0
            updateCandidates()
        }
        return surface
    }

    fun commitCandidate(index: Int) {
        if (dropIfTaken()) return
        dismissPendingInferred()
        if (livePending && inputState == InputState.COMPOSING) {   // 待っている間の候補は前の読みの変換: 今の読みで変換し直して、その 1 位で
            flushLiveNow()
            if (index != 0) return
        }
        if (inputState == InputState.BUNSETSU) {
            pickBunsetsu(index)
            return
        }
        val text = candidates.getOrNull(index)
        if (text.isNullOrEmpty()) {
            resetComposition()
            return
        }
        commitChosen(text)
    }

    /** いま選んでいる候補で確定 (候補が無ければかなのまま) */
    fun commitTopCandidate() {
        if (dropIfTaken()) return
        dismissPendingInferred()
        if (inputState == InputState.BUNSETSU) {
            commitBunsetsu()
            return
        }
        val text = BunsetsuExtras.candidateToCommit(candidates, inputState == InputState.SELECTING, selectedCandidateIndex, livePhrase)
        if (text.isNullOrEmpty()) {
            commitPending()
            return
        }
        commitChosen(text)
    }

    /** 1 位以外を選んだ: 選び直した語だけを語として数える (読み全体だけだと次の文に効かない) */
    private fun learnCommit(reading: String, text: String): Learning.Undo? {
        val words = host.ai?.changedWords(reading, text)?.filter { it.reading != reading }.orEmpty()
        // 選んだ文の中での品詞 (文節の頭の語)。品詞ごとに分けて数える (PC 版と同じ。2026-11-09)
        val pw = host.ai?.pathPos(reading, text).orEmpty()
        val wholeLid = Pos.headLid(pw, 0)
        if (words.isEmpty()) return if (reading.length <= MAX_WHOLE_LEARN_LEN) learning.recordChoice(reading, text, ctx, wholeLid) else null
        val done = words.mapNotNull { learning.recordChoice(it.reading, it.surface, it.left, if (it.start >= 0) Pos.headLid(pw, it.start) else -1) }
        val whole = if (reading.length <= MAX_WHOLE_LEARN_LEN) learning.recordChoice(reading, text, ctx, wholeLid) else null
        return learning.undoOf(done + listOfNotNull(whole))
    }

    private fun isKnownConversion(reading: String, surface: String): Boolean {
        if (UnknownWordLearner.candidates(reading).contains(surface)) return true
        return host.ai?.canProduce(reading, surface) ?: false
    }

    private fun observeUnknownWord(reading: String, surface: String) {
        if (quasiCandidates.contains(surface)) {
            UnknownWordLearner.confirmQuasi(reading, surface)
        }
        UnknownWordLearner.observe(reading, surface) { r, s -> isKnownConversion(r, s) }
        host.saveUnknownWords()
    }

    private fun endUnknownWordRun() {
        UnknownWordLearner.endRun { r, s -> isKnownConversion(r, s) }
        host.saveUnknownWords()
    }

    private fun noteDeletedTailIfFrozen(composing: String, pending: String) {
        if (pending.isNotEmpty()) return
        val fk = host.ai?.frozenKana() ?: return
        if (fk.isEmpty() || composing != fk) return
        val wm = composingWatermark
        if (wm.length > fk.length && wm.startsWith(fk)) {
            UnknownWordLearner.noteDeletedTail(wm.substring(fk.length))
            composingWatermark = composing
        }
    }

    private fun commitChosen(text: String) {
        if (pendingEditActive) {
            insertText(text)
            val (_, tail) = splitAtConversionEnd(composingText)
            if (tail.isNotEmpty()) {
                continueWithTail(tail)
                return
            }
            resetComposition()
            host.render()
            return
        }
        val (typed, tail) = splitAtConversionEnd(composingText)
        val reading = (if (tail.isEmpty()) host.ai?.fixedReading(typed, text) else null) ?: typed   // 押し間違いを直した文は、直した読みで覚える
        val nonLearning = privateField || isNonLearningCandidate(reading, text)
        noteDateUse(reading, text)
        if (!privateField && tail.isEmpty() && text !in completions) SentenceFlow.noteSentence(reading, text)
        val undo = if (nonLearning) null else learnCommit(reading, text)
        if (!nonLearning) observeUnknownWord(reading, text)
        keepTyped(typed) { insertLearned(undo, text, if (tail.isEmpty()) reading else null) }
        if (!privateField && text !in completions) host.ai?.aiLearn(ctx, reading, text)   // AI学習 (設定でオンのときだけ学ぶ)。語の続きや打ったとおりの形は、読みと合わないので渡さない
        ctx += text
        if (tail.isNotEmpty()) {
            continueWithTail(tail)
            return
        }
        resetComposition()
        pushPredictions(text)
    }

    private fun commitPending() {
        flushRomaji()
        if (composingText.isNotEmpty()) keepTyped(composingText) { insertText(composingText) }
        resetComposition()
    }

    // ---------------------------------------------------------------- 英単語・数字・箇条書き (フォークだけの機能)
    private val spellConv by lazy { JapaneseConverter(tables.ROMAJI_TABLE) }   // つづりがかなに読めるかを見る

    /** カーソルの左が英数字か (Good の後の空白は半角に) */
    private fun afterEnglish(): Boolean = with(EnglishWords) { settings.englishSpace } &&
        host.ic?.getTextBeforeCursor(1, 0)?.lastOrNull()?.let { EnglishWords.latin(it) || it in '0'..'9' } == true

    /** 空白キーで、変換せずに確定する英単語。違えば空 */
    private fun englishWord(): String {
        if (inputState != InputState.COMPOSING || inputMode == InputMode.ALPHANUMERIC || !keysValid || rawKeys.isEmpty() || isRangeShrunk()) return ""
        if (!with(EnglishWords) { settings.englishSpace }) return ""
        return EnglishWords.toCommit(rawKeys.toString(), composingText, if (showsLive()) liveText() else null, spellConv)
    }

    private fun commitEnglishWord(): Boolean {
        val word = englishWord()
        if (word.isEmpty()) return false
        alphaRun = false
        flushRomaji()
        commitChosen(word)
        insertText(" ")
        predictions = emptyList()   // 空白の後には助詞 (は・の) を出さない
        host.render()
        return true
    }

    /** 打っている英単語の続き (Git → GitHub) と、打ち終わった英単語を候補に足して、足した語を返す (選んでも、かなの読みでは覚えない) */
    private fun addEnglish(cands: MutableList<String>): List<String> {
        if (!with(EnglishWords) { settings.englishPredict } || inputMode == InputMode.ALPHANUMERIC || !keysValid || isRangeShrunk() || cands.isEmpty()) return emptyList()
        val added = ArrayList<String>()
        val afterWord = ctx.length > 1 && ctx.endsWith(" ") && EnglishWords.latin(ctx[ctx.length - 2])
        for (a in EnglishWords.suggest(rawKeys.toString(), cands[0], afterWord, spellConv)) {
            var at = minOf(a.at, cands.size)
            for (w in a.words) {
                val now = cands.indexOf(w)
                if (now in 0 until at) continue
                if (now >= 0) cands.removeAt(now)
                if (at == 0) typoTop = ""
                cands.add(at++, w)
                added.add(w)
            }
        }
        return added
    }

    private val numbers = NumberStrip()

    /** 数字を入れた後: 3 桁カンマ・万・漢数字と、郵便番号の住所を帯に出す */
    private fun numbersAfter(text: String) {
        if (numbers.shows(predictions)) { predictions = emptyList(); host.render() }   // 1234 の後に . など: 前の数字の候補は片付ける
        numbers.clear()
        if (text.length != 1 || text[0] !in '0'..'9' || numericField || passwordField) return
        val n = NumberStrip.tail(host.ic?.getTextBeforeCursor(NumberStrip.LOOK, 0)?.toString() ?: return)
        val zip = NumberStrip.zip(n)
        showNumbers(n, NumberStrip.forms(n, emptyList()))
        if (zip.isNotEmpty()) host.ai?.address(zip) { a ->   // 住所は辞書から (裏で引く)。その間に何か打っていたら出さない
            if (inputState == InputState.IDLE && a.isNotEmpty() && NumberStrip.tail(host.ic?.getTextBeforeCursor(NumberStrip.LOOK, 0)?.toString() ?: "") == n)
                showNumbers(n, NumberStrip.forms(n, a))
        }
    }

    private fun showNumbers(n: String, forms: List<String>) {
        if (forms.isEmpty()) return
        predictions = numbers.show(n, forms)
        host.render()
    }

    /** 帯の 12,345 や住所を押した: 打った数字と入れ替える */
    private fun replaceNumber(index: Int) {
        val form = predictions.getOrNull(index) ?: return
        val old = numbers.old
        val ic = host.ic
        if (ic == null || ic.getTextBeforeCursor(old.length, 0)?.toString() != old) {   // カーソルを動かした後など: ほかの字を消さない
            numbers.clear()
            predictions = emptyList()
            host.render()
            return
        }
        val at = cursor()
        ic.beginBatchEdit()
        ic.deleteSurroundingText(old.length, 0)
        at?.let { pushHostOp(false, old, it - old.length) }
        SentenceFlow.backspace(old.length)
        predictions = emptyList()
        insertText(form, raw = true)
        ic.endBatchEdit()
        host.render()
    }

    /** カーソルのある行が「・」で始まっていれば、行の頭からカーソルまで */
    private fun listLine(): String {
        if (!with(ListMark) { settings.listMark } || passwordField) return ""
        val left = host.ic?.getTextBeforeCursor(ListMark.LOOK, 0)?.toString() ?: return ""
        return ListMark.line(left, left.length < ListMark.LOOK)
    }

    /** 改行が入ったのを見てから「・」を続ける。改行を送信に使うアプリでは、改行が入らないので何もしない */
    private fun continueList(line: String, tries: Int) {
        val ic = host.ic ?: return
        if (inputState != InputState.IDLE) return
        val erase = ListMark.after(line, ic.getTextBeforeCursor(line.length + 3, 0)?.toString() ?: return)
        when {
            erase == null -> if (tries > 0) host.postDelayed(ListMark.WAIT_MS) { continueList(line, tries - 1) }
            erase == 0 -> insertText(ListMark.MARK, raw = true)
            else -> ic.deleteSurroundingText(erase, 0)
        }
    }

    // ---------------------------------------------------------------- グライド入力 (HarmonyOS 版 KeyboardController と同じ。2026-12-08)
    /** 英語のなぞりで入れた語 (cur)、候補の全部 (all)、帯に出しているもの (shown)、語の後ろに付けた字 (英語は空白) */
    private class GlideRep(var cur: String, val all: List<String>, val suffix: String) {
        var shown: List<String> = emptyList()
    }

    /** 英語のなぞりで入れた語と、確定の後の帯に出したほかの候補。帯の候補を押すと、入れた語をその候補に置き換える */
    private var glideRep: GlideRep? = null

    private fun glideContext(): String =
        if (composingText.isNotEmpty()) ctx else host.ic?.getTextBeforeCursor(40, 0)?.toString() ?: ""

    private fun glidePrefix(): String = if (inputState == InputState.COMPOSING) composingText else ""

    private fun capWord(t: String, caps: Int): String =
        if (caps == 2) t.uppercase() else if (caps == 1) t.replaceFirstChar { it.uppercaseChar() } else t

    private fun showGlideAlts(rep: GlideRep) {
        glideRep = rep
        val shown = rep.all.filter { it != rep.cur }.take(12)
        rep.shown = shown
        // insertText の後の帯 (文の流れの続き) より後に出す
        host.post {
            if (glideRep !== rep) return@post
            predictions = Suppressed.filterAny(shown)   // 読みを空けて削除に足した表記を含む予測は出さない
            host.render()
        }
    }

    /** 確定の後の帯のなぞりの候補を押した: 入れた語 (と後ろの空白) を消して、その候補を入れる */
    private fun replaceGlide(rep: GlideRep, index: Int) {
        val alt = rep.shown.getOrNull(index) ?: return
        val old = rep.cur + rep.suffix
        val ic = host.ic
        val before = ic?.getTextBeforeCursor(old.length, 0)?.toString() ?: ""
        if (ic == null || before != old) {
            // 指でカーソルを動かした・アプリが書き換えたなど: ほかの字を消さないよう触らない
            glideRep = null
            predictions = emptyList()
            host.render()
            return
        }
        val at = cursor()
        ic.deleteSurroundingText(old.length, 0)
        at?.let { pushHostOp(false, old, it - old.length) }
        insertText(alt + rep.suffix, raw = true)
        rep.cur = alt
        showGlideAlts(rep)
    }

    /** なぞっている間の途中結果: 今指を離したら入る語 (QwertyKeyboardView が 0.1 秒ごとに呼んで、軌跡の近くに浮かせる)。何も変えない */
    fun glidePreview(keys: String, kxy: FloatArray, pts: FloatArray, caps: Int, done: (String) -> Unit) {
        val ai = host.ai ?: return done("")
        val gm = if (inputMode == InputMode.ALPHANUMERIC) 1 else 0
        ai.glide(gm, keys, kxy, pts, glideContext(), glidePrefix(), true) { r ->
            if (r.readings.isEmpty()) return@glide done("")
            val w = r.readings[r.pick.coerceIn(0, r.readings.size - 1)]
            done(if (gm == 1) capWord(w, caps) else w)
        }
    }

    /**
     * グライド入力: なぞった軌跡 (QwertyKeyboardView が集める) から読みか英単語を出して入れる。
     * keys = キーの文字、kxy = キーの中心、pts = 軌跡 (どちらも x, y の並び。キーの横の間隔を 1 にした単位)
     */
    fun handleGlide(keys: String, kxy: FloatArray, pts: FloatArray, caps: Int) {
        val ai = host.ai ?: return
        val gm = if (inputMode == InputMode.ALPHANUMERIC) 1 else 0
        val prefix = glidePrefix()
        // かなの選び直しの変換は、なぞっている間の途中結果 (glidePreview) で済んでいて覚えてあるので、ここでは数十 ms
        ai.glide(gm, keys, kxy, pts, glideContext(), prefix, true) { r ->
            if (r.readings.isEmpty()) return@glide
            val w = r.readings[r.pick.coerceIn(0, r.readings.size - 1)]
            if (gm == 1) {
                val word = capWord(w, caps)
                commitPending()
                insertText("$word ")
                showGlideAlts(GlideRep(word, r.readings.map { capWord(it, caps) }, " "))
                return@glide
            }
            // かな: 選ばなかった読みの変換を提案として帯に出す (入力中の読みがこのなぞりの直後のままの間だけ)
            ai.glideAltComp = prefix + w
            ai.glideAlts = r.alts
            handleDirectKana(w)
        }
    }

    /** 確定の後の帯の候補をタップ */
    fun commitPrediction(index: Int) {
        dismissPendingInferred()
        val gr = glideRep
        if (gr != null && predictions == gr.shown) {
            replaceGlide(gr, index)
            return
        }
        if (numbers.shows(predictions)) {
            replaceNumber(index)
            return
        }
        val text = predictions.getOrNull(index) ?: return
        insertText(text, raw = true)
        predictions = afterInsertStrip(emptyList())
        host.render()
    }

    /** 変換範囲を縮めて確定したときの残りを、続けて変換できる状態にする */
    private fun continueWithTail(tail: String) {
        revived = null
        composingUndoStack.clear()
        composingText = tail
        conversionEnd = 0
        inputState = InputState.COMPOSING
        selectedCandidateIndex = 0
        updateCandidates()
    }

    /** AI 変換で固定された前の方 (読み fk -> 表記 fs) を確定し、残りのかなを入力中に残す */
    private fun autoCommitFrozen(target: String, fk: String, fs: String) {
        // 速く打つと、ここに来るまでに入力がもう進んでいる。固定した読みが頭に残っていれば確定してよい
        if (fk.isEmpty() || !composingText.startsWith(fk) || !target.startsWith(fk) || isRangeShrunk()) return
        if (inputState != InputState.COMPOSING) return
        if (composingText == revived) return   // 取消キーで戻した文は、選び直している途中なので確定しない
        // 確定した文節も数える (PC の固定した文節と同じ。学習のある読みだけ)
        var left = ctx
        val chunks = host.ai?.frozenChunks().orEmpty()
        val done = if (privateField) emptyList() else chunks.mapNotNull { (k, s) ->
            learning.confirm(k, s, left).also { left += s }
        }
        if (!privateField) {
            for ((k, s) in chunks) UnknownWordLearner.observe(k, s) { r, t -> isKnownConversion(r, t) }
            host.saveUnknownWords()
        }
        insertLearned(learning.undoOf(done), fs)
        if (!privateField) host.ai?.aiLearn(ctx, fk, fs)
        ctx += fs
        host.ai?.clearFrozen(fk, fs)
        continueWithTail(composingText.substring(fk.length))
    }

    /** touchField = false: 入力欄の字はアプリが片付けたので、こちらでは消し直さない (送った字やほかの字を消さないため) */
    private fun resetComposition(touchField: Boolean = true) {
        livePending = false
        romaji.reset()
        rawKeys.setLength(0)
        touchAlts.clear()
        keysValid = true
        suggestions = emptyList()
        if (touchField && (composingText.isNotEmpty() || inputState != InputState.IDLE)) {
            reclaimComposing()
            host.ic?.setComposingText("", 1)
            host.ic?.finishComposingText()
        }
        composingShown = ""
        fieldHadComposing = false
        composingUndoStack.clear()
        composingText = ""
        revived = null
        composingWatermark = ""
        conversionEnd = 0
        candidates = emptyList()
        inferredCandidates = emptyList()
        quasiCandidates = emptyList()
        selectedCandidateIndex = 0
        bSegs.clear()
        bChosen.clear()
        bTails.clear()
        bNonLearning.clear()
        bCur = 0
        inputState = InputState.IDLE
        host.render()
    }

    fun handleCursorLeft() {
        if (inputState == InputState.BUNSETSU) {
            selectBunsetsu(bCur - 1)
            return
        }
        if (inputState != InputState.IDLE && composingText.isNotEmpty()) {
            if (conversionEnd == 0) conversionEnd = composingText.length
            if (conversionEnd > 1) {
                conversionEnd--
                updateCandidates()
            }
        } else {
            moveCursor(KeyEvent.KEYCODE_DPAD_LEFT)
        }
    }

    fun handleCursorRight() {
        if (inputState == InputState.BUNSETSU) {
            selectBunsetsu(bCur + 1)
            return
        }
        if (inputState != InputState.IDLE && composingText.isNotEmpty()) {
            if (conversionEnd > 0 && conversionEnd < composingText.length) {
                conversionEnd++
                if (conversionEnd == composingText.length) conversionEnd = 0
                updateCandidates()
            }
        } else {
            moveCursor(KeyEvent.KEYCODE_DPAD_RIGHT)
        }
    }

    /** あA キー: 日本語 → 英字 (→ 数字パッド。設定でオンのとき) → 日本語 (HarmonyOS 版 cycleInputMode と同じ) */
    // ---------------------------------------------------------------- 文節 (HarmonyOS 版 handleBunsetsu と同じ動き)
    private val bSegs = ArrayList<String>()     // 文節ごとの読み
    private val bChosen = ArrayList<String>()   // 文節ごとの今の表記
    private val bTails = ArrayList<String>()    // 文節の末尾の付属語 (かなだけの語をまとめた分) の読み
    private val bFixes = HashMap<String, String>()   // 打ち間違いを直した文節の読み -> 直した表記
    private val bNonLearning = ArrayList<HashSet<String>>()   // 文節ごとの、選んでも学習しない候補 (日付・数字・絵文字・提案)
    private var bCur = 0

    /** 空白キーで文節に分けられるか (2 字以上の入力中で、AI 変換が使えるとき) */
    val bunsetsuAvailable: Boolean
        get() = host.ai != null && composingText.length >= 2 && inputState == InputState.COMPOSING

    /** 空白キーの表示: 何も打っていなければ idle、入力中は「文節」(分けられないときと、文節の中は「変換」) */
    fun spaceLabel(idle: String): String = when {
        inputState == InputState.IDLE -> idle
        englishWord().isNotEmpty() -> "空白"
        bunsetsuAvailable -> "文節"
        else -> "変換"
    }

    /** 入力中なら文節に分ける。文節の中なら読みに戻す */
    private fun toggleBunsetsu() {
        if (dropIfTaken()) return
        if (inputState == InputState.BUNSETSU) {
            leaveBunsetsu()
            return
        }
        if (inputState != InputState.COMPOSING && inputState != InputState.SELECTING) return
        flushRomaji()
        val ai = host.ai ?: return
        if (composingText.isEmpty()) return
        adoptTouchFix()
        splitBunsetsu(ai, composingText)
        // 文節の最初の表記は変換の 1 位のままなので、削除した候補なら残った候補の先頭に替える (替えないと、そのまま確定される)
        for (i in bSegs.indices) {
            if (Suppressed.hidden(bSegs[i], bChosen[i])) bChosen[i] = Suppressed.filter(bSegs[i], bunsetsuCandidates(i)).first()
        }
        conversionEnd = 0
        suggestions = emptyList()
        typoTop = ""
        bCur = 0
        inputState = InputState.BUNSETSU
        showBunsetsu()
    }

    /**
     * 文節に分ける: 読み全体を AI 変換して、1 位の候補の語の区切りで分ける。かなだけの語 (助詞・助動詞・送り) は
     * 前の語につなげる (しゃしん|を|とっ|た -> 写真を|撮った)。区切りが取れなければ全体を 1 文節に
     */
    private fun splitBunsetsu(ai: AiConverter, reading: String) {
        val r = ai.convertNow(ctx, reading, if ("まる" in reading) 30 else 1, keys = keysValid)
        val typed = candidates.firstOrNull()?.takeIf { it == TypedForms.address(if (keysValid) rawKeys.toString() else "", reading) }
        val top = typed ?: r.cands.firstOrNull() ?: reading
        bFixes.clear()
        bSegs.clear()
        bChosen.clear()
        bTails.clear()
        bNonLearning.clear()
        // 数字にする・打ち間違いを直すなどで 1 位が差し替わると、語の区切りが 1 位と合わない。切ると字が欠けるので 1 文節に
        // 丸数字 (まるにじゅういち → ㉑)・URL・式の答えも、分けると出せなくなるので 1 文節に (フォークだけの決まり)
        if (r.ends.isEmpty() || r.lens.sum() != top.length || typed != null || TypedForms.calc(reading) != null ||
            r.cands.any { it.length == 1 && isCircledNumber(it[0]) }) {
            bSegs.add(reading)
            bChosen.add(top)
            bTails.add("")
            bNonLearning.add(HashSet())
            return
        }
        var rs = 0
        var ss = 0
        for (i in r.ends.indices) {
            val end = r.ends[i].coerceIn(rs, reading.length)
            val seg = reading.substring(rs, end)
            val surf = top.substring(ss, ss + r.lens[i])
            rs = end
            ss += r.lens[i]
            if (bSegs.isNotEmpty() && surf.isNotEmpty() && surf.all { it in 'ぁ'..'ゖ' || it == 'ー' } && seg !in BUNSETSU_PUNCT) {
                bSegs[bSegs.size - 1] += seg
                bChosen[bChosen.size - 1] += surf
                bTails[bTails.size - 1] += seg
            } else {
                // 辞書の長い複合語は辞書の語ごとに分ける (自然言語処理 → 自然|言語|処理。ユーザー辞書の語は分けない)
                val parts = if (userDict.lookup(seg).contains(surf)) null
                    else BunsetsuExtras.splitCompound(seg, surf) { pr, ps -> ai.hasWord(pr, ps) }
                for ((pr, ps) in parts ?: listOf(seg to surf)) {
                    bSegs.add(pr)
                    bChosen.add(ps)
                    bTails.add("")
                    bNonLearning.add(HashSet())
                }
            }
        }
        if (rs < reading.length) {   // 区切りが読みの終わりまで届いていなければ、残りを最後の文節に
            val rest = reading.substring(rs)
            bSegs[bSegs.size - 1] += rest
            bChosen[bChosen.size - 1] += rest
            bTails[bTails.size - 1] += rest
        }
        if (ForkDates.merge(bSegs, bChosen, bTails)) {   // 12月|25日 は 1 つの日付に
            bNonLearning.clear()
            repeat(bSegs.size) { bNonLearning.add(HashSet()) }
        }
        // 打ち間違いを直した文節: 候補の 2 番目に打ったままの形を出す。打った読みと表記が合わないので学習しない
        var from = 0
        for (i in bSegs.indices) {
            val to = from + bSegs[i].length
            if ((0 until r.typoSpans.size / 2).any { r.typoSpans[2 * it] < to && r.typoSpans[2 * it + 1] > from }) {
                bFixes[bSegs[i]] = bChosen[i]
                bNonLearning[i].add(bChosen[i])
            }
            from = to
        }
    }

    /** i 番目の文節の読みと、末尾の付属語の読み (かなだけの語をまとめた分)。分からなければ末尾は空 */
    private fun bunsetsuHeadTail(i: Int): Pair<String, String> =
        BunsetsuExtras.headTail(bSegs[i], bTails.getOrNull(i).orEmpty())

    /** i 番目の文節の候補 (日付・数字・ユーザー辞書・学習順・絵文字/顔文字/提案)。今の表記を必ず先頭に、前の文節を文脈にして変換 */
    private fun bunsetsuCandidates(i: Int): List<String> {
        val seg = bSegs[i]
        val (head, tail) = bunsetsuHeadTail(i)
        val left = ctx + bChosen.take(i).joinToString("")
        val r = host.ai?.convertNow(left, seg, 30)
        val out = ArrayList<String>()
        val nonLearning = HashSet<String>()
        var insAt = 0
        fun addUnique(s: String) {
            if (s !in out) out.add(s)
        }
        fun addAt(s: String) {
            if (s !in out) out.add(minOf(insAt++, out.size), s)
        }
        r?.cands?.forEach { if (renderable(it)) addUnique(it) }
        addUnique(seg)
        addUnique(toKatakana(seg))
        // 学習した未知語は 1 位のすぐ後ろに (読み全体と、頭+付属語の両方)
        insAt = if (out.isNotEmpty()) 1 else 0
        val unknownReadings = ArrayList<Pair<String, String>>()
        unknownReadings.add(seg to "")
        if (tail.isNotEmpty()) unknownReadings.add(head to tail)
        for ((reading, suffix) in unknownReadings) {
            for (u in UnknownWordLearner.candidates(reading)) addAt(u + suffix)
        }
        // 数字の書き換えは 1 位のすぐ後ろに、日付・時刻はその後ろに 1 つおきに。頭の読みに付属語をつなげて出す (今日の -> 12月25日の)
        val now = Calendar.getInstance()
        val numbers = ArrayList(BunsetsuExtras.withSuffix(NumberFormatter.predict(head), tail))
        val dates = ArrayList(BunsetsuExtras.withSuffix(ForkDates.predict(head, now), tail))
        if (tail.isNotEmpty()) {
            numbers.addAll(NumberFormatter.predict(seg))
            dates.addAll(ForkDates.predict(seg, now))
        }
        for (n in numbers) addAt(n)
        BunsetsuExtras.mixDates(out, dates, insAt + 1)
        nonLearning.addAll(numbers)
        nonLearning.addAll(dates)
        TypedForms.calc(seg)?.let { a ->   // 式の答え
            for (x in listOf(a.text, (r?.cands?.firstOrNull() ?: seg) + a.text)) { addAt(x); nonLearning.add(x) }
        }
        // 括弧は全種類 (文全体と同じ読みで引く)
        val brackets = Brackets.variants(seg)
        if (brackets.firstOrNull() == seg) {
            val rest = out.filter { it !in brackets }
            out.clear()
            out.addAll(brackets)
            out.addAll(rest)
            insAt = minOf(insAt, out.size)
        } else {
            for (b in brackets) {
                val at = out.indexOf(b)
                if (at in 0 until insAt) continue
                if (at >= 0) out.removeAt(at)
                out.add(minOf(insAt, out.size), b)
                insAt++
            }
        }
        preferGreetings(seg, out)
        // ユーザー辞書に登録した語は先頭に (読み全体と、頭+付属語)
        val user = LinkedHashSet<String>()
        user.addAll(userDict.lookup(seg))
        if (tail.isNotEmpty()) for (w in userDict.lookup(head)) user.add(w + tail)
        if (user.isNotEmpty()) {
            val next = ArrayList<String>()
            next.addAll(user)
            for (c in out) if (c !in user) next.add(c)
            out.clear()
            out.addAll(next)
        }
        // メールアドレス: @ の後ろにドメインの候補 + 半角 @
        var emailAt = minOf(1, out.size)
        for (m in emailCompletions(seg)) if (m !in out) {
            out.add(minOf(emailAt, out.size), m)
            emailAt++
        }
        val fwAt = out.indexOf("＠")
        if (fwAt >= 0 && "@" !in out) out.add(fwAt, "@")
        // 絵文字・顔文字は後ろに (辞書の表 + エンジンの提案)。読みの頭に付属語をつなげる
        val emojiReadings = ArrayList<Pair<String, String>>()
        emojiReadings.add(seg to "")
        if (tail.isNotEmpty()) emojiReadings.add(head to tail)
        for ((reading, suffix) in emojiReadings) {
            for (e in (tables.EMOJI_MAP[reading] ?: emptyList()) + (tables.KAOMOJI_MAP[reading] ?: emptyList())) {
                val x = e + suffix
                addUnique(x)
                nonLearning.add(x)
            }
        }
        // エンジンの提案 (絵文字・顔文字・記号・日付・英単語・住所・打ち間違いの直し)。選んでも学習しない
        val aiTop = r?.cands?.firstOrNull() ?: ""
        for ((kind, s) in EnglishWords.withCapital(r?.sugg.orEmpty())) {
            if (kind == 8) continue   // 1 位にした打ち間違いの直し (候補の帯で “ ” に囲む)
            val x = if (kind == 9 && tail.isNotEmpty()) s + tail else s
            addUnique(x)
            if (BunsetsuExtras.isSuggestionKindNonLearning(kind, x, aiTop, seg)) nonLearning.add(x)
        }
        val from = bSegs.take(i).sumOf { it.length }
        addTypedLatin(out, bSegs.joinToString(""), from, from + head.length, tail)
        // 学習した順 (文節の読みで。モデルの 1 位を覆さない範囲で)
        var list = ArrayList(learning.applyLearnedOrder(seg, out))
        // 準候補も末尾に
        val quasi = bunsetsuQuasi(i)
        for (q in quasi) if (q !in list) list.add(q)
        bFixes[seg]?.let { fixed ->   // 打ち間違いを直した文節: 直した形、打ったままの形、直した読みのほかの候補の順
            val near = listOf(fixed) + host.ai?.aroundFix(left, seg, fixed).orEmpty()
            list.removeAll(near.toSet())
            list.addAll(0, near)
            nonLearning.addAll(near.filter { it != near.getOrNull(1) })
        }
        // 半角カタカナはいちばん後ろに
        val fullKata = toKatakana(seg)
        val half = toHalfKatakana(fullKata)
        if (half != fullKata && half !in list) list.add(half)
        list = ArrayList(list.filter { renderable(it) })
        if (bSegs.size == 1) nonLearning.addAll(addEnglish(list))   // 英語の予測 (フォークだけの機能)
        // 読みのままの形は 5 番目までに必ず出す (文全体と同じ)
        BunsetsuExtras.readingWithinFirstFive(list, seg)
        // 今の表記は必ず先頭 (選んでいない文節の見た目と揃える)
        val cur = bChosen[i]
        list = ArrayList(BunsetsuExtras.withCurrentFirst(list, cur))
        if (i < bNonLearning.size) bNonLearning[i] = nonLearning
        return list
    }

    /** i 番目の文節の準候補 (読み全体と、頭+付属語) */
    private fun bunsetsuQuasi(i: Int): List<String> {
        val seg = bSegs[i]
        val (head, tail) = bunsetsuHeadTail(i)
        val out = LinkedHashSet<String>()
        for (q in UnknownWordLearner.quasiCandidates(seg)) out.add(q)
        if (tail.isNotEmpty()) for (q in UnknownWordLearner.quasiCandidates(head)) out.add(q + tail)
        return out.toList()
    }

    /** i 番目の文節で text を選んだとき、学習しない候補か (日付・数字・絵文字・顔文字・提案。文全体と同じ決まり) */
    private fun bunsetsuIsNonLearning(i: Int, text: String): Boolean {
        if (text in (bNonLearning.getOrNull(i) ?: emptySet())) return true
        if (i >= bSegs.size) return false
        val seg = bSegs[i]
        val (head, tail) = bunsetsuHeadTail(i)
        val now = Calendar.getInstance()
        if (BunsetsuExtras.isDateOrNumber(head, tail, text, now)) return true
        if (tail.isNotEmpty()) {
            if (text in ForkDates.predict(seg, now)) return true
            if (text in NumberFormatter.predict(seg)) return true
            if (tables.EMOJI_MAP[head]?.any { it + tail == text } == true) return true
            if (tables.KAOMOJI_MAP[head]?.any { it + tail == text } == true) return true
            if (tables.EMOJI_MAP[seg]?.contains(text) == true) return true
            if (tables.KAOMOJI_MAP[seg]?.contains(text) == true) return true
        } else {
            if (tables.EMOJI_MAP[seg]?.contains(text) == true) return true
            if (tables.KAOMOJI_MAP[seg]?.contains(text) == true) return true
        }
        return false
    }

    private fun showBunsetsu() {
        candidates = Suppressed.filter(bSegs[bCur], bunsetsuCandidates(bCur))   // 削除した候補を外す (HarmonyOS 版と同じ)
        val (head, tail) = bunsetsuHeadTail(bCur)
        val fullFlags = UnknownWordLearner.inferredFlags(bSegs[bCur], candidates)
        val flags = BooleanArray(candidates.size)
        for (i in candidates.indices) {
            flags[i] = fullFlags[i]
            if (!flags[i] && tail.isNotEmpty() && candidates[i].endsWith(tail)) {
                val base = candidates[i].dropLast(tail.length)
                if (base.isNotEmpty() && UnknownWordLearner.inferredFlags(head, listOf(base))[0]) flags[i] = true
            }
        }
        val inferred = ArrayList<String>()
        for (i in candidates.indices) if (flags[i]) inferred.add(candidates[i])
        inferredCandidates = inferred
        quasiCandidates = bunsetsuQuasi(bCur)
        selectedCandidateIndex = 0
        showComposing()
        host.render()
    }

    private fun selectBunsetsu(i: Int) {
        if (i < 0 || i >= bSegs.size) return
        bCur = i
        showBunsetsu()
    }

    /** 今の文節に候補を選んで、次の文節へ (最後の文節なら全部を確定) */
    private fun pickBunsetsu(index: Int) {
        candidates.getOrNull(index)?.let { bChosen[bCur] = it }
        if (bCur + 1 < bSegs.size) selectBunsetsu(bCur + 1) else commitBunsetsu()
    }

    /** 文節をやめて、読みの入力に戻す */
    private fun leaveBunsetsu() {
        bSegs.clear()
        bChosen.clear()
        bTails.clear()
        bNonLearning.clear()
        bCur = 0
        inputState = InputState.COMPOSING
        selectedCandidateIndex = 0
        updateCandidates()
    }

    /** 文節を全部つないで確定する。文節ごとに学習する (かなのままの文節は、その読みの学習があるときだけ数える) */
    private fun commitBunsetsu() {
        val text = bChosen.joinToString("")
        val reading = bSegs.joinToString("")
        val done = ArrayList<Learning.Undo>()
        if (!privateField) {
            var left = ctx
            // 確定した文の中での品詞 (文節ごとの頭の語。学習を品詞ごとに分ける。PC 版と同じ。2026-11-09)
            val pw = host.ai?.pathPos(reading, text).orEmpty()
            var r0 = 0
            for (i in bSegs.indices) {
                val lid = if (pw.isEmpty()) -1 else Pos.headLid(pw, r0)
                val chosen = bChosen[i]
                val nonLearning = bunsetsuIsNonLearning(i, chosen)
                val u = if (nonLearning) null
                    else if (bSegs[i] == chosen) learning.confirm(bSegs[i], chosen, left, lid)
                    else learning.recordChoice(bSegs[i], chosen, left, lid)
                if (u != null) done.add(u)
                left += chosen
                r0 += bSegs[i].length
                if (!nonLearning) UnknownWordLearner.observe(bSegs[i], chosen) { r, s -> isKnownConversion(r, s) }
            }
            host.saveUnknownWords()
            for (i in bSegs.indices) bunsetsuHeadTail(i).let { (h, t) -> noteDateUse(h, bChosen[i].removeSuffix(t)) }
            SentenceFlow.noteSentence(reading, text)
        }
        keepTyped(reading) { insertLearned(if (privateField) null else learning.undoOf(done), text, reading) }
        if (!privateField) host.ai?.aiLearn(ctx, reading, text)
        ctx += text
        resetComposition()
        pushPredictions(text)
    }

    fun cycleInputMode() {
        // 入力中の文字は確定しない (英字・数字も続けて足して一緒に変換する: ぱちんこ + CR、2000 + えん)
        when {
            subMode == SubMode.NUMERIC -> {
                inputMode = InputMode.HIRAGANA
                subMode = SubMode.KANA
            }
            inputMode == InputMode.ALPHANUMERIC -> {
                if (settings.numericPad) subMode = SubMode.NUMERIC
                else inputMode = InputMode.HIRAGANA
            }
            else -> inputMode = InputMode.ALPHANUMERIC
        }
        host.render()
    }

    /** 表示だけ出し直す (キーボードの種類を変えたときなど) */
    fun updateView() = host.render()

    /** 記号・絵文字の帯からの入力 */
    fun insertSymbol(sym: String) {
        dismissPendingInferred()
        if (inputState == InputState.COMPOSING && TypedForms.continuesCalc(composingText, sym)) {   // 式の途中の記号 (1+1=) は確定しないで続ける
            handleDirectKana(sym)
            return
        }
        commitTopCandidate()
        insertText(sym)
    }

    /** トグル入力で前の字を替えるための 1 字消し。取消キーで戻す記録には残さない (残すと取消で替える前の字が戻る。2026-12-30) */
    fun backspaceForToggle() {
        val cs = composingUndoStack.size
        val hs = hostUndoStack.size
        val last = hostUndoStack.lastOrNull()
        val lt = last?.text
        val la = last?.at
        val ltt = last?.t
        handleBackspace()
        while (composingUndoStack.size > cs) composingUndoStack.removeAt(composingUndoStack.size - 1)
        while (hostUndoStack.size > hs) hostUndoStack.removeAt(hostUndoStack.size - 1)
        if (last != null && hostUndoStack.lastOrNull() === last) { last.text = lt!!; last.at = la!!; last.t = ltt!! }
    }

    // ---------------------------------------------------------------- 取消
    /**
     * 取消キー。入力中ならその場で 1 文字ずつ戻す。確定済みなら、入力欄への直前の操作 (入れた・消した) を
     * 起きた位置まで戻って取り消す (本当の元に戻すと同じ順序で遡る)。変換の確定は、消さずに変換中へ戻す (CommitUndo)。
     * 戻した読みのままもう一度押すと消えて、次はその前の操作へ進む
     */
    fun undoLastDeletion() {
        if (dropIfTaken()) return
        dismissPendingInferred()
        if (inputState != InputState.IDLE) {
            if (inputState == InputState.COMPOSING && composingUndoStack.isEmpty() && composingText == revived && romaji.pending().isEmpty()) {
                resetComposition()
                return
            }
            val ch = composingUndoStack.removeLastOrNull() ?: return
            if (inputState == InputState.BUNSETSU) leaveBunsetsu()
            if (inputState == InputState.SELECTING) inputState = InputState.COMPOSING   // 候補を確定せず、読みへ戻す
            handleDirectKana(ch)
            return
        }
        retype = null
        val op = hostUndoStack.removeLastOrNull() ?: return
        val ic = host.ic ?: return
        ic.beginBatchEdit()
        if (op.kind == 2) {
            ic.setSelection(op.at, op.at)
        } else if (op.kind == 0) {
            // 入れた字の直後へ動いて、その字が本当にそこにあるときだけ消す
            ic.setSelection(op.at + op.text.length, op.at + op.text.length)
            if (ic.getTextBeforeCursor(op.text.length, 0)?.toString() == op.text) {
                ic.deleteSurroundingText(op.text.length, 0)
                UnknownWordLearner.abandonRun()
                // その確定で覚えたことも戻す (PC と同じ)。節が閉じて数えた文の流れは戻らない
                op.learn?.let { learning.restore(it); saveLearningSoon() }
                SentenceFlow.backspace(op.text.length)
                if (!pendingEditActive) op.typed?.let { revive(it) }   // 覚える語の欄を直している間は、そちらに入ってしまうので戻さない
            }
        } else {
            ic.setSelection(op.at, op.at)
            ic.commitText(op.text, 1)
        }
        ic.endBatchEdit()
    }

    /** insert で入れる字が、打った読み reading の確定だと控える (取消キーで変換中に戻すため) */
    private inline fun keepTyped(reading: String, insert: () -> Unit) {
        val last = hostUndoStack.lastOrNull()
        val typed = CommitUndo(reading, if (keysValid) rawKeys.toString() else null, touchAlts.toList())
        insert()
        hostUndoStack.lastOrNull()?.takeIf { it !== last }?.typed = typed
    }

    /** 確定した字を消した所で、打った読みの変換中に戻す */
    private fun revive(t: CommitUndo) {
        beginIfIdle()
        composingUndoStack.clear()   // 前に消した字は、この読みの続きではない
        composingText = t.reading
        keysValid = t.keysFit(JapaneseConverter(tables.ROMAJI_TABLE))
        if (keysValid) {
            rawKeys.append(t.keys)
            touchAlts.addAll(t.touch)
        }
        conversionEnd = 0
        inputState = InputState.COMPOSING
        revived = t.reading
        updateCandidates()
    }

    // ---------------------------------------------------------------- 入力欄への出力
    /** 入力欄に文字を確定する (出口はここ 1 箇所。取消のための記録もここ)。raw = 貼り付けなど: 括弧を組にしない */
    fun insertText(text: String, raw: Boolean = false) {
        if (pendingEditActive) {
            if (pendingEditTarget == "reading") pendingEditReading += text else pendingEditSurface += text
            host.render()
            return
        }
        val ic = host.ic ?: return
        if (text.isNotEmpty()) UnknownWordLearner.noteCommit()
        retype = null           // 打ち直しの判定は insertLearned が付け直す
        pasteFrom = null        // 自分で入れた (アプリに頼んだ貼り付けが失敗して自分で入れたときも、ここで記録する)
        reclaimComposing()      // 確定は未確定の範囲を置き換える。範囲が無いと見えている字の後ろに足されてしまう
        composingShown = ""     // ここから先の字は確定済み (同じ字でも付け直さない)
        // 開き括弧 (記号の欄の 1 字・かっこ の変換の組) は閉じと組で入れて、カーソルを中へ (HarmonyOS 版 組で。2026-10-14)
        val close = if (raw || passwordField) null   // 伏せ字の欄では、勝手に足した閉じ括弧に気づけない
            else Brackets.PAIRS[text] ?: if (text.length == 2 && Brackets.PAIRS[text.substring(0, 1)] == text.substring(1)) "" else null
        if (close != null) {
            val pair = if (close.isEmpty()) text else text + close
            val open = if (close.isEmpty()) text.substring(0, 1) else text
            // 開きを入れてから閉じを「カーソルは閉じの前」で入れる。確定の直後に位置を読んで 1 字戻すと、確定の前の古い位置を
            // 返すアプリでカーソルが開き括弧の左へ行った (ユーザー 2026-11-26「たまに開き括弧の左側にカーソルがいく」)
            ic.beginBatchEdit()
            ic.commitText(open, 1)
            ic.commitText(pair.substring(open.length), 0)
            ic.endBatchEdit()
            cursor()?.let { pushHostOp(true, pair, it - open.length) }
            if (!privateField) SentenceFlow.feed(pair.substring(0, 1))
            return
        }
        ic.commitText(text, 1)
        cursor()?.let { pushHostOp(true, text, it - text.length) }
        // 文の流れ (SentenceFlow) に入れる。@ を入れた (あっと の変換・記号) ときはメールのドメインの続き、ほかは文の流れの続きを
        // 確定の後の帯に出す (ユーザー 2026-10-13)。変換の確定のときは、この後の pushPredictions がまとめて出し直す
        if (!privateField) SentenceFlow.feed(text)
        val st = afterInsertStrip(emptyList())
        if (st.isNotEmpty()) { predictions = st; host.render() }
        numbersAfter(text)   // 3 桁カンマと住所 (フォークだけの機能)
    }

    /** 確定の後の帯: メールのドメインの続き > 文の流れの続き > base (絵文字など) */
    private fun afterInsertStrip(base: List<String>): List<String> {
        val es = emailStrip()
        lastEmailStrip = es
        if (es.isNotEmpty()) return es
        if (!settings.nextPhrases || privateField) return (SentenceFlow.predict() + base).distinct().take(16)
        // 句読点など > 自分が打った文の続き > 表の続き (表と助詞は、絵文字などの前に多くて 6 つ)
        val next = Suppressed.filterAny(NextPhrases.after(SentenceFlow.current())).take(6)
        return (SentenceFlow.predict() + SentenceFlow.continuations() + next + base).distinct().take(20)
    }

    private var lastEmailStrip: List<String> = emptyList()

    /** 入力欄のカーソルの前が「…@打ちかけのドメイン」なら、ドメインの続き (gmail.com …) */
    private fun emailStrip(): List<String> {
        val before = host.ic?.getTextBeforeCursor(64, 0)?.toString() ?: return emptyList()
        contactRest = if (passwordField) emptyMap() else ContactBook.emailRest(before)   // 連絡先のメールアドレスの続き (フォークだけの機能)
        if (contactRest.isNotEmpty()) return contactRest.keys.toList()
        val m = EMAIL_TAIL.find(before) ?: return emptyList()
        val typed = m.groupValues[1].lowercase()
        return EMAIL_DOMAINS.filter { it.startsWith(typed) && it != typed }.take(6).map { it.substring(typed.length) }
    }

    private fun deleteBeforeCursor() {
        deleteBeforeCursorRaw()
        // メールのドメインを出していたら、消した後の形で出し直す (@ を消したら帯を空に。ユーザー 2026-10-13)
        if (lastEmailStrip.isNotEmpty() && predictions == lastEmailStrip) {
            predictions = emailStrip()
            lastEmailStrip = predictions
        }
    }

    private fun deleteBeforeCursorRaw() {
        val ic = host.ic ?: return
        val sel = ic.getSelectedText(0)
        if (!sel.isNullOrEmpty()) {
            retype = null
            SentenceFlow.backspace(sel.length)
            val at = cursor()
            // ウェブページの欄では ⌫ キーを送る。commitText("") だと、段落を丸ごと選んだとき、WordPress (7.2 から) のブロックエディタで
            // 字が消えずに、カーソルが前の段落へ飛んだ
            if (fieldKind == EditorInfo.TYPE_CLASS_TEXT or EditorInfo.TYPE_TEXT_VARIATION_WEB_EDIT_TEXT) {
                ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DEL))
                ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_DEL))
            } else ic.commitText("", 1)
            at?.let { pushHostOp(false, sel.toString(), it) }
            return
        }
        // 最後の 1 文字 (絵文字の合成列なども 1 文字として) を消す
        val before = ic.getTextBeforeCursor(16, 0)?.toString() ?: ""
        if (before.isEmpty()) {
            // 読めない入力欄 (や先頭): キーを送って入力欄に任せる
            SentenceFlow.backspace()
            ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DEL))
            ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_DEL))
            return
        }
        val bi = BreakIterator.getCharacterInstance()
        bi.setText(before)
        val start = bi.preceding(before.length).coerceAtLeast(0)
        val ch = before.substring(start)
        SentenceFlow.backspace(ch.length)
        val at = cursor()
        // 確定した字を後ろから消している (確定した分より多く消したら打ち直しではない)
        retype?.let { r -> if (r.erased) retype = null else { r.chars -= ch.length; if (r.chars <= 0) r.erased = true } }
        ic.deleteSurroundingText(ch.length, 0)
        at?.let { pushHostOp(false, ch, it - ch.length) }
        predictions = emptyList()
        host.render()
    }

    // アプリに貼り付けを頼んだときの、頼む前のカーソルの位置 (アプリが入れた字を、取消キーで戻せるように後から記録する)
    private var pasteFrom: Int? = null
    private var pasteUntil = 0L

    /** アプリに貼り付けを頼む直前に呼ぶ。入った字は、カーソルが前へ動いたとき (onHostSelection) に記録する */
    fun expectAppPaste() {
        pasteFrom = cursor()
        pasteUntil = SystemClock.uptimeMillis() + PASTE_WAIT_MS
    }

    /**
     * 入力欄のカーソルが動いた (onUpdateSelection)。アプリに頼んだ貼り付けなら、入った字を取消の記録に積む。
     * 直前の確定の遅れた通知 (位置が動いていない) は飛ばして待つ。待つのは PASTE_WAIT_MS まで (後で指で動かした分を数えない)
     */
    /**
     * 指で (タップ・► など) カーソルを未確定の範囲の外へ動かした。範囲を残したままだと、次の 1 字はその範囲に書かれて
     * カーソルが前の場所へ戻る (ユーザー 2026-11-26「文末をタップしても、1 文字でも打つと元の位置に戻ってしまう」)。
     * 範囲を外し、入力中なら見えている字のまま確定して入力を終える。自分の書き込みの後はカーソルが範囲の端にあるので、ここに来ない
     */
    fun onHostCursor(selStart: Int, selEnd: Int, compStart: Int, compEnd: Int) {
        if (compStart < 0 || compEnd <= compStart) return
        if (selStart in compStart..compEnd && selEnd in compStart..compEnd) return
        host.ic?.finishComposingText()
        fieldComposing = false
        if (inputState != InputState.IDLE) dropComposing()
    }

    fun onHostSelection(start: Int, end: Int) {
        val from = pasteFrom ?: return
        if (SystemClock.uptimeMillis() > pasteUntil) { pasteFrom = null; return }
        if (start != end || start <= from) return
        pasteFrom = null
        val text = host.ic?.getTextBeforeCursor(start - from, 0)?.toString() ?: return
        if (text.length == start - from) pushHostOp(true, text, from)
    }

    private fun pushHostOp(insert: Boolean, text: String, at: Int) {
        if (text.isEmpty() || at < 0) return
        val now = System.currentTimeMillis()
        val last = hostUndoStack.lastOrNull()
        // ⌫ を続けて押して消した分は 1 回にまとめる (取消キー 1 回で消した語ごと戻る。HarmonyOS 版と同じ、2026-10-14)
        if (!insert && last != null && last.kind == 1 && last.at == at + text.length && now - last.t < UNDO_MERGE_MS) {
            last.text = text + last.text
            last.at = at
            last.t = now
            return
        }
        hostUndoStack.add(HostOp(if (insert) 0 else 1, text, at))
        if (hostUndoStack.size > MAX_HOST_UNDO) hostUndoStack.removeAt(0)
    }

    /** 入力欄のカーソルの位置 (読めなければ null) */
    private fun cursor(): Int? {
        val et = host.ic?.getExtractedText(ExtractedTextRequest().apply { hintMaxChars = 0 }, 0) ?: return null
        if (et.selectionStart < 0) return null
        return et.startOffset + et.selectionStart
    }

    private fun moveCursor(code: Int) {
        val ic = host.ic ?: return
        // 欄の端で矢印キーを送ると、アプリはカーソルの代わりにフォーカスを隣の部品へ動かし、欄をタップし直すまで打てなくなる
        // (ユーザー 2026-11-26「なにも入力していない状態で左矢印を押すと、なにも入力できなくなる」)。動く先の字が無ければ送らない
        val side = if (code == KeyEvent.KEYCODE_DPAD_LEFT) ic.getTextBeforeCursor(1, 0) else ic.getTextAfterCursor(1, 0)
        if (side != null && side.isEmpty()) return
        // ◄► の移動も取消キーで戻せるように (続けて動かした分は 1 つ、動かす前の位置を残す)
        cursor()?.let { from -> if (hostUndoStack.lastOrNull()?.kind != 2) hostUndoStack.add(HostOp(2, "", from)) }
        ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, code))
        ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, code))
    }

    /** 入力中の文字列を入力欄に出す: 読み (変換範囲を縮めていればその部分に色) か、選んでいる候補 + 残りのかな */
    /** ライブ変換で見せる 1 位 (読み全体を変換した候補があるとき)。無ければ null (かなのまま見せる) */
    private fun liveTop(): String? =
        if (settings.liveDisplay && !kanaField && inputState == InputState.COMPOSING && conversionEnd == 0 && composingText.isNotEmpty())
            BunsetsuExtras.candidateToCommit(candidates, false, 0, livePhrase)?.takeIf { it.isNotEmpty() } else null

    /** 短いのでかなのまま見せるか。変換を待っている間は、前に変換した読みが短ければ (かなで見せていた続き)、変換するまでかなのまま */
    private fun staysKana() = LiveShort.keeps(composingText, settings.liveShort) || (livePending && LiveShort.keeps(liveRead, settings.liveShort))
    private var liveRead = ""   // 最後に変換した読み

    /** ライブ変換で見せる文。短い言葉をかなのままにするときは null */
    private fun liveText(): String? = if (staysKana()) null else liveTop()

    /** 入力中の全部が、変換した形で見えているか (打ちかけのローマ字が後ろに残っていない。打ったとおりのアドレスには、打ちかけの字も入っている) */
    private fun showsLive(): Boolean = liveText()?.let { romaji.pending().isEmpty() || TypedForms.isAddress(it) } ?: false

    private fun showComposing() {
        if (deleteRange?.text == typedShown()) return   // ⌫ のスライドの途中に届いた変換の結果: 終わってから出す
        val ic = host.ic ?: return
        lastComposingEdit = SystemClock.uptimeMillis()
        if (!reclaimComposing()) {   // 遅れて届いた変換の結果: アプリが空にした欄へ書き戻さない
            dropComposing()
            return
        }
        if (inputState == InputState.BUNSETSU) {   // 文節をつないで、今の文節に色を付ける
            composingShown = bChosen.joinToString("")
            val s = SpannableString(composingShown)
            val at = bChosen.take(bCur).sumOf { it.length }
            val len = bChosen.getOrNull(bCur)?.length ?: 0
            if (len > 0) s.setSpan(BackgroundColorSpan(RANGE_BG), at, at + len, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            ic.setComposingText(s, 1)
            return
        }
        if (inputState == InputState.SELECTING) {
            val (_, tail) = splitAtConversionEnd(composingText)
            composingShown = (candidates.getOrNull(selectedCandidateIndex) ?: "") + tail
            ic.setComposingText(composingShown, 1)
            return
        }
        val live = liveText()
        val typed = live != null && TypedForms.isAddress(live)   // 打ったとおりのアドレスには、打ちかけの字も入っている
        val shown = (live ?: composingText) + if (typed) "" else romaji.pending()   // 打ちかけのローマ字も後ろに出す
        composingShown = shown
        if (live == null && isRangeShrunk()) {
            val s = SpannableString(shown)
            s.setSpan(BackgroundColorSpan(RANGE_BG), 0, conversionEnd, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            ic.setComposingText(s, 1)
        } else {
            ic.setComposingText(shown, 1)
        }
    }

    // ---------------------------------------------------------------- 候補
    private fun isRangeShrunk() = conversionEnd in 1 until composingText.length

    private fun splitAtConversionEnd(composing: String): Pair<String, String> {
        val end = if (isRangeShrunk()) conversionEnd else composing.length
        return composing.substring(0, end) to composing.substring(end)
    }

    private fun conversionTarget() = splitAtConversionEnd(composingText).first

    /** 予測 (読みの続きの語・決まり文句) で出した候補。読みが打った分より長いので、打った読みでは学習しない */
    private var completions: Set<String> = emptySet()

    /** 候補の先頭に足した決まり文句 (無ければ空)。入力中の確定とライブ変換では使わない */
    private var livePhrase = ""

    /** 日付・数字の書き換え・絵文字・予測は、その場の値や記号や読みの違う語なので学習しない */
    private fun isNonLearningCandidate(reading: String, text: String): Boolean =
        text in completions ||
            text in ForkDates.predict(reading, Calendar.getInstance()) ||
            text in NumberFormatter.predict(reading) ||
            tables.EMOJI_MAP[reading]?.contains(text) == true ||
            tables.KAOMOJI_MAP[reading]?.contains(text) == true

    // ---------------------------------------------------------------- ライブ変換の遅延 (PC 版 live_wait と同じ。2026-12-06)
    // 字を打っている間は変換を待ち、打つ手が LIVE_WAIT_MS 止まってから変換する。待っている間は、前の変換に後から打ったかなを
    // つないで見せる。消す・動かすなどのキーでは、今までどおりその場で変換する (updateCandidates が待ちを取り消す)
    private var livePending = false
    private var liveGen = 0

    private fun afterTyped() {
        if (!(settings.liveDisplay && settings.liveWait) || inputState != InputState.COMPOSING || composingText.isEmpty()) {
            updateCandidates()
            return
        }
        livePending = true
        livePhrase = ""
        candidates = host.ai?.provisional(conversionTarget()) ?: emptyList()
        quasiCandidates = emptyList()
        val flags = UnknownWordLearner.inferredFlags(conversionTarget(), candidates)
        val inferred = ArrayList<String>()
        for (i in candidates.indices) if (flags[i]) inferred.add(candidates[i])
        inferredCandidates = inferred
        suggestions = emptyList()
        showComposing()
        host.render()
        val g = ++liveGen
        host.postDelayed(LIVE_WAIT_MS) {
            if (g == liveGen && livePending) updateCandidates()
        }
    }

    /** 待っている変換を今すぐ行う (確定・変換・候補を押したとき) */
    private fun flushLiveNow() {
        if (!livePending) return
        host.ai?.prime(ctx, conversionTarget())
        updateCandidates()
    }

    fun updateCandidates() {
        livePending = false
        liveRead = composingText
        if (inputState == InputState.BUNSETSU) return   // 文節の候補は文節ごとに出す (裏の変換の結果が届いても上書きしない)
        if (composingText.isEmpty()) {
            if (composingWatermark.isNotEmpty()) {
                UnknownWordLearner.noteAbandonedReading(composingWatermark)
                composingWatermark = ""
            }
            candidates = emptyList()
            inferredCandidates = emptyList()
            quasiCandidates = emptyList()
            suggestions = emptyList()
            showComposing()   // ローマ字の打ちかけだけのとき
            host.render()
            return
        }
        if (composingText.length > composingWatermark.length) { composingWatermark = composingText }
        val target = conversionTarget()
        val fullKatakana = toKatakana(target)
        val ai = host.ai
        var cands = ArrayList<String>()
        if (ai != null) {
            ai.liveCommit = settings.liveCommit
            cands.addAll(ai.candidates(ctx, target) { if (conversionTarget() == target) updateCandidates() })
            // 長い入力で前の方が固定されたとき: 既定 (保留) では入力欄に確定しない (固定した部分に候補を持たせ、一覧から選び直せる)。
            // 設定「オート確定」がオンなら、固定した所を入力欄に確定して、残りだけを入力中に残す
            val fk = ai.frozenKana()
            if (ai.liveCommit && fk.isNotEmpty() && !isRangeShrunk()) {
                val fs = ai.frozenSurf()
                host.post { autoCommitFrozen(target, fk, fs) }
            }
        }
        if (fullKatakana !in cands) cands.add(fullKatakana)
        if (target !in cands) cands.add(target)
        // 英数字の全角 (issue #101: 全角数字を打つ手段が無かった)
        val wide = buildString { for (ch in target) append(if (ch in '!'..'~') ch + 0xFEE0 else ch) }
        if (wide != target && wide !in cands) cands.add(wide)
        // 日付・時刻と数字の書き換えは 1 位のすぐ後ろに
        var insAt = if (cands.isNotEmpty()) 1 else 0
        for (u in UnknownWordLearner.candidates(target)) {
            if (u !in cands) cands.add(insAt++, u)
        }
        for (d in ForkDates.predict(target, Calendar.getInstance()) + NumberFormatter.predict(target)) {
            if (d !in cands) cands.add(insAt++, d)
        }
        // 括弧は全種類を必ず出す (Brackets.kt)。括弧 1 字を打ったときは同じ側の全種類を先頭から (打った字が 1 位)、
        // かっこ などの読みでは全種類の組を 1 位の後ろに足す
        val brackets = Brackets.variants(target)
        if (brackets.firstOrNull() == target) {
            cands = ArrayList(brackets + cands.filter { it !in brackets })
        } else {
            // 辞書に下の方で入っている組 (（）「」 など) も引き上げる
            for (b in brackets) {
                val at = cands.indexOf(b)
                if (at in 0 until insAt) continue
                if (at >= 0) cands.removeAt(at)
                cands.add(insAt++, b)
            }
        }
        preferGreetings(target, cands)
        // 予測 (HarmonyOS 版と同じ置き方): 決まり文句は先頭に、読みの続く語 (学習した語・辞書の語) は 1 位の直後に 3 つまで
        val comp = LinkedHashSet<String>()
        val phrase = tables.PREDICTIVE_PHRASES.firstOrNull {
            target.length >= it.minPrefix && target.length < it.reading.length && it.reading.startsWith(target)
        }
        var words = emptyList<String>()
        var sentence = ""
        if (target.length >= 2 && !isRangeShrunk()) {
            sentence = SentenceFlow.sentenceFor(target, romaji.nextKana())?.takeIf { !privateField && inputMode != InputMode.ALPHANUMERIC } ?: ""
            if (sentence.isNotEmpty()) comp.add(sentence)   // 何度も確定した文 (設定でオンのときだけ)
            comp.addAll(learning.completions(target, 2))
            // 辞書の続きは、4 字以上打っていて続きの語が 1 つに絞れたときだけ (HarmonyOS 版 PredictiveConversion と同じ。
            // 何でも足すと、打った以上に続きが付いた候補が並んだ。ユーザー 2026-10-14)
            // 1 つに絞れないときは、よく使う順に 3 つまでを 4 番目から (いんすと → インストール。フォークだけの機能)
            if (target.length >= 4) words = ai?.completeWords(target, romaji.nextKana(), 4).orEmpty()
            if (words.size == 1) { comp.addAll(words); words = emptyList() }
        }
        val inserted = ArrayList<String>()
        var at = minOf(1, cands.size)
        for (c in comp) {
            if (inserted.size >= 3) break
            if (c in cands || c == phrase?.text) continue
            // 同じ語の書き方違い (ごめんなさい・ゴメンナサイ) で枠を埋めない
            if (c != sentence && (inserted + listOfNotNull(phrase?.text)).any { ai?.sameWord(target, it, c) == true }) continue
            cands.add(at++, c)
            inserted.add(c)
        }
        at = maxOf(at, 3)
        for (c in words) {
            if (inserted.size >= 3) break
            if (c in cands || (inserted + listOfNotNull(phrase?.text)).any { it == c || ai?.sameWord(target, it, c) == true }) continue
            at = minOf(at, cands.size)
            cands.add(at++, c)
            inserted.add(c)
        }
        // 分野別の追加辞書の続き (かくまくはん → 角膜反射)。4 番目から 2 つまで。フォークだけの機能
        if (target.length >= 4 && !isRangeShrunk()) for (c in ai?.fieldWords(target, romaji.nextKana(), 2).orEmpty()) {
            if (c in cands || c == phrase?.text) continue
            at = minOf(at, cands.size)
            cands.add(at++, c)
            inserted.add(c)
        }
        if (phrase != null) {
            cands.remove(phrase.text)
            cands.add(0, phrase.text)
        }
        completions = (inserted + listOfNotNull(phrase?.text)).toSet()
        // ユーザー辞書に登録した語は先頭に (HarmonyOS 版 withRegisteredWords と同じ)
        val user = userDict.lookup(target)
        if (user.isNotEmpty()) cands = ArrayList(user + cands.filter { it !in user })
        livePhrase = phrase?.text?.takeIf { it !in user } ?: ""   // 自分で登録した語なら予測として除かない
        // メールアドレス: @ の後ろにドメインの候補 (HarmonyOS 版 emailCompletions と同じ。ユーザー 2026-10-13)
        var emailAt = minOf(1, cands.size)
        for (m in emailCompletions(target)) if (m !in cands) cands.add(emailAt++, m)
        // あっと -> 全角の ＠ しか無かった。メールアドレスに使う半角の @ をその前に
        val fwAt = cands.indexOf("＠")
        if (fwAt >= 0 && "@" !in cands) cands.add(fwAt, "@")
        // 絵文字・顔文字は後ろに (HarmonyOS 版の辞書変換と同じ位置)
        for (e in (tables.EMOJI_MAP[target] ?: emptyList()) + (tables.KAOMOJI_MAP[target] ?: emptyList())) {
            if (e !in cands) cands.add(e)
        }
        addTypedLatin(cands, composingText, 0, target.length)
        addLatinInSentence(cands, target)
        cands = ArrayList(learning.applyLearnedOrder(target, cands))
        // 提案: 候補に混ぜず分ける (エンジンの提案 + こちらの日付・括弧・絵文字・顔文字)。候補からは外す
        if (settings.separateSuggest && ai != null) {
            // 1 位にした打ち間違いの直し (種類 8) は提案に出さず、候補の帯で “ ” で囲む印にだけ使う
            typoTop = ai.suggestions.firstOrNull { it.first == 8 }?.second ?: ""
            afterEmoji = ai.suggestions.filter { it.first == 9 }.map { it.second }   // 確定の後の帯に出す絵文字・顔文字
            val sg = ArrayList(EnglishWords.withCapital(ai.suggestions).filter { it.first != 8 && it.first != 9 })
            val dates = ForkDates.predict(target, Calendar.getInstance())
            val moveDates = sg.any { it.first == 2 }
            // 単位の記号 (℃・%・° …) と丸数字 (①) は文の中で使うので提案に回さない (HarmonyOS 版のエンジンと同じ、2026-10-14)
            val symbolic = { c: String -> c.any { it !in UNIT_MARKS && !isCircledNumber(it) } && c.none { it.isLetterOrDigit() } || (tables.EMOJI_MAP[target]?.contains(c) == true) || (tables.KAOMOJI_MAP[target]?.contains(c) == true) }
            val moved = cands.filter { c -> c != target && (sg.any { it.second == c } || (moveDates && c in dates) || (symbolic(c) && target.any { it in 'ぁ'..'ゖ' })) }
            for (c in moved) if (sg.none { it.second == c }) sg.add(7 to c)
            val rest = cands.filter { it !in moved }
            if (rest.isNotEmpty()) cands = ArrayList(rest)
            // 選んだことのある提案を同じ種類の中で前に (括弧は人によって使う組が違う。HarmonyOS 版と同じ、2026-10-14)
            // なぞりのかなの、ほかの読みの変換 (種類 10)。入力中の読みがなぞった直後のままのときだけ (HarmonyOS 版と同じ)
            if (ai.glideAlts.isNotEmpty() && composingText == ai.glideAltComp) {
                for (t in ai.glideAlts) if (t != cands.firstOrNull() && sg.none { it.second == t }) sg.add(10 to t)
            }
            val use = withDateShapes(settings.suggestUse, dates)
            val hidden = Suppressed.filterAny(sg.map { it.second }).toHashSet()
            suggestions = Brackets.orderSuggestions(brackets, sg.filter { renderable(it.second) && it.second in hidden }.distinctBy { it.second }, use)
        } else {
            suggestions = emptyList()
        }
        val quasi = UnknownWordLearner.quasiCandidates(target)
        for (q in quasi) {
            if (q !in cands) cands.add(q)
        }
        // 半角カタカナ (ほかに出す手段が無かった。ユーザー 2026-10-13)。いちばん後ろに
        val half = toHalfKatakana(toKatakana(target))
        if (half != toKatakana(target) && half !in cands) cands.add(half)
        cands = ArrayList(cands.filter { renderable(it) })
        completions = completions + addEnglish(cands)   // 英語の予測 (フォークだけの機能)
        // 読みのままの形は 5 番目までに必ず出す (あいうえおんがく のような題名。スマホには無変換キーが無い。ユーザー 2026-10-31)
        val kanaAt = cands.indexOf(target)
        if (kanaAt > 4) {
            cands.removeAt(kanaAt)
            cands.add(4, target)
        }
        if (!isRangeShrunk()) addTypedForms(target, cands)
        val near = if (passwordField) emptyList() else NearPlaces.pick(target, cands)   // 近くの駅・市区町村 (フォークだけの機能)
        candidates = Suppressed.filter(target, cands)   // 削除した候補を外す (HarmonyOS 版と同じ)
        quasiCandidates = quasi
        val flags = UnknownWordLearner.inferredFlags(target, candidates)
        val inferred = ArrayList<String>()
        for (i in candidates.indices) if (flags[i]) inferred.add(candidates[i])
        inferredCandidates = inferred
        if (near.isNotEmpty()) suggestions = suggestions.filter { s -> near.none { it.second == s.second } } + near
        if (!passwordField) suggestions = ContactBook.withContacts(target, candidates, typedLetters(), suggestions)   // 連絡先 (フォークだけの機能)
        orderSuggestions(target, candidates)
        if (inputState != InputState.SELECTING) selectedCandidateIndex = 0
        else selectedCandidateIndex = selectedCandidateIndex.coerceAtMost(cands.size - 1)
        showComposing()
        host.render()
    }

    /** URL・メールアドレスは打ったとおりを先頭に、式の後の = では答えを 2 番目から (フォークだけの機能。TypedForms) */
    private fun addTypedForms(target: String, cands: MutableList<String>) {
        val typed = TypedForms.address(if (keysValid) rawKeys.toString() else "", target)
        if (typed != null) {
            cands.remove(typed)
            cands.add(0, typed)
            typoTop = ""
            completions = completions + typed   // 学習はしない
            return
        }
        val a = TypedForms.calc(target) ?: return
        val add = listOfNotNull(a.text.takeIf { a.at == 0 }, (cands.firstOrNull() ?: target) + a.text)   // 2、1+1=2
        cands.removeAll(add)
        cands.addAll(minOf(1, cands.size), add)
        completions = completions + add
    }

    /** よく選ぶ日付の形 (2 回以上) を、提案の並びで前に */
    private fun withDateShapes(use: Map<String, Int>, dates: List<String>): Map<String, Int> =
        use + dates.associateWith { maxOf(use[it] ?: 0, (use[ForkDates.SHAPE_KEY + TypedForms.dateShape(it)] ?: 0).takeIf { n -> n >= 2 } ?: 0) }

    private fun noteDateUse(reading: String, text: String) {
        if (!privateField && text in ForkDates.predict(reading, Calendar.getInstance())) settings.recordSuggestUse(ForkDates.SHAPE_KEY + TypedForms.dateShape(text))
    }

    private fun orderSuggestions(reading: String, cands: List<String>) {
        if (suggestions.isEmpty() || cands.isEmpty() || !isKanaReadingForOrder(reading)) {
            suggestionExtraFrom = suggestions.size
            suggestionExtraAfter = 0
            return
        }
        val last = lastVariantIndexForOrder(reading, cands)
        if (last == 0) {
            suggestionExtraFrom = suggestions.size
            suggestionExtraAfter = 0
            return
        }
        val front = ArrayList<Pair<Int, String>>()
        val extra = ArrayList<Pair<Int, String>>()
        for (sg in suggestions) {
            if (isExtraSuggestionKindForOrder(sg.first)) extra.add(sg) else front.add(sg)
        }
        if (extra.isEmpty()) {
            suggestionExtraFrom = suggestions.size
            suggestionExtraAfter = 0
            return
        }
        suggestions = front + extra
        suggestionExtraFrom = front.size
        // かっこ では、読みの続く当て字 (かっ子・勝っこ) の後ろまで下げると見えなくなるので、括弧・格好 のすぐ後ろに
        suggestionExtraAfter = if (Brackets.variants(reading).isEmpty()) last + 1 else minOf(last + 1, Brackets.AFTER)
    }

    /**
     * 挨拶はかな書きを先に。モデルは「こんにちは」を「今日は」と書きがち (教材の読みの入れ替え「今日 → こんにち」の副作用)。
     * こんにちは は読みのどこにあっても (きょうは も打っていなければ)、こんばんは は読みがそれだけのとき (今晩は寒い があるので)、
     * 1 位の「今日は」「今晩は」をかな書きに直した候補を 1 位に置く (漢字の方も残す)
     */
    private fun preferGreetings(target: String, cands: MutableList<String>) {
        val top = cands.firstOrNull() ?: return
        val rules = listOf(
            Triple("今日は", "こんにちは", "こんにちは" in target && "きょうは" !in target),
            Triple("今晩は", "こんばんは", target.trimEnd('、', '。', '！', '？', '!', '?', 'ー', '〜') == "こんばんは"),
        )
        for ((kanji, kana, ok) in rules) {
            if (!ok || kanji !in top) continue
            val fixed = top.replace(kanji, kana)
            cands.remove(fixed)
            cands.add(0, fixed)
            return
        }
    }

    /**
     * 確定の後の帯: 確定した文の終わりの語に決まった絵文字があれば出す (HarmonyOS 版 EmojiSuggest)。
     * 向こうは確定した語で引くが、AI 変換は文ごと確定するので、文の末尾のいちばん長い一致で引く
     */
    private fun pushPredictions(text: String) {
        val strip = ArrayList<String>()
        // 言い方の揺れ (疲れました・疲れちゃった・嬉しいです) は表の形 (疲れた・嬉しい) に戻して引く (HarmonyOS 版 EmojiSuggest.forms)
        val t = text.replace(Regex("[。．、！!？?ー〜~…・wｗ笑]+$"), "")
        search@ for (i in t.indices) {
            val s = t.substring(i)
            val forms = mutableListOf(s)
            for (p in PAST_FORMS) if (s.length > p.length && s.endsWith(p)) forms.add(s.dropLast(p.length) + "た")
            for (p in TAIL_PARTICLES) if (s.length > p.length && s.endsWith(p)) forms.add(s.dropLast(p.length))
            for (k in forms) {
                val e = tables.EMOJI_FOR_SURFACE[k] ?: continue
                for (x in e) if (x !in strip && strip.size < 16) strip.add(x)
                break@search
            }
        }
        for (x in afterEmoji) if (x !in strip && strip.size < 16) strip.add(x)   // 文の中の語の絵文字・顔文字 (2026-10-14)
        afterEmoji = emptyList()
        predictions = afterInsertStrip(strip)
        host.render()
        SentenceFlow.save()
    }

    companion object {
        const val KANA_FIELD = "com.shunti.japaneseime.kana"   // 設定の画面の「読み」の欄に付ける印 (privateImeOptions)
        private const val PENDING_INFER_MS = 10_000L
        private const val UNDO_MERGE_MS = 1500L
        private const val LIVE_WAIT_MS = 200L     // ライブ変換の遅延: 打つ手がこれだけ止まったら変換する (PC 版と同じ)
        private const val PASTE_WAIT_MS = 1500L   // アプリに頼んだ貼り付けの字が入るのを待つ長さ
        private const val FIELD_CHECK_MS = 150L   // 未確定の範囲が消えた通知を信じるまでの時間
        private const val TOUCH_MAX = 60          // これより長い読みでは押し間違いを直さない (AiConverter が前の方を固定する長さ)
        private const val RESTART_RETRY_MS = 80L  // 入力のやり直しの後、欄を読み直すまでの時間
        private const val LEARNING_SAVE_MS = 500L // 確定から学習をファイルに書くまでの時間 (HarmonyOS 版と同じ)
        private const val RETYPE_MS = 10_000L     // 確定してから打ち直しとみなす時間 (PC 版と同じ)
        private const val UNIT_MARKS = "℃°%％‰℉Ω㎏㎞㎝㎜㎡㎥¥￥$＄€£"
        private val PAST_FORMS = listOf("てしまいました", "ちゃいました", "てしまった", "ちゃった", "ちゃう", "ました", "ています", "ている", "てる", "ます")
        private val TAIL_PARTICLES = listOf("ですね", "ですよ", "でした", "です", "だね", "だよ", "だな", "すぎる", "すぎ", "ね", "よ", "な", "わ", "だ")
        private val EMAIL_TAIL = Regex("""[A-Za-z0-9._%+-]*[@＠]([A-Za-z0-9.-]*)$""")
        private const val MAX_HOST_UNDO = 50
        private const val DELETE_RANGE_MAX = 2000   // ⌫ のスライドで 1 回に選べる長さ
        private val DELETE_BG = Color.argb(0x40, 0x80, 0x80, 0x80)
        private val RANGE_BG = Color.argb(0x60, 0x4C, 0x8D, 0xFF)
        private const val BUNSETSU_PUNCT = "、。！？!?"
        fun toKatakana(s: String) = buildString { for (c in s) append(if (c in 'ぁ'..'ゖ') c + 0x60 else c) }

        private const val HALF_BASE = "ｧｱｨｲｩｳｪｴｫｵｶｶｷｷｸｸｹｹｺｺｻｻｼｼｽｽｾｾｿｿﾀﾀﾁﾁｯﾂﾂﾃﾃﾄﾄﾅﾆﾇﾈﾉﾊﾊﾊﾋﾋﾋﾌﾌﾌﾍﾍﾍﾎﾎﾎﾏﾐﾑﾒﾓｬﾔｭﾕｮﾖﾗﾘﾙﾚﾛﾜﾜｲｴｦﾝｳｶｹ"
        private const val MAX_WHOLE_LEARN_LEN = 12   // 語に分けられたとき、読み全体も覚えるのはこの字数まで (長い文は二度と来ない)
        private const val HALF_MARK ="00000000000101010101010101010101010010101000000120120120120120000000000000000000000100"

        /** 全角カタカナ -> 半角カタカナ (HarmonyOS 版 toHalfKatakana と同じ表) */
        fun toHalfKatakana(s: String) = buildString {
            for (c in s) {
                val i = c - 'ァ'
                when {
                    i in HALF_BASE.indices -> { append(HALF_BASE[i]); when (HALF_MARK[i]) { '1' -> append('ﾞ'); '2' -> append('ﾟ') } }
                    c == 'ー' -> append('ｰ')
                    c == '・' -> append('･')
                    else -> append(c)
                }
            }
        }

        /** メールのドメイン。順は教材に「@ドメイン」が書かれた回数の多い順 (HarmonyOS 版 EMAIL_DOMAINS と同じ) */
        private val EMAIL_DOMAINS = listOf("gmail.com", "yahoo.co.jp", "docomo.ne.jp", "i.softbank.jp", "hotmail.com", "ezweb.ne.jp",
            "live.jp", "hotmail.co.jp", "ybb.ne.jp", "softbank.ne.jp", "nifty.com", "me.com", "yahoo.com", "icloud.com", "outlook.jp",
            "outlook.com", "au.com", "rakuten.jp")
        private val EMAIL = Regex("""^([A-Za-z0-9._%+-]+)@([A-Za-z0-9.-]*)$""")

        fun emailCompletions(s: String): List<String> {
            val m = EMAIL.matchEntire(s) ?: return emptyList()
            val typed = m.groupValues[2].lowercase()
            return EMAIL_DOMAINS.filter { it.startsWith(typed) && it != typed }.take(5).map { "${m.groupValues[1]}@$it" }
        }
    }
}

private const val HANDAKU_CHARS = "ぱぴぷぺぽパピプペポ"
private const val SMALL_CHARS = "ぁぃぅぇぉっゃゅょゎゕゖァィゥェォッャュョヮヵヶ"

private fun isPlainKana(c: String) = c !in HANDAKU_CHARS && c !in SMALL_CHARS &&
    !java.text.Normalizer.normalize(c, java.text.Normalizer.Form.NFD).contains('\u3099')

/** 切り替えの輪 (VARIANT_CYCLE) から、c の半濁点・小さい字を探す。もうその形なら輪の中の元の字。無ければ null */
internal fun variantTarget(c: String, kind: InputHandler.Variant, cycle: Map<String, String>): String? {
    val ring = ArrayList<String>().apply { add(c) }
    var x = cycle[c] ?: return null
    while (x != c && ring.size < 8) { ring.add(x); x = cycle[x] ?: break }
    val set = if (kind == InputHandler.Variant.HANDAKU) HANDAKU_CHARS else SMALL_CHARS
    val target = ring.firstOrNull { it in set } ?: return null
    return if (c != target) target else ring.firstOrNull { isPlainKana(it) }
}

private fun isKanaReadingForOrder(s: String): Boolean {
    if (s.isEmpty()) return false
    for (c in s) {
        val x = c.code
        if (!((x in 0x3041..0x3096) || x == 0x30FC)) return false
    }
    return true
}

private fun isKanaCpForOrder(x: Int): Boolean = (x in 0x3041..0x3096) || (x in 0x30A1..0x30FA) || x == 0x30FC
private fun isKanjiCpForOrder(x: Int): Boolean = (x in 0x4E00..0x9FFF) || (x in 0x3400..0x4DBF)
private fun hiraCpForOrder(x: Int): Int = if (x in 0x30A1..0x30FA) x - 0x60 else x

private fun isExtraSuggestionKindForOrder(kind: Int): Boolean = kind == 4 || kind == 6 || kind == 7

/** 白丸の数字 ⓪〜㊿ (エンジンの circled_number が普通の候補に入れるもの) */
private fun isCircledNumber(c: Char): Boolean = c == '⓪' || c in '①'..'⑳' || c in '㉑'..'㉟' || c in '㊱'..'㊿'

private fun isExtraSurfaceForOrder(s: String): Boolean {
    if (s.isEmpty()) return false
    var word = false
    var latin = false
    var special = false
    var emoji = false
    var i = 0
    while (i < s.length) {
        val cp = s.codePointAt(i)
        if (isKanaCpForOrder(cp) || isKanjiCpForOrder(cp) || cp == 0x3005 || cp == 0x3007) word = true
        if ((cp in 0x1F000..0x1FAFF) || (cp in 0x2600..0x27BF) || (cp in 0x2B00..0x2BFF)) emoji = true
        if (cp in 'a'.code..'z'.code || cp in 'A'.code..'Z'.code || cp in 0xFF21..0xFF5A ||
            cp in 0x0370..0x052F || cp in 0x0250..0x02AF) latin = true
        if (cp == '('.code || cp == ')'.code || cp == '['.code || cp == ']'.code || cp == '{'.code || cp == '}'.code) special = true
        i += Character.charCount(cp)
    }
    return !word && (emoji || latin || special)
}

private fun uniformKanaEqForOrder(s: String, r: String): Boolean {
    if (s.isEmpty()) return false
    var hasH = false
    var hasK = false
    val norm = StringBuilder()
    for (c in s) {
        val x = c.code
        if (!isKanaCpForOrder(x)) return false
        if (x in 0x30A1..0x30FA) hasK = true else if (x != 0x30FC) hasH = true
        norm.append(hiraCpForOrder(x).toChar())
    }
    if (hasH && hasK) return false
    val rn = StringBuilder()
    for (c in r) rn.append(hiraCpForOrder(c.code).toChar())
    return norm.toString() == rn.toString()
}

private fun mixedKanaScriptForOrder(s: String): Boolean {
    var h = false
    var k = false
    for (c in s) {
        val x = c.code
        if (x in 0x3041..0x3096) h = true else if (x in 0x30A1..0x30FA) k = true
    }
    return h && k
}

private fun allKanjiForOrder(s: String): Boolean {
    if (s.isEmpty()) return false
    for (c in s) if (!isKanjiCpForOrder(c.code)) return false
    return true
}

private fun sharedKanjiForOrder(a: String, b: String): Int {
    var n = 0
    for (c in a) if (isKanjiCpForOrder(c.code) && b.indexOf(c) >= 0) n++
    return n
}

private fun trailingKanaSuffixForOrder(c: String, r: String): Boolean {
    var hasKanji = false
    for (ch in c) if (isKanjiCpForOrder(ch.code)) hasKanji = true
    if (!hasKanji) return false
    val tail = StringBuilder()
    for (i in c.length - 1 downTo 0) {
        val x = c[i].code
        if (!isKanaCpForOrder(x)) break
        tail.append(hiraCpForOrder(x).toChar())
    }
    if (tail.length < 2) return false
    val t = tail.reverse().toString()
    val rn = StringBuilder()
    for (ch in r) rn.append(hiraCpForOrder(ch.code).toChar())
    return rn.endsWith(t)
}

private fun isVariantOfTopForOrder(reading: String, top: String, cand: String): Boolean {
    if (cand == top) return true
    if (isExtraSurfaceForOrder(cand)) return false
    var jp = false
    for (ch in cand) if (isKanaCpForOrder(ch.code) || isKanjiCpForOrder(ch.code) || ch == '\u3005' || ch == '\u3007') jp = true
    if (!jp) return false
    if (!mixedKanaScriptForOrder(top) && uniformKanaEqForOrder(cand, reading)) return true
    var hasKanji = false
    for (ch in cand) if (isKanjiCpForOrder(ch.code)) hasKanji = true
    if (hasKanji) {
        val shared = sharedKanjiForOrder(top, cand)
        if (shared >= 2) return true
        if (shared >= 1 && allKanjiForOrder(top) && allKanjiForOrder(cand)) return true
        if (trailingKanaSuffixForOrder(cand, reading)) return true
    }
    return false
}

private fun lastVariantIndexForOrder(reading: String, cands: List<String>): Int {
    if (cands.isEmpty()) return 0
    val lim = minOf(cands.size, 20)
    var last = 0
    for (i in 1 until lim) {
        if (isExtraSurfaceForOrder(cands[i])) continue
        if (isVariantOfTopForOrder(reading, cands[0], cands[i])) last = i
    }
    return last
}
