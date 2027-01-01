package com.shunti.japaneseime

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import android.text.format.DateUtils
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView

/** 設定の画面の「ほかの端末と同期」のカード (フォークだけの機能。DictSync)。部品は MainActivity の物を使う */
internal class DictSyncUi(
    private val a: Activity,
    private val box: LinearLayout,
    private val text: (String) -> TextView,
    private val button: (String, () -> Unit) -> View,
    private val switch: (String, Boolean, (Boolean) -> Unit) -> View,
    private val changed: () -> Unit,   // 辞書が変わった: 一覧を出し直す
) {
    private val file = text("")
    private val status = text("")
    private val setUp = LinearLayout(a).apply { orientation = LinearLayout.VERTICAL }
    private val active = LinearLayout(a).apply { orientation = LinearLayout.VERTICAL }

    init {
        box.addView(text("Google ドライブなどに置いた 1 つのファイルを通して、ほかのスマホや Windows 版と単語をそろえます。1 台目で「新しく作る」、2 台目からは「選ぶ」で同じファイルを選びます。" +
            "ファイルを送り届けるのはドライブなどのアプリで、このアプリは通信しません。"))
        box.addView(file)
        box.addView(status)
        setUp.addView(button("同期ファイルを選ぶ") { pick(false) })
        setUp.addView(button("新しく作る (1 台目)") { pick(true) })
        active.addView(button("今すぐ同期") { sync(DictSync.uri(a), choosing = false) })
        active.addView(switch("自動で覚えた語 (未知語) も同期する", DictSync.autoWords(a)) { DictSync.setAutoWords(a, it) })
        active.addView(button("同期をやめる") {
            AlertDialog.Builder(a).setTitle("同期をやめますか？").setMessage("このスマホの辞書と、同期ファイルはそのまま残ります。")
                .setPositiveButton("やめる") { _, _ -> DictSync.setFile(a, null); refresh() }
                .setNegativeButton("キャンセル", null).show()
        })
        box.addView(setUp)
        box.addView(active)
        refresh()
    }

    private fun pick(create: Boolean) {
        val i = Intent(if (create) Intent.ACTION_CREATE_DOCUMENT else Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION or Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
            .setType(if (create) "application/json" else "*/*")
        if (create) i.putExtra(Intent.EXTRA_TITLE, "shunti-dict-sync.json")
        @Suppress("DEPRECATION")
        runCatching { a.startActivityForResult(i, REQ) }.onFailure { status.text = "ファイルを選ぶ画面を開けませんでした。" }
    }

    /** 選ぶ画面から戻った。自分の分なら true */
    fun onResult(code: Int, result: Int, data: Intent?): Boolean {
        if (code != REQ) return false
        val u = data?.data
        if (result != Activity.RESULT_OK || u == null) return true
        val flags = Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION
        if (runCatching { a.contentResolver.takePersistableUriPermission(u, flags) }.isFailure) {
            status.text = "このファイルは、続けて読み書きする許可をもらえませんでした。ほかの場所のファイルを選んでください。"
            return true
        }
        sync(u, choosing = true)
        return true
    }

    private fun title(u: Uri): String = runCatching {
        a.contentResolver.query(u, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null }
    }.getOrNull() ?: "同期ファイル"

    /** choosing = 選んだばかりのファイル: 使えると分かってから設定に入れる */
    private fun sync(u: Uri?, choosing: Boolean, deletes: DictSync.Deletes = DictSync.Deletes.HOLD, repair: Boolean = false) {
        status.text = "同期しています…"
        DictSync.start(a, u, deletes, repair, record = !choosing) { r ->
            if (a.isDestroyed) return@start
            if (r.code == DictSync.Code.OK && choosing && u != null) { DictSync.setFile(a, u, title(u)); DictSync.record(a, r) }
            if (r.added + r.changed + r.removed > 0) changed()
            refresh()
            when {
                r.code == DictSync.Code.OK && r.held > 0 -> AlertDialog.Builder(a).setTitle("たくさんの語が消えています")
                    .setMessage("このスマホの辞書から ${r.held} 語が消えています。ほかの端末からも消しますか？")
                    .setPositiveButton("ほかの端末からも消す") { _, _ -> sync(DictSync.uri(a), false, DictSync.Deletes.SEND) }
                    .setNegativeButton("消さずに戻す") { _, _ -> sync(DictSync.uri(a), false, DictSync.Deletes.RESTORE) }
                    .setNeutralButton("後で決める", null).show()
                r.code == DictSync.Code.OK -> status.text = done(r)
                r.code == DictSync.Code.FILE_BROKEN -> AlertDialog.Builder(a).setTitle("同期ファイルが壊れています")
                    .setMessage(message(r.code) + "\n\nこのスマホの辞書から作り直しますか？ ほかの端末で登録した語は、その端末が次に同期したときに戻ります。")
                    .setPositiveButton("作り直す") { _, _ -> sync(u, choosing, deletes, repair = true) }
                    .setNegativeButton("しない") { _, _ -> status.text = message(r.code) }.show()
                else -> status.text = message(r.code)
            }
        }
    }

    private fun done(r: DictSync.Result): String {
        val l = ArrayList<String>()
        if (r.added > 0) l.add("${r.added} 語を足しました")
        if (r.changed > 0) l.add("${r.changed} 語を直しました")
        if (r.removed > 0) l.add("${r.removed} 語を消しました")
        if (r.sent > 0) l.add("${r.sent} 件の変更をファイルに書きました")
        return "同期しました。" + (if (l.isEmpty()) "変わった語はありません。" else l.joinToString("、") + "。")
    }

    private fun refresh() {
        val on = DictSync.uri(a) != null
        setUp.visibility = if (on) View.GONE else View.VISIBLE
        active.visibility = if (on) View.VISIBLE else View.GONE
        file.visibility = active.visibility
        file.text = "同期ファイル: " + DictSync.name(a)
        val at = DictSync.okAt(a)
        val l = ArrayList<String>()
        if (on && at > 0) l.add("最後に同期した時刻: " + DateUtils.formatDateTime(a, at, DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME))
        if (on && DictSync.lastCode(a) != DictSync.Code.OK) l.add(message(DictSync.lastCode(a)))
        if (on && DictSync.held(a) > 0) l.add("${DictSync.held(a)} 語の削除は、まだほかの端末に伝えていません。「今すぐ同期」を押して選んでください。")
        status.text = l.joinToString("\n")
    }

    private fun message(c: DictSync.Code) = when (c) {
        DictSync.Code.OK -> "同期しました。"
        DictSync.Code.NOT_SET_UP -> "同期ファイルを選んでいません。"
        DictSync.Code.FILE_MISSING -> "同期ファイルが見つかりません。ドライブなどのアプリでファイルを消したり移したりしていないかを確かめてください。"
        DictSync.Code.FILE_UNREADABLE -> "同期ファイルを読めませんでした。電波の届く所で、もう一度試してください。"
        DictSync.Code.FILE_BROKEN -> "同期ファイルが書きかけか、壊れています。"
        DictSync.Code.NOT_SYNC_FILE -> "選んだファイルは、SPlus IME の同期ファイルではありません。中身は変えていません。"
        DictSync.Code.NEWER_FORMAT -> "同期ファイルは、新しいバージョンの SPlus IME で作られています。このアプリを更新してください。"
        DictSync.Code.DICT_UNREADABLE -> "このスマホの辞書を読めませんでした。"
        DictSync.Code.DICT_WRITE_FAILED -> "このスマホの辞書に書けませんでした。空き容量を確かめてください。"
        DictSync.Code.FILE_WRITE_FAILED -> "同期ファイルに書けませんでした。"
        DictSync.Code.BUSY -> "ほかの処理が書き換えているので、同期できませんでした。少し後でもう一度試してください。"
    }

    private companion object { const val REQ = 61 }
}
