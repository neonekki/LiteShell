// Screen readers: an MSAA object for the drawn controls; UI Automation reads it through its MSAA bridge.
#include "ui.h"

struct Access : IAccessible {
  LONG refs = 1;
  struct Item {
    std::wstring name, value;
    long role;
    int checked, expanded;
    bool selected, disabled;
    D2D1_RECT_F r;  // panel DIPs
    bool visible;
  };
  static bool Find(LONG child, Focus& out) {  // 1..hots, then the rows of each list
    if (child < 1) return false;
    int i = child - 1;
    if (i < int(g.hots.size())) return out = {nullptr, i}, true;
    i -= int(g.hots.size());
    for (auto* l : g.lists) {
      if (i < int(l->rows.size())) return out = {l, i}, true;
      i -= int(l->rows.size());
    }
    return false;
  }
  static bool Get(LONG child, Item& out) {
    Focus f;
    if (!Find(child, f)) return false;
    Element const& e = *::Get(f);
    const auto r = RectOf(f);
    const bool seen = f.list ? Live(*f.list) && r.bottom > f.list->view.top && r.top < f.list->view.bottom : Live(g.hots[f.i]);
    const bool sel = f.list && f.list->sel == f.i;
    out = {e.name, e.value, e.role, e.checked, e.expanded, sel, e.disabled, r, g.shown && seen};
    return true;
  }
  static LONG Count() {
    size_t n = g.hots.size();
    for (auto* l : g.lists) n += l->rows.size();
    return LONG(n);
  }
  static bool Self(VARIANT const& v) { return v.vt == VT_I4 && v.lVal == CHILDID_SELF; }

  // IUnknown, IDispatch
  HRESULT __stdcall QueryInterface(REFIID id, void** out) override {
    if (id == IID_IUnknown || id == IID_IDispatch || id == IID_IAccessible) return AddRef(), *out = this, S_OK;
    return *out = nullptr, E_NOINTERFACE;
  }
  ULONG __stdcall AddRef() override { return InterlockedIncrement(&refs); }
  ULONG __stdcall Release() override {
    const LONG n = InterlockedDecrement(&refs);
    if (!n) delete this;
    return n;
  }
  HRESULT __stdcall GetTypeInfoCount(UINT* n) override { return *n = 0, S_OK; }
  HRESULT __stdcall GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
  HRESULT __stdcall GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
  HRESULT __stdcall Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

  // IAccessible
  HRESULT __stdcall get_accParent(IDispatch** out) override {
    return AccessibleObjectFromWindow(g.hwnd, DWORD(OBJID_WINDOW), IID_IDispatch, reinterpret_cast<void**>(out));
  }
  HRESULT __stdcall get_accChildCount(long* n) override { return *n = Count(), S_OK; }
  HRESULT __stdcall get_accChild(VARIANT, IDispatch** out) override { return *out = nullptr, S_FALSE; }  // simple elements
  HRESULT __stdcall get_accName(VARIANT v, BSTR* out) override {
    Item it;
    *out = SysAllocString(Self(v) ? L"Start" : Get(v.lVal, it) ? it.name.c_str() : L"");
    return S_OK;
  }
  HRESULT __stdcall get_accValue(VARIANT v, BSTR* out) override {
    Item it;
    *out = nullptr;
    if (!Self(v) && Get(v.lVal, it) && !it.value.empty()) *out = SysAllocString(it.value.c_str());
    return *out ? S_OK : S_FALSE;
  }
  HRESULT __stdcall get_accDescription(VARIANT v, BSTR* out) override { return get_accValue(v, out); }
  HRESULT __stdcall get_accRole(VARIANT v, VARIANT* out) override {
    Item it;
    out->vt = VT_I4;
    out->lVal = Self(v) ? ROLE_SYSTEM_MENUPOPUP : Get(v.lVal, it) ? it.role : ROLE_SYSTEM_CLIENT;
    return S_OK;
  }
  HRESULT __stdcall get_accState(VARIANT v, VARIANT* out) override {
    Item it;
    out->vt = VT_I4;
    out->lVal = 0;
    if (Self(v)) return S_OK;
    if (!Get(v.lVal, it)) return E_INVALIDARG;
    out->lVal = (it.disabled ? STATE_SYSTEM_UNAVAILABLE : STATE_SYSTEM_FOCUSABLE) | (it.visible ? 0 : STATE_SYSTEM_INVISIBLE) |
                (it.checked == 1 ? STATE_SYSTEM_CHECKED : 0) | (it.selected ? STATE_SYSTEM_SELECTED : 0) |
                (it.expanded == 1 ? STATE_SYSTEM_EXPANDED : it.expanded == 0 ? STATE_SYSTEM_COLLAPSED : 0);
    VARIANT focus;
    if (SUCCEEDED(get_accFocus(&focus)) && focus.vt == VT_I4 && focus.lVal == v.lVal) out->lVal |= STATE_SYSTEM_FOCUSED;
    return S_OK;
  }
  HRESULT __stdcall get_accHelp(VARIANT, BSTR* out) override { return *out = nullptr, S_FALSE; }
  HRESULT __stdcall get_accHelpTopic(BSTR* out, VARIANT, long*) override { return *out = nullptr, S_FALSE; }
  HRESULT __stdcall get_accKeyboardShortcut(VARIANT, BSTR* out) override { return *out = nullptr, S_FALSE; }
  HRESULT __stdcall get_accFocus(VARIANT* out) override {
    out->vt = VT_I4;
    Focus f = g.ring || g.menu.v ? g.over : Focus{};
    if (!f && !g.menu.v)  // else what Enter would run
      for (auto* l : g.lists)
        if (Live(*l) && l->sel >= 0) f = {l, l->sel};
    out->lVal = f ? AccessChild(f) : CHILDID_SELF;
    return S_OK;
  }
  HRESULT __stdcall get_accSelection(VARIANT* out) override { return out->vt = VT_EMPTY, S_FALSE; }
  HRESULT __stdcall get_accDefaultAction(VARIANT v, BSTR* out) override {
    *out = Self(v) ? nullptr : SysAllocString(L"Press");
    return *out ? S_OK : S_FALSE;
  }
  HRESULT __stdcall accSelect(long, VARIANT) override { return E_NOTIMPL; }
  HRESULT __stdcall accLocation(long* x, long* y, long* w, long* h, VARIANT v) override {
    RECT win;
    GetWindowRect(g.hwnd, &win);
    Item it;
    D2D1_RECT_F r{0, 0, W, H};
    if (!Self(v)) {
      if (!Get(v.lVal, it)) return E_INVALIDARG;
      r = it.r;
    }
    *x = win.left + Room() + std::lround(r.left * g.scale);
    *y = win.top + Room() + std::lround(r.top * g.scale);
    *w = std::lround((r.right - r.left) * g.scale);
    *h = std::lround((r.bottom - r.top) * g.scale);
    return S_OK;
  }
  // UI Automation walks the children this way; hidden pages and closed popups are skipped.
  HRESULT __stdcall accNavigate(long dir, VARIANT from, VARIANT* out) override {
    out->vt = VT_EMPTY;
    const LONG n = Count();
    LONG c, step;
    if (Self(from) && dir == NAVDIR_FIRSTCHILD) c = 1, step = 1;
    else if (Self(from) && dir == NAVDIR_LASTCHILD) c = n, step = -1;
    else if (!Self(from) && (dir == NAVDIR_NEXT || dir == NAVDIR_DOWN || dir == NAVDIR_RIGHT)) c = from.lVal + 1, step = 1;
    else if (!Self(from) && (dir == NAVDIR_PREVIOUS || dir == NAVDIR_UP || dir == NAVDIR_LEFT)) c = from.lVal - 1, step = -1;
    else return E_NOTIMPL;
    Item it;
    for (; c >= 1 && c <= n; c += step)
      if (Get(c, it) && it.visible) return out->vt = VT_I4, out->lVal = c, S_OK;
    return S_FALSE;
  }
  HRESULT __stdcall accHitTest(long x, long y, VARIANT* out) override {
    RECT win;
    GetWindowRect(g.hwnd, &win);
    const float px = (x - win.left - Room()) / g.scale, py = (y - win.top - Room()) / g.scale;
    out->vt = VT_I4;
    out->lVal = CHILDID_SELF;
    Item it;
    for (LONG c = Count(); c >= 1; --c)
      if (Get(c, it) && it.visible && In(it.r, px, py)) return out->lVal = c, S_OK;
    return S_OK;
  }
  HRESULT __stdcall accDoDefaultAction(VARIANT v) override {
    Item it;
    if (Self(v) || !Get(v.lVal, it) || !it.visible) return E_INVALIDARG;
    Focus f;
    Find(v.lVal, f);
    if (auto act = ::Get(f)->act) OnUi([act, r = it.r] { g.anchor = r, act(); });
    return S_OK;
  }
  HRESULT __stdcall put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
  HRESULT __stdcall put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }
};

LONG AccessChild(Focus f) {
  size_t child = size_t(f.i) + 1;
  if (!f.list) return LONG(child);
  child += g.hots.size();
  for (auto* l : g.lists) {
    if (l == f.list) break;
    child += l->rows.size();
  }
  return LONG(child);
}

LRESULT AccessObject(WPARAM wp) {
  auto* access = new Access;
  const LRESULT r = LresultFromObject(IID_IAccessible, wp, access);
  access->Release();
  return r;
}
