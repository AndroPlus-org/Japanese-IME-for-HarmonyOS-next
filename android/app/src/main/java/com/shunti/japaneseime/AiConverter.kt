package com.shunti.japaneseime

import android.os.Handler
import java.util.concurrent.ExecutorService

/**
 * AI 変換 (HarmonyOS 版 ime/AiConverter.ets の移植。関数名と決まりは向こうと同じ)。
 * 変換は worker のスレッドで行い、結果は main のスレッドで受け取る。このクラスの状態は main のスレッドだけで触る。
 */
class AiConverter(private val engine: Engine, private val worker: ExecutorService, private val main: Handler) {

    var lastMs = 0.0
        private set

    /** 読み -> 打ったキーの並び (InputHandler が QWERTY・GODAN で打った分を覚えている。無ければ null) */
    var keysFor: (String) -> Pair<String, IntArray>? = { null }

    /** 読み -> 隣のキーに替えて試す材料 (TouchFix)。無ければ null */
    var touchFor: (String) -> TouchFix.Job? = { null }

    /** (語の読み, 左の文, 文節の頭の語の品詞) -> 学習で置き換える表記 (Learning.top) */
    var learnedTop: (String, String, Int) -> String? = { _, _, _ -> null }

    // ---- 長い入力: 前の方を固定して、後ろだけを変換する ----
    // 変換 1 回が BUDGET_MS を超えて遅れを感じる長さになったら、1 位の候補の語の区切りのうち、最後の KEEP_WORDS 語より前にあって、
    // 2 回続けて同じ変換になったところ (または「、」「。」の後ろ) までを固定する。それより短いうちは文全体に AI をかけ続ける。
    // 固定した部分は文脈としてモデルに渡すので、後ろの変換の質は落ちない。
    // 固定した読みまで消して戻ったら・確定して文脈が変わったら、固定を解く。
    //
    // 既定 (保留) では、固定した部分は入力欄に確定しない。固定した時点でその部分だけを 1 回変換して上位 ALT 個の候補を持たせ、
    // 以後は AI にかけない。候補の一覧には「前の方を持たせた候補に替えた文」も並べ、そこから確定できる。
    // 設定「オート確定」(liveCommit) がオンなら、以前のように末尾 LIVE_KEEP 字より前の固まった所を固定し、呼ぶ側が入力欄に確定する。
    // (HarmonyOS 版 AiConverter.ets と同じ決まり)
    /** 長い入力で固定した前の方の 1 か所 (読みと、選び直せる候補。cands[0] が今の表記) */
    private class FrozenChunk(val kana: String, var cands: List<String>, val fixed: String? = null)   // fixed = 押し間違いを直した読み

    var liveCommit = false
    private var chunks = ArrayList<FrozenChunk>()
    private var fCtx = ""      // 固定を始めたときの文脈
    private var fKana = ""     // 固定した読み (chunks の読みをつないだもの)
    private var fSurf = ""     // 固定した表記 (chunks の cands[0] をつないだもの)
    private var prevSegs = HashMap<Int, String>()   // 前回の結果の (区切りの位置 -> そこまでの表記)
    private var lastTarget = ""                     // 最後に出した読みと、その候補 (結果を待つ間の表示に使う)
    private var lastCands: List<String> = emptyList()
    /** いまの読みの提案 (種類, 表記。表記は固定した前の方込み)。candidates() が更新する */
    var suggestions: List<Pair<Int, String>> = emptyList()
        private set

    /**
     * 読みの全体 target の候補 (固定した部分を前に付けた文)。変換がまだ届いていなければ、裏で変換を頼み、
     * 前回の候補 + 新しく打ったかな を仮に返す (届いたら onDone で出し直す)
     */
    fun candidates(context: String, target: String, onDone: () -> Unit): List<String> {
        if (fCtx != context || !target.startsWith(fKana)) {
            fCtx = context
            fKana = ""
            fSurf = ""
            chunks = ArrayList()
            prevSegs.clear()
        }
        freezeBeforePunct(target)
        val tail = target.substring(fKana.length)
        if (tail.isEmpty()) return listOf(fSurf)
        val ctx2 = (context + fSurf).takeLast(40)
        val cached = cache[key(ctx2, tail)]
        val hit = cached?.let { withLearned(ctx2, tail, it) }
        if (hit != null && hit.cands.isNotEmpty()) {
            val fx = fixFor(ctx2, tail)
            var out = withFrozenAlternatives(hit.cands.map { fSurf + it }, hit.cands[0])
            if (fx != null) out = (listOf(fSurf + fx.second) + out).distinct()
            lastTarget = target
            lastCands = out
            if (fx != null) {
                // 押し間違いを直した文を 1 位に。打ち間違いの直しと同じ印 (種類 8) を付け、打ったとおりの 1 位は 2 位に残す
                suggestions = listOf(8 to out[0]) + fx.first.result.sugg.filter { it.first != 8 && it.first != 1 }
                    .map { it.first to (if (it.first == 9) it.second else fSurf + it.second) }.filter { it.first == 9 || it.second != out[0] }
                return out
            }
            // 1 位に上げた直し (種類 8) は 1 位と同じ表記なので外さない (候補の帯で “ ” で囲む印に使う。2026-10-14)
            suggestions = hit.sugg.map { it.first to (if (it.first == 9) it.second else fSurf + it.second) }.filter { it.first == 8 || it.first == 9 || it.second != out.firstOrNull() }
            maybeFreeze(tail, hit)
            return out
        }
        // 空の結果も控えてある。頼み直すと、読みが変わるまで変換を繰り返してしまう
        if (cached == null) request(ctx2, tail, onDone)
        // 結果が届くまでは、前回の候補に新しく打ったかなをつないで出す (かなに戻ったり、候補の帯が縮んだりしない)
        if (lastTarget.isNotEmpty() && target.startsWith(lastTarget) && lastCands.isNotEmpty()) {
            val extra = target.substring(lastTarget.length)
            return lastCands.map { it + extra }
        }
        return listOf(fSurf + tail)
    }

    /**
     * 候補の一覧: AI の上位 3 つ (前の方は固定したまま) → 前の方の 1 か所を持たせた候補に替えた文 (後ろは AI の 1 位)
     * → AI の残り。前の方を替えた文は、後ろの方の固定ほど先に (直したいのは、たいてい直前に固定された所)
     */
    private fun withFrozenAlternatives(full: List<String>, tailTop: String): List<String> {
        if (chunks.isEmpty()) return full
        val variants = ArrayList<String>()
        for (i in chunks.indices.reversed()) {
            if (variants.size >= 8) break
            for (j in 1 until chunks[i].cands.size) {
                variants.add(chunks.mapIndexed { idx, c -> if (idx == i) c.cands[j] else c.cands[0] }.joinToString("") + tailTop)
            }
        }
        return (full.take(3) + variants + full.drop(3)).distinct()
    }

    /**
     * ライブ変換の遅延 (打つ手が止まるのを待っている間) に見せる候補: 前の候補に、後から打ったかなをつないだもの。
     * 前の候補が今の読みの前の方でなければ null (かなのまま見せる)。PC 版 Composer::live_stale と同じ
     */
    fun provisional(target: String): List<String>? {
        if (lastTarget.isEmpty() || lastCands.isEmpty() || !target.startsWith(lastTarget)) return null
        val extra = target.substring(lastTarget.length)
        return lastCands.map { it + extra }
    }

    /**
     * 今の読みの変換をこの場で済ませておく (遅延の途中で確定・変換を押したとき。PC 版の finish が先に変換するのと同じ)。
     * 次の candidates() が控えから返す
     */
    fun prime(context: String, target: String) {
        if (fCtx != context || !target.startsWith(fKana)) return
        val tail = target.substring(fKana.length)
        if (tail.isEmpty()) return
        val ctx2 = (context + fSurf).takeLast(40)
        val k = key(ctx2, tail)
        if (cache.containsKey(k)) return
        val keys = keysFor(tail)
        val touch = touchFor(tail)
        val start = heldSwaps(touch)
        val (r, fx) = runCatching {
            worker.submit(java.util.concurrent.Callable {
                val r = withTypoWords(tail, engine.convertWithSegments(ctx2, tail, CANDIDATES, true, null, keys))
                r to touch?.let { fixTouch(ctx2, it, r, start, it.tests(start)) }
            }).get(3, java.util.concurrent.TimeUnit.SECONDS)
        }.getOrNull() ?: return
        cache.clear()   // 今の読みの結果だけを持つ
        cache[k] = r
        fix = fx
        fixKey = k
    }

    // ---- 隣のキーの押し間違い (TouchFix) ----
    private var fix: TouchFix.Found<Engine.Result>? = null   // fixKey の読みで、1 位にする直し
    private var fixKey = ""

    /** 前の読みで選んだ替え方のうち、今の入力でもそのまま使えるもの */
    private fun heldSwaps(job: TouchFix.Job?): List<TouchFix.Alt> =
        if (job == null) emptyList() else fix?.swaps.orEmpty().takeIf { s -> s.all { a -> job.alts.any { it === a } } } ?: emptyList()

    /** worker で呼ぶ */
    private fun fixTouch(ctx: String, job: TouchFix.Job, r: Engine.Result, start: List<TouchFix.Alt>, tests: List<TouchFix.Alt>,
                         stop: () -> Boolean = { false }): TouchFix.Found<Engine.Result>? {
        if (r.cands.isEmpty()) return null
        return TouchFix.search(job, r.cost, start, tests) { kana ->
            if (stop()) null
            else runCatching { engine.convertWithSegments(ctx, kana, 1, true) }.getOrNull()?.takeIf { it.cands.isNotEmpty() }?.let { it to it.cost }
        }
    }

    /** 今の読みの直しと、その 1 位 (学習した語に置き換えた後) */
    private fun fixFor(ctx: String, tail: String): Pair<TouchFix.Found<Engine.Result>, String>? {
        val f = fix?.takeIf { fixKey == key(ctx, tail) } ?: return null
        return f to withLearned(ctx, f.reading, f.result).cands[0]
    }

    /** 候補 text が押し間違いを直した文なら、直した読みの全体。そうでなければ null */
    fun fixedReading(target: String, text: String): String? {
        if (!target.startsWith(fKana) || !text.startsWith(fSurf)) return null
        val tail = target.substring(fKana.length)
        val head = chunks.joinToString("") { it.fixed ?: it.kana }
        val fx = if (tail.isEmpty()) null else fixFor((fCtx + fSurf).takeLast(40), tail)
        val whole = head + (if (fx != null && fSurf + fx.second == text) fx.first.reading else tail)
        return whole.takeIf { it != target }
    }

    /** 1 位が押し間違いを直した文なら、替えたキー */
    fun fixedSwaps(target: String): List<TouchFix.Alt> {
        if (fKana.isNotEmpty()) return emptyList()
        return fixFor(fCtx.takeLast(40), target)?.first?.swaps.orEmpty()
    }

    /** オート確定のとき: 固定した読みと表記 (呼ぶ側がこれを入力欄に確定して、残りだけを入力中に残す) */
    fun frozenKana() = fKana
    fun frozenChunks(): List<Pair<String, String>> = chunks.map { it.kana to it.cands[0] }
    fun frozenSurf() = fSurf

    /**
     * 固定した部分 (読み fk、表記 fs) を確定したあと。前回の候補も、確定した分だけ前を削って残す
     * (消してしまうと、次の結果が届くまで残りがかなで出てちらつく)
     */
    fun clearFrozen(fk: String = "", fs: String = "") {
        fKana = ""
        fSurf = ""
        chunks = ArrayList()
        prevSegs.clear()
        if (fk.isNotEmpty() && lastTarget.startsWith(fk)) {
            lastTarget = lastTarget.substring(fk.length)
            lastCands = lastCands.filter { it.startsWith(fs) }.map { it.substring(fs.length) }
        } else {
            lastTarget = ""
            lastCands = emptyList()
        }
    }

    private fun maybeFreeze(tail: String, r: Engine.Result) {
        val top = r.cands[0]
        // 数字にする・打ち間違いを直すなどで 1 位が差し替わると、語の区切りは 1 位と合わない。切ると字が欠けるので固定しない
        if (r.lens.sum() != top.length) {
            prevSegs.clear()
            return
        }
        var cum = 0
        var freezeEnd = 0
        var freezeLen = 0
        val segs = HashMap<Int, String>()
        for (i in 0 until r.ends.size - 1) {   // 最後の語は固定しない
            cum += r.lens[i]
            val end = r.ends[i]
            val surf = top.substring(0, minOf(cum, top.length))
            segs[end] = surf
            val punct = "、。！？!?".indexOf(tail[end - 1]) >= 0
            val stable = prevSegs[end] == surf
            val wordsAfter = r.ends.size - 1 - i   // この語より後ろに残る語の数
            // 読みが長すぎるとモデルの入力の長さの上限に届いて変換できなくなるので、MAX_TAIL 字を超えたら固定する。
            // 変換 1 回の時間 (前は 80 ms 超) では固定しない: たまたま遅かった時だけ前の方が固定され、区切りが崩れたまま
            // 戻らないことがあった (ユーザー 2026-12-06「たまに分節区切りがデタラメになる」「固定も外そう」)
            val slow = tail.length > MAX_TAIL
            val ready = if (liveCommit) end <= tail.length - LIVE_KEEP else slow && wordsAfter >= KEEP_WORDS
            if (ready && (stable || punct)) {
                freezeEnd = end
                freezeLen = cum
            }
        }
        prevSegs = segs
        if (freezeEnd > 0) {
            val kana = tail.substring(0, freezeEnd)
            // 固定する前の方にも、挨拶のかな書きを当てる (候補の並べ替えだけでは、ここで「今日は」が固定されてしまう)
            freezeChunk(kana, greetingFix(kana, top.substring(0, minOf(freezeLen, top.length))))
        }
    }

    /** 読み kana・表記 surf の前の方を固定する */
    private fun freezeChunk(kana: String, surf: String, fixed: String? = null) {
        val chunk = FrozenChunk(kana, listOf(surf), fixed)
        val ctx = (fCtx + fSurf).takeLast(40)
        chunks.add(chunk)
        fKana += kana
        fSurf += surf
        prevSegs.clear()
        if (liveCommit) return   // すぐ入力欄に確定されるので、選び直しの候補は要らない
        // 固定した部分だけを 1 回変換して、選び直せる候補を持たせる (以後この部分は AI にかけない)
        worker.execute {
            val alts = runCatching { engine.convert(ctx, kana, 8, true) }.getOrElse { emptyList() }
            main.post { chunk.cands = listOf(surf) + alts.filter { it != surf }.take(ALT - 1) }
        }
    }

    /**
     * 句読点 (、。！？) を打った直後: その前は、打つ直前に出していた 1 位のまま固定する。打つと前の方まで変換し直されて、
     * 良かった変換が変わってしまった (ブログの報告 2026-11-02。PC 版と同じ決まり)。。。。 のように句読点が続くときは分けない
     */
    private fun freezeBeforePunct(target: String) {
        if (lastCands.isEmpty() || lastTarget.length <= fKana.length || !target.startsWith(lastTarget) || !lastTarget.startsWith(fKana)) return
        val extra = target.substring(lastTarget.length)
        if (extra.isEmpty() || extra.any { it !in PUNCT } || lastTarget.last() in PUNCT) return
        val top = lastCands[0]
        if (!top.startsWith(fSurf) || top.length <= fSurf.length) return
        val kana = lastTarget.substring(fKana.length)
        // 直前に出していた 1 位が押し間違いを直した文なら、直した読みも覚えておく (学習に使う)
        val ctx = (fCtx + fSurf).takeLast(40)
        val fx = fix?.takeIf { fixKey.startsWith("$ctx|$kana|") && withLearned(ctx, it.reading, it.result).cands[0] == top.substring(fSurf.length) }
        freezeChunk(kana, greetingFix(kana, top.substring(fSurf.length)), fx?.reading)
    }

    /**
     * 1 位の文の語を学習で置き換える。置き換えた文を新しい 1 位にして、元の 1 位は 2 位に残す (選び直せば反対の票になる)。
     * 引くのは文節 (自立語 + 付属語) の読みごと (PC 版と同じ)
     */
    private fun withLearned(ctx: String, tail: String, r: Engine.Result): Engine.Result {
        val top = r.paths.firstOrNull()?.split('\u0001') ?: return r
        if (r.cands.isEmpty() || top.filterIndexed { i, _ -> i % 2 == 1 }.joinToString("") != r.cands[0]) return r
        // 文節 (自立語 + 付属語) ごとに学習を引く (PC 版 Composer::convert_phrases と同じ単位)。語の単位 (1〜3 語) で引くと、
        // か・と・て のような 1 字の付属語まで覚えた表記に置き換わった (ユーザー 2026-11-07)
        if (r.phraseEnds.isEmpty()) return r
        // 1 位の語ごとの品詞 (語の読みの始まり -> 左 ID)。文節の頭の語の品詞で学習を引く (PC 版と同じ。2026-11-09)
        val lidAt = HashMap<Int, Int>()
        if (r.lids.size == r.ends.size) {
            var st = 0
            for (w in r.ends.indices) { lidAt[st] = r.lids[w]; st = r.ends[w] }
        }
        val path = ArrayList<String>()
        var left = ctx
        var start = 0
        var i = 0
        var changed = false
        for (pe in r.phraseEnds) {
            var j = i
            val was = StringBuilder()
            while (j < top.size && top[j].toInt() <= pe) {
                was.append(top[j + 1])
                val end = top[j].toInt()
                j += 2
                if (end == pe) break
            }
            if (j == i || top[j - 2].toInt() != pe) return r   // 文節の区切りが経路の語の区切りと合わない
            val t = learnedTop(tail.substring(start, pe), left, lidAt[start] ?: -1)
            if (t != null && t != was.toString()) {
                changed = true
                path.add(pe.toString())
                path.add(t)
                left += t
            } else {
                for (k in i until j) path.add(top[k])   // 置き換えない文節は語の区切りのまま (選んだ語の学習が経路の語と比べる)
                left += was
            }
            start = pe
            i = j
        }
        if (i != top.size) return r
        if (!changed) return r
        val ends = IntArray(path.size / 2) { path[2 * it].toInt() }
        val lens = IntArray(path.size / 2) { path[2 * it + 1].length }
        return Engine.Result((listOf(left.substring(ctx.length)) + r.cands).distinct(), ends, lens, r.sugg, listOf(path.joinToString("\u0001")) + r.paths)
    }

    /** 語の置き換え: 読み・表記・語の左の文。start = 読みの全体 (changedWords の target) の中での語の始まり (品詞を引く) */
    class Word(val reading: String, val surface: String, val left: String, val start: Int = -1)

    private var latinPicks: Map<String, Word> = emptyMap()   // latinInSentence で出した候補と、英字にした語

    /** latinInSentence の語が、辞書に大文字の書き方のある語 (API・OpenAI) か */
    var latinKnown = false
        private set

    /** 文の中のカタカナの語を、打った英字にした候補 (日本語イメ → 日本語IME・日本語ime)。無ければ空 */
    fun latinInSentence(target: String, keysAt: (Int, Int) -> String): List<String> {
        latinPicks = emptyMap()
        latinKnown = false
        if (!target.startsWith(fKana)) return emptyList()
        val tail = target.substring(fKana.length)
        val ctx2 = (fCtx + fSurf).takeLast(40)
        val paths = cache[key(ctx2, tail)]?.let { withLearned(ctx2, tail, it) }?.paths ?: return emptyList()
        val p = TypedLatin.inSentence(paths) { a, b -> keysAt(fKana.length + a, fKana.length + b) } ?: return emptyList()
        val left = (ctx2 + p.before).takeLast(40)
        val word = latinWord(p.keys.lowercase())
        latinKnown = word.any { it in 'A'..'Z' }
        latinPicks = TypedLatin.forms(p.keys, word).associate {
            fSurf + p.before + it + p.after to Word(tail.substring(p.from, p.to), it, left, fKana.length + p.from)
        }
        return latinPicks.keys.toList()
    }

    /** 1 位以外を選んだとき、1 位の経路と違う所を返す。分からなければ null (1 位を選んだ・経路に無い候補) */
    fun changedWords(target: String, chosen: String): List<Word>? {
        latinPicks[chosen]?.let { return listOf(it) }
        if (!target.startsWith(fKana)) return null
        if (!chosen.startsWith(fSurf)) return frozenChange(chosen)
        val tail = target.substring(fKana.length)
        val pick = chosen.substring(fSurf.length)
        val ctx2 = (fCtx + fSurf).takeLast(40)
        val paths = cache[key(ctx2, tail)]?.let { withLearned(ctx2, tail, it) }?.paths ?: return null
        if (paths.size < 2) return null
        val top = paths[0].split('\u0001')
        for (p in 1 until paths.size) {
            val words = paths[p].split('\u0001')
            if (words.filterIndexed { i, _ -> i % 2 == 1 }.joinToString("") == pick) return diffWords(ctx2, tail, top, words, fKana.length)
        }
        return null
    }

    /** 前の方を替えた文 (withFrozenAlternatives) を選んだ: 替えた所を返す */
    private fun frozenChange(chosen: String): List<Word>? {
        for (i in chunks.indices) {
            for (j in 1 until chunks[i].cands.size) {
                val head = chunks.mapIndexed { idx, c -> if (idx == i) c.cands[j] else c.cands[0] }.joinToString("")
                if (!chosen.startsWith(head)) continue
                val left = (fCtx + chunks.take(i).joinToString("") { it.cands[0] }).takeLast(40)
                return listOf(Word(chunks[i].kana, chunks[i].cands[j], left, chunks.take(i).sumOf { it.kana.length }))
            }
        }
        return null
    }

    /** a・b は [読みの終わり, 表記, …]。両方の語の区切りがそろう所まで進めて、表記が違えば b の側を返す */
    private fun diffWords(ctx: String, tail: String, a: List<String>, b: List<String>, base: Int): List<Word> {
        val out = ArrayList<Word>()
        var i = 0
        var j = 0
        var start = 0
        var left = ctx
        while (i < a.size && j < b.size) {
            var ea = a[i].toInt()
            var eb = b[j].toInt()
            var sa = a[i + 1]
            var sb = b[j + 1]
            while (ea != eb) {
                if (ea < eb) {
                    i += 2
                    if (i >= a.size) return out
                    ea = a[i].toInt()
                    sa += a[i + 1]
                } else {
                    j += 2
                    if (j >= b.size) return out
                    eb = b[j].toInt()
                    sb += b[j + 1]
                }
            }
            if (sa != sb) out.add(Word(tail.substring(start, ea), sb, left, base + start))
            left += sb
            start = ea
            i += 2
            j += 2
        }
        return out
    }

    /** 予測 (読みの続く辞書の語) */
    /**
     * 確定した文 (読み, 表記) の語ごとの品詞 (Engine.pathPos)。エンジンは変換と同じ worker で呼ぶ (確定のときに 1 回。辞書の網をたどるだけ)。
     * 品詞ごとの学習で、選んだ文の中での品詞を決める (PC 版と同じ。2026-11-09)。間に合わなければ空
     */
    fun pathPos(reading: String, text: String): List<Engine.PosWord> {
        if (reading.isEmpty() || text.isEmpty() || worker.isShutdown) return emptyList()
        return runCatching {
            worker.submit(java.util.concurrent.Callable { engine.pathPos(reading, text) }).get(1, java.util.concurrent.TimeUnit.SECONDS)
        }.getOrElse { emptyList() }
    }

    // 品詞の記録の無い (前の版の) 学習の表記の品詞 (PC 版 Composer の lid_resolver と同じく、読みと表記だけで網をたどって
    // 文節の頭の語の品詞)。PC はその場で引くが、ここは main のスレッドから呼ばれるので、無ければ worker に頼んで今回は -1
    // (分からない = 前の版と同じ扱い)。結果は控えて次から使う
    private val lidCache = HashMap<String, Int>()
    private val lidPending = HashSet<String>()

    fun resolveLid(reading: String, surface: String): Int {
        val key = reading + "\t" + surface
        lidCache[key]?.let { return it }
        if (worker.isShutdown || !lidPending.add(key)) return -1
        worker.execute {
            val lid = runCatching { engine.pathPos(reading, surface).let { if (it.isEmpty()) -1 else Pos.headLid(it, 0) } }.getOrElse { -1 }
            main.post {
                lidPending.remove(key)
                if (lidCache.size > 50000) lidCache.clear()
                lidCache[key] = lid
            }
        }
        return -1
    }

    /**
     * その場で変換して待つ (文節の区切り・文節ごとの候補。HarmonyOS 版の convertNow)。エンジンは裏の変換と同じ 1 本の
     * worker で呼ぶ (2 つのスレッドから同時に触らない)。keys = true なら打ったキーの並びを渡す (読み全体のときだけ合う)
     */
    fun convertNow(context: String, kana: String, max: Int, keys: Boolean = false): Engine.Result {
        val k = if (keys) keysFor(kana) else null
        return runCatching {
            worker.submit(java.util.concurrent.Callable { engine.convertWithSegments(context, kana, max, true, null, k) })
                .get(3, java.util.concurrent.TimeUnit.SECONDS)
        }.getOrElse { Engine.Result(emptyList(), IntArray(0), IntArray(0)) }
    }

    fun complete(prefix: String, max: Int) = engine.complete(prefix, max)

    /** 郵便番号 (7 桁) の住所を裏で引いて渡す (フォークだけの機能。NumberStrip) */
    fun address(zip: String, done: (List<String>) -> Unit) {
        if (!worker.isShutdown) worker.execute {
            val a = runCatching { engine.convertWithSegments("", zip, 1, true).sugg.filter { it.first == 3 }.map { it.second } }.getOrElse { emptyList() }
            main.post { done(a) }
        }
    }

    // ---- 予測の語 (フォークだけの機能。ForkWords) ----
    /** 決まり文句 (読み, 表記)。打ち間違いを直した形の続きに使う */
    var phrases: List<Pair<String, String>> = emptyList()

    /** 同じ語の書き方違いか。prefix = その語の読みの頭 */
    fun sameWord(prefix: String, a: String, b: String): Boolean =
        ForkWords.same(a, b, { x, y -> engine.sameReading(prefix, x, y) }, { r, s -> engine.hasWord(r, s) })

    /** 読みの続く語を、書き方違いを除いて max 個まで */
    fun completeWords(prefix: String, next: String, max: Int): List<String> =
        ForkWords.distinct(engine.completeNext(prefix, next, max * 2), max) { a, b -> sameWord(prefix, a, b) }

    /** 分野別の追加辞書の、読みの続く語 */
    fun fieldWords(prefix: String, next: String, max: Int): List<String> = engine.fieldCompletions(prefix, next, max)

    /** 打ち間違いを直した形が途中の語なら、その続きを「もしかして」(種類 1) に足す。worker で呼ぶ */
    private fun withTypoWords(kana: String, r: Engine.Result): Engine.Result {
        val top = r.sugg.firstOrNull { it.first == 8 }?.second
        val fixed = top ?: r.sugg.firstOrNull { it.first == 1 }?.second ?: return r
        if (kana.length < 4 || engine.completeNext(kana, "", 1).isNotEmpty()) return r   // 打ったままの読みで続く語がある
        var head = ""
        var first = kana.take(1)   // 直した語の読みの、打った最初の字
        if (top != null && top == r.cands.firstOrNull() && r.phraseEnds.size > 1 && r.lens.sum() == top.length) {   // 文の途中: 最後の文節だけ
            val from = r.phraseEnds[r.phraseEnds.size - 2]
            if (r.typoSpans.isEmpty() || r.typoSpans.last() <= from) return r   // 直した所は前の文節
            first = kana.substring(from).take(1)
            head = top.take(r.ends.indices.filter { r.ends[it] <= from }.sumOf { r.lens[it] })
        }
        val more = ForkWords.typoCompletions(fixed, head, { engine.wordReading(first, it) }, { engine.completeNext(it, "", 6) }, phrases, ::sameWord)
            .filter { x -> x !in r.cands && r.sugg.none { it.second == x } }
        if (more.isEmpty()) return r
        return Engine.Result(r.cands, r.ends, r.lens, r.sugg + more.map { 1 to it }, r.paths, r.phraseEnds, r.lids, r.cost, r.typoSpans)
    }

    /**
     * 打ち間違いを直した文節 (読み seg、表記 surf) の候補の、1 位の後ろに置くもの: 打ったままの形と、直した読みのほかの候補。
     * エンジンは worker で呼んで待つ
     */
    fun aroundFix(context: String, seg: String, surf: String): List<String> = runCatching {
        worker.submit(java.util.concurrent.Callable {
            val r = engine.readingOf(surf)
            (listOf(engine.convertAsTyped(context, seg)) + (if (r.isEmpty()) emptyList() else engine.convert(context, r, 6))).distinct() - surf
        }).get(3, java.util.concurrent.TimeUnit.SECONDS)
    }.getOrElse { emptyList() }

    fun canProduce(reading: String, surface: String): Boolean =
        reading.isNotEmpty() && surface.isNotEmpty() && convertNow("", reading, 30).cands.contains(surface)

    /** 綴り (小文字) の辞書の英字の語の書き方 (openai → OpenAI)。無ければ空 */
    fun latinWord(key: String): String = engine.latinWord(key)

    fun hasWord(reading: String, surface: String): Boolean =
        reading.isNotEmpty() && surface.isNotEmpty() && engine.hasWord(reading, surface)

    // ---- グライド入力 (HarmonyOS 版 AiConverter.glidePrepare・glide と同じ。2026-12-08) ----
    private val glidePrepared = booleanArrayOf(false, false)

    /** なぞりのかな (mode 0) の選ばなかった読みの変換。入力中の読みが glideAltComp のときだけ、提案として候補の帯に足す */
    var glideAltComp = ""
    var glideAlts: List<String> = emptyList()

    /** 辞書の読みの木を裏で作っておく (初めの 1 回は数百 ms。なぞった時に無ければ作るが、待たせないように前もって) */
    fun glidePrepare(mode: Int) {
        if (glidePrepared[mode] || worker.isShutdown) return
        glidePrepared[mode] = true
        worker.execute { runCatching { engine.glidePrepare(mode) } }
    }

    /** なぞりを裏で解いて、結果を main のスレッドで done に渡す */
    fun glide(mode: Int, keys: String, kxy: FloatArray, pts: FloatArray, ctx: String, prefix: String, rerank: Boolean,
              done: (Engine.GlideResult) -> Unit) {
        if (worker.isShutdown) return
        glidePrepared[mode] = true
        worker.execute {
            val r = runCatching { engine.glide(mode, keys, kxy, pts, ctx, prefix, rerank) }.getOrNull() ?: return@execute
            main.post { done(r) }
        }
    }

    /** AI学習のオン・オフ (path = 保存先、null ならオフ。変換と同じ作業用のスレッドで) */
    fun setAiLearn(path: String?) {
        if (!worker.isShutdown) worker.execute { runCatching { engine.setAiLearn(path) } }
    }

    /** 確定した文から AI学習で 1 歩学ぶ (オフならエンジンが何もしない)。学んだら変換の結果の控えを捨てる */
    fun aiLearn(ctx: String, reading: String, text: String) {
        if (worker.isShutdown || reading.isEmpty() || text.isEmpty() || text == reading) return
        worker.execute {
            val loss = runCatching { engine.aiLearn(ctx, reading, text) }.getOrElse { -1f }
            if (loss >= 0f) main.post { cache.clear() }
        }
    }

    /** 変換の結果の控えを捨てる (ユーザー辞書が変わって、同じ読みでも結果が変わるとき) */
    fun clearCache() {
        cache.clear()
    }

    // ---- 裏のスレッドでの変換 ----
    // 裏の変換の結果の受け渡し。今の読みの結果 1 件だけを持つ (前は 256 件持って、消して打ち直した読みに使い回していた。
    // 打ち直すのは前の変換が違っていた時なので、同じ結果を速く出しても意味がない。ユーザー 2026-12-06)
    private val cache = HashMap<String, Engine.Result>()
    private var inflight = false
    @Volatile private var wantKey = ""
    private var wantCtx = ""
    private var wantKana = ""
    private var wantCb: () -> Unit = {}

    private fun key(context: String, kana: String) = "$context|$kana|${keysFor(kana)?.first ?: ""}"

    /** 変換中にまた頼まれたら、終わったあとで最新の 1 つだけを変換する (古い読みの変換を溜めない) */
    private fun request(context: String, kana: String, onDone: () -> Unit) {
        wantKey = key(context, kana)
        wantCtx = context
        wantKana = kana
        wantCb = onDone
        if (!inflight) run()
    }

    private fun run() {
        if (worker.isShutdown) {   // IME が終わった後に前の結果が届いた
            inflight = false
            return
        }
        inflight = true
        val key = wantKey
        val ctx = wantCtx
        val kana = wantKana
        val cb = wantCb
        val keys = keysFor(kana)
        val touch = touchFor(kana)
        val start = heldSwaps(touch)
        worker.execute {
            val t = DoubleArray(5)
            val r = runCatching { withTypoWords(kana, engine.convertWithSegments(ctx, kana, CANDIDATES, true, t, keys)) }
                .getOrElse { Engine.Result(emptyList(), IntArray(0), IntArray(0)) }
            // 前の読みで選んだ直しは、いっしょに変換してすぐ出す (打つたびに元の変換が一瞬見えないように)
            val held = if (touch != null && start.isNotEmpty()) fixTouch(ctx, touch, r, start, emptyList()) else null
            main.post {
                lastMs = t.sum()
                cache.clear()   // 今の読みの結果だけを持つ
                cache[key] = r
                fix = held
                fixKey = key
                inflight = false
                if (wantKey != key) run()      // 変換中に読みが変わった: 最新の読みを変換する
                else {
                    cb()
                    if (touch != null) lookForFix(key, ctx, touch, r, held?.swaps.orEmpty(), cb)
                }
            }
        }
    }

    /** 変換を出した後で、隣のキーの読みを試す (数回の変換になるので、次の字を打ったらやめる) */
    private fun lookForFix(key: String, ctx: String, job: TouchFix.Job, r: Engine.Result, start: List<TouchFix.Alt>, cb: () -> Unit) {
        val tests = job.tests(start)
        if (tests.isEmpty() || worker.isShutdown) return
        worker.execute {
            val f = fixTouch(ctx, job, r, start, tests) { wantKey != key }
            main.post {
                if (wantKey != key || fixKey != key || f == null || f.swaps == fix?.swaps) return@post
                fix = f
                cb()
            }
        }
    }

    companion object {
        private const val KEEP_WORDS = 4      // 固定しても、最後のこの語数は必ず AI に残す
        private const val MAX_TAIL = 60
        private const val LIVE_KEEP = 8       // オート確定のときに、末尾に残す字数 (以前の決まり)
        private const val CANDIDATES = 30     // 10 では短い読み (き・かん) の単漢字が足りない
        private const val ALT = 4             // 固定した部分に持たせる候補の数
        private const val PUNCT = "、。！？!?"

        /** 読み reading とその表記 surf の組で、挨拶の「今日は」をかな書きに直す (きょうは を打っていないときだけ) */
        fun greetingFix(reading: String, surf: String): String =
            if ("こんにちは" in reading && "きょうは" !in reading) surf.replace("今日は", "こんにちは") else surf
    }
}
