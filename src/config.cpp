#include "config.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>

namespace spacepeek {

namespace {
constexpr wchar_t kConfigRegPath[] = L"Software\\SpacePeek";
constexpr wchar_t kRunRegPath[]    = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[]  = L"SpacePeek";
} // namespace

AppConfig LoadConfig() {
    AppConfig cfg;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kConfigRegPath, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 1;
        DWORD size = sizeof(val);
        if (RegQueryValueExW(hKey, L"Enabled", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS) {
            cfg.enabled = (val != 0);
        }
        val = 0;
        size = sizeof(val);
        if (RegQueryValueExW(hKey, L"BgStyle", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS) {
            if (val <= static_cast<DWORD>(BgStyle::Light)) {
                cfg.bgStyle = static_cast<BgStyle>(val);
            }
        }
        RegCloseKey(hKey);
    }
    return cfg;
}

void SaveConfig(const AppConfig& cfg) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kConfigRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        DWORD enabled = cfg.enabled ? 1 : 0;
        DWORD bgStyle = static_cast<DWORD>(cfg.bgStyle);
        RegSetValueExW(hKey, L"Enabled", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&enabled), sizeof(enabled));
        RegSetValueExW(hKey, L"BgStyle", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&bgStyle), sizeof(bgStyle));
        RegCloseKey(hKey);
    }
}

bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG res = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return (res == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t));
}

bool SetAutoStartEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG res = ERROR_SUCCESS;
    if (enable) {
        std::wstring exePath = GetExecutablePath();
        std::wstring cmd = L"\"" + exePath + L"\" --background";
        res = RegSetValueExW(
            hKey,
            kRunValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        res = RegDeleteValueW(hKey, kRunValueName);
        if (res == ERROR_FILE_NOT_FOUND) res = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

std::wstring GetStartMenuShortcutPath() {
    PWSTR programsDir = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programsDir)) && programsDir) {
        result = std::wstring(programsDir) + L"\\SpacePeek.lnk";
        CoTaskMemFree(programsDir);
    }
    return result;
}

bool HasStartMenuShortcut() {
    std::wstring path = GetStartMenuShortcutPath();
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
}

bool CreateStartMenuShortcut() {
    std::wstring lnkPath = GetStartMenuShortcutPath();
    std::wstring exePath = GetExecutablePath();
    if (lnkPath.empty() || exePath.empty()) return false;

    std::wstring workDir = exePath;
    size_t slash = workDir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        workDir.resize(slash);
    }

    IShellLinkW* pShellLink = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pShellLink));
    if (FAILED(hr) || !pShellLink) return false;

    pShellLink->SetPath(exePath.c_str());
    pShellLink->SetWorkingDirectory(workDir.c_str());
    pShellLink->SetDescription(L"SpacePeek - 按住空格快速预览图片");
    pShellLink->SetIconLocation(exePath.c_str(), 0);

    IPersistFile* pPersistFile = nullptr;
    hr = pShellLink->QueryInterface(IID_PPV_ARGS(&pPersistFile));
    bool ok = false;
    if (SUCCEEDED(hr) && pPersistFile) {
        ok = SUCCEEDED(pPersistFile->Save(lnkPath.c_str(), TRUE));
        pPersistFile->Release();
    }
    pShellLink->Release();
    return ok;
}

bool RemoveStartMenuShortcut() {
    std::wstring lnkPath = GetStartMenuShortcutPath();
    if (lnkPath.empty()) return false;
    if (DeleteFileW(lnkPath.c_str())) return true;
    return GetLastError() == ERROR_FILE_NOT_FOUND;
}

} // namespace spacepeek
