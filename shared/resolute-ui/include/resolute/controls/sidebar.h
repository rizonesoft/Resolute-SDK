#pragma once
// ── ResoluteUI Sidebar Control ───────────────────────────────────
// Animated sidebar with selection slide, hover fade, icon pulse,
// collapse/expand, staggered entry, and ripple effects.

#include <windows.h>
#include <wrl/client.h>
#include <d2d1.h>
#include <commctrl.h>
#include <memory>
#include <string>
#include <vector>
#include "../export.h"
#include "../dpi.h"
#include "../theme.h"
#include "../render.h"
#include "../icons.h"
#include "../animation.h"

using Microsoft::WRL::ComPtr;

namespace rui {

class SidebarUiaProvider;

struct SidebarItem {
    const wchar_t* label;
    const char*    iconName;
};

struct SidebarEntry {
    int          id = 0;
    std::wstring label;
    std::string  iconName;
};

inline constexpr SidebarItem kCategories[] = {
    { L"All",        "view-list"  },
    { L"System",     "system"     },
    { L"Network",    "network"    },
    { L"Security",   "security"   },
    { L"Display",    "display"    },
    { L"Programs",   "programs"   },
};
inline constexpr int kCategoryCount = _countof(kCategories);

class RESUI_API Sidebar {
public:
    Sidebar();
    // Cancels every animation whose callbacks reach this control, so
    // none runs against it after teardown (D00 T02 §7).
    ~Sidebar();
    Sidebar(const Sidebar&) = delete;
    Sidebar& operator=(const Sidebar&) = delete;
    static constexpr int BASE_WIDTH       = 200;
    static constexpr int BASE_ITEM_HEIGHT = 40;
    static constexpr int BASE_PADDING_X   = 16;
    static constexpr int BASE_FONT_SIZE   = 14;
    static constexpr int BASE_HEADER_FONT = 11;
    static constexpr int BASE_ICON_SIZE   = 18;

    int  ScaledWidth() const;
    void Create(HWND parent, HINSTANCE hInst, int id);
    HWND Handle() const;
    int  Selected() const;
    int  SelectedId() const;
    void Select(int idx, bool notify = false);
    void Resize(int x, int y, int w, int h);
    void Repaint();
    // Paints the control's current state into `target` (an offscreen
    // bitmap target, say) instead of its window, sized by the target;
    // the window's own target is untouched. False when drawing failed.
    bool RenderTo(ID2D1RenderTarget* target);
    void UpdateDpi(int dpi);

    // Dynamic items (defaults to kCategories when SetItems is never called).
    void SetItems(const std::vector<SidebarEntry>& items);
    int  ItemCount() const;
    std::wstring ItemLabel(int idx) const;
    int  ItemId(int idx) const;
    int  IndexOfId(int id) const;
    std::string ItemIconName(int idx) const;
    int  FocusedIndex() const { return m_focused; }
    int  BrushCreateCount() const { return m_brushCreateCount; }
    static void SetFailNextBrushCreateForTest(bool fail);

    // Reorder control (enabled by default; ToolWindow disables it to preserve fixed layout).
    void SetReorderEnabled(bool enabled);
    bool IsReorderEnabled() const { return m_reorderEnabled; }
    bool MoveItem(int fromIdx, int delta);

    // Sliding 3px left accent indicator bar (enabled by ToolWindow per DESIGN.md section 16).
    void  SetShowSelectionIndicator(bool show);
    float SelectionIndicatorY() const { return m_selectionY; }
    bool  IsSelectionAnimating() const { return m_selAnimId != 0; }

    // Reduced motion hook for deterministic testing of instant vs animated selection.
    using ReducedMotionQueryFn = bool(*)();
    static void SetReducedMotionQueryHook(ReducedMotionQueryFn hook);
    static bool IsReducedMotion();

    // Badge counts (by slot index or stable category ID)
    void SetBadge(int idx, int count);
    int  Badge(int idx) const;
    void SetBadgeById(int id, int count);
    int  BadgeById(int id) const;

    // Collapse/expand
    bool IsCollapsed() const;
    void SetCollapsed(bool collapsed);
    void ToggleCollapsed();
    int  TargetWidth() const;  // current animated width target

    // Screen-space bounds and programmatic selection (used by UI Automation).
    RECT ItemScreenRect(int idx) const;
    void SelectAndNotify(int idx);

    // Test-only hooks for Audit #12 (nullable DirectWrite factory / badge format).
    using BadgeDWriteFactoryFn = IDWriteFactory* (*)();
    using BadgeTextFormatFn    = ComPtr<IDWriteTextFormat> (*)(int dpi);
    static void SetBadgeDWriteHooksForTest(BadgeDWriteFactoryFn factoryFn, BadgeTextFormatFn formatFn);

private:
    friend class SidebarUiaProvider;
    SidebarUiaProvider*   m_uiaProvider = nullptr;
    std::shared_ptr<bool> m_windowAlive;
    static BadgeDWriteFactoryFn s_badgeDWriteFactoryHook;
    static BadgeTextFormatFn    s_badgeTextFormatHook;
    HWND m_hwnd     = nullptr;
    HWND m_parent   = nullptr;
    HWND m_tooltip  = nullptr;
    std::vector<SidebarEntry> m_items;
    int  m_selected = 0;
    int  m_hovered  = -1;
    int  m_focused  = -1;     // keyboard focus index
    bool m_kbFocus  = false;  // true when control has keyboard focus
    int  m_pressed  = -1;     // currently pressed item (mousedown)
    int  m_dpi      = 96;
    std::vector<int> m_badgeCounts;

    // Search/filter state
    wchar_t m_searchText[64] = {};
    int     m_searchLen = 0;
    std::vector<bool> m_searchVisible;
    void    ApplyFilter();
    // The window's own target, and the one paint draws into: the window's,
    // or an offscreen target for the duration of RenderTo (D00 T02 §9).
    ComPtr<ID2D1HwndRenderTarget> m_hwndRt;
    ComPtr<ID2D1RenderTarget>     m_rt;
    ComPtr<ID2D1SolidColorBrush>  m_solidBrush;
    ID2D1RenderTarget*            m_brushTarget = nullptr;
    int                           m_brushCreateCount = 0;
    ID2D1SolidColorBrush*         EnsureBrush();
    void ReleaseDeviceResources();
    HRESULT m_paintHr = S_OK;  // the last paint's EndDraw result, for RenderTo
    std::vector<ComPtr<ID2D1Bitmap>> m_iconBitmaps;       // normal color
    std::vector<ComPtr<ID2D1Bitmap>> m_accentIconBitmaps; // accent color
    int      m_cachedIconSize    = 0;
    uint32_t m_cachedIconColor   = 0;
    uint32_t m_cachedAccentColor = 0;
    uint64_t m_cachedPaletteGen  = 0;

    // ── Animation State ─────────────────────────────────────
    // Selection slide (animated Y position of accent bar)
    float m_selectionY   = 0.0f;  // current animated Y
    float m_selectionTargetY = 0.0f;
    uint32_t m_selAnimId = 0;

    // Hover fade (per-item opacity 0..1)
    std::vector<float>    m_hoverAlpha;
    std::vector<uint32_t> m_hoverAnimId;

    // Icon pulse (per-item scale, 1.0 = normal)
    std::vector<float> m_iconScale;

    // Staggered item enter (per-item opacity 0..1)
    std::vector<float> m_enterAlpha;
    bool  m_entered = false;
    bool  m_reorderEnabled        = true;
    bool  m_showSelectionIndicator = false;

    static ReducedMotionQueryFn s_reducedMotionHook;



    // Collapse/expand
    bool  m_collapsed    = false;
    float m_widthFactor  = 1.0f;   // 1.0 = full, icon-only fraction when collapsed
    uint32_t m_collapseAnimId = 0;

    // Drag reorder
    bool  m_dragging     = false;
    int   m_dragSrc      = -1;     // source item index
    int   m_dragTarget   = -1;     // current drop target
    float m_dragOffsetY  = 0.0f;   // mouse offset within item
    float m_dragY        = 0.0f;   // current mouse Y
    bool  m_chevronHovered = false;  // chevron hover state

    // ── Helpers ─────────────────────────────────────────────
    int   ItemHeight() const;
    int   PaddingX() const;
    int   IconSize() const;
    float YStart() const;
    float ItemYCenter(int idx) const;
    void  CreateRenderTarget();
    void  RebuildIconCache();
    void  OnPaint();
    int   HitTest(int y);

    void  AnimateSelection(int newIdx);
    void  AnimateHover(int idx, bool entering);
    void  AnimateIconPulse(int idx);
    void  AnimateEnter();
    void  AnimateCollapse(bool collapse);

    static LRESULT CALLBACK SidebarProc(HWND, UINT, WPARAM, LPARAM);
    static bool s_failNextBrushCreate;
};

} // namespace rui
