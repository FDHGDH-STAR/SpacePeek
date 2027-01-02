#include "app_types.h"
#include "config.h"
#include "control_window.h"
#include "image_loader.h"
#include "input_hook.h"
#include "preview_window.h"
#include "shell_picker.h"

#include <objbase.h>
#include <windowsx.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace spacepeek {

namespace {

constexpr wchar_t kDispatchWndClass[] = L"SpacePeek_DispatchWindow_Class";
constexpr UINT_PTR kLoadingDelayTimerId = 2001;
constexpr UINT_PTR kFileWatchTimerId    = 2002;

bool FileExistsRegular(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

class AppController {
public:
    bool Init(HINSTANCE hInst, bool startSilent) {
        hInst_ = hInst;
        config_ = LoadConfig();
        InitShellPicker();

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = kDispatchWndClass;
        RegisterClassExW(&wc);

        dispatchHwnd_ = CreateWindowExW(
            0, kDispatchWndClass, kAppName, 0,
            0, 0, 0, 0, nullptr, nullptr, hInst, this);
        if (!dispatchHwnd_) return false;

        if (!preview_.Create(hInst, dispatchHwnd_)) return false;
        preview_.SetBgStyle(config_.bgStyle);

        ControlCallbacks cbs;
        cbs.onToggleEnabled = [this](bool enabled) {
            config_.enabled = enabled;
            InputHook::SetEnabled(enabled);
            if (!enabled) ClosePreview();
        };
        cbs.onChangeBgStyle = [this](BgStyle style) {
            config_.bgStyle = style;
            preview_.SetBgStyle(style);
        };
        cbs.onExitRequested = [this]() {
            PostQuitMessage(0);
        };

        if (!control_.Create(hInst, config_, std::move(cbs))) return false;

        loader_.Start(dispatchHwnd_);
        InputHook::SetEnabled(config_.enabled);
        if (!InputHook::Install(dispatchHwnd_)) {
            return false;
        }

        if (!startSilent) {
            control_.ShowAndFocus();
        }
        return true;
    }

    void Shutdown() {
        InputHook::Uninstall();
        loader_.Stop();
        preview_.Destroy();
        control_.Destroy();
        if (dispatchHwnd_) {
            DestroyWindow(dispatchHwnd_);
            dispatchHwnd_ = nullptr;
        }
        ShutdownShellPicker();
    }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        AppController* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<AppController*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->dispatchHwnd_ = hwnd;
        } else {
            self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (self) return self->HandleMessage(msg, wParam, lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void SyncHookPreviewState() {
        InputHook::SetPreviewState(
            preview_.Hwnd(),
            activeFocus_.topHwnd,
            preview_.IsVisible(),
            preview_.IsPinned());
    }

    void ClosePreview() {
        KillTimer(dispatchHwnd_, kLoadingDelayTimerId);
        KillTimer(dispatchHwnd_, kFileWatchTimerId);
        loader_.CancelAll();
        activeRequestId_ = 0;
        pendingLoadResize_ = false;
        activeFocus_ = {};
        siblings_.clear();
        siblingIndex_ = 0;
        preview_.Hide();
        SyncHookPreviewState();
    }

    void BeginLoadPath(const std::wstring& path, HWND anchorHwnd, bool resizeWindow) {
        KillTimer(dispatchHwnd_, kLoadingDelayTimerId);
        pendingAnchorHwnd_ = anchorHwnd;
        pendingLoadResize_ = resizeWindow;

        size_t slash = path.find_last_of(L"\\/");
        pendingFileName_ = (slash == std::wstring::npos) ? path : path.substr(slash + 1);

        activeRequestId_ = loader_.RequestLoad(path);
        SetTimer(dispatchHwnd_, kLoadingDelayTimerId, 180, nullptr);
    }

    void OnSpaceDown() {
        if (!config_.enabled) return;

        ShellFocusInfo focus = CheckShellFileListFocus();
        if (!focus.isSupportedContext) return;

        std::vector<SiblingItem> resolvedSiblings;
        size_t resolvedIndex = 0;
        bool fromHover = false;
        if (!ResolvePreviewTarget(focus, resolvedSiblings, resolvedIndex, fromHover)) {
            return;
        }

        activeFocus_ = focus;
        siblings_ = std::move(resolvedSiblings);
        siblingIndex_ = resolvedIndex;
        preview_.SetPinned(false);

        const auto& target = siblings_[siblingIndex_];
        // Start async decode immediately, then sync Explorer/Desktop selection if triggered by hover.
        BeginLoadPath(target.path, focus.topHwnd, true);
        if (fromHover) {
            SelectShellSibling(activeFocus_, target);
        }
        SetTimer(dispatchHwnd_, kFileWatchTimerId, 400, nullptr);
    }

    void OnSpaceUp() {
        if (preview_.IsPinned()) {
            SyncHookPreviewState();
            return;
        }
        ClosePreview();
    }

    void AdvanceAfterCurrentRemoved() {
        if (siblings_.empty()) {
            ClosePreview();
            return;
        }

        if (siblingIndex_ < siblings_.size()) {
            siblings_.erase(siblings_.begin() + static_cast<std::ptrdiff_t>(siblingIndex_));
        }

        // Skip any other already-deleted entries cleanly.
        while (!siblings_.empty()) {
            if (siblingIndex_ >= siblings_.size()) {
                siblingIndex_ = siblings_.size() - 1;
            }
            if (FileExistsRegular(siblings_[siblingIndex_].path)) {
                break;
            }
            siblings_.erase(siblings_.begin() + static_cast<std::ptrdiff_t>(siblingIndex_));
        }

        if (siblings_.empty()) {
            ClosePreview();
            return;
        }

        const auto& next = siblings_[siblingIndex_];
        SelectShellSibling(activeFocus_, next);
        BeginLoadPath(next.path, pendingAnchorHwnd_, true);
        SyncHookPreviewState();
    }

    void OnDeleteCurrent() {
        if (!preview_.IsVisible() || siblings_.empty() || siblingIndex_ >= siblings_.size()) {
            return;
        }
        std::wstring victimPath = siblings_[siblingIndex_].path;
        if (MoveFileToRecycleBin(victimPath)) {
            AdvanceAfterCurrentRemoved();
        }
    }

    void NavigateSibling(int delta) {
        if (siblings_.size() <= 1) return;

        size_t attempts = siblings_.size();
        while (!siblings_.empty() && attempts-- > 0) {
            size_t n = siblings_.size();
            siblingIndex_ = (siblingIndex_ + n + static_cast<size_t>(delta)) % n;
            if (FileExistsRegular(siblings_[siblingIndex_].path)) {
                const auto& target = siblings_[siblingIndex_];
                SelectShellSibling(activeFocus_, target);
                BeginLoadPath(target.path, pendingAnchorHwnd_, true);
                return;
            }
            // Purge stale deleted entry and continue stepping in the same direction.
            siblings_.erase(siblings_.begin() + static_cast<std::ptrdiff_t>(siblingIndex_));
            if (delta > 0 && !siblings_.empty()) {
                // Keep index aligned after erase so next +1 lands on the following item.
                siblingIndex_ = (siblingIndex_ + siblings_.size() - 1) % siblings_.size();
            }
        }

        if (siblings_.empty()) {
            ClosePreview();
        }
    }

    void OnPreviewKey(UINT vk) {
        if (!preview_.IsVisible()) return;
        switch (vk) {
            case VK_ESCAPE:
                ClosePreview();
                break;
            case 'P':
                preview_.TogglePinned();
                if (!preview_.IsPinned() && !InputHook::IsSpaceHeld()) {
                    ClosePreview();
                } else {
                    SyncHookPreviewState();
                }
                break;
            case VK_LEFT:
                NavigateSibling(-1);
                break;
            case VK_RIGHT:
                NavigateSibling(+1);
                break;
            case VK_ADD:
            case VK_OEM_PLUS:
                preview_.ZoomStep(true);
                break;
            case VK_SUBTRACT:
            case VK_OEM_MINUS:
                preview_.ZoomStep(false);
                break;
            case '0':
            case VK_NUMPAD0:
                preview_.ResetZoomToFit();
                break;
            default:
                break;
        }
    }

    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_APP_SHOW_CONTROL:
                control_.ShowAndFocus();
                return 0;

            case WM_APP_SPACE_DOWN:
                OnSpaceDown();
                return 0;

            case WM_APP_SPACE_UP:
                OnSpaceUp();
                return 0;

            case WM_APP_PREVIEW_KEY:
                OnPreviewKey(static_cast<UINT>(wParam));
                return 0;

            case WM_APP_DELETE_CURRENT:
                OnDeleteCurrent();
                return 0;

            case WM_APP_PREVIEW_WHEEL: {
                short delta = static_cast<short>(wParam);
                POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                preview_.ZoomByWheel(delta, pt);
                return 0;
            }

            case WM_TIMER:
                if (wParam == kLoadingDelayTimerId) {
                    KillTimer(dispatchHwnd_, kLoadingDelayTimerId);
                    if (activeRequestId_ != 0 && (InputHook::IsSpaceHeld() || preview_.IsPinned())) {
                        preview_.ShowLoading(pendingAnchorHwnd_, pendingFileName_);
                        SyncHookPreviewState();
                    }
                    return 0;
                }
                if (wParam == kFileWatchTimerId) {
                    // Detect external deletion (e.g., user right-clicked -> Delete in Explorer while pinned)
                    if (preview_.IsVisible() && !siblings_.empty() && siblingIndex_ < siblings_.size()) {
                        if (!FileExistsRegular(siblings_[siblingIndex_].path)) {
                            AdvanceAfterCurrentRemoved();
                        }
                    } else if (!preview_.IsVisible() && activeRequestId_ == 0) {
                        KillTimer(dispatchHwnd_, kFileWatchTimerId);
                    }
                    return 0;
                }
                break;

            case WM_APP_IMAGE_LOADED: {
                uint64_t reqId = static_cast<uint64_t>(wParam);
                if (reqId != activeRequestId_) return 0;
                KillTimer(dispatchHwnd_, kLoadingDelayTimerId);
                activeRequestId_ = 0;

                if (!InputHook::IsSpaceHeld() && !preview_.IsPinned()) {
                    loader_.TakeCompletedImage(reqId);
                    return 0;
                }

                auto img = loader_.TakeCompletedImage(reqId);
                if (img) {
                    preview_.SetImage(std::move(img), pendingLoadResize_);
                    SyncHookPreviewState();
                }
                return 0;
            }

            case WM_APP_IMAGE_FAILED: {
                uint64_t reqId = static_cast<uint64_t>(wParam);
                if (reqId != activeRequestId_) return 0;
                KillTimer(dispatchHwnd_, kLoadingDelayTimerId);
                activeRequestId_ = 0;
                if (preview_.IsVisible()) {
                    preview_.ShowError(L"无法解码此图片格式");
                }
                return 0;
            }
        }
        return DefWindowProcW(dispatchHwnd_, msg, wParam, lParam);
    }

    HINSTANCE hInst_ = nullptr;
    HWND dispatchHwnd_ = nullptr;
    AppConfig config_;

    ControlWindow control_;
    PreviewWindow preview_;
    ImageLoader loader_;

    uint64_t activeRequestId_ = 0;
    HWND pendingAnchorHwnd_ = nullptr;
    std::wstring pendingFileName_;
    bool pendingLoadResize_ = true;

    ShellFocusInfo activeFocus_;
    std::vector<SiblingItem> siblings_;
    size_t siblingIndex_ = 0;
};

bool HasArg(const wchar_t* cmdLine, const wchar_t* flag) {
    return cmdLine && std::wcsstr(cmdLine, flag) != nullptr;
}

} // namespace
} // namespace spacepeek

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, spacepeek::kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!spacepeek::HasArg(lpCmdLine, L"--background")) {
            HWND existing = FindWindowW(L"SpacePeek_DispatchWindow_Class", spacepeek::kAppName);
            if (existing) {
                PostMessageW(existing, spacepeek::WM_APP_SHOW_CONTROL, 0, 0);
            }
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hrCom)) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    bool startSilent = spacepeek::HasArg(lpCmdLine, L"--background");

    spacepeek::AppController app;
    int exitCode = 0;
    if (app.Init(hInst, startSilent)) {
        MSG msg = {};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        exitCode = static_cast<int>(msg.wParam);
    } else {
        exitCode = 2;
    }

    app.Shutdown();
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return exitCode;
}
