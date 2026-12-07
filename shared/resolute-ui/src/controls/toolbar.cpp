#include <resolute/controls/toolbar.h>
#include <resolute/controls/popupmenu.h>
#include <resolute/typography.h>
#include <windowsx.h>  // GET_X_LPARAM, GET_Y_LPARAM
#include <cmath>
#include <algorithm>

namespace rui {

namespace {

int TooltipPadX(int dpi) { return Dpi::Scale(8, dpi); }
int TooltipPadY(int dpi) { return Dpi::Scale(4, dpi); }

HFONT CreateTooltipFont(int dpi) {
    const float basePx = kTypeSizes[static_cast<int>(TypeStyle::Caption)];
    const int heightPx = -static_cast<int>(std::lround(Dpi::ScaleF(basePx, dpi)));
    return CreateFontW(
        heightPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

LRESULT CALLBACK ToolbarTooltipProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int dpi = static_cast<int>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (dpi <= 0) dpi = 96;
            const auto& c = Theme::Colors();
            HBRUSH bgBr = CreateSolidBrush(c.surfaceHigh);
            FillRect(hdc, &rc, bgBr);
            DeleteObject(bgBr);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, c.text);
            HFONT tipFont = CreateTooltipFont(dpi);
            HGDIOBJ oldFont = SelectObject(hdc, tipFont ? tipFont : GetStockObject(DEFAULT_GUI_FONT));
            wchar_t text[128] = {};
            GetWindowTextW(hwnd, text, static_cast<int>(_countof(text)));
            RECT textRc = rc;
            InflateRect(&textRc, -TooltipPadX(dpi), -TooltipPadY(dpi));
            DrawTextW(hdc, text, -1, &textRc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            SelectObject(hdc, oldFont);
            if (tipFont) DeleteObject(tipFont);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

Toolbar::OverflowMenuTestHooks* Toolbar::s_overflowMenuHooks = nullptr;
Toolbar::ModalChoiceFn          Toolbar::s_modalChoiceHook   = nullptr;
bool                            Toolbar::s_failNextBrushCreate = false;

void Toolbar::SetFailNextBrushCreateForTest(bool fail) {
    s_failNextBrushCreate = fail;
}

void Toolbar::SetOverflowMenuTestHooks(OverflowMenuTestHooks* hooks) {
    s_overflowMenuHooks = hooks;
}

void Toolbar::SetModalChoiceHookForTest(ModalChoiceFn fn) {
    s_modalChoiceHook = fn;
}

Toolbar::~Toolbar() {
    if (m_windowAlive) {
        *m_windowAlive = false;
        m_windowAlive.reset();
    }
    AnimationManager::Instance().CancelOwner(this);
    DestroyTooltipWindow();
    if (m_hwnd) {
        HWND h = m_hwnd;
        m_hwnd = nullptr;
        if (m_tooltipTimer) {
            KillTimer(h, m_tooltipTimer);
            m_tooltipTimer = 0;
        }
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        if (IsWindow(h)) {
            DestroyWindow(h);
        }
    }
    ReleaseDeviceResources();
    m_hwndRt.Reset();
    m_rt.Reset();
}

// ── Accessors ───────────────────────────────────────────────
int  Toolbar::ScaledHeight() const { return Dpi::Scale(BASE_HEIGHT, m_dpi); }
HWND Toolbar::Handle() const { return m_hwnd; }
int  Toolbar::ItemWidth(int idx) const {
    // In compact mode, labeled buttons shrink to icon-only width
    if (m_compact && kItems[idx].label && kItems[idx].label[0]
        && kItems[idx].kind != ItemKind::Separator) {
        return Dpi::Scale(36, m_dpi);
    }
    return Dpi::Scale(kItems[idx].baseWidth, m_dpi);
}
int  Toolbar::Pad() const { return Dpi::Scale(4, m_dpi); }
int  Toolbar::Margin() const { return Dpi::Scale(8, m_dpi); }
int  Toolbar::Height() const { return Dpi::Scale(BASE_HEIGHT, m_dpi); }
int  Toolbar::IconSize() const { return Dpi::Scale(BASE_ICON_SIZE, m_dpi); }

const char* Toolbar::CurrentThemeIcon() const {
    switch (Theme::GetMode()) {
    case Theme::Mode::Light:  return "theme-light";
    case Theme::Mode::Dark:   return "theme-dark";
    case Theme::Mode::System: return "theme-system";
    }
    return "theme-dark";
}

// ── Create ──────────────────────────────────────────────────
void Toolbar::Create(HWND parent, HINSTANCE hInst, int id) {
    if (m_hwnd && IsWindow(m_hwnd)) {
        // Route replacement through WM_NCDESTROY teardown.
        DestroyWindow(m_hwnd);
    } else if (m_windowAlive) {
        *m_windowAlive = false;
    }
    m_windowAlive = std::make_shared<bool>(true);
    m_parent = parent;

    for (int i = 0; i < kItemCount; i++) {
        m_hoverAlpha[i] = 0.0f;
        m_pressScale[i] = 1.0f;
    }

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = ToolbarProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"ResoluteToolbar";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0, L"ResoluteToolbar", nullptr,
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP,
        0, 0, 800, BASE_HEIGHT,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        hInst, this
    );

    m_dpi = Dpi::Get(m_hwnd);
    CreateRenderTarget();
    RebuildIconCache();

}

void Toolbar::Resize(int x, int y, int w, int h) {
    MoveWindow(m_hwnd, x, y, w, h, TRUE);
    if (m_hwndRt) m_hwndRt->Resize(D2D1::SizeU(w, h));
}

void Toolbar::Repaint() { InvalidateRect(m_hwnd, nullptr, FALSE); }

void Toolbar::UpdateDpi(int dpi) {
    m_dpi = dpi;
    m_cachedIconSize = 0;
    Repaint();
}

// ── D2D Setup ───────────────────────────────────────────────
void Toolbar::CreateRenderTarget() {
    m_hwndRt = RenderContext::CreateHwndTarget(m_hwnd);
    m_rt     = m_hwndRt;
    m_cachedIconSize = 0;
}

void Toolbar::RebuildIconCache() {
    if (!m_rt) return;
    int sz = IconSize();
    uint32_t color = Theme::ControlIconColor();
    uint32_t accentColor = Theme::SelectedIconColor();
    uint64_t paletteGen = Theme::PaletteGeneration();

    bool needsRebuild = (sz != m_cachedIconSize) ||
                        (color != m_cachedIconColor) ||
                        (accentColor != m_cachedAccentColor) ||
                        (paletteGen != m_cachedPaletteGen);
    if (!needsRebuild) return;

    for (int i = 0; i < kItemCount; i++) {
        // Skip separators — no icons
        if (kItems[i].kind != ItemKind::Button &&
            kItems[i].kind != ItemKind::Dropdown) continue;

        const char* name = kItems[i].iconName;
        // For theme button, use current theme icon
        if (kItems[i].id == IDC_TB_THEME)
            name = CurrentThemeIcon();

        m_iconBitmaps[i].Reset();
        auto* rgba = LucideIcons::Render(LucideIcons::Resolve(name), sz, color);
        if (rgba) {
            m_iconBitmaps[i] = RenderContext::CreateBitmapFromRGBA(
                m_rt.Get(), rgba, sz, sz);
            LucideIcons::Free(rgba);
        }

        m_accentIconBitmaps[i].Reset();
        rgba = LucideIcons::Render(LucideIcons::Resolve(name), sz, accentColor);
        if (rgba) {
            m_accentIconBitmaps[i] = RenderContext::CreateBitmapFromRGBA(
                m_rt.Get(), rgba, sz, sz);
            LucideIcons::Free(rgba);
        }
    }
    m_cachedIconSize = sz;
    m_cachedIconColor = color;
    m_cachedAccentColor = accentColor;
    m_cachedPaletteGen = paletteGen;
}

// ── Layout ──────────────────────────────────────────────────
D2D1_RECT_F Toolbar::ItemRect(int idx, float totalWidth) const {
    float pad    = static_cast<float>(Pad());
    float margin = static_cast<float>(Margin());
    float h      = static_cast<float>(Height());
    float x      = margin;
    float rightX = totalWidth - margin;

    float rightBtns[kItemCount];
    for (int i = kItemCount - 1; i >= 0; i--) {
        if (kItems[i].rightAlign) {
            rightX -= static_cast<float>(ItemWidth(i)) + pad;
            rightBtns[i] = rightX;
        } else {
            rightBtns[i] = -1;
        }
    }

    if (kItems[idx].rightAlign) {
        float bx = rightBtns[idx];
        return D2D1::RectF(bx, pad, bx + static_cast<float>(ItemWidth(idx)), h - pad);
    }

    for (int i = 0; i < idx; i++) {
        if (!kItems[i].rightAlign)
            x += static_cast<float>(ItemWidth(i)) + pad;
    }


    return D2D1::RectF(x, pad, x + static_cast<float>(ItemWidth(idx)), h - pad);
}

D2D1_RECT_F Toolbar::OverflowRect(float totalWidth) const {
    // Right after the last visible left-aligned item, or at the left margin
    // when even the first item overflows (D00 T02 §9 found that case hiding
    // every command with no button to reach them).
    float overW = Dpi::ScaleF(36.0f, m_dpi);
    float padF  = static_cast<float>(Pad());
    float left  = m_overflowStart > 0
        ? ItemRect(m_overflowStart - 1, totalWidth).right + padF
        : static_cast<float>(Margin());
    return D2D1::RectF(left, padF, left + overW, static_cast<float>(Height()) - padF);
}

HMENU Toolbar::BuildOverflowMenu() const {
    if (m_overflowStart < 0) return nullptr;
    HMENU menu = CreatePopupMenu();
    for (int i = m_overflowStart; i < kItemCount; i++) {
        if (kItems[i].rightAlign) continue;
        if (kItems[i].kind == ItemKind::Separator) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        const wchar_t* label = kItems[i].label && kItems[i].label[0]
            ? kItems[i].label : kItems[i].tooltip;
        if (kItems[i].kind == ItemKind::Dropdown && kItems[i].choices) {
            // A dropdown keeps its choices: its own id is not a command
            // anything handles (independent review of D00 T02 §9).
            HMENU sub = CreatePopupMenu();
            if (!sub) continue;
            for (int k = 0; k < kItems[i].choiceCount; k++)
                AppendMenuW(sub, MF_STRING, kItems[i].choices[k].id, kItems[i].choices[k].label);
            const BOOL attached = (s_overflowMenuHooks && s_overflowMenuHooks->failPopupAppend)
                ? FALSE
                : AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), label);
            if (!attached) {
                DestroyMenu(sub);
                if (s_overflowMenuHooks) ++s_overflowMenuHooks->submenuDestroyCount;
            }
            continue;
        }
        AppendMenuW(menu, MF_STRING, kItems[i].id, label);
    }
    return menu;
}

int Toolbar::HitTest(int mx, int my, float totalWidth) {
    for (int i = 0; i < kItemCount; i++) {
        // Separators are not clickable
        if (kItems[i].kind == ItemKind::Separator) continue;
        // Skip overflowed items
        if (m_overflowStart >= 0 && !kItems[i].rightAlign && i >= m_overflowStart)
            continue;
        auto r = ItemRect(i, totalWidth);
        if (mx >= r.left && mx <= r.right && my >= r.top && my <= r.bottom)
            return i;
    }
    // Check overflow button
    if (m_overflowStart >= 0) {
        D2D1_RECT_F overRc = OverflowRect(totalWidth);
        if (mx >= overRc.left && mx <= overRc.right &&
            my >= overRc.top && my <= overRc.bottom)
            return -2;  // special: overflow button
    }
    return -1;
}

// ── Animation Triggers ──────────────────────────────────────
void Toolbar::AnimateHover(int idx, bool entering) {
    auto& mgr = AnimationManager::Instance();
    if (m_hoverAnimId[idx]) mgr.Cancel(m_hoverAnimId[idx]);

    float from = m_hoverAlpha[idx];
    float to   = entering ? 1.0f : 0.0f;
    m_hoverAnimId[idx] = mgr.AnimateFor(this, 
        from, to, entering ? 150.0f : 250.0f,
        entering ? ease::OutQuart : ease::InQuad,
        [this, idx](float v, const Animation&) {
            m_hoverAlpha[idx] = v;
            Repaint();
        }
    );
}

void Toolbar::AnimateIndicator(int btnIdx, float totalWidth) {
    auto& mgr = AnimationManager::Instance();
    if (m_indicatorAnimId) mgr.Cancel(m_indicatorAnimId);

    auto targetRc = ItemRect(btnIdx, totalWidth);
    float targetX = targetRc.left;
    float targetW = targetRc.right - targetRc.left;
    float fromX = m_indicatorX;
    float fromW = m_indicatorW;

    m_indicatorAnimId = mgr.AnimateFor(this, 
        0.0f, 1.0f, 300.0f,
        ease::OutQuart,
        [this, fromX, fromW, targetX, targetW](float t, const Animation&) {
            m_indicatorX = fromX + (targetX - fromX) * t;
            m_indicatorW = fromW + (targetW - fromW) * t;
            Repaint();
        }
    );
}

void Toolbar::AnimateRefreshSpin() {
    auto& mgr = AnimationManager::Instance();
    if (m_refreshAnimId) mgr.Cancel(m_refreshAnimId);

    m_refreshAngle = 0.0f;
    m_refreshAnimId = mgr.AnimateFor(this, 
        0.0f, -360.0f, 600.0f,
        ease::InOutCubic,
        [this](float v, const Animation&) {
            m_refreshAngle = v;
            Repaint();
        }
    );
}

void Toolbar::ShowTooltip(int idx) {
    if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
        ShowWindow(m_tooltipHwnd, SW_HIDE);
    }
    m_activeTooltipText.clear();
    m_tooltipIdx = idx;
    if (m_tooltipTimer) {
        KillTimer(m_hwnd, m_tooltipTimer);
        m_tooltipTimer = 0;
    }
    ++m_tooltipEpoch;
    const UINT_PTR nextId = static_cast<UINT_PTR>(0xAA01u) + static_cast<UINT_PTR>(m_tooltipEpoch & 0xFFu);
    m_tooltipTimer = SetTimer(m_hwnd, nextId, 500, nullptr);
}

void Toolbar::HideTooltip() {
    if (m_tooltipTimer && m_hwnd) {
        KillTimer(m_hwnd, m_tooltipTimer);
        m_tooltipTimer = 0;
    }
    m_tooltipIdx = -1;
    m_tooltipAlpha = 0.0f;
    m_activeTooltipText.clear();
    if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
        ShowWindow(m_tooltipHwnd, SW_HIDE);
    }
}

void Toolbar::DestroyTooltipWindow() {
    if (m_tooltipTimer && m_hwnd) {
        KillTimer(m_hwnd, m_tooltipTimer);
        m_tooltipTimer = 0;
    }
    m_tooltipIdx = -1;
    m_activeTooltipText.clear();
    if (m_tooltipHwnd) {
        HWND th = m_tooltipHwnd;
        m_tooltipHwnd = nullptr;
        if (IsWindow(th)) DestroyWindow(th);
    }
}

bool Toolbar::IsTooltipVisible() const {
    return m_tooltipHwnd != nullptr && IsWindow(m_tooltipHwnd) && IsWindowVisible(m_tooltipHwnd) != FALSE;
}

void Toolbar::DisplayTooltipNow() {
    if (!m_hwnd || m_tooltipIdx < 0 || m_tooltipIdx >= kItemCount) return;
    const wchar_t* tip = kItems[m_tooltipIdx].tooltip;
    if (!tip || !tip[0]) return;

    if (!m_tooltipHwnd || !IsWindow(m_tooltipHwnd)) {
        static const bool tipRegistered = []() {
            WNDCLASSEXW wc{};
            wc.cbSize        = sizeof(wc);
            wc.lpfnWndProc   = ToolbarTooltipProc;
            wc.hInstance     = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"ResoluteToolbarTooltip";
            if (RegisterClassExW(&wc) != 0) return true;
            return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }();
        if (tipRegistered) {
            m_tooltipHwnd = CreateWindowExW(
                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                L"ResoluteToolbarTooltip", L"",
                WS_POPUP | WS_BORDER,
                0, 0, 1, 1,
                m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        }
    }
    if (!m_tooltipHwnd || !IsWindow(m_tooltipHwnd)) return;

    m_activeTooltipText = tip;
    SetWindowLongPtrW(m_tooltipHwnd, GWLP_USERDATA, static_cast<LONG_PTR>(m_dpi));
    SetWindowTextW(m_tooltipHwnd, tip);

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const D2D1_RECT_F itemRc = ItemRect(m_tooltipIdx, static_cast<float>(rc.right));
    POINT pt{static_cast<LONG>(itemRc.left), static_cast<LONG>(itemRc.bottom + static_cast<float>(Pad()))};
    ClientToScreen(m_hwnd, &pt);

    const int padX = TooltipPadX(m_dpi);
    const int padY = TooltipPadY(m_dpi);
    const int borderPx = 2;  // 1px WS_BORDER on each edge
    SIZE textSz{Dpi::Scale(80, m_dpi), Dpi::Scale(22, m_dpi)};
    if (HDC hdc = GetDC(m_tooltipHwnd)) {
        HFONT tipFont = CreateTooltipFont(m_dpi);
        HGDIOBJ oldFont = SelectObject(hdc, tipFont ? tipFont : GetStockObject(DEFAULT_GUI_FONT));
        SIZE measured{};
        if (GetTextExtentPoint32W(hdc, tip, static_cast<int>(wcslen(tip)), &measured)) {
            textSz.cx = measured.cx + 2 * padX + borderPx;
            textSz.cy = measured.cy + 2 * padY + borderPx;
        }
        SelectObject(hdc, oldFont);
        if (tipFont) DeleteObject(tipFont);
        ReleaseDC(m_tooltipHwnd, hdc);
    }

    SetWindowPos(m_tooltipHwnd, HWND_TOPMOST, pt.x, pt.y, textSz.cx, textSz.cy,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    // Only show the popup window when the toolbar and its top-level host are visible
    // (hidden headless test hosts must not flash visible desktop popups).
    HWND rootWnd = GetAncestor(m_hwnd, GA_ROOT);
    const bool hostVisible = IsWindowVisible(m_hwnd) && (!rootWnd || IsWindowVisible(rootWnd));
    if (hostVisible) {
        ShowWindow(m_tooltipHwnd, SW_SHOWNOACTIVATE);
        InvalidateRect(m_tooltipHwnd, nullptr, TRUE);
    } else {
        ShowWindow(m_tooltipHwnd, SW_HIDE);
    }
}

void Toolbar::ActivateItem(int idx) {
    if (!m_hwnd || idx < 0 || idx >= kItemCount) return;
    const auto& item = kItems[idx];
    if (item.kind == ItemKind::Separator) return;

    const auto alive = m_windowAlive;
    HWND hwnd = m_hwnd;
    HideTooltip();

    if (item.kind == ItemKind::Dropdown && item.choices && item.choiceCount > 0) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        auto btnRc = ItemRect(idx, static_cast<float>(rc.right));
        POINT pt = { static_cast<LONG>(btnRc.left), static_cast<LONG>(btnRc.bottom) };
        ClientToScreen(hwnd, &pt);
        WORD choiceId = Toolbar::s_modalChoiceHook
            ? Toolbar::s_modalChoiceHook(hwnd, false)
            : PopupMenu::Show(hwnd, pt, item.choices, item.choiceCount, m_dpi);
        if (!alive || !*alive) return;
        if (choiceId) {
            SendMessageW(m_parent, WM_COMMAND,
                MAKEWPARAM(choiceId, 0), reinterpret_cast<LPARAM>(hwnd));
            if (!alive || !*alive) return;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (item.id == IDC_TB_REFRESH) {
        AnimateRefreshSpin();
    }

    if (item.id == IDC_TB_THEME) {
        Theme::Toggle();
        m_cachedIconSize = 0;  // force icon rebuild
        RenderContext::ClearSvgCache();  // clear SVG cache for new colors
        Theme::ApplyToWindow(m_parent);
        RedrawWindow(m_parent, nullptr, nullptr,
            RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        SendMessageW(m_parent, WM_COMMAND,
            MAKEWPARAM(item.id, 0), reinterpret_cast<LPARAM>(hwnd));
        if (!alive || !*alive) return;
    } else {
        SendMessageW(m_parent, WM_COMMAND,
            MAKEWPARAM(item.id, 0), reinterpret_cast<LPARAM>(hwnd));
        if (!alive || !*alive) return;
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

ID2D1SolidColorBrush* Toolbar::EnsureBrush() {
    if (!m_rt) return nullptr;
    if (m_brushTarget != m_rt.Get() || !m_solidBrush) {
        m_solidBrush.Reset();
        m_brushTarget = nullptr;
        if (s_failNextBrushCreate) {
            s_failNextBrushCreate = false;
            return nullptr;
        }
        ComPtr<ID2D1SolidColorBrush> br;
        if (SUCCEEDED(m_rt->CreateSolidColorBrush(D2D1::ColorF(0, 0), &br)) && br) {
            m_solidBrush = std::move(br);
            m_brushTarget = m_rt.Get();
            ++m_brushCreateCount;
        }
    }
    return m_solidBrush.Get();
}


// ── Paint ───────────────────────────────────────────────────
void Toolbar::OnPaint() {
    if (!m_rt) { CreateRenderTarget(); if (!m_rt) return; }
    RebuildIconCache();

    auto& c = Theme::Colors();
    int iconSz = IconSize();

    m_rt->BeginDraw();
    m_rt->Clear(ToD2DColor(c.toolbar));

    auto size = m_rt->GetSize();

    // ── Compact mode + overflow calculation ─────────────────
    {
        // Calculate right-aligned items total width
        float rightTotal = 0;
        int pad = Pad();
        int margin = Margin();
        for (int i = 0; i < kItemCount; i++) {
            if (kItems[i].rightAlign)
                rightTotal += static_cast<float>(Dpi::Scale(kItems[i].baseWidth, m_dpi) + pad);
        }
        float avail = size.width - static_cast<float>(margin * 2) - rightTotal;

        // First try normal widths
        float leftTotal = 0;
        for (int i = 0; i < kItemCount; i++) {
            if (!kItems[i].rightAlign)
                leftTotal += static_cast<float>(Dpi::Scale(kItems[i].baseWidth, m_dpi) + pad);
        }

        if (leftTotal > avail) {
            m_compact = true;
            // Recalculate with compact widths
            leftTotal = 0;
            for (int i = 0; i < kItemCount; i++) {
                if (!kItems[i].rightAlign) {
                    int w = (kItems[i].label && kItems[i].label[0] &&
                             kItems[i].kind != ItemKind::Separator)
                        ? Dpi::Scale(36, m_dpi) : Dpi::Scale(kItems[i].baseWidth, m_dpi);
                    leftTotal += static_cast<float>(w + pad);
                }
            }
            if (leftTotal > avail) {
                // Still overflowing — find overflow start
                float overflowBtnW = static_cast<float>(Dpi::Scale(36, m_dpi) + pad);
                float budget = avail - overflowBtnW;
                float accum = 0;
                m_overflowStart = -1;
                for (int i = 0; i < kItemCount; i++) {
                    if (kItems[i].rightAlign) continue;
                    int w = (kItems[i].label && kItems[i].label[0] &&
                             kItems[i].kind != ItemKind::Separator)
                        ? Dpi::Scale(36, m_dpi) : Dpi::Scale(kItems[i].baseWidth, m_dpi);
                    accum += static_cast<float>(w + pad);
                    if (accum > budget) {
                        m_overflowStart = i;
                        break;
                    }
                }
            } else {
                m_overflowStart = -1;
            }
        } else {
            m_compact = false;
            m_overflowStart = -1;
        }
    }

    // Single cached solid brush reused across frames via SetColor() (Audit #25)
    ID2D1SolidColorBrush* br = EnsureBrush();
    if (!br) {
        m_paintHr = E_FAIL;
        m_rt->EndDraw();
        return;
    }

    // Bottom border
    br->SetColor(ToD2DColor(c.border));
    m_rt->DrawLine(
        D2D1::Point2F(0, size.height - 0.5f),
        D2D1::Point2F(size.width, size.height - 0.5f),
        br, 1.0f
    );

    auto textFmt = Typography::Format(TypeStyle::Body, FontWeight::Regular, m_dpi);
    if (textFmt) {
        textFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        textFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    const D2D1_COLOR_F textCol   = ToD2DColor(Theme::ControlTextColor());
    const D2D1_COLOR_F activeCol = ToD2DColor(Theme::SelectedTextColor());

    // ── Items ───────────────────────────────────────────────
    for (int i = 0; i < kItemCount; i++) {
        // Skip overflowed items (they go in the overflow menu)
        if (m_overflowStart >= 0 && !kItems[i].rightAlign && i >= m_overflowStart)
            continue;

        auto itemRc = ItemRect(i, size.width);

        // ── Separator ───────────────────────────────────────
        if (kItems[i].kind == ItemKind::Separator) {
            float sepX = (itemRc.left + itemRc.right) * 0.5f;
            float sepInset = Dpi::ScaleF(6.0f, m_dpi);
            auto sepColor = ToD2DColor(c.border);
            sepColor.a = 0.35f;
            br->SetColor(sepColor);
            m_rt->DrawLine(
                D2D1::Point2F(sepX, itemRc.top + sepInset),
                D2D1::Point2F(sepX, itemRc.bottom - sepInset),
                br, 1.0f);
            continue;
        }

        // ── Button / Dropdown ───────────────────────────────
        bool active = false;  // No toggle items in current layout

        D2D1_RECT_F btnRc = itemRc;

        // Apply press scale (shrink inward) — skip for dropdowns to avoid content shift
        float scale = m_pressScale[i];
        if (scale < 1.0f && kItems[i].kind != ItemKind::Dropdown) {
            float cx = (btnRc.left + btnRc.right) * 0.5f;
            float cy = (btnRc.top + btnRc.bottom) * 0.5f;
            float hw = (btnRc.right - btnRc.left) * 0.5f * scale;
            float hh = (btnRc.bottom - btnRc.top) * 0.5f * scale;
            btnRc = D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh);
        }

        // Active button filled background
        if (active) {
            auto accentColor = ToD2DColor(c.accent);
            accentColor.a = Theme::IsDark() ? 0.85f : 0.90f;
            br->SetColor(accentColor);
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(btnRc, 4.0f, 4.0f), br);
        }

        // Hover glow background
        if (m_hoverAlpha[i] > 0.001f) {
            auto hoverColor = active
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, m_hoverAlpha[i] * 0.1f)
                : ToD2DColor(c.surfaceHover);
            if (!active) hoverColor.a = m_hoverAlpha[i];
            br->SetColor(hoverColor);
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(btnRc, 4.0f, 4.0f), br);

            if (!active) {
                // Contrast-safe hover border (>= 3:1 against toolbar ground at full hover)
                COLORREF hoverGround = Theme::BlendOver(c.surfaceHover, c.toolbar, m_hoverAlpha[i]);
                auto borderColor = ToD2DColor(
                    Theme::EnsureContrast(c.border, hoverGround, 3.0f), m_hoverAlpha[i]);
                br->SetColor(borderColor);
                D2D1_RECT_F alignedRc = D2D1::RectF(
                    std::floor(btnRc.left) + 0.5f, std::floor(btnRc.top) + 0.5f,
                    std::ceil(btnRc.right) - 0.5f, std::ceil(btnRc.bottom) - 0.5f);
                m_rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(alignedRc, 4.0f, 4.0f), br, 1.0f);
            }
        }

        // Icon + label layout
        bool hasLabel = !m_compact && kItems[i].label && kItems[i].label[0];
        float fIconSz = static_cast<float>(iconSz);
        float gap = Dpi::ScaleF(4.0f, m_dpi);

        // Choose correct icon name (theme button uses current mode icon)
        const char* iconName = kItems[i].iconName;
        if (kItems[i].id == IDC_TB_THEME)
            iconName = CurrentThemeIcon();

        uint32_t iconColor = active
            ? Theme::SelectedIconColor()
            : Theme::ControlIconColor();

        if (hasLabel) {
            // Icon + text side by side with horizontal padding
            float padH = Dpi::ScaleF(8.0f, m_dpi);
            float iconY = (btnRc.top + btnRc.bottom - fIconSz) * 0.5f;
            float iconX = btnRc.left + padH;

            // Draw icon
            D2D1_RECT_F iconRc = D2D1::RectF(
                iconX, iconY, iconX + fIconSz, iconY + fIconSz);
            float iconOp = active ? 1.0f : 0.8f;

            if (!RenderContext::DrawSvgIcon(m_rt.Get(), iconName,
                                             iconRc, iconColor, iconOp)) {
                auto& bmp = active ? m_accentIconBitmaps[i] : m_iconBitmaps[i];
                if (bmp) m_rt->DrawBitmap(bmp.Get(), iconRc, iconOp);
            }

            // Draw text — use DrawText with PARAGRAPH_ALIGNMENT_CENTER
            // for proper optical centering alongside icon
            br->SetColor(active ? activeCol : textCol);
            auto labelFmt = Typography::Format(TypeStyle::Body,
                active ? FontWeight::SemiBold : FontWeight::Regular, m_dpi);
            float textEndX = iconX + fIconSz + gap; // fallback
            if (labelFmt) {
                labelFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                labelFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                D2D1_RECT_F labelRc = D2D1::RectF(
                    iconX + fIconSz + gap, btnRc.top,
                    btnRc.right - padH, btnRc.bottom);
                m_rt->DrawText(kItems[i].label,
                    static_cast<UINT32>(wcslen(kItems[i].label)),
                    labelFmt.Get(), labelRc, br);

                // Measure actual text width for chevron positioning
                if (kItems[i].kind == ItemKind::Dropdown) {
                    auto dw = RenderContext::DWrite();
                    if (dw) {
                        ComPtr<IDWriteTextLayout> tl;
                        UINT32 labelLen = static_cast<UINT32>(wcslen(kItems[i].label));
                        dw->CreateTextLayout(kItems[i].label, labelLen,
                            labelFmt.Get(), 500.0f, 100.0f, &tl);
                        if (tl) {
                            DWRITE_TEXT_METRICS tm{};
                            tl->GetMetrics(&tm);
                            textEndX = iconX + fIconSz + gap + tm.width;
                        }
                    }
                }
            }

            // Dropdown chevron-down icon — positioned after label text
            if (kItems[i].kind == ItemKind::Dropdown) {
                float chevSz = Dpi::ScaleF(14.0f, m_dpi);
                float chevGap = Dpi::ScaleF(4.0f, m_dpi);
                float chevX = textEndX + chevGap;
                float chevY = (btnRc.top + btnRc.bottom - chevSz) * 0.5f;
                D2D1_RECT_F chevRc = D2D1::RectF(
                    chevX, chevY, chevX + chevSz, chevY + chevSz);
                RenderContext::DrawSvgIcon(m_rt.Get(), "chevron-down",
                    chevRc, iconColor, 0.6f);
            }
        } else {
            // Icon only (centered)
            float iconX = (btnRc.left + btnRc.right - fIconSz) * 0.5f;
            float iconY = (btnRc.top + btnRc.bottom - fIconSz) * 0.5f;
            D2D1_RECT_F iconRc = D2D1::RectF(
                iconX, iconY, iconX + fIconSz, iconY + fIconSz);

            // Handle refresh spin
            if (kItems[i].id == IDC_TB_REFRESH && std::abs(m_refreshAngle) > 0.01f) {
                float cx = iconX + fIconSz * 0.5f;
                float cy = iconY + fIconSz * 0.5f;
                D2D1_MATRIX_3X2_F oldXform;
                m_rt->GetTransform(&oldXform);
                m_rt->SetTransform(
                    D2D1::Matrix3x2F::Rotation(m_refreshAngle, D2D1::Point2F(cx, cy))
                    * oldXform
                );

                if (!RenderContext::DrawSvgIcon(m_rt.Get(), iconName,
                                                 iconRc, iconColor, 0.8f)) {
                    auto& bmp = m_iconBitmaps[i];
                    if (bmp) m_rt->DrawBitmap(bmp.Get(), iconRc, 0.8f);
                }
                m_rt->SetTransform(oldXform);
            } else {
                if (!RenderContext::DrawSvgIcon(m_rt.Get(), iconName,
                                                 iconRc, iconColor, 0.8f)) {
                    auto& bmp = m_iconBitmaps[i];
                    if (bmp) m_rt->DrawBitmap(bmp.Get(), iconRc, 0.8f);
                }
            }
        }
    }

    // ── Overflow ⋯ Button ─────────────────────────────────────
    // Drawn whenever anything overflows, including the first item: with
    // `> 0` a toolbar too narrow for even its first item hid every command
    // and offered no way to reach them (found by the D00 T02 §9 goldens).
    if (m_overflowStart >= 0) {
        D2D1_RECT_F overRc = OverflowRect(size.width);

        // Hover highlight
        if (m_hovered == -2) {
            auto hoverColor = ToD2DColor(c.surfaceHover);
            hoverColor.a = 1.0f;
            br->SetColor(hoverColor);
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(overRc, 4.0f, 4.0f), br);
        }

        // Draw ⋯ icon
        float fIconSz = static_cast<float>(iconSz);
        float oIconX = (overRc.left + overRc.right - fIconSz) * 0.5f;
        float oIconY = (overRc.top + overRc.bottom - fIconSz) * 0.5f;
        D2D1_RECT_F oIconRc = D2D1::RectF(
            oIconX, oIconY, oIconX + fIconSz, oIconY + fIconSz);
        RenderContext::DrawSvgIcon(m_rt.Get(), "ellipsis",
            oIconRc, Theme::IconColor(), 0.7f);
    }



    // ── Keyboard Focus Ring ─────────────────────────────────
    if (m_kbFocus && m_focused >= 0 && m_focused < kItemCount) {
        auto focusRc = ItemRect(m_focused, size.width);
        // Contrast-safe keyboard focus ring (>= 3:1 against toolbar ground)
        auto focusColor = ToD2DColor(Theme::EnsureContrast(c.accent, c.toolbar, 3.0f), 1.0f);
        br->SetColor(focusColor);
        float focusStroke = Dpi::ScaleF(2.0f, m_dpi);
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(focusRc, 4.0f, 4.0f),
            br, focusStroke);
    }

    HRESULT hr = m_rt->EndDraw();
    m_paintHr = hr;
    // Only the window's own target is recreated here: an offscreen target
    // RenderTo lent is the caller's, and the window target stays intact
    // (panel round 4 of the D00 T02 §9 review).
    if (hr == D2DERR_RECREATE_TARGET && m_rt.Get() == static_cast<ID2D1RenderTarget*>(m_hwndRt.Get())) {
        ReleaseDeviceResources();
        m_rt.Reset();
        m_hwndRt.Reset();
    }
}

// ── Window Proc ─────────────────────────────────────────────
LRESULT CALLBACK Toolbar::ToolbarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Toolbar* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<Toolbar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<Toolbar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->OnPaint();
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SIZE:
        if (self->m_hwndRt) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            self->m_hwndRt->Resize(D2D1::SizeU(rc.right, rc.bottom));


        }
        return 0;

    case WM_LBUTTONDOWN: {
        self->HideTooltip();
        RECT rc;
        GetClientRect(hwnd, &rc);
        int idx = self->HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), static_cast<float>(rc.right));
        if (idx >= 0 || idx == -2) {
            self->m_pressed = idx;
            if (idx >= 0) self->m_pressScale[idx] = 0.96f;
            InvalidateRect(hwnd, nullptr, FALSE);
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const auto alive = self->m_windowAlive;
        if (self->m_pressed >= 0 || self->m_pressed == -2) {
            int pressedIdx = self->m_pressed;

            // Overflow button: show popup with hidden items if still overflowing;
            // if a resize cleared overflow during capture, cancel the press without indexing m_pressScale[-2].
            if (pressedIdx == -2) {
                self->m_pressed = -1;
                if (GetCapture() == hwnd) ReleaseCapture();
                if (self->m_overflowStart >= 0) {
                    RECT rc;
                    GetClientRect(hwnd, &rc);
                    HMENU hMenu = self->BuildOverflowMenu();
                    auto overRc = self->OverflowRect(static_cast<float>(rc.right));
                    POINT pt = { static_cast<LONG>(overRc.left),
                        static_cast<LONG>(static_cast<float>(self->Height())) };
                    ClientToScreen(hwnd, &pt);
                    WORD choiceId = 0;
                    if (Toolbar::s_modalChoiceHook) {
                        choiceId = Toolbar::s_modalChoiceHook(hwnd, true);
                    } else if (hMenu) {
                        choiceId = static_cast<WORD>(TrackPopupMenu(hMenu,
                            TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN,
                            pt.x, pt.y, 0, hwnd, nullptr));
                    }
                    if (hMenu) DestroyMenu(hMenu);
                    if (!alive || !*alive) return 0;
                    if (choiceId) {
                        SendMessageW(self->m_parent, WM_COMMAND,
                            MAKEWPARAM(choiceId, 0), reinterpret_cast<LPARAM>(hwnd));
                        if (!alive || !*alive) return 0;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (pressedIdx < 0 || pressedIdx >= kItemCount) {
                self->m_pressed = -1;
                if (GetCapture() == hwnd) ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            // Spring back
            auto& mgr = AnimationManager::Instance();
            mgr.AnimateFor(self, 0.96f, 1.0f, 200.0f, ease::Spring,
                [self, pressedIdx](float v, const Animation&) {
                    self->m_pressScale[pressedIdx] = v;
                    self->Repaint();
                });

            RECT rc;
            GetClientRect(hwnd, &rc);
            int idx = self->HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), static_cast<float>(rc.right));

            self->m_pressed = -1;
            if (GetCapture() == hwnd) ReleaseCapture();

            if (idx == pressedIdx) {
                self->ActivateItem(idx);
                if (!alive || !*alive) return 0;
            } else {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        self->m_pressed = -1;
        for (float& s : self->m_pressScale) s = 1.0f;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_CANCELMODE:
        self->m_pressed = -1;
        for (float& s : self->m_pressScale) s = 1.0f;
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_MOUSEMOVE: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int idx = self->HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), static_cast<float>(rc.right));
        if (idx != self->m_hovered) {
            int prev = self->m_hovered;
            self->m_hovered = idx;

            if (prev >= 0) self->AnimateHover(prev, false);
            if (idx >= 0)  self->AnimateHover(idx, true);
            // Overflow button lacks animated alpha — just repaint
            if (prev == -2 || idx == -2) self->Repaint();

            // Tooltip management
            self->HideTooltip();
            if (idx >= 0) self->ShowTooltip(idx);

            TRACKMOUSEEVENT tme{};
            tme.cbSize    = sizeof(tme);
            tme.dwFlags   = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
        }

        return 0;
    }

    case WM_MOUSELEAVE:
        if (self->m_hovered >= 0) {
            self->AnimateHover(self->m_hovered, false);
            self->m_hovered = -1;
        }
        self->HideTooltip();
        return 0;

    case WM_TIMER:
        if (self->m_tooltipTimer != 0 && wp == self->m_tooltipTimer && self->m_tooltipIdx >= 0) {
            KillTimer(hwnd, self->m_tooltipTimer);
            self->m_tooltipTimer = 0;
            self->DisplayTooltipNow();
        }
        return 0;

    case WM_SETFOCUS:
        // Focus first non-separator item
        self->m_focused = -1;
        if (self->m_focused < 0) {
            // Find first non-separator item
            for (int i = 0; i < kItemCount; i++) {
                if (kItems[i].kind != ItemKind::Separator) {
                    self->m_focused = i;
                    break;
                }
            }
        }
        // Only show focus ring if gained via keyboard (Tab)
        // m_kbFocus is set in WM_KEYDOWN for explicit arrow keys
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_KILLFOCUS:
        self->m_kbFocus = false;
        self->m_focused = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_KEYDOWN:
        switch (wp) {
        case VK_LEFT:
            self->m_kbFocus = true;
            // Skip separators when navigating left
            if (self->m_focused > 0) {
                int next = self->m_focused - 1;
                while (next > 0 && kItems[next].kind == ItemKind::Separator)
                    next--;
                if (kItems[next].kind != ItemKind::Separator)
                    self->m_focused = next;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case VK_RIGHT:
            self->m_kbFocus = true;
            // Skip separators when navigating right
            if (self->m_focused < kItemCount - 1) {
                int next = self->m_focused + 1;
                while (next < kItemCount - 1 && kItems[next].kind == ItemKind::Separator)
                    next++;
                if (kItems[next].kind != ItemKind::Separator)
                    self->m_focused = next;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case VK_DOWN:
            if (self->m_focused >= 0 && self->m_focused < kItemCount &&
                kItems[self->m_focused].kind == ItemKind::Dropdown) {
                self->m_kbFocus = true;
                self->ActivateItem(self->m_focused);
                return 0;
            }
            break;
        case VK_RETURN:
        case VK_SPACE:
            if (self->m_focused >= 0 && self->m_focused < kItemCount &&
                kItems[self->m_focused].kind != ItemKind::Separator) {
                self->ActivateItem(self->m_focused);
            }
            return 0;
        case VK_ESCAPE:
        case VK_TAB: {
            LPARAM shift = (wp == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000)) ? 1 : 0;
            SendMessageW(self->m_parent, WM_RESUI_TAB,
                reinterpret_cast<WPARAM>(hwnd), shift);
            return 0;
        }
        }
        break;

    case WM_GETDLGCODE: {
        LRESULT code = DLGC_WANTARROWS | DLGC_WANTTAB;
        auto* pmsg = reinterpret_cast<MSG*>(lp);
        if (pmsg && (pmsg->message == WM_KEYDOWN || pmsg->message == WM_KEYUP)) {
            if (pmsg->wParam == VK_RETURN || pmsg->wParam == VK_SPACE ||
                pmsg->wParam == VK_DOWN || pmsg->wParam == VK_ESCAPE)
                code |= DLGC_WANTMESSAGE;
        }
        return code;
    }

    // WM_MEASUREITEM / WM_DRAWITEM no longer needed — custom PopupMenu renders via D2D

    case WM_NCDESTROY:
        if (self->m_windowAlive) {
            *self->m_windowAlive = false;
            self->m_windowAlive.reset();
        }
        AnimationManager::Instance().CancelOwner(self);
        self->DestroyTooltipWindow();
        self->ReleaseDeviceResources();
        self->m_hwndRt.Reset();
        self->m_rt.Reset();
        self->m_hwnd = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_ERASEBKGND:
        return 1;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ── Offscreen rendering (D00 T02 §9) ────────────────────────
void Toolbar::ReleaseDeviceResources() {
    m_solidBrush.Reset();
    m_brushTarget = nullptr;
    for (auto& b : m_iconBitmaps) b.Reset();
    for (auto& b : m_accentIconBitmaps) b.Reset();
    m_cachedIconSize = 0;
}

bool Toolbar::RenderTo(ID2D1RenderTarget* target) {
    if (!target) return false;
    // Device-bound resources belong to one target: release them, and the
    // shared SVG documents, on the way in and on the way out.
    ReleaseDeviceResources();
    RenderContext::ClearSvgCache();
    ComPtr<ID2D1RenderTarget> saved = m_rt;
    m_rt = target;
    // A paint that returns before EndDraw leaves this unset, and fails.
    m_paintHr = E_PENDING;
    OnPaint();
    const bool drew = SUCCEEDED(m_paintHr);
    m_rt = m_hwndRt ? ComPtr<ID2D1RenderTarget>(m_hwndRt) : saved;
    ReleaseDeviceResources();
    RenderContext::ClearSvgCache();
    return drew;
}

} // namespace rui
