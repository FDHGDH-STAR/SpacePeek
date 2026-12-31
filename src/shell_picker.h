#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace spacepeek {

struct ShellFocusInfo {
    bool isSupportedContext = false;
    bool isDesktop = false;
    bool cursorOverFileList = false;
    HWND topHwnd = nullptr;
    HWND defViewHwnd = nullptr;
    HWND listCtrlHwnd = nullptr;
    POINT cursorScreenPt = {};
};

struct SiblingItem {
    std::wstring path;
    std::wstring displayName;       // Explorer display name (SHGDN_NORMAL) matching UIA Name
    std::vector<uint8_t> childPidl; // Raw ITEMID_CHILD bytes for exact IShellView::SelectItem
};

// Initializes / cleans up shared UI Automation helper on the main STA thread.
void InitShellPicker();
void ShutdownShellPicker();

// Fast, non-COM check safe to call inside WH_KEYBOARD_LL (< 0.1ms).
// Returns supported context if foreground is Explorer/Desktop, focus is NOT an input/edit box,
// and either cursor is hovering over a file list OR focus is inside a file list.
ShellFocusInfo CheckShellFileListFocus();

// Fast check for whether the foreground window is the active source Explorer/Desktop file list
// (excluding rename/address/search boxes), used when preview is pinned.
bool IsForegroundSourceShell(HWND sourceTopHwnd);

// Returns true if the file extension is a supported image format.
bool IsSupportedImageExtension(const std::wstring& path);

// Resolves the image to preview:
// 1. If cursor is hovering over an item in Explorer/Desktop, resolves that hovered item.
//    (If hovering over a non-image item, returns false rather than showing an unrelated selection.)
// 2. If cursor is over blank area / outside items, falls back to the currently selected image.
// Also populates `outSiblings` in Explorer's exact visual view order and `outIndex`.
bool ResolvePreviewTarget(
    const ShellFocusInfo& focus,
    std::vector<SiblingItem>& outSiblings,
    size_t& outIndex,
    bool& outFromHover);

// Updates the active Explorer/Desktop selection & focus highlight to match `item`.
bool SelectShellSibling(const ShellFocusInfo& focus, const SiblingItem& item);

// Safely moves a file to the Windows Recycle Bin (recoverable, no confirmation popup).
bool MoveFileToRecycleBin(const std::wstring& path);

} // namespace spacepeek
