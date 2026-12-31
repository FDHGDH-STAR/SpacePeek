#pragma once

#include <windows.h>

namespace spacepeek {

class InputHook {
public:
    static bool Install(HWND targetHwnd);
    static void Uninstall();

    static void SetEnabled(bool enabled);
    static void SetPreviewState(HWND previewHwnd, HWND sourceShellTopHwnd, bool visible, bool pinned);
    static bool IsSpaceHeld();

private:
    static LRESULT CALLBACK KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK MouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    static void UpdateMouseHook(bool needMouseHook);
};

} // namespace spacepeek
