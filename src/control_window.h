#pragma once

#include "app_types.h"
#include <functional>

namespace spacepeek {

struct ControlCallbacks {
    std::function<void(bool enabled)> onToggleEnabled;
    std::function<void(BgStyle style)> onChangeBgStyle;
    std::function<void()> onExitRequested;
};

class ControlWindow {
public:
    ControlWindow();
    ~ControlWindow();

    bool Create(HINSTANCE hInst, const AppConfig& initialCfg, ControlCallbacks callbacks);
    void Destroy();

    HWND Hwnd() const { return hwnd_; }
    void ShowAndFocus();
    void HideToBackground();
    void SyncState(const AppConfig& cfg);

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls();
    void LayoutControls();
    void UpdateStatusLabel();
    void ApplyFonts();
    int Scale(int px) const;

    HWND hwnd_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    UINT dpi_ = 96;
    AppConfig config_;
    ControlCallbacks callbacks_;

    HFONT titleFont_ = nullptr;
    HFONT bodyFont_ = nullptr;
    HFONT smallFont_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH cardBrush_ = nullptr;

    HWND lblTitle_ = nullptr;
    HWND lblStatus_ = nullptr;
    HWND lblGuide_ = nullptr;
    HWND chkEnabled_ = nullptr;
    HWND chkAutoStart_ = nullptr;
    HWND chkStartMenu_ = nullptr;
    HWND lblBgStyle_ = nullptr;
    HWND cmbBgStyle_ = nullptr;
    HWND btnHide_ = nullptr;
    HWND btnExit_ = nullptr;
};

} // namespace spacepeek
