#pragma once
// ── ResoluteUI Tool Window Host ──────────────────────────────────
// Shared main window arrangement for every Resolute tool (DESIGN.md section 16):
// library-drawn caption bar, sidebar with the tool's declared sections first and
// Activity / Settings / About placed last, content header with title left and
// actions right (primary action last as the accent button, with keyboard-operable
// overflow), hosted active section content with input isolation for inactive pages,
// and a full-width status bar spanning both panes.

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "controls/contentview.h"
#include "controls/listview.h"
#include "controls/popupmenu.h"
#include "controls/sidebar.h"
#include "controls/statusbar.h"
#include "controls/toolbar.h"
#include "dpi.h"
#include "export.h"
#include "render.h"
#include "theme.h"
#include "typography.h"

using Microsoft::WRL::ComPtr;

namespace rui {

enum class ToolDensity : uint8_t {
    Compact     = 0,
    Normal      = 1,
    Comfortable = 2,
};

struct ToolAction {
    int                   id = 0;
    std::wstring          label;
    std::string           iconName;
    bool                  isPrimary = false;
    bool                  enabled   = true;
    std::wstring          disabledReason;
    std::function<void()> onInvoke;
};

struct ToolSection {
    std::wstring                                         id;
    std::wstring                                         name;
    std::string                                          iconName;
    std::wstring                                         statusText;
    std::vector<ToolAction>                              actions;
    std::function<HWND(HWND parent)>                     createContent;
    std::function<void(HWND content, int w, int h, int dpi)> layoutContent;
    std::function<void(ID2D1RenderTarget* rt, const D2D1_RECT_F& bounds)> renderContent;
    std::function<void()>                                onActivate;
};

struct ToolActivityEntry {
    std::wstring timestamp;
    std::wstring action;
    std::wstring detail;
};

struct ToolSettingsOption {
    std::wstring                               key;
    std::wstring                               label;
    std::wstring                               value;
    std::vector<std::wstring>                  choices;
    std::function<void(const std::wstring&)>   onChange;
};

struct ToolHeaderButtonLayout {
    int          actionId    = 0;
    std::wstring label;
    D2D1_RECT_F  bounds{};
    bool         isPrimary   = false;
    bool         isOverflow  = false;
    bool         enabled     = true;
    bool         visible     = true;
    bool         truncated   = false;
};

struct ToolWindowConfig {
    std::wstring                    title;
    std::string                     iconName    = "system";
    std::wstring                    version     = L"1.0.0";
    std::wstring                    description;
    std::vector<ToolSection>        sections;
    std::vector<ToolSettingsOption> toolOptions;

    // Optional persistence hooks (wired by framework/consumer or tests).
    std::function<void(const RECT&)>                                   savePlacement;
    std::function<std::optional<RECT>()>                               loadPlacement;
    std::function<void(const std::wstring&, const std::wstring&)>      saveSetting;
    std::function<std::optional<std::wstring>(const std::wstring&)>    loadSetting;
};

class ToolWindowUiaProvider;

class RESUI_API ToolWindow {
public:
    static constexpr int BASE_CAPTION_HEIGHT = 36;
    static constexpr int BASE_HEADER_HEIGHT  = 48;
    static constexpr int BASE_COLLAPSE_WIDTH = 600;
    static constexpr int BASE_MIN_WIDTH      = 420;
    static constexpr int BASE_MIN_HEIGHT     = 320;
    static constexpr int BASE_MIN_HIT_TARGET = 32;

    ToolWindow() = default;
    ~ToolWindow();
    ToolWindow(const ToolWindow&) = delete;
    ToolWindow& operator=(const ToolWindow&) = delete;
    ToolWindow(ToolWindow&&) = delete;
    ToolWindow& operator=(ToolWindow&&) = delete;

    // Creates the host window (top-level by default; pass a parent HWND for embedded/hidden-host tests).
    bool Create(const ToolWindowConfig& config, HINSTANCE hInst = nullptr, HWND parent = nullptr);
    void Show(int nCmdShow = SW_SHOW);
    void Resize(int x, int y, int w, int h);
    void Repaint();
    void UpdateDpi(int dpi);
    bool RenderTo(ID2D1RenderTarget* target);

    HWND Handle() const { return m_hwnd; }
    bool IsAlive() const { return m_hwnd != nullptr; }

    // ── Section Navigation ──────────────────────────────────────
    int          SectionCount() const;
    int          ToolSectionCount() const { return m_toolSectionCount; }
    int          ActiveSectionIndex() const { return m_activeSection; }
    std::wstring SectionName(int index) const;
    std::wstring ActiveSectionName() const;
    std::wstring ActiveSectionId() const;
    bool         SelectSection(int index);
    bool         SelectSectionById(const std::wstring& id);

    // Updates a section's status text or actions dynamically and repaints if active.
    void SetSectionStatusText(int index, const std::wstring& text);
    void SetSectionActions(int index, const std::vector<ToolAction>& actions);

    // ── Header Actions & Ctrl+K Command Palette Surface ─────────
    std::vector<ToolAction> ActiveCommands() const;
    bool InvokeAction(int actionId);
    bool InvokePrimaryAction();
    const std::vector<ToolHeaderButtonLayout>& LastHeaderButtons() const { return m_headerButtons; }
    bool HasOverflowActions() const { return !m_overflowActions.empty(); }
    int  FocusedHeaderButtonIndex() const { return m_focusedHeaderBtn; }
    std::wstring ActiveHeaderTooltip() const;

    // ── Status Bar & Non-Blocking Progress ──────────────────────
    std::wstring StatusText() const { return m_statusText; }
    void SetStatusText(const std::wstring& text);
    void StartProgress();
    void SetProgress(float value);
    void HideProgress();
    void ShowNotification(const std::wstring& text, COLORREF color = 0, float durationSec = 3.0f);

    // ── Built-in Activity Log (newest first, virtualized) ───────
    void RecordActivity(const std::wstring& timestamp,
                        const std::wstring& action,
                        const std::wstring& detail);
    int  ActivityCount() const { return static_cast<int>(m_activity.size()); }
    const ToolActivityEntry* ActivityAt(int index) const;
    void ClearActivity();

    // ── Built-in Settings & Density ─────────────────────────────
    ToolDensity Density() const { return m_density; }
    void        SetDensity(ToolDensity density);
    bool        SetToolOptionValue(const std::wstring& key, const std::wstring& value);
    std::wstring ToolOptionValue(const std::wstring& key) const;
    void        ApplyThemeMode(Theme::Mode mode);
    HWND        SettingsThemeComboHandle() const { return m_settingsThemeCombo; }
    HWND        SettingsDensityComboHandle() const { return m_settingsDensityCombo; }
    HWND        SettingsOptionEditHandle(size_t index) const {
        return index < m_settingsOptionEdits.size() ? m_settingsOptionEdits[index] : nullptr;
    }

    // ── Built-in About (selectable/copyable build info) ─────────
    std::wstring AboutBuildInfo() const;
    HWND         AboutEditHandle() const { return m_aboutEdit; }

    // ── Placement Persistence ───────────────────────────────────
    void SavePlacement() const;
    bool RestorePlacement();
    static RECT ClampRectToVisibleMonitor(const RECT& desired, int minW, int minH);

    // ── Child Controls & Diagnostics ────────────────────────────
    Sidebar&     GetSidebar() { return m_sidebar; }
    const Sidebar& GetSidebar() const { return m_sidebar; }
    StatusBar&   GetStatusBar() { return m_statusBar; }
    ListView&    ActivityListView() { return m_activityList; }
    ContentView& ActivityEmptyView() { return m_activityEmpty; }
    HWND         ActiveContentHandle() const;
    D2D1_RECT_F  CaptionRect() const { return m_captionRect; }
    D2D1_RECT_F  HeaderRect() const { return m_headerRect; }
    D2D1_RECT_F  ContentRect() const { return m_contentRect; }
    D2D1_RECT_F  StatusBarRect() const { return m_statusRect; }

    // UIA helpers
    std::wstring UiaName() const;
    std::wstring UiaValue() const;
    int          HeaderButtonCount() const { return static_cast<int>(m_headerButtons.size()); }
    bool         HasHeaderKeyboardFocus() const { return m_headerKbFocus; }
    int          FindHeaderButtonIndex(int sectionIndex, int actionId, bool isOverflow) const;
    int          HeaderButtonActionId(int index) const;
    bool         HeaderButtonIsOverflow(int index) const;
    RECT         HeaderButtonScreenRect(int index) const;
    std::wstring HeaderButtonAccessibleName(int index) const;
    std::wstring HeaderButtonHelpText(int index) const;
    bool         HeaderButtonIsEnabled(int index) const;
    bool         InvokeHeaderButton(int index);
    bool         FocusHeaderButton(int index);
    int          SettingsScrollY() const { return m_settingsScrollY; }

private:
    struct HostedSection {
        ToolSection  spec;
        HWND         contentHwnd = nullptr;
        bool         isBuiltIn   = false;
    };

    // 8-byte aligned members first
    HWND m_hwnd                 = nullptr;
    HWND m_parent               = nullptr;
    HWND m_aboutPanel           = nullptr;
    HWND m_aboutEdit            = nullptr;
    HWND m_settingsPanel        = nullptr;
    HWND m_settingsThemeCombo   = nullptr;
    HWND m_settingsDensityCombo = nullptr;
    HFONT m_uiFont              = nullptr;
    HFONT m_headingFont         = nullptr;
    HFONT m_monoUiFont          = nullptr;
    HINSTANCE m_hInst           = nullptr;

    ComPtr<ID2D1HwndRenderTarget> m_hwndRt;
    ComPtr<ID2D1RenderTarget>     m_rt;
    ID2D1RenderTarget*            m_brushTarget = nullptr;
    ComPtr<ID2D1SolidColorBrush>  m_solidBrush;
    ComPtr<IDWriteTextFormat>     m_captionFmt;
    ComPtr<IDWriteTextFormat>     m_bodyFmt;
    ComPtr<IDWriteTextFormat>     m_titleFmt;
    ComPtr<IDWriteTextFormat>     m_monoFmt;
    ToolWindowUiaProvider*        m_uiaProvider = nullptr;

    ToolWindowConfig                   m_config;
    std::vector<HostedSection>         m_sections;
    std::vector<ToolActivityEntry>     m_activity;
    ListItem                           m_activityRowScratch;
    std::vector<ToolHeaderButtonLayout> m_headerButtons;
    std::vector<ToolAction>            m_overflowActions;
    std::vector<HWND>                  m_settingsOptionEdits;
    std::wstring                       m_statusText;
    std::wstring                       m_headerTooltip;

    Sidebar     m_sidebar;
    StatusBar   m_statusBar;
    ListView    m_activityList;
    ContentView m_activityEmpty;

    D2D1_RECT_F m_captionRect{};
    D2D1_RECT_F m_headerRect{};
    D2D1_RECT_F m_contentRect{};
    D2D1_RECT_F m_statusRect{};
    D2D1_RECT_F m_captionButtons[3]{};  // min, max, close
    D2D1_RECT_F m_titleRect{};

    // 4-byte aligned members
    HRESULT     m_paintHr          = S_OK;
    int         m_dpi              = 96;
    int         m_formatDpi        = 0;
    int         m_toolSectionCount = 0;
    int         m_activeSection    = 0;
    int         m_hoveredHeaderBtn = -1;
    int         m_pressedHeaderBtn = -1;
    int         m_focusedHeaderBtn = -1;
    int         m_hoveredCaptionBtn = -1;
    int         m_pressedCaptionBtn = -1;
    int         m_settingsScrollY   = 0;
    int         m_activityIndex     = -1;
    int         m_settingsIndex    = -1;
    int         m_aboutIndex       = -1;

    // 1-byte aligned members
    ToolDensity m_density           = ToolDensity::Normal;
    bool        m_isTopLevel        = true;
    bool        m_headerKbFocus     = false;
    bool        m_titleTruncated    = false;
    bool        m_hoveredTitle      = false;
    bool        m_syncingSettingsUi = false;

    void BuildBuiltInPages();
    void LayoutChildren(int clientW, int clientH);
    void LayoutSettingsControls();
    void ScrollSettingsTo(int scrollY);
    void SyncSettingsControls();
    const std::wstring& DisabledReasonForAction(int actionId) const;
    void RecreateGdiFonts();
    void ComputeHeaderButtons();
    void ActivateSectionInternal(int index, bool syncSidebar);
    void SyncActivityView();
    void LoadPersistedSettings();
    void PersistSetting(const std::wstring& key, const std::wstring& value);
    void OpenOverflowMenu();
    void CycleFocus(bool reverse);

    void CreateRenderTarget();
    void ReleaseDeviceResources();
    void EnsureResources(ID2D1RenderTarget* rt);
    void PaintChrome(ID2D1RenderTarget* rt, const D2D1_SIZE_F& size);
    void OnPaint();

    int ScaledCaptionHeight() const;
    int ScaledHeaderHeight() const;

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK SettingsPanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK AboutPanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
};

} // namespace rui
