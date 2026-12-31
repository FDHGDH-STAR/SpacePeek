#pragma once

#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace spacepeek {

inline constexpr wchar_t kAppName[] = L"SpacePeek";
inline constexpr wchar_t kMutexName[] = L"Local\\SpacePeek_SingleInstance_Mutex_v1";
inline constexpr wchar_t kControlWndClass[] = L"SpacePeek_ControlWindow_Class";
inline constexpr wchar_t kPreviewWndClass[] = L"SpacePeek_PreviewWindow_Class";

// Custom window messages
inline constexpr UINT WM_APP_SHOW_CONTROL   = WM_APP + 1;
inline constexpr UINT WM_APP_SPACE_DOWN     = WM_APP + 2;
inline constexpr UINT WM_APP_SPACE_UP       = WM_APP + 3;
inline constexpr UINT WM_APP_PREVIEW_KEY    = WM_APP + 4;
inline constexpr UINT WM_APP_PREVIEW_WHEEL  = WM_APP + 5;
inline constexpr UINT WM_APP_IMAGE_LOADED   = WM_APP + 6;
inline constexpr UINT WM_APP_IMAGE_FAILED   = WM_APP + 7;
inline constexpr UINT WM_APP_DELETE_CURRENT = WM_APP + 8;

enum class BgStyle : int {
    Checkerboard = 0,
    Dark = 1,
    Light = 2,
};

struct AppConfig {
    bool enabled = true;
    BgStyle bgStyle = BgStyle::Checkerboard;
};

struct ImageFrame {
    UINT width = 0;
    UINT height = 0;
    UINT delayMs = 100;
    std::vector<uint8_t> pixels; // 32bpp PBGRA (premultiplied BGRA)
};

struct DecodedImage {
    uint64_t requestId = 0;
    std::wstring path;
    std::wstring fileName;
    UINT originalWidth = 0;
    UINT originalHeight = 0;
    UINT decodedWidth = 0;
    UINT decodedHeight = 0;
    uint64_t fileSizeBytes = 0;
    bool isAnimated = false;
    std::vector<ImageFrame> frames;
};

inline bool IsSystemDarkMode() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &value,
            &size) == ERROR_SUCCESS) {
        return value == 0;
    }
    return false;
}

inline std::wstring GetExecutablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

} // namespace spacepeek
