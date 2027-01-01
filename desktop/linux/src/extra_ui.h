// shunti-ime-dict の、辞書の編集のほかの画面 (Fcitx5 の設定の画面のボタンから、--sync などを付けて開く)
#pragma once
#include <QDialog>

#include <string>

namespace shunti {
namespace fx {

QDialog* make_sync_dialog(QWidget* parent);        // 辞書の同期 (--sync)
QDialog* make_backup_dialog(QWidget* parent);      // 設定の書き出しと読み込み (--backup)
QDialog* make_clip_rules_dialog(QWidget* parent);  // クリップボードの書き換えの規則 (--clip-rules)
// 画面を出さずに、全部を書き出す・読み込む (--export ファイル・--import ファイル)
bool export_settings(const std::string& file);
bool import_settings(const std::string& file);

}  // namespace fx
}  // namespace shunti
