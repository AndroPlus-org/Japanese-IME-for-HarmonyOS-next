#include "services.h"

#include <fcitx-utils/dbus/matchrule.h>
#include <fcitx-utils/dbus/message.h>
#include <fcitx-utils/dbus/variant.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <sstream>

#include "user_paths.h"

namespace fs = std::filesystem;

namespace shunti {
namespace fx {

namespace {
long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

// ---------------------------------------------------------------- 辞書の同期

DictSync::DictSync(fs::path dir, std::recursive_mutex& busy) : dir_(std::move(dir)), busy_(busy), thread_([this] { loop(); }) {}

DictSync::~DictSync() {
    {
        std::lock_guard<std::mutex> g(m_);
        stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

bool DictSync::sleep(int ms) {
    std::unique_lock<std::mutex> g(m_);
    return !cv_.wait_for(g, std::chrono::milliseconds(ms), [this] { return stop_; });
}

void DictSync::loop() {
    constexpr long long FULL = 10 * 60 * 1000, RETRY = 60 * 1000, REPAIR = 30 * 60 * 1000;
    auto sig_of = [](const fs::path& p) {
        std::error_code ec;
        const auto n = fs::file_size(p, ec);
        if (ec) return std::string("-");
        const auto t = fs::last_write_time(p, ec);
        return std::to_string(n) + ":" + std::to_string(ec ? 0 : t.time_since_epoch().count());
    };
    std::string prev, done, memo;
    long long at = 0, broken = 0;
    bool failed = false;
    do {
        const dict_sync::Config c = dict_sync::load_config(dir_);
        if (c.file.empty()) { done.clear(); broken = 0; continue; }
        dict_sync::Options op = dict_sync::options_for(dir_, c);
        const std::string cf = c.file + (c.auto_words ? "\n1" : "\n0");
        auto sig_now = [&] { return cf + "\n" + sig_of(op.dict) + "\n" + sig_of(op.file); };
        const std::string sig = sig_now();
        const bool settled = sig == prev;
        prev = sig;
        const long long now = now_ms();
        const bool due = failed ? now - at >= RETRY : (sig != done && settled) || now - at >= FULL || done.empty();
        if (!due) continue;
        op.memo = &memo;
        op.locked = [&](const std::function<void()>& write) {
            std::lock_guard<std::recursive_mutex> g(busy_);
            write();
        };
        // 壊れたまま 30 分たったら、書いている途中ではない。この端末の控えから作り直す (ほかの端末の分は、その端末が次の同期で足す)
        op.repair = broken && now - broken >= REPAIR;
        const dict_sync::Result r = sync_once(dir_, op, 0);
        failed = r.code != dict_sync::Code::Ok;
        if (r.code != dict_sync::Code::FileBroken) broken = 0;
        else if (!broken) broken = now;
        at = now;
        done = prev = sig_now();
    } while (sleep(5000));
}

// ---------------------------------------------------------------- いる場所

namespace {
const char* GEO = "org.freedesktop.GeoClue2";
const char* GEO_CLIENT = "org.freedesktop.GeoClue2.Client";
const char* PROPS = "org.freedesktop.DBus.Properties";
constexpr long long EVERY = 15 * 60 * 1000, AGAIN = 5 * 60 * 1000, KEEP = 60 * 60 * 1000, WAIT = 30 * 1000;
constexpr uint32_t NEIGHBORHOOD = 5;   // 駅を並べるだけなので、おおまかでよい
}  // namespace

void NearWatch::typed() {
    const long long now = now_ms();
    if (have_ && now - got_at_ > KEEP) { have_ = false; put_(nullptr); }
    if (asking_ && now - asked_at_ > WAIT) done(false);
    if (!asking_ && (next_ == 0 || now >= next_)) ask();
}

void NearWatch::stop() {
    slots_.clear();
    bus_.reset();
    client_.clear();
    asking_ = false;
    next_ = 0;
    if (have_) put_(nullptr);
    have_ = false;
}

// 呼んで、うまくいったら ok へ。だめなら今回はやめる
void NearWatch::call(fcitx::dbus::Message& m, std::function<void(fcitx::dbus::Message&)> ok) {
    auto slot = m.callAsync(uint64_t(WAIT) * 1000, [this, ok = std::move(ok)](fcitx::dbus::Message& reply) {
        if (!asking_) return true;
        if (reply.isError()) done(false);
        else ok(reply);
        return true;
    });
    if (slot) slots_.push_back(std::move(slot));
    else done(false);
}

void NearWatch::ask() {
    slots_.clear();
    asking_ = true;
    asked_at_ = now_ms();
    try {
        if (!bus_ || !bus_->isOpen()) {
            bus_ = std::make_unique<fcitx::dbus::Bus>(fcitx::dbus::BusType::System);
            bus_->attachEventLoop(&loop_);
        }
    } catch (const std::exception&) {
        bus_.reset();
        done(false);
        return;
    }
    auto m = bus_->createMethodCall(GEO, "/org/freedesktop/GeoClue2/Manager", "org.freedesktop.GeoClue2.Manager", "GetClient");
    call(m, [this](fcitx::dbus::Message& reply) {
        fcitx::dbus::ObjectPath p;
        reply >> p;
        client_ = p.path();
        // 名乗る名前。位置情報を許すかを聞く画面に、この .desktop ファイルの名前が出る
        auto id = bus_->createMethodCall(GEO, client_.c_str(), PROPS, "Set");
        id << GEO_CLIENT << "DesktopId" << fcitx::dbus::Variant(std::string("shunti-ime-dict"));
        call(id, [](fcitx::dbus::Message&) {});
        auto level = bus_->createMethodCall(GEO, client_.c_str(), PROPS, "Set");
        level << GEO_CLIENT << "RequestedAccuracyLevel" << fcitx::dbus::Variant(NEIGHBORHOOD);
        call(level, [](fcitx::dbus::Message&) {});
        slots_.push_back(bus_->addMatch(fcitx::dbus::MatchRule(GEO, client_, GEO_CLIENT, "LocationUpdated"), [this](fcitx::dbus::Message& s) {
            fcitx::dbus::ObjectPath before, after;
            s >> before >> after;
            if (asking_ && after.path().size() > 1) read(after.path());
            return true;
        }));
        auto start = bus_->createMethodCall(GEO, client_.c_str(), GEO_CLIENT, "Start");
        call(start, [](fcitx::dbus::Message&) {});
    });
}

void NearWatch::read(const std::string& location) {
    auto get = [this, location](const char* name, std::function<void(double)> f) {
        auto m = bus_->createMethodCall(GEO, location.c_str(), PROPS, "Get");
        m << "org.freedesktop.GeoClue2.Location" << name;
        call(m, [this, f = std::move(f)](fcitx::dbus::Message& reply) {
            // Variant の型の登録に小数が無いので、中身の型を決めて読む
            using fcitx::dbus::Container;
            double x = 0;
            if (reply >> Container(Container::Type::Variant, fcitx::dbus::Signature("d")) && reply >> x && reply >> fcitx::dbus::ContainerEnd()) f(x);
            else done(false);
        });
    };
    get("Latitude", [this](double x) { at_[0] = x; });
    get("Longitude", [this](double x) {   // 呼んだ順に返ってくるので、緯度はもうある
        at_[1] = x;
        done(true);
    });
}

void NearWatch::done(bool ok) {
    asking_ = false;
    next_ = now_ms() + (ok ? EVERY : AGAIN);
    if (bus_ && !client_.empty()) {   // 調べ終わったら止める (位置情報を使っている印を出したままにしない)
        auto m = bus_->createMethodCall(GEO, client_.c_str(), GEO_CLIENT, "Stop");
        m.send();
    }
    client_.clear();
    if (!ok) return;
    have_ = true;
    got_at_ = now_ms();
    put_(at_);
}

// ---------------------------------------------------------------- クリップボードへの書き込み

namespace {
std::string find_program(const char* name) {
    std::istringstream path(getenv("PATH") ? getenv("PATH") : "/usr/local/bin:/usr/bin:/bin");
    for (std::string d; std::getline(path, d, ':');) {
        const std::string p = d + "/" + name;
        if (!d.empty() && access(p.c_str(), X_OK) == 0) return p;
    }
    return "";
}
}  // namespace

bool set_clipboard(const std::string& text) {
    std::vector<std::string> args;
    const char* w = getenv("WAYLAND_DISPLAY");
    const char* x = getenv("DISPLAY");
    std::string p;
    if (w && *w && !(p = find_program("wl-copy")).empty()) args = {p, "--type", "text/plain;charset=utf-8"};
    else if (x && *x && !(p = find_program("xclip")).empty()) args = {p, "-selection", "clipboard"};
    else if (x && *x && !(p = find_program("xsel")).empty()) args = {p, "--input", "--clipboard"};
    else return false;
    const int fd = memfd_create("shunti-clip", MFD_CLOEXEC);
    if (fd < 0) return false;
    bool ok = write(fd, text.data(), text.size()) == ssize_t(text.size()) && lseek(fd, 0, SEEK_SET) == 0;
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    const pid_t pid = ok ? fork() : -1;
    if (pid == 0) {   // 2 回分けて、終わるのを待たなくてよいようにする
        if (fork() == 0) {
            dup2(fd, STDIN_FILENO);
            const int null = open("/dev/null", O_WRONLY);
            if (null >= 0) { dup2(null, STDOUT_FILENO); dup2(null, STDERR_FILENO); }
            execv(argv[0], argv.data());
        }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
    close(fd);
    return pid > 0;
}

}  // namespace fx
}  // namespace shunti
