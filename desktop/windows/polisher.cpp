#include "polisher.h"

#include <algorithm>
#include <cstdio>

#include "globals.h"
#include "strings.h"
#include "theme_ui.h"

namespace shunti {
namespace win {

using polish::Status;

namespace {
constexpr UINT MSG_REPLY = WM_APP + 1;
constexpr UINT_PTR TIMER_POLL = 1, TIMER_START = 2;
constexpr UINT POLL_MS = 120;
constexpr UINT START_MS = 80;                      // 入力の途中の文を確定してから、欄に反映されるのを待つ時間
constexpr ULONGLONG KEEP_MS = 30 * 60 * 1000;      // 元の欄に戻るのを待つ時間
constexpr ULONGLONG SYNC_MS = 1500;                // 1 か所書いてから、欄の文に表れるのを待つ時間
constexpr ULONGLONG SETTLE_MS = 300;               // 書き終えてから、アプリが文を整えるのを待つ時間
constexpr ULONGLONG SHOW_MS = 3500;                // 知らせを出しておく時間
constexpr size_t RECORDS = 10;

// 空白・改行だけの違いか (アプリが段落の終わりを整えただけ)
bool same_but_space(const u16& a, const u16& b) {
    auto strip = [](const u16& s) {
        u16 o;
        for (char16_t c : s) if (c != u' ' && c != u'　' && c != u'\t' && c != u'\r' && c != u'\n' && c != 0xA0) o.push_back(c);
        return o;
    };
    return strip(a) == strip(b);
}

int status_message(Status s) {
    switch (s) {
        case Status::Disabled: return 408;
        case Status::NoKey: return 409;
        case Status::Auth: return 410;
        case Status::Billing: return 411;
        case Status::RateLimit: return 412;
        case Status::Busy: return 413;
        case Status::Network: return 414;
        case Status::Refused: return 415;
        case Status::TooLong: return 406;
        case Status::BadModel: return 416;
        case Status::NoHost: return 418;
        default: return 417;
    }
}
}  // namespace

// カーソルの近くに出す短い知らせ。前に出ず、クリックも通す (mode_tip.h と同じ)
class PolishTip {
public:
    ~PolishTip() { if (wnd_) DestroyWindow(wnd_); }
    void hide() { if (wnd_ && shown_) ShowWindow(wnd_, SW_HIDE); shown_ = false; }
    void show(const std::wstring& text, POINT at, LONG line_h) {
        if (!wnd_) {
            WNDCLASSW wc = {};
            wc.lpfnWndProc = proc;
            wc.hInstance = g_inst;
            wc.lpszClassName = L"shunti_polish_tip";
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            RegisterClassW(&wc);
            wnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, wc.lpszClassName, L"",
                                   WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_inst, this);
            if (!wnd_) return;
        }
        if (shown_ && text == text_ && at.x == at_.x && at.y == at_.y) return;
        text_ = text;
        at_ = at;
        const int dpi = int(GetDpiForWindow(wnd_) ? GetDpiForWindow(wnd_) : 96);
        const ThemeStyle st = style(dpi);
        HDC dc = GetDC(wnd_);
        HFONT f = theme_font(st, 14, FW_NORMAL);
        HGDIOBJ of = SelectObject(dc, f);
        RECT r = {0, 0, MulDiv(420, dpi, 96), 0};
        DrawTextW(dc, text_.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, of);
        DeleteObject(f);
        ReleaseDC(wnd_, dc);
        const int pad = MulDiv(9, dpi, 96), w = r.right + pad * 2, h = r.bottom + pad * 2 - MulDiv(4, dpi, 96), gap = MulDiv(6, dpi, 96);
        POINT p = {at.x, at.y + line_h + gap};
        MONITORINFO mi = {sizeof mi};
        if (GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi)) {
            if (p.y + h > mi.rcWork.bottom) p.y = at.y - h - gap;
            p.x = std::max(mi.rcWork.left, std::min(p.x, mi.rcWork.right - w));
            p.y = std::max(mi.rcWork.top, p.y);
        }
        apply_theme_window(wnd_, st, true);
        SetWindowPos(wnd_, HWND_TOPMOST, p.x, p.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(wnd_, nullptr, TRUE);
        shown_ = true;
    }

private:
    static ThemeStyle style(int dpi) {
        const Settings& s = user_settings().get();
        return resolved_theme_style(s.theme, s.theme_custom, apps_dark(), dpi);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(reinterpret_cast<const CREATESTRUCTW*>(l)->lpCreateParams));
        auto* self = reinterpret_cast<PolishTip*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (m == WM_PAINT && self) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc;
            GetClientRect(h, &rc);
            const int dpi = int(GetDpiForWindow(h) ? GetDpiForWindow(h) : 96), pad = MulDiv(9, dpi, 96);
            const ThemeStyle st = style(dpi);
            paint_window_panel(dc, rc, st, st.bg);
            HFONT f = theme_font(st, 14, FW_NORMAL);
            HGDIOBJ of = SelectObject(dc, f);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, st.text);
            RECT t = {rc.left + pad, rc.top + pad - MulDiv(2, dpi, 96), rc.right - pad + 2, rc.bottom};
            DrawTextW(dc, self->text_.c_str(), -1, &t, DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(dc, of);
            DeleteObject(f);
            EndPaint(h, &ps);
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
    HWND wnd_ = nullptr;
    std::wstring text_;
    POINT at_ = {};
    bool shown_ = false;
};

Polisher::Polisher(Env env) : env_(std::move(env)), tip_(std::make_unique<PolishTip>()) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = g_inst;
    wc.lpszClassName = L"shunti_ime_polish";
    RegisterClassW(&wc);
    wnd_ = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_inst, this);
}

Polisher::~Polisher() {
    jobs_.clear();   // 待っている分をやめる
    if (wnd_) {
        MSG m;   // もう届いていた返事を捨てる
        while (PeekMessageW(&m, wnd_, MSG_REPLY, MSG_REPLY, PM_REMOVE)) delete reinterpret_cast<polish::Reply*>(m.lParam);
        DestroyWindow(wnd_);
    }
}

LRESULT CALLBACK Polisher::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(reinterpret_cast<const CREATESTRUCTW*>(l)->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<Polisher*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == MSG_REPLY) {
        std::unique_ptr<polish::Reply> r(reinterpret_cast<polish::Reply*>(l));
        if (self && r && self->busy_) { if (PostMessageW(h, m, w, l)) r.release(); }   // 書き換えの最中: 後でもう一度
        else if (self && r) self->on_reply(w, *r);
        return 0;
    }
    if (m == WM_TIMER && self) {
        if (w == TIMER_START) {
            if (self->busy_) return 0;   // 次の回で
            KillTimer(h, TIMER_START);
            self->start(self->env_.focus());
        } else {
            self->poll();
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void Polisher::arm() {
    if (jobs_.empty() && messages_.empty()) { KillTimer(wnd_, TIMER_POLL); tip_->hide(); }
    else SetTimer(wnd_, TIMER_POLL, POLL_MS, nullptr);
}

void Polisher::anchor(ITfContext* ctx, Job& j) {
    RECT rc = {}, w = {};
    if (!env_.caret || !env_.caret(ctx, rc)) {
        POINT p;
        GetCursorPos(&p);
        rc = {p.x, p.y, p.x, p.y + 16};
    }
    if (j.field.root) GetWindowRect(j.field.root, &w);
    j.tip = {rc.left - w.left, rc.top - w.top};
    j.tip_h = std::max<LONG>(0, rc.bottom - rc.top);
}

void Polisher::say(const Job& j, int id, const std::string& detail) {
    Message m;
    m.root = j.field.root;
    m.at = j.tip;
    m.h = j.tip_h;
    m.text = T(id);
    if (!detail.empty()) {   // API の返した説明。長いことがあるので切る
        u16 d = from_utf8(detail);
        if (d.size() > 200) d = d.substr(0, 200) + u"…";
        m.text += L"\n" + std::wstring(d.begin(), d.end());
    }
    m.born = GetTickCount64();
    for (auto it = messages_.begin(); it != messages_.end();) it = it->root == m.root ? messages_.erase(it) : it + 1;   // 同じ窓には最後の 1 つ
    messages_.push_back(std::move(m));
    if (env_.on_message) env_.on_message(id);
}

void Polisher::update_tip() {
    const ULONGLONG now = GetTickCount64();
    const HWND fg = GetForegroundWindow(), root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    auto place = [&](HWND r, POINT at) {
        RECT w = {};
        if (r) GetWindowRect(r, &w);
        return POINT{w.left + at.x, w.top + at.y};
    };
    // 知らせは、その窓が前に出ているときだけ出す (別の画面で作業している間は出さず、戻ったときに出す)
    for (auto it = messages_.begin(); it != messages_.end();) {
        if ((it->shown && now - it->shown > SHOW_MS) || now - it->born > KEEP_MS || (it->root && !IsWindow(it->root))) { it = messages_.erase(it); continue; }
        if (!it->root || it->root == root) {
            if (!it->shown) it->shown = now;
            tip_->show(it->text, place(it->root, it->at), it->h);
            return;
        }
        ++it;
    }
    for (auto& j : jobs_) {
        if (j->state != State::Waiting || j->focus != focus_no_ || j->field.root != root) continue;
        tip_->show(T(401), place(root, j->tip), j->tip_h);
        return;
    }
    tip_->hide();
}

void Polisher::on_focus_changed() {
    focus_no_++;
    focus_at_ = GetTickCount64();
    if (!jobs_.empty() || !messages_.empty()) { update_tip(); arm(); }
}

void Polisher::trigger() {
    if (!wnd_ || env_.composing()) return;   // 入力の途中の文を確定できなかった
    SetTimer(wnd_, TIMER_START, START_MS, nullptr);
}

void Polisher::start(ITfContext* ctx) {
    Microsoft::WRL::ComPtr<ITfContext> keep(ctx);   // 使っている間に欄が閉じても消えないように
    auto j = std::make_unique<Job>();
    j->field = polish_current_field(ctx);
    j->focus = focus_no_;
    j->born = GetTickCount64();
    anchor(ctx, *j);
    busy_ = true;
    struct Done { Polisher* p; ~Done() { p->busy_ = false; p->update_tip(); p->arm(); } } done{this};

    if (!j->field.edit && ctx && !env_.allowed(ctx)) return say(*j, 407);   // Edit のパスワードの欄は polish_read が断る
    PolishText now;
    switch (polish_read(j->field, env_.cid, now)) {
        case PolishRead::Ok: break;
        case PolishRead::ReadOnly: return say(*j, 407);
        case PolishRead::TooLong: return say(*j, 406);
        default: return say(*j, 405);
    }

    // この欄を推敲しているところ: やめる
    for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
        Job& o = **it;
        if (!polish_same_field(o.field, j->field)) continue;
        if (o.field.shared && o.focus != focus_no_ && now.text != o.before) continue;   // 同じページの別の欄
        if (o.state != State::Waiting && (o.next > 0 || o.state == State::Settling)) return;   // 書いている途中
        jobs_.erase(it);
        return say(*j, 404);
    }
    // 直したままの欄: 元に戻す
    if (!now.sel_len) {
        for (auto it = records_.rbegin(); it != records_.rend(); ++it) {
            if (now.text != it->after || !polish_same_field(it->field, j->field)) continue;
            j->undo = true;
            j->before = now.text;
            j->after = it->before;
            j->doc = now.text;
            j->caret = now.sel;
            j->state = State::Ready;
            j->ready = GetTickCount64();
            if (!polish::plan_edits(j->before, j->after, j->edits)) return say(*j, 419);
            records_.erase(std::next(it).base());
            if (!step(*j)) jobs_.push_back(std::move(j));
            return;
        }
    }
    j->start = now.sel_len ? now.sel : 0;
    size_t len = now.sel_len ? now.sel_len : now.text.size();
    polish::trim_range(now.text, j->start, len);
    if (len == 0) return say(*j, 405);
    if (len > polish::MAX_CHARS) return say(*j, 406);
    j->before = now.text;
    j->target = now.text.substr(j->start, len);
    j->result = now.newline;   // 返事が来るまで、改行の形を覚えておく
    j->id = ++last_id_;
    j->req = env_.send(wnd_, MSG_REPLY, j->id, j->target);
    if (!j->req) return say(*j, 418);
    jobs_.push_back(std::move(j));
}

void Polisher::on_reply(WPARAM id, polish::Reply& r) {
    for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
        Job& j = **it;
        if (j.id != id || j.state != State::Waiting) continue;
        j.req.reset();
        if (r.status != Status::Ok) {
            // 説明を添えるのは、番号だけでは何を直せばよいか分からないものだけ
            const bool explain = r.status == Status::BadReply || r.status == Status::Billing || r.status == Status::RateLimit || r.status == Status::BadModel;
            say(j, status_message(r.status), explain ? r.detail : std::string());
            jobs_.erase(it);
        } else {
            u16 t = from_utf8(r.text);
            size_t a = 0, n = t.size();
            polish::trim_range(t, a, n);   // 前後の空白・改行は、送るときに除いてある
            j.result = polish::from_lf(t.substr(a, n), j.before, j.result);
            if (n == 0 || j.result == j.target) {
                say(j, n == 0 ? 417 : 403);
                jobs_.erase(it);
            } else {
                j.state = State::Ready;
                j.ready = GetTickCount64();
            }
        }
        break;
    }
    poll();
}

void Polisher::poll() {
    if (busy_) return;
    busy_ = true;
    for (size_t i = 0; i < jobs_.size();) {
        if (step(*jobs_[i])) jobs_.erase(jobs_.begin() + ptrdiff_t(i));
        else i++;
    }
    busy_ = false;
    update_tip();
    arm();
}

// 今の欄の文 now の at の所にある target を result に替える計画を立てる
bool Polisher::plan(Job& j, const u16& now, size_t at) {
    j.before = now;
    j.after = now.substr(0, at) + j.result + now.substr(at + j.target.size());
    j.doc = now;
    j.next = 0;
    return polish::plan_edits(j.before, j.after, j.edits);
}

bool Polisher::finish(Job& j, const u16& after) {
    if (!j.undo && !after.empty()) {
        records_.push_back({j.field, j.before, after});
        if (records_.size() > RECORDS) records_.pop_front();
    }
    say(j, j.undo ? 420 : 402);
    return true;
}

bool Polisher::step(Job& j) {
    const ULONGLONG t = GetTickCount64();
    if (t - j.born > KEEP_MS || (j.field.edit && !IsWindow(j.field.edit)) || (j.field.root && !IsWindow(j.field.root))) return true;   // 欄が無くなった
    if (j.state == State::Waiting) return false;
    if (env_.composing()) return false;
    // 元の欄に戻るのを待っている間は、ほかの欄を何度も読まない (欄を移った直後だけこまめに見る)
    if (t - j.ready > 5000 && t - focus_at_ > 3000 && t - j.tried < 1000) return false;
    j.tried = t;

    // どの欄に書くか。離れていても書ける欄はそのまま、そうでなければ今フォーカスのある欄が元の欄かを見る
    PolishField f = j.field;
    PolishText now;
    bool sure = !f.shared && polish_read(f, env_.cid, now) == PolishRead::Ok;
    if (!sure) {
        ITfContext* c = env_.focus();
#ifdef POLISH_DEBUG
        printf("   dbg focus %p ctx %p\n", (void*)GetFocus(), (void*)c); fflush(stdout);
#endif
        if (j.field.edit || !GetFocus()) return false;
        if (!c) return false;
        f = polish_current_field(c);
        const PolishRead rr = f.edit ? PolishRead::Unavailable : polish_read(f, env_.cid, now);
#ifdef POLISH_DEBUG
        printf("   dbg read %d same %d shared %d/%d root %p/%p url [%ls]/[%ls] text %d before %d eq %d\n", int(rr), int(polish_same_field(f, j.field)), int(f.shared), int(j.field.shared), (void*)f.root, (void*)j.field.root, f.url.c_str(), j.field.url.c_str(), int(now.text.size()), int(j.before.size()), int(now.text == j.before)); fflush(stdout);
#endif
        if (rr != PolishRead::Ok || !polish_same_field(f, j.field)) return false;
    }
    const bool here = sure || j.focus == focus_no_;   // 欄を離れていない (文が変わっていても同じ欄だと言える)

    if (j.state == State::Settling) {
        if (t - j.wrote < SETTLE_MS) return false;
        // 元に戻すときに比べる文。続きを打った・送信して空になったときは、書いたときの文のままにする
        return finish(j, here && same_but_space(now.text, j.doc) ? now.text : j.doc);
    }
    if (j.next == 0) {
        if (now.text == j.before) {
            if (!j.undo && !plan(j, now.text, j.start)) { say(j, 419); return true; }
        } else {
            if (!here) return false;   // 同じページの別の欄か、変わってしまった元の欄。区別できないので触らない
            // 待っている間に続きを打った: 送った所がそのまま残っていれば、そこだけを直す
            // 離れている間に変わった欄は、短い文だと別の所に同じ文がたまたまあるかもしれないので触らない
            const bool moved = j.focus != focus_no_ && !j.field.edit && j.target.size() < 8;
            const size_t at = j.undo || moved ? u16::npos : polish::locate(now.text, j.target, j.start);
            if (at == u16::npos) { say(j, 421); return true; }
            if (!plan(j, now.text, at)) { say(j, 419); return true; }
        }
        j.caret = now.sel;
    } else if (now.text != j.doc) {
        // 1 つ前の書き換えがまだ欄に表れていない
        if (!here) return false;
        if (t - j.wrote < SYNC_MS) return false;
        // アプリが文を整えた (自動の書式など)。次に直す所がそのままなら続ける
        const polish::Edit& e = j.edits[j.next];
        if (e.start + e.len > now.text.size() || now.text.compare(e.start, e.len, j.doc, e.start, e.len) != 0) {
            finish(j, now.text);
            say(j, 422);
            return true;
        }
        j.doc = now.text;
    }

    if (!f.shared) {
        if (!polish_write(f, env_.cid, now.text, j.edits)) return false;
        j.field = f;
        j.doc = j.after;
        j.state = State::Settling;
        j.wrote = t;
        return false;
    }
    const polish::Edit e = j.edits[j.next];
    if (!polish_write_shared(f, env_.cid, env_.sink, env_.attr(), now.text, e)) return false;
    j.field = f;
    j.focus = focus_no_;
    j.wrote = t;
    j.doc = polish::apply_edit(j.doc, e);
    j.caret = polish::map_caret(j.caret, e);
    if (++j.next < j.edits.size()) return false;
    // カーソルは最後に書いた所の後ろに移っている。元の文字の所に戻すため、カーソルのすぐ前の 1 字を同じ字で書き直す
    if (j.caret != e.start + e.text.size() && j.caret > 0 && j.caret <= j.doc.size()) {
        const char16_t c = j.doc[j.caret - 1];
        const bool plain = c >= 0x20 && c != 0xFFFC && !(c >= 0xD800 && c < 0xE000) && !(c >= 0xFE00 && c <= 0xFE0F) && c != 0x200D &&
                           !(c >= 0x0300 && c <= 0x036F) && c != 0x3099 && c != 0x309A;
        if (plain && !(j.edits.back().start == j.caret - 1 && j.edits.back().len == 1 && j.edits.back().text == u16(1, c))) {
            j.edits.push_back({j.caret - 1, 1, u16(1, c)});
            return false;
        }
    }
    j.state = State::Settling;
    return false;
}

}  // namespace win
}  // namespace shunti
