#include "input_hook.h"
#include "app_types.h"
#include "shell_picker.h"

#include <atomic>

namespace spacepeek {

namespace {

HHOOK g_kbHook = nullptr;
HHOOK g_mouseHook = nullptr;
HWND  g_targetHwnd = nullptr;
HWND  g_previewHwnd = nullptr;
HWND  g_sourceShellTopHwnd = nullptr;

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_previewVisible{false};
std::atomic<bool> g_previewPinned{false};
std::atomic<bool> g_spaceHeld{false};

bool HasModifierDown() {
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_LWIN)    & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_RWIN)    & 0x8000) != 0;
}

} // namespace

bool InputHook::Install(HWND targetHwnd) {
    g_targetHwnd = targetHwnd;
    if (!g_kbHook) {
        g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, GetModuleHandleW(nullptr), 0);
    }
    return g_kbHook != nullptr;
}

void InputHook::Uninstall() {
    UpdateMouseHook(false);
    if (g_kbHook) {
        UnhookWindowsHookEx(g_kbHook);
        g_kbHook = nullptr;
    }
    g_spaceHeld.store(false);
}

void InputHook::SetEnabled(bool enabled) {
    g_enabled.store(enabled);
    if (!enabled) {
        g_spaceHeld.store(false);
    }
}

void InputHook::SetPreviewState(HWND previewHwnd, HWND sourceShellTopHwnd, bool visible, bool pinned) {
    g_previewHwnd = previewHwnd;
    g_sourceShellTopHwnd = visible ? sourceShellTopHwnd : nullptr;
    g_previewVisible.store(visible);
    g_previewPinned.store(pinned);
    UpdateMouseHook(visible);
}

bool InputHook::IsSpaceHeld() {
    return g_spaceHeld.load();
}

void InputHook::UpdateMouseHook(bool needMouseHook) {
    if (needMouseHook && !g_mouseHook) {
        g_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(nullptr), 0);
    } else if (!needMouseHook && g_mouseHook) {
        UnhookWindowsHookEx(g_mouseHook);
        g_mouseHook = nullptr;
    }
}

LRESULT CALLBACK InputHook::KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode != HC_ACTION || !lParam) {
        return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
    }

    const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (kb->flags & LLKHF_INJECTED) {
        return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
    }

    const bool isKeyDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    const bool isKeyUp   = (wParam == WM_KEYUP   || wParam == WM_SYSKEYUP);

    // Handle Spacebar press/release
    if (kb->vkCode == VK_SPACE) {
        if (isKeyDown) {
            if (!g_enabled.load()) {
                return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
            }
            if (g_spaceHeld.load()) {
                return 1;
            }
            if (HasModifierDown()) {
                return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
            }
            // If preview is currently pinned and focused, Space closes it.
            if (g_previewVisible.load() && g_previewPinned.load() &&
                g_previewHwnd && GetForegroundWindow() == g_previewHwnd) {
                PostMessageW(g_targetHwnd, WM_APP_PREVIEW_KEY, VK_ESCAPE, 0);
                return 1;
            }
            ShellFocusInfo focus = CheckShellFileListFocus();
            if (focus.isSupportedContext) {
                g_spaceHeld.store(true);
                PostMessageW(g_targetHwnd, WM_APP_SPACE_DOWN, 0, 0);
                return 1;
            }
        } else if (isKeyUp) {
            if (g_spaceHeld.exchange(false)) {
                PostMessageW(g_targetHwnd, WM_APP_SPACE_UP, 0, 0);
                return 1;
            }
        }
        return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
    }

    // Handle preview navigation, deletion & control keys while preview is visible.
    // Works when:
    //  1) Space is held, OR
    //  2) Preview window itself is focused, OR
    //  3) Preview is pinned AND user is focused on the source Explorer/Desktop file list (not typing in search/rename).
    if (isKeyDown && g_previewVisible.load()) {
        bool activeHold = g_spaceHeld.load();
        bool previewFocused = (g_previewHwnd && GetForegroundWindow() == g_previewHwnd);
        bool pinnedInSourceShell = (g_previewPinned.load() && IsForegroundSourceShell(g_sourceShellTopHwnd));

        if (activeHold || previewFocused || pinnedInSourceShell) {
            if (!HasModifierDown()) {
                if (kb->vkCode == VK_DELETE) {
                    PostMessageW(g_targetHwnd, WM_APP_DELETE_CURRENT, 0, 0);
                    return 1;
                }
                switch (kb->vkCode) {
                    case VK_LEFT:
                    case VK_RIGHT:
                    case VK_ESCAPE:
                    case 'P':
                    case VK_ADD:
                    case VK_SUBTRACT:
                    case VK_OEM_PLUS:
                    case VK_OEM_MINUS:
                    case '0':
                    case VK_NUMPAD0:
                        PostMessageW(g_targetHwnd, WM_APP_PREVIEW_KEY, kb->vkCode, 0);
                        return 1;
                    default:
                        break;
                }
            }
        }
    }

    return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
}

LRESULT CALLBACK InputHook::MouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode != HC_ACTION || !lParam || !g_previewVisible.load() || !g_previewHwnd) {
        return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);
    }

    if (wParam == WM_MOUSEWHEEL) {
        const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        short delta = static_cast<short>(HIWORD(ms->mouseData));

        RECT rc = {};
        GetWindowRect(g_previewHwnd, &rc);
        bool cursorInside = PtInRect(&rc, ms->pt) != FALSE;

        // While holding Space (unpinned), zoom from anywhere on screen.
        // While pinned, only zoom when cursor is inside the preview window.
        if (g_spaceHeld.load() || cursorInside) {
            LPARAM packedPt = MAKELPARAM(static_cast<SHORT>(ms->pt.x), static_cast<SHORT>(ms->pt.y));
            PostMessageW(g_targetHwnd, WM_APP_PREVIEW_WHEEL, static_cast<WPARAM>(delta), packedPt);
            return 1;
        }
    }

    return CallNextHookEx(g_mouseHook, nCode, wParam, lParam);
}

} // namespace spacepeek
