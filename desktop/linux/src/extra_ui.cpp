#include "extra_ui.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <fcitx-utils/dbus/bus.h>
#include <fcitx-utils/dbus/message.h>

#include "../../core/backup.h"
#include "../../core/clip_rules.h"
#include "user_paths.h"

namespace fs = std::filesystem;

namespace shunti {
namespace fx {

namespace {

QString q(const std::string& s) { return QString::fromStdString(s); }
std::string s8(const QString& s) { return s.toStdString(); }

fs::path user_dir() {
    const char* x = getenv("XDG_DATA_HOME");
    fs::path d = (x && *x ? fs::path(x) : home_dir() / ".local" / "share") / "shunti-ime";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

// ---------------------------------------------------------------- 辞書の同期 (core/dict_sync.h)。聞くこと・文は Windows 版の ds_sync と同じ

QString sync_error(dict_sync::Code c) {
    using dict_sync::Code;
    switch (c) {
        case Code::FileMissing: return "同期ファイルが見つかりません。Google ドライブなどのアプリが動いているか、ファイルを移していないかを確かめてください。";
        case Code::FileUnreadable: return "同期ファイルを読めませんでした。";
        case Code::FileBroken: return "同期ファイルが書きかけか、壊れています。少し待っても直らなければ「今すぐ同期」を押してください。";
        case Code::NotSyncFile: return "選んだファイルは、shunti IME の同期ファイルではありません。中身は変えていません。";
        case Code::NewerFormat: return "同期ファイルは、新しいバージョンの shunti IME で作られています。このパソコンの shunti IME を更新してください。";
        case Code::DictUnreadable: return "このパソコンのユーザー辞書を読めませんでした。";
        case Code::DictWriteFailed: return "このパソコンのユーザー辞書を保存できませんでした。";
        case Code::FileWriteFailed: return "同期ファイルに書けませんでした。";
        default: return "ほかの処理が書き換えているので、同期できませんでした。少し後でもう一度試してください。";
    }
}

class SyncDialog : public QDialog {
public:
    explicit SyncDialog(QWidget* parent) : QDialog(parent), dir_(user_dir()), conf_(dict_sync::load_config(dir_)) {
        setWindowTitle("辞書の同期");
        resize(560, 360);
        auto* about = new QLabel(
            "Google ドライブなどの同期フォルダに置いた 1 つのファイルを通して、ほかの端末と単語をそろえます。2 台目からは、同じファイルを選びます。\n\n"
            "ファイルを送り届けるのは、お使いの Google ドライブなどのアプリです。shunti IME は通信しません。\n\n"
            "登録した単語と、同期を始めた後に消した単語が、暗号化せずに入ります。ほかの人と共有していないフォルダを選んでください。");
        about->setWordWrap(true);
        file_ = new QLineEdit;
        file_->setReadOnly(true);
        auto* choose = new QPushButton("選ぶ…");
        auto* row = new QHBoxLayout;
        row->addWidget(new QLabel("同期ファイル:"));
        row->addWidget(file_, 1);
        row->addWidget(choose);
        auto_ = new QCheckBox("自動で覚えた語 (未知語) も同期する");
        status_ = new QLabel;
        status_->setWordWrap(true);
        now_ = new QPushButton("今すぐ同期");
        stop_ = new QPushButton("同期をやめる");
        auto* close = new QPushButton("閉じる");
        auto* ops = new QHBoxLayout;
        ops->addWidget(now_);
        ops->addWidget(stop_);
        ops->addStretch(1);
        ops->addWidget(close);
        auto* root = new QVBoxLayout(this);
        root->addWidget(about);
        root->addLayout(row);
        root->addWidget(auto_);
        root->addWidget(status_, 1);
        root->addLayout(ops);
        connect(choose, &QPushButton::clicked, this, [this] { this->choose(); });
        connect(auto_, &QCheckBox::clicked, this, [this](bool on) {
            conf_.auto_words = on;
            save(conf_);
        });
        connect(now_, &QPushButton::clicked, this, [this] { sync(conf_, false); show_(); });
        connect(stop_, &QPushButton::clicked, this, [this] {
            if (QMessageBox::question(this, windowTitle(), "同期をやめますか？\n\nこのパソコンの辞書と、同期ファイルはそのまま残ります。") != QMessageBox::Yes) return;
            dict_sync::Config c = conf_;
            c.file.clear();
            if (save(c)) conf_ = c;
            show_();
        });
        connect(close, &QPushButton::clicked, this, &QDialog::accept);
        auto* t = new QTimer(this);   // Fcitx5 の中で動いている自動の同期の結果を映す
        connect(t, &QTimer::timeout, this, [this] { show_(); });
        t->start(3000);
        show_();
    }

private:
    fs::path dir_;
    dict_sync::Config conf_;
    QLineEdit* file_;
    QCheckBox* auto_;
    QLabel* status_;
    QPushButton *now_, *stop_;

    bool save(const dict_sync::Config& c) {
        if (dict_sync::save_config(dir_, c)) return true;
        QMessageBox::warning(this, windowTitle(), "設定を保存できませんでした。");
        return false;
    }

    void show_() {
        const bool on = !conf_.file.empty();
        file_->setText(on ? q(conf_.file) : "(選んでいません)");
        auto_->setChecked(conf_.auto_words);
        now_->setEnabled(on);
        stop_->setEnabled(on);
        QString t;
        const dict_sync::Status st = dict_sync::load_status(dir_);
        if (on && st.any) {
            if (st.ok_at > 0) t = "最後に同期した時刻: " + QDateTime::fromSecsSinceEpoch(st.ok_at).toString("yyyy/MM/dd HH:mm");
            if (st.code != dict_sync::Code::Ok) t += (t.isEmpty() ? "" : "\n") + sync_error(st.code);
            else if (st.held > 0) t += QString("\n%1 語の削除は、まだほかの端末に伝えていません。「今すぐ同期」を押して選んでください。").arg(st.held);
        }
        status_->setText(t);
    }

    void choose() {
        // 「保存」の窓で、今あるファイルを選ぶことも、新しい名前を入れることもできる。中身はマージするだけなので、上書きの確かめは出さない
        const QString now = conf_.file.empty() ? QDir::homePath() + "/shunti-dict-sync.json" : q(conf_.file);
        QString path = QFileDialog::getSaveFileName(this, "同期ファイルを選ぶ (無ければ新しい名前を入れる)", now, "JSON (*.json)", nullptr, QFileDialog::DontConfirmOverwrite);
        if (path.isEmpty()) return;
        if (!path.contains('.')) path += ".json";
        dict_sync::Config c = conf_;
        c.file = s8(path);
        sync(c, true);   // 使えないファイルなら、前の設定のまま
        show_();
    }

    // 聞かないと進めないこと (大量の削除・ファイルが無い・壊れている) は、ここで聞く。choosing = ファイルを選んだとき (無ければ作る)
    void sync(const dict_sync::Config& c, bool choosing) {
        using dict_sync::Code;
        dict_sync::Options op = dict_sync::options_for(dir_, c);
        op.create = choosing;
        auto go = [&] {
            setCursor(Qt::WaitCursor);
            const dict_sync::Result r = sync_once(dir_, op, 15000, !choosing);
            unsetCursor();
            return r;
        };
        dict_sync::Result r = go();
        if ((r.code == Code::FileMissing && !choosing) || r.code == Code::FileBroken) {
            const bool missing = r.code == Code::FileMissing;
            const QString ask = missing ? "同じ場所に、このパソコンの辞書から作り直しますか？"
                                        : "このパソコンの辞書から作り直しますか？ (ほかの端末で登録した語は、その端末が次に同期したときに戻ります)";
            if (QMessageBox::question(this, windowTitle(), sync_error(r.code) + "\n\n" + ask) != QMessageBox::Yes) return;
            (missing ? op.create : op.repair) = true;
            r = go();
        }
        if (r.code == Code::Ok && r.held > 0) {
            QMessageBox box(QMessageBox::Question, windowTitle(), QString("%1 語が、このパソコンの辞書から一度に消えています。").arg(r.held), QMessageBox::NoButton, this);
            auto* send = box.addButton("ほかの端末でも消す", QMessageBox::DestructiveRole);
            auto* restore = box.addButton("消さずに、辞書に戻す", QMessageBox::AcceptRole);
            box.setDefaultButton(box.addButton("後で決める", QMessageBox::RejectRole));
            box.exec();
            if (box.clickedButton() == send || box.clickedButton() == restore) {
                op.deletes = box.clickedButton() == send ? dict_sync::Options::Deletes::Send : dict_sync::Options::Deletes::Restore;
                const dict_sync::Result r2 = go();
                r.code = r2.code; r.held = r2.held; r.sent += r2.sent;
                r.added += r2.added; r.changed += r2.changed; r.removed += r2.removed;
            }
        }
        if (r.code != Code::Ok) { QMessageBox::warning(this, windowTitle(), sync_error(r.code)); return; }
        if (choosing) {   // 使えるファイルだと分かったので、これからはこのファイルで同期する
            if (!save(c)) return;
            conf_ = c;
            dict_sync::save_status(dir_, r);
        }
        if (r.held == 0)
            QMessageBox::information(this, windowTitle(), QString("同期しました。\n\nこのパソコンの辞書: 追加 %1・変更 %2・削除 %3\n同期ファイルに書いた変更: %4")
                                                              .arg(r.added).arg(r.changed).arg(r.removed).arg(r.sent));
    }
};

// ---------------------------------------------------------------- 設定の書き出しと読み込み (core/backup.h)

// Linux 版の設定は Fcitx5 のフォルダにあるので、書き出す前にこの名前で設定のフォルダへ写し、読み込んだ後に戻す
constexpr const char* CONF_COPY = "shunti.conf";

struct ConfCopy {
    fs::path at;
    explicit ConfCopy(const fs::path& dir) : at(dir / CONF_COPY) {
        std::string s;
        read_file(config_file(), s);   // まだ無ければ空 (初めの設定)
        write_file_atomic(at, s);
    }
    ~ConfCopy() {
        std::error_code ec;
        fs::remove(at, ec);
    }
};

void reload_fcitx() {   // 動いている Fcitx5 に、設定を読み直してもらう (動いていなければ何もしない)
    try {
        fcitx::dbus::Bus bus(fcitx::dbus::BusType::Session);
        auto m = bus.createMethodCall("org.fcitx.Fcitx5", "/controller", "org.fcitx.Fcitx.Controller1", "ReloadAddonConfig");
        m << "shunti";
        m.call(3000000);
    } catch (const std::exception&) {
    }
}

// 読み込んだ結果。conf = Linux 版の設定も入っていた
struct Restored { RestoreError error = RestoreError::NotBackup; unsigned parts = 0; bool conf = false; };

Restored restore(const fs::path& dir, const fs::path& file) {
    Restored r;
    std::string data, c;
    if (!read_file(file, data)) return r;
    SyncLock lock(dir, 15000);   // 辞書の同期と重ならないように
    ConfCopy copy(dir);
    r.error = restore_backup(dir, data, &r.parts);
    if (r.error != RestoreError::None) return r;
    r.conf = (r.parts & BACKUP_SETTINGS) && read_file(dir / CONF_COPY, c);
    if (!r.conf) return r;
    std::error_code ec;
    fs::create_directories(config_file().parent_path(), ec);
    if (!write_file_atomic(config_file(), c)) r.error = RestoreError::WriteFailed;
    else reload_fcitx();
    return r;
}

bool backup_to(const fs::path& dir, const fs::path& file, unsigned parts) {
    ConfCopy copy(dir);
    const std::string data = make_backup(dir, parts);
    return !data.empty() && write_file_atomic(file, data);
}

const struct { unsigned part; const char* label; } PARTS[] = {
    {BACKUP_SETTINGS, "設定 (キー配列・クリップボードの書き換えも)"},
    {BACKUP_DICT, "ユーザー辞書"},
    {BACKUP_LEARN, "覚えた変換・書き方の癖・未知語"},
    {BACKUP_AI, "AI学習で育てた中身"},
};

class BackupDialog : public QDialog {
public:
    explicit BackupDialog(QWidget* parent) : QDialog(parent), dir_(user_dir()) {
        setWindowTitle("設定を書き出す・読み込む");
        resize(480, 300);
        auto* root = new QVBoxLayout(this);
        auto* out = new QGroupBox("書き出すものを選んでください");
        auto* ol = new QVBoxLayout(out);
        for (auto& p : PARTS) {
            auto* c = new QCheckBox(p.label);
            c->setChecked(true);
            ol->addWidget(c);
            checks_.push_back({p.part, c});
        }
        auto* save = new QPushButton("書き出す…");
        ol->addWidget(save, 0, Qt::AlignLeft);
        root->addWidget(out);
        auto* note = new QLabel("Windows 版で書き出したファイルも読み込めます。ユーザー辞書と学習が入り、設定の項目は入りません。");
        note->setWordWrap(true);
        root->addWidget(note);
        auto* load = new QPushButton("読み込む…");
        auto* close = new QPushButton("閉じる");
        auto* ops = new QHBoxLayout;
        ops->addWidget(load);
        ops->addStretch(1);
        ops->addWidget(close);
        root->addStretch(1);
        root->addLayout(ops);
        connect(save, &QPushButton::clicked, this, [this] { exportFile(); });
        connect(load, &QPushButton::clicked, this, [this] { importFile(); });
        connect(close, &QPushButton::clicked, this, &QDialog::accept);
    }

private:
    fs::path dir_;
    std::vector<std::pair<unsigned, QCheckBox*>> checks_;

    void exportFile() {
        unsigned parts = 0;
        for (auto& [p, c] : checks_) if (c->isChecked()) parts |= p;
        if (!parts) return;
        const QString path = QFileDialog::getSaveFileName(this, "設定を書き出す", QDir::homePath() + "/shunti-ime-backup.json", "JSON (*.json)");
        if (path.isEmpty()) return;
        if (!backup_to(dir_, fs::path(s8(path)), parts)) QMessageBox::warning(this, windowTitle(), "書き出せませんでした。");
        else QMessageBox::information(this, windowTitle(), "書き出しました。");
    }

    void importFile() {
        const QString path = QFileDialog::getOpenFileName(this, "設定を読み込む", QDir::homePath(), "JSON (*.json);;すべて (*)");
        if (path.isEmpty()) return;
        if (QMessageBox::question(this, windowTitle(), "ファイルに入っているものを、ファイルの中身に置き換えます。ファイルに入っていないものはそのままです。\n\n"
                                                       "置き換える前の状態は、自動で別のファイルに残します。よろしいですか？") != QMessageBox::Yes) return;
        const Restored r = restore(dir_, fs::path(s8(path)));
        if (r.error == RestoreError::None) {
            QMessageBox::information(this, windowTitle(), QString("読み込みました。%1\n\n元に戻すときは、「読み込む…」で次のファイルを選んでください。\n%2")
                .arg((r.parts & BACKUP_SETTINGS) && !r.conf ? "このファイルに Linux 版の設定は無かったので、設定の項目はそのままです。" : "").arg(q((dir_ / BACKUP_BEFORE).string())));
        } else {
            QMessageBox::warning(this, windowTitle(), r.error == RestoreError::WriteFailed ? "書き込めなかったので、読み込みをやめました。"
                : "shunti IME の書き出したファイルではないか、ファイルが壊れています。何も変えていません。");
        }
    }
};

// ---------------------------------------------------------------- クリップボードの書き換えの規則 (core/clip_rules.h)

class ClipRulesDialog : public QDialog {
public:
    explicit ClipRulesDialog(QWidget* parent) : QDialog(parent), path_(user_dir() / "clip_rules.json") {
        rules_.load(path_);
        setWindowTitle("クリップボードの書き換え");
        resize(720, 760);
        auto* note = new QLabel("書き換えは、Fcitx5 の設定の「コピーした URL の追跡用の部分などを、自動で書き換える」をオンにすると働きます。上の規則から順に試します。");
        note->setWordWrap(true);
        notify_ = new QCheckBox("書き換えたら知らせる");
        notify_->setChecked(rules_.notify);
        table_ = new QTableWidget(0, 3);
        table_->setHorizontalHeaderLabels({"題名", "種類", "サイト"});
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table_->setColumnWidth(1, 160);
        table_->setColumnWidth(2, 170);
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setSelectionMode(QAbstractItemView::SingleSelection);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->verticalHeader()->hide();
        del_ = new QPushButton("削除");
        restore_ = new QPushButton("用意した規則を戻す");
        auto* ops = new QHBoxLayout;
        ops->addWidget(del_);
        ops->addStretch(1);
        ops->addWidget(restore_);

        auto* box = new QGroupBox("規則を足す・直す");
        auto* form = new QFormLayout(box);
        title_ = new QLineEdit;
        desc_ = new QPlainTextEdit;
        desc_->setFixedHeight(64);
        kind_ = new QComboBox;
        for (int k = 0; k <= cliprules::KIND_USER_N; k++) kind_->addItem(cliprules::kind_label(cliprules::Kind(k)));
        site_ = new QLineEdit;
        site_->setPlaceholderText("空けると、どこでも働きます");
        find_ = new QLineEdit;
        repl_ = new QLineEdit;
        hint_ = new QLabel;
        hint_->setWordWrap(true);
        form->addRow("題名", title_);
        form->addRow("説明", desc_);
        form->addRow("種類", kind_);
        form->addRow("サイト", site_);
        form->addRow("探す・目印", find_);
        form->addRow("置き換え", repl_);
        form->addRow(hint_);
        auto* add = new QPushButton("足す");
        update_ = new QPushButton("直す");
        auto* fops = new QHBoxLayout;
        fops->addStretch(1);
        fops->addWidget(add);
        fops->addWidget(update_);
        form->addRow(fops);

        test_ = new QLineEdit;
        test_->setPlaceholderText("ここに貼ると、書き換えた結果が下に出ます");
        result_ = new QLineEdit;
        result_->setReadOnly(true);
        auto* close = new QPushButton("閉じる");
        auto* root = new QVBoxLayout(this);
        root->addWidget(note);
        root->addWidget(notify_);
        root->addWidget(table_, 1);
        root->addLayout(ops);
        root->addWidget(box);
        root->addWidget(new QLabel("試す"));
        root->addWidget(test_);
        root->addWidget(result_);
        root->addWidget(close, 0, Qt::AlignRight);

        connect(notify_, &QCheckBox::clicked, this, [this](bool on) { rules_.notify = on; save(); });
        connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { showSelected(); });
        connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* it) {
            if (it->column() != 0 || size_t(it->row()) >= rules_.rules.size()) return;
            rules_.rules[size_t(it->row())].on = it->checkState() == Qt::Checked;
            save();
            test();
        });
        connect(add, &QPushButton::clicked, this, [this] {
            cliprules::Rule r;
            if (!readForm(r)) return;
            rules_.rules.push_back(r);
            changed(int(rules_.rules.size()) - 1);
        });
        connect(update_, &QPushButton::clicked, this, [this] {
            const int row = table_->currentRow();
            if (row < 0) return;
            cliprules::Rule r = rules_.rules[size_t(row)];
            if (!readForm(r)) return;
            rules_.rules[size_t(row)] = r;
            changed(row);
        });
        connect(del_, &QPushButton::clicked, this, [this] {
            const int row = table_->currentRow();
            if (row < 0) return;
            rules_.rules.erase(rules_.rules.begin() + row);
            changed(std::min(row, int(rules_.rules.size()) - 1));
        });
        connect(restore_, &QPushButton::clicked, this, [this] {
            if (QMessageBox::question(this, windowTitle(), "削除した用意した規則を、すべて元の位置に戻しますか？") != QMessageBox::Yes) return;
            rules_.restore_templates();
            changed(-1);
        });
        connect(test_, &QLineEdit::textChanged, this, [this] { test(); });
        connect(close, &QPushButton::clicked, this, &QDialog::accept);
        for (auto* b : findChildren<QPushButton*>()) b->setAutoDefault(false);   // 欄で Enter を押しても、ボタンを押したことにしない
        fill(-1);
    }

private:
    fs::path path_;
    cliprules::Rules rules_;
    QCheckBox* notify_;
    QTableWidget* table_;
    QPushButton *del_, *restore_, *update_;
    QLineEdit *title_, *site_, *find_, *repl_, *test_, *result_;
    QPlainTextEdit* desc_;
    QComboBox* kind_;
    QLabel* hint_;

    void save() {
        if (!rules_.save(path_)) QMessageBox::warning(this, windowTitle(), "設定を保存できませんでした。");
    }
    void changed(int select) { save(); fill(select); test(); }
    void test() { result_->setText(q(rules_.apply(s8(test_->text())))); }

    void fill(int select) {
        table_->blockSignals(true);
        table_->setRowCount(int(rules_.rules.size()));
        for (size_t i = 0; i < rules_.rules.size(); i++) {
            const auto& r = rules_.rules[i];
            auto* name = new QTableWidgetItem(q(r.name()));
            name->setCheckState(r.on ? Qt::Checked : Qt::Unchecked);
            table_->setItem(int(i), 0, name);
            table_->setItem(int(i), 1, new QTableWidgetItem(cliprules::kind_label(r.kind)));
            table_->setItem(int(i), 2, new QTableWidgetItem(r.site.empty() ? QString("(どこでも)") : q(r.site)));
        }
        if (select >= 0) table_->selectRow(select);
        else { table_->clearSelection(); table_->setCurrentCell(-1, -1); }
        table_->blockSignals(false);
        restore_->setEnabled(rules_.missing_templates());
        showSelected();
    }

    void showSelected() {
        const int row = table_->currentRow();
        const bool any = row >= 0 && size_t(row) < rules_.rules.size();
        const bool special = any && rules_.rules[size_t(row)].kind == cliprules::Kind::Special;
        if (any) {
            const auto& r = rules_.rules[size_t(row)];
            title_->setText(q(r.title));
            desc_->setPlainText(q(r.desc));
            kind_->setCurrentIndex(int(r.kind));
            site_->setText(q(r.site));
            find_->setText(q(r.find));
            repl_->setText(q(r.repl));
        }
        for (QWidget* w : std::initializer_list<QWidget*>{kind_, site_, find_, repl_}) w->setEnabled(!special);
        del_->setEnabled(any);
        update_->setEnabled(any);
        hint_->setText(special ? "この規則は専用の処理です。題名と説明だけ直せます。オン・オフと削除もできます。"
                               : "URL の項目を消すときは、名前を , で区切ります。末尾に * を付けると、そこで始まる名前をまとめて消します (utm_*)。");
    }

    // 欄を r に読む。専用の処理は題名と説明だけ
    bool readForm(cliprules::Rule& r) {
        r.title = s8(title_->text());
        r.desc = s8(desc_->toPlainText());
        if (r.kind == cliprules::Kind::Special) return true;
        if (kind_->currentIndex() >= cliprules::KIND_USER_N) {
            QMessageBox::information(this, windowTitle(), "「専用の処理」は自分では足せません。ほかの種類を選んでください。");
            return false;
        }
        r.kind = cliprules::Kind(kind_->currentIndex());
        r.site = s8(site_->text());
        r.find = s8(find_->text());
        r.repl = s8(repl_->text());
        if (r.kind == cliprules::Kind::UrlOnly ? r.site.empty() : r.find.empty()) {
            QMessageBox::information(this, windowTitle(), "探す・目印を入れてください。\nURL だけ残すときは、サイトを入れてください。");
            return false;
        }
        return true;
    }
};

}  // namespace

bool export_settings(const std::string& file) { return backup_to(user_dir(), fs::path(file), BACKUP_ALL); }
bool import_settings(const std::string& file) { return restore(user_dir(), fs::path(file)).error == RestoreError::None; }

QDialog* make_sync_dialog(QWidget* parent) { return new SyncDialog(parent); }
QDialog* make_backup_dialog(QWidget* parent) { return new BackupDialog(parent); }
QDialog* make_clip_rules_dialog(QWidget* parent) { return new ClipRulesDialog(parent); }

}  // namespace fx
}  // namespace shunti
