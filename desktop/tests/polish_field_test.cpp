// 推敲の書き換え (windows/polisher.cpp・polish_field.cpp) の試験。Windows の TSF (msctf.dll) を本当に使う。
// 通信はしない (返事は試験の側で作る)。入力欄は 3 種類:
//   1. Edit・RichEdit
//   2. 欄ごとに ITfContext があり、フォーカスが無くても書けるアプリ
//   3. Chromium をまねた欄: 1 つの ITfContext を全部の欄で使い回し、フォーカスが無いと断る。
//      編集の枠が終わったときの処理は Chromium の ui/base/ime/win/tsf_text_store.cc (RequestLock・CommitTextAndEndCompositionIfAny) と同じ順番
#include <windows.h>
#include <msctf.h>
#include <olectl.h>
#include <richedit.h>
#include <textstor.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#include "../windows/globals.h"
#include "../windows/polisher.h"

using Microsoft::WRL::ComPtr;
using namespace shunti;
using namespace shunti::win;

// globals.cpp・composer_api.cpp の代わり (変換エンジンを持ち込まない)
namespace shunti {
namespace win {
HINSTANCE g_inst = nullptr;
bool apps_dark() { return false; }
SettingsFile& user_settings() { static SettingsFile f(L"polish_test_no_settings.json"); return f; }
bool start_host() { return false; }
}  // namespace win
}  // namespace shunti

static int g_bad = 0, g_all = 0;
static void ok(const char* name, bool v) {
    g_all++;
    if (!v) { g_bad++; printf("FAIL %s\n", name); fflush(stdout); }
}
static void eq(const char* name, const u16& got, const u16& want) {
    ok(name, got == want);
    if (got != want) printf("   got  [%s]\n   want [%s]\n", to_utf8(got).c_str(), to_utf8(want).c_str());
}

static void pump(DWORD ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        const ULONGLONG t = GetTickCount64();
        if (t >= until) return;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(until - t), QS_ALLINPUT);
    }
}

// ページの中の入力欄 (Chromium の描画の側)
struct Box {
    u16 text;
    size_t a = 0, b = 0;           // 選択
    bool comp = false;
    size_t ca = 0, cb = 0;         // 変換中の範囲
    std::wstring url = L"https://chat.example/room1";
    int broken = 0;                // ありえない範囲を指示された数
    void set(const u16& t) { text = t; a = b = t.size(); comp = false; }
    void compose_existing(size_t s, size_t e) {
        if (s > e || e > text.size()) { broken++; return; }
        comp = true; ca = s; cb = e;
    }
    void replace(size_t s, size_t e, const u16& t) {
        if (s > e || e > text.size()) { broken++; return; }
        text = text.substr(0, s) + t + text.substr(e);
        a = b = s + t.size();
    }
    void compose(const u16& t) {
        const size_t s = comp ? ca : a, e = comp ? cb : b;
        replace(s, e, t);
        comp = !t.empty(); ca = s; cb = s + t.size();
    }
    void insert(const u16& t) {
        if (comp) replace(ca, cb, t); else replace(a, b, t);
        comp = false;
    }
    void delete_before(size_t n) {   // ExtendSelectionAndDelete(n, 0)
        const size_t s = a >= n ? a - n : 0;
        replace(s, b, u"");
    }
};

// ITextStoreACP。shared = Chromium をまねる、そうでなければ素直な欄 (box は 1 つに決まっている)
class Store : public ITextStoreACP, public ITfContextOwnerCompositionSink, public ITfTextEditSink {
public:
    Store(bool shared, HWND wnd) : shared_(shared), wnd_(wnd) {}
    Box* box = nullptr;      // 今つながっている欄 (Chromium ではフォーカスのある欄。無ければ null)
    ITfContext* ctx = nullptr;
    int locks = 0;

    void focus(Box* b) {
        box = b;
        doc_ = b ? b->text : u16();
        sa_ = b ? b->a : 0;
        sb_ = b ? b->b : 0;
        has_comp_range_ = false;
        notify();
    }
    // 描画の側で文が変わった (打った・整えた)
    void sync() {
        if (!box) return;
        doc_ = box->text; sa_ = box->a; sb_ = box->b;
        notify();
    }

    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        *p = nullptr;
        if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, IID_ITextStoreACP)) *p = static_cast<ITextStoreACP*>(this);
        else if (IsEqualIID(r, IID_ITfContextOwnerCompositionSink)) *p = static_cast<ITfContextOwnerCompositionSink*>(this);
        else if (IsEqualIID(r, IID_ITfTextEditSink)) *p = static_cast<ITfTextEditSink*>(this);
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }   // 試験の間は消さない
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP AdviseSink(REFIID, IUnknown* u, DWORD) override { return u->QueryInterface(IID_PPV_ARGS(&sink_)); }
    STDMETHODIMP UnadviseSink(IUnknown*) override { sink_.Reset(); return S_OK; }
    STDMETHODIMP GetStatus(TS_STATUS* s) override {
        s->dwDynamicFlags = 0;
        s->dwStaticFlags = TS_SS_NOHIDDENTEXT | (shared_ ? TS_SS_TRANSITORY : 0);
        return S_OK;
    }
    STDMETHODIMP RequestLock(DWORD flags, HRESULT* res) override {
        if (!box) return E_UNEXPECTED;
        if (lock_) { *res = (flags & TS_LF_SYNC) ? TS_E_SYNCHRONOUS : TS_S_ASYNC; if (!(flags & TS_LF_SYNC)) queued_ = flags & TS_LF_READWRITE; return S_OK; }
        locks++;
        lock_ = flags & TS_LF_READWRITE;
        edit_ = false;
        const size_t last_start = box->comp ? comp_start_ : sa_;
        *res = sink_->OnLockGranted(lock_);
        lock_ = 0;
        while (queued_) { lock_ = queued_; queued_ = 0; sink_->OnLockGranted(lock_); lock_ = 0; }
        if (!shared_) {   // 素直な欄: SetText のたびに box も書いてある
            box->a = sa_; box->b = sb_;
            return S_OK;
        }
        if (edit_) unlock(last_start);
        inserted_ = false;
        started_ = false;
        if (!box->comp) pending_.clear();
        return S_OK;
    }
    // Chromium: 枠の中の編集を、描画の側への指示に直す
    void unlock(size_t last_start) {
        if (pending_.empty()) {
            if (!box->comp) {
                if (inserted_ && rs_ != re_ && !rn_) { box->a = rs_; box->b = re_; box->delete_before(0); }
                if (has_comp_range_ && started_) box->compose_existing(cs_, ce_);
                else comp_start_ = sa_;
                return;
            }
            comp_start_ = last_start;
        }
        const size_t new_start = !has_comp_range_ && inserted_ ? rs_ + rn_ : comp_start_;
        if ((new_start > last_start && box->comp) || !has_comp_range_) commit(last_start, new_start);
        const u16 cstr = has_comp_range_ ? doc_.substr(cs_, ce_ - cs_) : u16();
        if (has_comp_range_ && cstr != prev_) {
            prev_ = cstr;
            if (inserted_ && rs_ != re_ && !box->comp && last_start > rs_) box->delete_before(last_start - rs_);
            box->compose(cstr);
        }
    }
    void commit(size_t old_size, size_t new_size) {
        size_t off, size;
        if (inserted_ && !box->comp) {
            const size_t n = new_size == rs_ ? new_size : new_size - rs_;
            off = std::min(rs_, doc_.size());
            size = n == 0 && sb_ > off ? sb_ - off : n;
            if (old_size > rs_) box->delete_before(old_size - rs_);
        } else {
            off = old_size;
            size = new_size - old_size;
            if (inserted_ && old_size > rs_ && rs_ != re_) { box->delete_before(re_ - rs_); off = rs_; size = rn_; }
            off = std::min(off, doc_.size());
            if (size == 0 && sb_ > off) size = sb_ - off;
        }
        const u16 s = doc_.substr(off, size);
        if (!s.empty()) box->insert(s);
        else if (box->comp) { box->compose(u""); }
    }

    STDMETHODIMP QueryInsert(LONG s, LONG e, ULONG, LONG* a, LONG* b) override { *a = s; *b = e; return S_OK; }
    STDMETHODIMP GetSelection(ULONG, ULONG n, TS_SELECTION_ACP* s, ULONG* got) override {
        if (!lock_) return TS_E_NOLOCK;
        *got = 0;
        if (!n) return S_OK;
        s->acpStart = LONG(sa_); s->acpEnd = LONG(sb_);
        s->style.ase = TS_AE_END; s->style.fInterimChar = FALSE;
        *got = 1;
        return S_OK;
    }
    STDMETHODIMP SetSelection(ULONG n, const TS_SELECTION_ACP* s) override {
        if (lock_ != TS_LF_READWRITE) return TS_E_NOLOCK;
        if (!n) return S_OK;
        if (s->acpStart > s->acpEnd || s->acpEnd > LONG(doc_.size())) return TS_E_INVALIDPOS;
        sa_ = size_t(s->acpStart); sb_ = size_t(s->acpEnd);
        return S_OK;
    }
    STDMETHODIMP GetText(LONG s, LONG e, WCHAR* p, ULONG n, ULONG* got, TS_RUNINFO* ri, ULONG rn, ULONG* rgot, LONG* next) override {
        if (!lock_) return TS_E_NOLOCK;
        if (e == -1) e = LONG(doc_.size());
        if (s < 0 || s > e || e > LONG(doc_.size())) return TS_E_INVALIDPOS;
        if (n) e = std::min(e, s + LONG(n));
        *got = n ? ULONG(e - s) : 0;
        for (ULONG i = 0; i < *got; i++) p[i] = wchar_t(doc_[size_t(s) + i]);
        *rgot = 0;
        if (rn && e > s) { ri[0].uCount = ULONG(e - s); ri[0].type = TS_RT_PLAIN; *rgot = 1; }
        *next = e;
        return S_OK;
    }
    STDMETHODIMP SetText(DWORD, LONG s, LONG e, const WCHAR* p, ULONG n, TS_TEXTCHANGE* c) override {
        TS_SELECTION_ACP sel = {s, e, {TS_AE_NONE, FALSE}};
        const size_t oa = sa_, ob = sb_;
        const HRESULT hr = SetSelection(1, &sel);
        if (FAILED(hr)) return hr;
        const HRESULT r = put(p, n, c);
        if (!shared_) {   // 素直な欄はカーソルを元の字の所に残す
            const polish::Edit ed{size_t(s), size_t(e - s), u16(n, u'x')};
            sa_ = polish::map_caret(oa, ed); sb_ = polish::map_caret(ob, ed);
        }
        return r;
    }
    HRESULT put(const WCHAR* p, ULONG n, TS_TEXTCHANGE* c) {
        const size_t s = sa_, e = sb_;
        const u16 t(reinterpret_cast<const char16_t*>(p), n);
        if (!inserted_) { inserted_ = true; rs_ = s; re_ = e; rn_ = n; }
        else ok("one change per session", false);   // Chromium はまとめるが、この機能では 1 つの枠で 1 回しか書かない
        doc_ = doc_.substr(0, s) + t + doc_.substr(e);
        pending_ = t;
        if (!shared_) { box->text = doc_; inserted_ = false; }
        sa_ = s; sb_ = s + n;
        if (c) { c->acpStart = LONG(s); c->acpOldEnd = LONG(e); c->acpNewEnd = LONG(s + n); }
        return S_OK;
    }
    STDMETHODIMP GetFormattedText(LONG, LONG, IDataObject**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEmbedded(LONG, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
    STDMETHODIMP QueryInsertEmbedded(const GUID*, const FORMATETC*, BOOL* b) override { *b = FALSE; return S_OK; }
    STDMETHODIMP InsertEmbedded(DWORD, LONG, LONG, IDataObject*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
    STDMETHODIMP InsertTextAtSelection(DWORD f, const WCHAR* p, ULONG n, LONG* a, LONG* b, TS_TEXTCHANGE* c) override {
        if (f & TS_IAS_QUERYONLY) { if (a) *a = LONG(sa_); if (b) *b = LONG(sb_); return S_OK; }
        const HRESULT hr = put(p, n, c);
        if (a) *a = LONG(sa_);
        if (b) *b = LONG(sb_);
        return hr;
    }
    STDMETHODIMP InsertEmbeddedAtSelection(DWORD, IDataObject*, LONG*, LONG*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
    STDMETHODIMP RequestSupportedAttrs(DWORD, ULONG n, const TS_ATTRID* a) override {
        attrs_.assign(a, a + n);
        return S_OK;
    }
    STDMETHODIMP RequestAttrsAtPosition(LONG, ULONG n, const TS_ATTRID* a, DWORD) override { attrs_.assign(a, a + n); return S_OK; }
    STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
    STDMETHODIMP FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG* n, BOOL* f, LONG* o) override { *n = 0; *f = FALSE; *o = 0; return S_OK; }
    STDMETHODIMP RetrieveRequestedAttrs(ULONG n, TS_ATTRVAL* v, ULONG* got) override {
        static const GUID URL = {0xd5138268, 0xa1bf, 0x4308, {0xbc, 0xbf, 0x2e, 0x73, 0x93, 0x98, 0xe2, 0x34}};
        *got = 0;
        for (auto& g : attrs_) {
            if (*got >= n) break;
            if (!IsEqualGUID(g, URL) || !box) continue;
            v[*got].idAttr = g;
            v[*got].dwOverlapId = 0;
            v[*got].varValue.vt = VT_BSTR;
            v[*got].varValue.bstrVal = SysAllocString(box->url.c_str());
            (*got)++;
        }
        return S_OK;
    }
    STDMETHODIMP GetEndACP(LONG* p) override { if (!lock_) return TS_E_NOLOCK; *p = LONG(doc_.size()); return S_OK; }
    STDMETHODIMP GetActiveView(TsViewCookie* c) override { *c = 1; return S_OK; }
    STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP GetTextExt(TsViewCookie, LONG, LONG, RECT* r, BOOL* c) override { *r = {10, 10, 20, 30}; *c = FALSE; return S_OK; }
    STDMETHODIMP GetScreenExt(TsViewCookie, RECT* r) override { *r = {0, 0, 500, 500}; return S_OK; }
    STDMETHODIMP GetWnd(TsViewCookie, HWND* h) override { *h = wnd_; return S_OK; }

    STDMETHODIMP OnStartComposition(ITfCompositionView*, BOOL* b) override { *b = TRUE; started_ = true; return S_OK; }
    STDMETHODIMP OnUpdateComposition(ITfCompositionView*, ITfRange*) override { return S_OK; }
    STDMETHODIMP OnEndComposition(ITfCompositionView*) override { return S_OK; }
    STDMETHODIMP OnEndEdit(ITfContext* c, TfEditCookie, ITfEditRecord*) override {
        edit_ = true;
        ComPtr<ITfContextComposition> cc;
        ComPtr<IEnumITfCompositionView> en;
        ComPtr<ITfCompositionView> v;
        ComPtr<ITfRange> r;
        ComPtr<ITfRangeACP> ra;
        if (SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&cc))) && SUCCEEDED(cc->EnumCompositions(&en)) && en->Next(1, &v, nullptr) == S_OK &&
            SUCCEEDED(v->GetRange(&r)) && SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&ra)))) {
            LONG s = 0, n = 0;
            if (SUCCEEDED(ra->GetExtent(&s, &n)) && n > 0) {
                comp_start_ = size_t(s);
                has_comp_range_ = true;
                cs_ = size_t(s); ce_ = size_t(s + n);
                return S_OK;
            }
        }
        comp_start_ = sa_;
        has_comp_range_ = false;
        prev_.clear();
        return S_OK;
    }

private:
    void notify() {
        if (!sink_ || lock_) return;
        TS_TEXTCHANGE c = {0, LONG(told_), LONG(doc_.size())};
        told_ = doc_.size();
        sink_->OnTextChange(0, &c);
        sink_->OnSelectionChange();
    }
    bool shared_;
    HWND wnd_;
    ComPtr<ITextStoreACPSink> sink_;
    std::vector<TS_ATTRID> attrs_;
    u16 doc_, pending_, prev_;
    size_t told_ = 0, sa_ = 0, sb_ = 0, rs_ = 0, re_ = 0, rn_ = 0, cs_ = 0, ce_ = 0, comp_start_ = 0;
    bool inserted_ = false, started_ = false, has_comp_range_ = false, edit_ = false;
    DWORD lock_ = 0, queued_ = 0;
};

class Sink : public ITfCompositionSink {
public:
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        *p = IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, IID_ITfCompositionSink) ? static_cast<ITfCompositionSink*>(this) : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP OnCompositionTerminated(TfEditCookie, ITfComposition*) override { return S_OK; }
};

static ComPtr<ITfThreadMgr> g_tm;
static TfClientId g_cid;

struct Doc {
    ComPtr<ITfDocumentMgr> dm;
    ComPtr<ITfContext> ctx;
    Doc(Store& s) {
        TfEditCookie ec = 0;
        if (FAILED(g_tm->CreateDocumentMgr(&dm)) || FAILED(dm->CreateContext(g_cid, 0, static_cast<ITextStoreACP*>(&s), &ctx, &ec)) || FAILED(dm->Push(ctx.Get()))) { ok("document", false); return; }
        s.ctx = ctx.Get();
        ComPtr<ITfSource> src;
        DWORD ck = 0;
        ctx.As(&src);
        ok("text edit sink", SUCCEEDED(src->AdviseSink(IID_ITfTextEditSink, static_cast<ITfTextEditSink*>(&s), &ck)));
    }
};

// 送った文を覚えておき、返事を好きなときに返す
struct Net {
    HWND to = nullptr;
    UINT msg = 0;
    std::vector<std::pair<WPARAM, u16>> sent;
    std::vector<int> said;
    bool secure = false, composing = false;
    void answer(size_t i, const char* text, polish::Status st = polish::Status::Ok) {
        auto* r = new polish::Reply;
        r->status = st;
        r->text = text;
        PostMessageW(to, msg, sent[i].first, LPARAM(r));
    }
    int last() const { return said.empty() ? 0 : said.back(); }
};

static ITfContext* focused() {
    ComPtr<ITfDocumentMgr> dm;
    ComPtr<ITfContext> c;
    if (g_tm && SUCCEEDED(g_tm->GetFocus(&dm)) && dm) dm->GetTop(&c);
    return c.Get();
}

static std::unique_ptr<Polisher> make(Net& n) {
    static Sink sink;
    Polisher::Env e;
    e.cid = g_cid;
    e.sink = &sink;
    e.focus = focused;
    e.attr = [] { return TfGuidAtom(0); };
    e.composing = [&n] { return n.composing; };
    e.allowed = [&n](ITfContext*) { return !n.secure; };
    e.caret = [](ITfContext*, RECT& r) { r = {10, 10, 11, 30}; return true; };
    e.send = [&n](HWND to, UINT msg, WPARAM id, const u16& t) {
        n.to = to; n.msg = msg;
        n.sent.push_back({id, t});
        return std::make_shared<polish_client::Request>();
    };
    e.on_message = [&n](int id) { n.said.push_back(id); };
    return std::make_unique<Polisher>(std::move(e));
}

static HWND g_top, g_child;

static void press(Polisher& p) { p.trigger(); pump(150); }

static void test_edit(const wchar_t* cls) {
    printf("edit: %ls\n", cls);
    HWND e1 = CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 0, 0, 200, 80, g_top, nullptr, nullptr, nullptr);
    HWND e2 = CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 0, 90, 200, 80, g_top, nullptr, nullptr, nullptr);
    if (!e1 || !e2) { ok("create edit", false); return; }
    auto text = [](HWND h) { std::wstring s(size_t(GetWindowTextLengthW(h)) + 1, 0); s.resize(size_t(GetWindowTextW(h, s.data(), int(s.size())))); return polish::to_lf(u16(s.begin(), s.end())); };
    auto put = [&](HWND h, const u16& t) { const u16 c = polish::from_lf(t, u"", u"\r\n"); SetWindowTextW(h, std::wstring(c.begin(), c.end()).c_str()); };
    Net n;
    auto p = make(n);
    put(e1, u"資料を送りまs\n確認してくださ\n");
    put(e2, u"資料を送りまs\n確認してくださ\n");
    SetFocus(e1);
    SendMessageW(e1, EM_SETSEL, 3, 3);
    press(*p);
    ok("edit sent", n.sent.size() == 1);
    if (n.sent.empty()) return;
    eq("edit sent text", polish::to_lf(n.sent[0].second), u"資料を送りまs\n確認してくださ");
    SetFocus(e2);   // 同じ文の別の欄に移る
    p->on_focus_changed();
    n.answer(0, "資料を送ります\n確認してください");
    pump(700);
    eq("edit written away", text(e1), u"資料を送ります\n確認してください\n");
    eq("other edit untouched", text(e2), u"資料を送りまs\n確認してくださ\n");
    ok("focus stays", GetFocus() == e2);
    DWORD a = 9, b = 9;
    SendMessageW(e1, EM_GETSEL, WPARAM(&a), LPARAM(&b));
    ok("edit caret kept", a == 3 && b == 3);
    press(*p);   // 今の欄は直していないので、新しく送る
    ok("other edit is new", n.sent.size() == 2);
    SetFocus(e1);
    p->on_focus_changed();
    press(*p);
    pump(500);
    eq("edit undone", text(e1), u"資料を送りまs\n確認してくださ\n");
    ok("undo said", n.last() == 9020 && n.sent.size() == 2);
    // 待っている間に続きを打つ
    press(*p);
    SendMessageW(e1, EM_SETSEL, 0, 0);
    SendMessageW(e1, EM_REPLACESEL, TRUE, LPARAM(L"至急 "));
    n.answer(2, "資料を送ります\n確認してください");
    pump(600);
    eq("edit typed while waiting", text(e1), u"至急 資料を送ります\n確認してください\n");
    // 送った所を直してしまった
    put(e1, u"おはよう");
    press(*p);
    put(e1, u"こんばんは");
    n.answer(3, "おはようございます");
    pump(500);
    eq("edit changed", text(e1), u"こんばんは");
    ok("changed said", n.last() == 9021);
    // 窓が消えた
    press(*p);
    DestroyWindow(e1);
    n.answer(4, "こんばんは。");
    pump(400);
    ok("edit gone", p->pending() == 1);   // e2 の分だけ残っている
    DestroyWindow(e2);
    pump(300);
    ok("all gone", p->pending() == 0);
}

static void test_plain() {
    printf("per-field contexts\n");
    Box b1, b2;
    b1.set(u"明日の会議わ中止です");
    b2.set(u"明日の会議わ中止です");
    Store s1(false, g_child), s2(false, g_child);
    s1.box = &b1; s2.box = &b2;
    Doc d1(s1), d2(s2);
    s1.focus(&b1); s2.focus(&b2);
    Net n;
    auto p = make(n);
    SetFocus(g_child);
    g_tm->SetFocus(d1.dm.Get());
    press(*p);
    ok("plain sent", n.sent.size() == 1);
    if (n.sent.empty()) { printf("  said %d\n", n.last()); return; }
    eq("plain sent text", n.sent[0].second, u"明日の会議わ中止です");
    g_tm->SetFocus(d2.dm.Get());
    p->on_focus_changed();
    SetFocus(nullptr);   // 別のアプリに移った
    n.answer(0, "明日の会議は中止です");
    pump(700);
    eq("plain written in background", b1.text, u"明日の会議は中止です");
    eq("plain other untouched", b2.text, u"明日の会議わ中止です");
    ok("plain caret", b1.a == b1.text.size() && b1.b == b1.a);
    SetFocus(g_child);
    g_tm->SetFocus(d1.dm.Get());
    p->on_focus_changed();
    press(*p);
    pump(500);
    eq("plain undone", b1.text, u"明日の会議わ中止です");
    // 一部だけ選んで直す
    b1.set(u"一行目わ\r二行目わ\r三行目わ");
    b1.a = 5; b1.b = 9;
    s1.sync();
    press(*p);
    ok("selection sent", n.sent.size() == 2);
    if (n.sent.size() == 2) eq("selection only", n.sent[1].second, u"二行目わ");
    n.answer(1, "二行目は");
    pump(600);
    eq("selection written", b1.text, u"一行目わ\r二行目は\r三行目わ");
    // 推敲している欄でもう一度: やめる
    b1.set(u"やめるぶん");
    s1.sync();
    press(*p);
    press(*p);
    ok("cancelled", n.last() == 9004 && p->pending() == 0);
    if (n.sent.size() == 3) n.answer(2, "やめる文");
    pump(400);
    eq("cancelled untouched", b1.text, u"やめるぶん");
    // 送れない欄・失敗
    n.secure = true;
    press(*p);
    ok("secure", n.last() == 9007 && n.sent.size() == 3);
    n.secure = false;
    b1.set(u" \r ");
    s1.sync();
    press(*p);
    ok("blank", n.last() == 9005 && n.sent.size() == 3);
    b1.set(u16(5001, u'あ'));
    s1.sync();
    press(*p);
    ok("too long", n.last() == 9006 && n.sent.size() == 3);
    b1.set(u"そのまま");
    s1.sync();
    press(*p);
    n.answer(3, "そのまま");
    pump(300);
    ok("no change", n.last() == 9003 && b1.text == u"そのまま");
    press(*p);
    n.answer(4, "", polish::Status::Auth);
    pump(300);
    ok("error", n.last() == 9010 && b1.text == u"そのまま" && p->pending() == 0);
    // 入力の途中は書き換えない
    press(*p);
    n.composing = true;
    n.answer(5, "そのままで");
    pump(500);
    ok("waits while composing", b1.text == u"そのまま");
    n.composing = false;
    pump(500);
    eq("written after composing", b1.text, u"そのままで");
    d1.dm->Pop(TF_POPF_ALL);
    d2.dm->Pop(TF_POPF_ALL);
}

static void test_chromium() {
    printf("chromium-like shared context\n");
    Box a, b, c;
    a.set(u"お疲れさまでs\nあしたの会議わ中止です\nよろしく");
    a.a = a.b = a.text.size();
    b.set(u"別の部屋に書いている文");
    c.url = L"https://chat.example/room2";
    c.set(a.text);   // 別のページに同じ文
    Store st(true, g_child);
    st.box = &a;
    Doc d(st);
    g_tm->SetFocus(d.dm.Get());
    SetFocus(g_child);
    Net n;
    auto p = make(n);
    auto go = [&](Box* x) {   // ブラウザの中で欄を移る (null = 別のアプリに移る)
        st.focus(x);
        SetFocus(x ? g_child : nullptr);
        g_tm->SetFocus(nullptr);   // 同じ種類の欄に移るときも、いったん外して付け直す (TSFBridge の OnTextInputTypeChanged)
        if (x) g_tm->SetFocus(d.dm.Get());
        p->on_focus_changed();
    };
    go(&a);
    press(*p);
    ok("chromium sent", n.sent.size() == 1);
    if (n.sent.empty()) { printf("  said %d\n", n.last()); return; }
    eq("chromium sent text", n.sent[0].second, u"お疲れさまでs\nあしたの会議わ中止です\nよろしく");
    const u16 a0 = a.text, b0 = b.text, want = u"お疲れさまです\n明日の会議は中止です\nよろしく";
    go(nullptr);   // 別のアプリへ
    n.answer(0, "お疲れさまです\n明日の会議は中止です\nよろしく");
    pump(500);
    eq("not written while away", a.text, a0);
    go(&b);        // 同じブラウザの別の欄へ
    pump(500);
    eq("other box untouched", b.text, b0);
    b.set(u"別の部屋に書いている文をさらに打つ");
    st.sync();
    pump(300);
    go(&c);        // 同じ文が入っている、別のページの欄へ
    pump(500);
    eq("same text on other page untouched", c.text, a0);
    ok("still pending", p->pending() == 1 && n.said.empty());
    go(&a);        // 元の欄に戻る
    pump(1500);
    eq("written on return", a.text, want);
    ok("caret at end", a.a == a.text.size() && a.b == a.a && !a.comp);
    eq("b as typed", b.text, u"別の部屋に書いている文をさらに打つ");
    ok("said done", n.last() == 9002);
    st.sync();
    press(*p);     // 元に戻す
    pump(1200);
    eq("chromium undone", a.text, a0);
    ok("undo not sent", n.sent.size() == 1 && n.last() == 9020);

    // カーソルが途中にある (欄を離れない)
    st.sync();
    a.a = a.b = 3;
    st.sync();
    press(*p);
    ok("sent again", n.sent.size() == 2);
    n.answer(1, "お疲れさまです\n明日の会議は中止です\nよろしく");
    pump(1500);
    eq("middle caret text", a.text, want);
    ok("middle caret kept", a.a == 3 && a.b == 3);
    if (a.a != 3) printf("   caret %d\n", int(a.a));

    // 待っている間に続きを打つ
    a.set(u"会議わ中止です");
    st.sync();
    press(*p);
    a.set(u"会議わ中止です。また連絡します");
    st.sync();
    n.answer(2, "会議は中止です");
    pump(1200);
    eq("typed while waiting", a.text, u"会議は中止です。また連絡します");
    ok("caret after typed", a.a == a.text.size());

    // 離れて戻ったら変わっていた欄は、別の欄と区別できないので触らない
    a.set(u"資料わ後で送ります");
    st.sync();
    press(*p);
    go(&b);
    a.set(u"資料わ後で送ります。了解です");
    go(&a);
    n.answer(3, "資料は後で送ります");
    pump(700);
    eq("changed after leaving", a.text, u"資料わ後で送ります。了解です");

    // 段落の数が変わる返事、絵文字、埋め込まれた物
    auto round = [&](const char* name, const u16& from, const char* reply, const u16& to) {
        a.set(from);
        go(&a);
        const size_t k = n.sent.size();
        press(*p);
        if (n.sent.size() != k + 1) { ok(name, false); return; }
        n.answer(k, reply);
        pump(1300);
        eq(name, a.text, to);
        size_t end = a.text.size();   // カーソルのすぐ前が改行のときは、その前の行の終わりに残る (改行だけの置き換えはできない)
        while (end > 0 && a.text[end - 1] == u'\n') end--;
        ok(name, a.a == end && a.broken == 0 && !a.comp);
    };
    round("paragraph added", u"一つ目です二つ目です", "一つ目です。\n二つ目です。", u"一つ目です。\n二つ目です。");
    round("trailing newline", u"ありがとうございまs\n", "ありがとうございます", u"ありがとうございます\n");
    round("emoji", u"いいね👍でs", "いいね👎です", u"いいね👎です");
    round("mention kept", u"￼さん、確認おねがいしまs", "￼さん、確認お願いします", u"￼さん、確認お願いします");
    a.set(u"￼さん、確認おねがいしまs");
    go(&a);
    press(*p);
    n.answer(n.sent.size() - 1, "さん、確認お願いします");
    pump(600);
    eq("mention not lost", a.text, u"￼さん、確認おねがいしまs");
    ok("mention said", n.last() == 9019);

    // 送信して空になった欄で押しても、元の文を入れない
    round("send", u"おくりまs", "おくります", u"おくります");
    a.set(u"");
    st.sync();
    press(*p);
    ok("empty after send", a.text.empty() && n.last() == 9005);
    d.dm->Pop(TF_POPF_ALL);
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoadLibraryW(L"msftedit.dll");
    g_top = CreateWindowExW(0, L"STATIC", L"polish test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 400, 300, nullptr, nullptr, nullptr, nullptr);
    g_child = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE, 210, 0, 100, 100, g_top, nullptr, nullptr, nullptr);
    pump(100);
    const std::string only = argc > 1 ? argv[1] : "";
    if (only.empty() || only == "edit") { test_edit(L"EDIT"); test_edit(MSFTEDIT_CLASS); }
    if (only != "edit") {
        if (FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_tm))) || FAILED(g_tm->Activate(&g_cid))) ok("thread manager", false);
        else {
            if (only.empty() || only == "plain") test_plain();
            if (only.empty() || only == "chromium") test_chromium();
        }
    }
    if (g_bad) printf("polish_field_test: %d of %d failed\n", g_bad, g_all);
    else printf("polish_field_test: all ok (%d)\n", g_all);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_bad ? 1 : 0);   // 静的な ComPtr を COM の後に放さない
}
