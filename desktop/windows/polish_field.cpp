#include "polish_field.h"

#include <inputscope.h>
#include <richedit.h>

#include <algorithm>
#include <cstdio>
#include <functional>

#ifdef POLISH_DEBUG
#define DBG(...) (printf("   dbg " __VA_ARGS__), printf("\n"), fflush(stdout))
#else
#define DBG(...) ((void)0)
#endif

namespace shunti {
namespace win {

using Microsoft::WRL::ComPtr;

namespace {

const wchar_t* W(const u16& s) { return reinterpret_cast<const wchar_t*>(s.c_str()); }

class Session : public ITfEditSession {
public:
    explicit Session(std::function<void(TfEditCookie)> f) : f_(std::move(f)) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_ITfEditSession)) return E_NOINTERFACE;
        *ppv = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG n = InterlockedDecrement(&refs_);
        if (!n) delete this;
        return ULONG(n);
    }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override { f_(ec); return S_OK; }

private:
    LONG refs_ = 1;
    std::function<void(TfEditCookie)> f_;
};

// その場で行う編集の枠 (後回しになるなら行わない)
bool run(ITfContext* ctx, TfClientId cid, DWORD mode, std::function<void(TfEditCookie)> f) {
    if (!ctx || cid == TF_CLIENTID_NULL) return false;
    auto* s = new Session(std::move(f));
    HRESULT hr = E_FAIL;
    const HRESULT r = ctx->RequestEditSession(cid, s, TF_ES_SYNC | mode, &hr);
    if (FAILED(r) || FAILED(hr)) DBG("session %08lx %08lx mode %lx", r, hr, mode);
    s->Release();
    return SUCCEEDED(r) && SUCCEEDED(hr);
}

// 範囲の字を全部読む (max を超えたら false)
bool range_text(TfEditCookie ec, ITfRange* range, size_t max, u16& out) {
    out.clear();
    ComPtr<ITfRange> r;
    if (!range || FAILED(range->Clone(&r))) return false;
    std::vector<WCHAR> buf(8192);
    for (;;) {
        ULONG got = 0;
        if (FAILED(r->GetText(ec, TF_TF_MOVESTART, buf.data(), ULONG(buf.size()), &got))) return false;
        if (got == 0) return true;
        out.append(reinterpret_cast<const char16_t*>(buf.data()), got);
        if (out.size() > max) return false;
    }
}

// 欄の [start, start + len) の範囲。中身が want と違えば null
ComPtr<ITfRange> range_at(TfEditCookie ec, ITfContext* ctx, size_t start, size_t len, const u16& want) {
    ComPtr<ITfRange> r;
    LONG moved = 0;
    if (FAILED(ctx->GetStart(ec, &r)) || !r) return nullptr;
    if (FAILED(r->ShiftEnd(ec, LONG(start + len), &moved, nullptr)) || moved != LONG(start + len)) return nullptr;
    if (start && (FAILED(r->ShiftStart(ec, LONG(start), &moved, nullptr)) || moved != LONG(start))) return nullptr;
    u16 got;
    if (!range_text(ec, r.Get(), len + 1, got) || got != want) return nullptr;
    return r;
}

bool set_selection(TfEditCookie ec, ITfContext* ctx, ITfRange* r) {
    TF_SELECTION s = {};
    s.range = r;
    s.style.ase = TF_AE_NONE;
    s.style.fInterimChar = FALSE;
    return SUCCEEDED(ctx->SetSelection(ec, 1, &s));
}

// 欄の選択 (頭の位置と長さ)
bool selection(TfEditCookie ec, ITfContext* ctx, size_t& at, size_t& len) {
    TF_SELECTION s = {};
    ULONG n = 0;
    if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &s, &n)) || n != 1 || !s.range) return false;
    ComPtr<ITfRange> r, head;
    r.Attach(s.range);
    u16 a, b;
    if (FAILED(ctx->GetStart(ec, &head)) || !head || FAILED(head->ShiftEndToRange(ec, r.Get(), TF_ANCHOR_START)) ||
        !range_text(ec, head.Get(), POLISH_FIELD_MAX, a) || !range_text(ec, r.Get(), POLISH_FIELD_MAX, b)) return false;
    at = a.size();
    len = b.size();
    return true;
}

std::wstring page_url(TfEditCookie ec, ITfContext* ctx) {
    static const GUID PROP_URL = {0xd5138268, 0xa1bf, 0x4308, {0xbc, 0xbf, 0x2e, 0x73, 0x93, 0x98, 0xe2, 0x34}};   // GUID_PROP_URL
    ComPtr<ITfReadOnlyProperty> prop;
    TF_SELECTION s = {};
    ULONG n = 0;
    if (FAILED(ctx->GetAppProperty(PROP_URL, &prop)) || !prop) return L"";
    if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &s, &n)) || n != 1 || !s.range) return L"";
    ComPtr<ITfRange> r;
    r.Attach(s.range);
    VARIANT v;
    VariantInit(&v);
    std::wstring out;
    if (SUCCEEDED(prop->GetValue(ec, r.Get(), &v)) && v.vt == VT_BSTR && v.bstrVal) out.assign(v.bstrVal, SysStringLen(v.bstrVal));
    VariantClear(&v);
    return out;
}

// ---- Win32 の Edit・RichEdit

enum class EditKind { None, Edit, Rich };
EditKind edit_kind(HWND h) {
    wchar_t c[128] = L"";
    if (!h || GetWindowThreadProcessId(h, nullptr) != GetCurrentThreadId() || !GetClassNameW(h, c, 128)) return EditKind::None;
    std::wstring s(c);
    for (auto& ch : s) if (ch >= L'A' && ch <= L'Z') ch = wchar_t(ch + 32);
    if (s.find(L"richedit") != std::wstring::npos) return EditKind::Rich;   // RichEdit20W・RICHEDIT50W・RichEditD2DPT・WindowsForms10.RichEdit…
    if (s == L"edit" || s == L"tedit" || s == L"tmemo" || s.find(L"windowsforms10.edit.") == 0) return EditKind::Edit;
    return EditKind::None;
}

bool edit_read(HWND h, EditKind k, PolishText& out, bool& too_long) {
    too_long = false;
    if (k == EditKind::Rich) {   // RichEdit の位置は改行を 1 字に数える
        GETTEXTLENGTHEX gl = {GTL_NUMCHARS | GTL_PRECISE, 1200};
        const LRESULT n = SendMessageW(h, EM_GETTEXTLENGTHEX, WPARAM(&gl), 0);
        if (n < 0) return false;
        if (size_t(n) > POLISH_FIELD_MAX) { too_long = true; return false; }
        out.text.assign(size_t(n) + 1, u'\0');
        GETTEXTEX gt = {};
        gt.cb = DWORD(out.text.size() * 2);
        gt.flags = GT_DEFAULT;
        gt.codepage = 1200;
        const LRESULT got = SendMessageW(h, EM_GETTEXTEX, WPARAM(&gt), LPARAM(out.text.data()));
        out.text.resize(got > 0 ? size_t(got) : 0);
        CHARRANGE cr = {};
        SendMessageW(h, EM_EXGETSEL, 0, LPARAM(&cr));
        out.sel = size_t(std::max<LONG>(cr.cpMin, 0));
        out.sel_len = cr.cpMax > cr.cpMin ? size_t(cr.cpMax - cr.cpMin) : 0;
        out.newline = u"\r";
    } else {
        const LRESULT n = SendMessageW(h, WM_GETTEXTLENGTH, 0, 0);
        if (n < 0) return false;
        if (size_t(n) > POLISH_FIELD_MAX) { too_long = true; return false; }
        out.text.assign(size_t(n) + 1, u'\0');
        const LRESULT got = SendMessageW(h, WM_GETTEXT, WPARAM(out.text.size()), LPARAM(out.text.data()));
        out.text.resize(got > 0 ? size_t(got) : 0);
        DWORD a = 0, b = 0;
        SendMessageW(h, EM_GETSEL, WPARAM(&a), LPARAM(&b));
        out.sel = a;
        out.sel_len = b > a ? b - a : 0;
        out.newline = u"\r\n";
    }
    if (out.sel > out.text.size()) out.sel = out.text.size();
    if (out.sel_len > out.text.size() - out.sel) out.sel_len = out.text.size() - out.sel;
    return true;
}

void edit_select(HWND h, EditKind k, size_t a, size_t b) {
    if (k == EditKind::Rich) {
        CHARRANGE cr = {LONG(a), LONG(b)};
        SendMessageW(h, EM_EXSETSEL, 0, LPARAM(&cr));
    } else {
        SendMessageW(h, EM_SETSEL, WPARAM(a), LPARAM(b));
    }
}

bool edit_write(HWND h, EditKind k, const u16& before, const std::vector<polish::Edit>& edits) {
    PolishText now;
    bool big = false;
    if (!edit_read(h, k, now, big) || now.text != before) return false;
    size_t a = now.sel, b = now.sel + now.sel_len;
    SendMessageW(h, WM_SETREDRAW, FALSE, 0);
    for (auto& e : edits) {
        edit_select(h, k, e.start, e.start + e.len);
        SendMessageW(h, EM_REPLACESEL, TRUE, LPARAM(W(e.text)));   // TRUE = アプリの「元に戻す」にも入れる
        a = polish::map_caret(a, e);
        b = polish::map_caret(b, e);
    }
    edit_select(h, k, a, b);
    SendMessageW(h, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(h, nullptr, TRUE);
    return true;
}

}  // namespace

PolishField polish_current_field(ITfContext* ctx) {
    PolishField f;
    const HWND focus = GetFocus();
    if (edit_kind(focus) != EditKind::None) f.edit = focus;
    HWND h = focus;
    if (!f.edit) {
        f.ctx = ctx;
        ComPtr<ITfContextView> view;
        HWND vh = nullptr;
        if (ctx && SUCCEEDED(ctx->GetActiveView(&view)) && view && SUCCEEDED(view->GetWnd(&vh)) && vh) h = vh;
        TF_STATUS st = {};
        f.shared = !ctx || FAILED(ctx->GetStatus(&st)) || (st.dwStaticFlags & TF_SS_TRANSITORY) != 0;
    }
    f.root = h ? GetAncestor(h, GA_ROOT) : nullptr;
    return f;
}

PolishRead polish_read(PolishField& f, TfClientId cid, PolishText& out) {
    out = PolishText();
    if (f.edit) {
        const EditKind k = IsWindow(f.edit) ? edit_kind(f.edit) : EditKind::None;
        if (k == EditKind::None) return PolishRead::Unavailable;
        const LONG style = GetWindowLongW(f.edit, GWL_STYLE);
        if (style & (ES_READONLY | ES_PASSWORD)) return PolishRead::ReadOnly;
        bool big = false;
        if (edit_read(f.edit, k, out, big)) return PolishRead::Ok;
        return big ? PolishRead::TooLong : PolishRead::Unavailable;
    }
    if (!f.ctx) return PolishRead::Unavailable;
    TF_STATUS st = {};
    if (SUCCEEDED(f.ctx->GetStatus(&st)) && (st.dwDynamicFlags & TF_SD_READONLY)) return PolishRead::ReadOnly;
    PolishRead res = PolishRead::Unavailable;
    ITfContext* ctx = f.ctx.Get();
    const bool ran = run(ctx, cid, TF_ES_READ, [&](TfEditCookie ec) {
        ComPtr<ITfRange> all, end;
        if (FAILED(ctx->GetStart(ec, &all)) || FAILED(ctx->GetEnd(ec, &end)) || !all || !end ||
            FAILED(all->ShiftEndToRange(ec, end.Get(), TF_ANCHOR_END))) return;
        if (!range_text(ec, all.Get(), POLISH_FIELD_MAX, out.text)) {
            if (out.text.size() > POLISH_FIELD_MAX) res = PolishRead::TooLong;
            return;
        }
        if (!selection(ec, ctx, out.sel, out.sel_len)) return;
        if (out.sel > out.text.size() || out.sel_len > out.text.size() - out.sel) return;
        f.url = page_url(ec, ctx);
        out.newline = f.shared ? u"\n" : u"\r";
        res = PolishRead::Ok;
    });
    return ran ? res : PolishRead::Unavailable;
}

bool polish_same_field(const PolishField& a, const PolishField& b) {
    if (a.edit || b.edit) return a.edit == b.edit;
    if (!a.ctx || !b.ctx || a.shared != b.shared) return false;
    if (!a.shared && a.ctx == b.ctx) return true;
    // 使い回しの欄と、フォーカスが戻ると ITfContext を作り直すアプリ (Firefox)
    return a.root == b.root && a.url == b.url;
}

bool polish_write(const PolishField& f, TfClientId cid, const u16& before, const std::vector<polish::Edit>& edits) {
    if (f.edit) {
        const EditKind k = IsWindow(f.edit) ? edit_kind(f.edit) : EditKind::None;
        return k != EditKind::None && edit_write(f.edit, k, before, edits);
    }
    if (!f.ctx || f.shared) return false;
    size_t done = 0;
    ITfContext* ctx = f.ctx.Get();
    run(ctx, cid, TF_ES_READWRITE, [&](TfEditCookie ec) {
        size_t a = 0, len = 0;
        const bool have_sel = selection(ec, ctx, a, len);
        size_t b = a + len;
        u16 doc = before;
        for (auto& e : edits) {
            ComPtr<ITfRange> r = range_at(ec, ctx, e.start, e.len, doc.substr(e.start, e.len));
            if (!r || FAILED(r->SetText(ec, 0, W(e.text), LONG(e.text.size())))) break;
            doc = polish::apply_edit(doc, e);
            a = polish::map_caret(a, e);
            b = polish::map_caret(b, e);
            done++;
        }
        if (!done || !have_sel) return;
        size_t na = 0, nl = 0;
        if (selection(ec, ctx, na, nl) && na == a && nl == b - a) return;   // アプリが正しい所に残した
        if (b <= doc.size())
            if (ComPtr<ITfRange> r = range_at(ec, ctx, a, b - a, doc.substr(a, b - a))) set_selection(ec, ctx, r.Get());
    });
    return done > 0;
}

// Chromium は、カーソルより後ろの字の SetText を正しく扱わない (カーソルの前だけを消して入れる)。
// 先に元の字の上で変換を始め (Chromium がその範囲を変換中の文字にする)、次の枠で中身を入れ替えて確定すると、どこでも直せる。
// 1 つの枠で両方を行うと「新しい字の入力」と見なされて同じ問題が出るので、必ず 2 つに分ける
bool polish_write_shared(const PolishField& f, TfClientId cid, ITfCompositionSink* sink, TfGuidAtom attr, const u16& before, const polish::Edit& e) {
    if (!f.ctx || e.len == 0 || e.text.empty() || e.start + e.len > before.size()) return false;
    ITfContext* ctx = f.ctx.Get();
    const u16 want = before.substr(e.start, e.len);
    ComPtr<ITfComposition> comp;
    run(ctx, cid, TF_ES_READWRITE, [&](TfEditCookie ec) {
        ComPtr<ITfContextComposition> cc;
        ComPtr<ITfRange> r = range_at(ec, ctx, e.start, e.len, want);
        if (!r || FAILED(ctx->QueryInterface(IID_PPV_ARGS(&cc)))) { DBG("range %p", r.Get()); return; }
        const HRESULT hrs = cc->StartComposition(ec, r.Get(), sink, &comp);
        DBG("start %08lx %p", hrs, comp.Get());
        if (FAILED(hrs) || !comp) { comp.Reset(); return; }
        ComPtr<ITfProperty> prop;
        if (attr != TF_INVALID_GUIDATOM && SUCCEEDED(ctx->GetProperty(GUID_PROP_ATTRIBUTE, &prop))) {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = LONG(attr);
            prop->SetValue(ec, r.Get(), &v);
        }
    });
    DBG("comp %p", comp.Get());
    if (!comp) return false;
    bool ok = false;
    auto finish = [&](bool write) {
        return run(ctx, cid, TF_ES_READWRITE, [&](TfEditCookie ec) {
            ComPtr<ITfRange> r;
            if (SUCCEEDED(comp->GetRange(&r)) && r) {
                u16 got;
                if (write && range_text(ec, r.Get(), want.size() + 1, got) && got == want) {
                    const HRESULT hrs = r->SetText(ec, 0, W(e.text), LONG(e.text.size()));
                    DBG("set %08lx", hrs);
                    ok = SUCCEEDED(hrs);
                } else DBG("got %d want %d", int(got.size()), int(want.size()));
                ComPtr<ITfProperty> prop;
                if (SUCCEEDED(ctx->GetProperty(GUID_PROP_ATTRIBUTE, &prop))) prop->Clear(ec, r.Get());
                if (ok) {
                    r->Collapse(ec, TF_ANCHOR_END);
                    set_selection(ec, ctx, r.Get());
                }
            }
            comp->EndComposition(ec);
        });
    };
    if (!finish(true)) finish(false);   // 書けなくても、始めた変換は終わらせる
    return ok;
}

}  // namespace win
}  // namespace shunti
