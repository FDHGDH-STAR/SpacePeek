#include "control_window.h"
#include "config.h"

#include <commctrl.h>
#include <algorithm>

namespace spacepeek {

namespace {

constexpr int kIdChkEnabled   = 101;
constexpr int kIdChkAutoStart = 102;
constexpr int kIdChkStartMenu = 103;
constexpr int kIdCmbBgStyle   = 104;
constexpr int kIdBtnHide      = 105;
constexpr int kIdBtnExit      = 106;

} // namespace

ControlWindow::ControlWindow() = default;

ControlWindow::~ControlWindow() {
    Destroy();
}

int ControlWindow::Scale(int px) const {
    return MulDiv(px, static_cast<int>(dpi_), 96);
}

bool ControlWindow::Create(HINSTANCE hInst, const AppConfig& initialCfg, ControlCallbacks callbacks) {
    hInst_ = hInst;
    config_ = initialCfg;
    callbacks_ = std::move(callbacks);

    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);

    bgBrush_ = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
    cardBrush_ = CreateSolidBrush(RGB(244, 246, 250));

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bgBrush_;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = kControlWndClass;
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    hwnd_ = CreateWindowExW(
        0,
        kControlWndClass,
        L"SpacePeek - 空格快速看图",
        style,
        CW_USEDEFAULT, CW_USEDEFAULT, 440, 385,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    CreateControls();
    ApplyFonts();
    LayoutControls();
    SyncState(config_);

    return true;
}

void ControlWindow::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (titleFont_) { DeleteObject(titleFont_); titleFont_ = nullptr; }
    if (bodyFont_)  { DeleteObject(bodyFont_);  bodyFont_ = nullptr; }
    if (smallFont_) { DeleteObject(smallFont_); smallFont_ = nullptr; }
    if (bgBrush_)   { DeleteObject(bgBrush_);   bgBrush_ = nullptr; }
    if (cardBrush_) { DeleteObject(cardBrush_); cardBrush_ = nullptr; }
}

void ControlWindow::CreateControls() {
    lblTitle_ = CreateWindowExW(0, L"STATIC", L"SpacePeek",
        WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_, nullptr, hInst_, nullptr);

    lblStatus_ = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_RIGHT, 0, 0, 0, 0, hwnd_, nullptr, hInst_, nullptr);

    const wchar_t* guideText =
        L"使用方式（无需托盘图标，关闭本窗口即在后台静默运行）：\r\n"
        L"  • 鼠标悬停在图片上按住 Space 即可预览（自动同步选中，松开即关）\r\n"
        L"  • 滚轮缩放，拖拽平移，双击/中键 100%，Delete 移至回收站并自动切下张\r\n"
        L"  • 预览中按 ← / → 跟随视图排序切图并同步图标，按 P 钉住，Esc 关闭\r\n"
        L"  • 下次只需从「开始菜单」再次打开 SpacePeek 即可调出本面板";

    lblGuide_ = CreateWindowExW(WS_EX_STATICEDGE, L"STATIC", guideText,
        WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd_, nullptr, hInst_, nullptr);

    chkEnabled_ = CreateWindowExW(0, L"BUTTON", L"启用按住空格预览",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkEnabled)), hInst_, nullptr);

    chkAutoStart_ = CreateWindowExW(0, L"BUTTON", L"开机自动启动（静默后台运行）",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoStart)), hInst_, nullptr);

    chkStartMenu_ = CreateWindowExW(0, L"BUTTON", L"在开始菜单保留入口快捷方式",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkStartMenu)), hInst_, nullptr);

    lblBgStyle_ = CreateWindowExW(0, L"STATIC", L"透明背景样式：",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE, 0, 0, 0, 0, hwnd_, nullptr, hInst_, nullptr);

    cmbBgStyle_ = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbBgStyle)), hInst_, nullptr);
    SendMessageW(cmbBgStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"棋盘格（推荐）"));
    SendMessageW(cmbBgStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"纯深色背景"));
    SendMessageW(cmbBgStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"纯浅色背景"));

    btnHide_ = CreateWindowExW(0, L"BUTTON", L"隐藏到后台",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnHide)), hInst_, nullptr);

    btnExit_ = CreateWindowExW(0, L"BUTTON", L"完全退出程序",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnExit)), hInst_, nullptr);
}

void ControlWindow::ApplyFonts() {
    if (titleFont_) DeleteObject(titleFont_);
    if (bodyFont_)  DeleteObject(bodyFont_);
    if (smallFont_) DeleteObject(smallFont_);

    titleFont_ = CreateFontW(-Scale(20), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    bodyFont_ = CreateFontW(-Scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    smallFont_ = CreateFontW(-Scale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

    auto setF = [](HWND h, HFONT f) {
        if (h && f) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
    };
    setF(lblTitle_, titleFont_);
    setF(lblStatus_, bodyFont_);
    setF(lblGuide_, smallFont_);
    setF(chkEnabled_, bodyFont_);
    setF(chkAutoStart_, bodyFont_);
    setF(chkStartMenu_, bodyFont_);
    setF(lblBgStyle_, bodyFont_);
    setF(cmbBgStyle_, bodyFont_);
    setF(btnHide_, bodyFont_);
    setF(btnExit_, bodyFont_);
}

void ControlWindow::LayoutControls() {
    int clientW = Scale(448);
    int clientH = Scale(372);
    RECT wr = {0, 0, clientW, clientH};
    DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
    DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
    AdjustWindowRectExForDpi(&wr, style, FALSE, exStyle, dpi_);

    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;

    // Center on primary/cursor monitor
    POINT pt = {};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - winW) / 2;
    int y = mi.rcWork.top  + ((mi.rcWork.bottom - mi.rcWork.top) - winH) / 2;

    SetWindowPos(hwnd_, nullptr, x, y, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);

    int pad = Scale(22);
    int contentW = clientW - pad * 2;
    int curY = Scale(18);

    MoveWindow(lblTitle_, pad, curY, Scale(170), Scale(28), TRUE);
    MoveWindow(lblStatus_, pad + Scale(175), curY + Scale(5), contentW - Scale(175), Scale(22), TRUE);
    curY += Scale(38);

    MoveWindow(lblGuide_, pad, curY, contentW, Scale(104), TRUE);
    curY += Scale(118);

    MoveWindow(chkEnabled_, pad, curY, contentW, Scale(24), TRUE);
    curY += Scale(30);

    MoveWindow(chkAutoStart_, pad, curY, contentW, Scale(24), TRUE);
    curY += Scale(30);

    MoveWindow(chkStartMenu_, pad, curY, contentW, Scale(24), TRUE);
    curY += Scale(36);

    MoveWindow(lblBgStyle_, pad, curY, Scale(112), Scale(26), TRUE);
    MoveWindow(cmbBgStyle_, pad + Scale(116), curY, Scale(170), Scale(120), TRUE);
    curY += Scale(46);

    int btnW = Scale(136);
    int btnH = Scale(34);
    int gap  = Scale(12);
    MoveWindow(btnExit_, clientW - pad - btnW, curY, btnW, btnH, TRUE);
    MoveWindow(btnHide_, clientW - pad - btnW * 2 - gap, curY, btnW, btnH, TRUE);
}

void ControlWindow::UpdateStatusLabel() {
    if (!lblStatus_) return;
    SetWindowTextW(lblStatus_, config_.enabled ? L"● 后台运行中（无托盘）" : L"○ 已暂停预览");
}

void ControlWindow::SyncState(const AppConfig& cfg) {
    config_ = cfg;
    if (chkEnabled_) {
        SendMessageW(chkEnabled_, BM_SETCHECK, config_.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (chkAutoStart_) {
        SendMessageW(chkAutoStart_, BM_SETCHECK, IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (chkStartMenu_) {
        SendMessageW(chkStartMenu_, BM_SETCHECK, HasStartMenuShortcut() ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (cmbBgStyle_) {
        SendMessageW(cmbBgStyle_, CB_SETCURSEL, static_cast<WPARAM>(config_.bgStyle), 0);
    }
    UpdateStatusLabel();
}

void ControlWindow::ShowAndFocus() {
    if (!hwnd_) return;
    SyncState(config_);
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
}

void ControlWindow::HideToBackground() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_HIDE);
}

LRESULT CALLBACK ControlWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ControlWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<ControlWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<ControlWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ControlWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CLOSE:
            // Closing the control panel hides it silently into the background (no tray icon).
            HideToBackground();
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            ApplyFonts();
            LayoutControls();
            return 0;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            if (ctrl == lblGuide_) {
                SetBkColor(hdc, RGB(244, 246, 250));
                SetTextColor(hdc, RGB(45, 52, 66));
                return reinterpret_cast<LRESULT>(cardBrush_);
            }
            SetBkColor(hdc, GetSysColor(COLOR_WINDOW));
            if (ctrl == lblStatus_) {
                SetTextColor(hdc, config_.enabled ? RGB(20, 138, 65) : RGB(150, 90, 20));
            } else {
                SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            }
            return reinterpret_cast<LRESULT>(bgBrush_);
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);

            if (id == kIdChkEnabled && code == BN_CLICKED) {
                bool checked = (SendMessageW(chkEnabled_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                config_.enabled = checked;
                SaveConfig(config_);
                UpdateStatusLabel();
                if (callbacks_.onToggleEnabled) callbacks_.onToggleEnabled(checked);
                return 0;
            }
            if (id == kIdChkAutoStart && code == BN_CLICKED) {
                bool checked = (SendMessageW(chkAutoStart_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SetAutoStartEnabled(checked);
                SendMessageW(chkAutoStart_, BM_SETCHECK, IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                return 0;
            }
            if (id == kIdChkStartMenu && code == BN_CLICKED) {
                bool checked = (SendMessageW(chkStartMenu_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                if (checked) CreateStartMenuShortcut();
                else RemoveStartMenuShortcut();
                SendMessageW(chkStartMenu_, BM_SETCHECK, HasStartMenuShortcut() ? BST_CHECKED : BST_UNCHECKED, 0);
                return 0;
            }
            if (id == kIdCmbBgStyle && code == CBN_SELCHANGE) {
                LRESULT sel = SendMessageW(cmbBgStyle_, CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel <= static_cast<LRESULT>(BgStyle::Light)) {
                    config_.bgStyle = static_cast<BgStyle>(sel);
                    SaveConfig(config_);
                    if (callbacks_.onChangeBgStyle) callbacks_.onChangeBgStyle(config_.bgStyle);
                }
                return 0;
            }
            if (id == kIdBtnHide && code == BN_CLICKED) {
                HideToBackground();
                return 0;
            }
            if (id == kIdBtnExit && code == BN_CLICKED) {
                if (callbacks_.onExitRequested) callbacks_.onExitRequested();
                return 0;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace spacepeek
