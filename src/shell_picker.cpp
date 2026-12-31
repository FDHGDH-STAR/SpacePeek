#include "shell_picker.h"

#include <exdisp.h>
#include <ole2.h>
#include <oleacc.h>
#include <shellapi.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <uiautomation.h>
#include <algorithm>
#include <cstring>
#include <cwctype>

namespace spacepeek {

namespace {

constexpr UINT kSvgioAllViewOrder = static_cast<UINT>(SVGIO_ALLVIEW) | 0x80000000u;

IUIAutomation* g_uia = nullptr;

bool EqualsClass(HWND hwnd, const wchar_t* target) {
    if (!hwnd) return false;
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) == 0) return false;
    return _wcsicmp(cls, target) == 0;
}

HWND FindAncestorClass(HWND hwnd, const wchar_t* target, int maxDepth = 6) {
    HWND cur = hwnd;
    for (int i = 0; i < maxDepth && cur; ++i) {
        if (EqualsClass(cur, target)) return cur;
        cur = GetParent(cur);
    }
    return nullptr;
}

HWND FindListCtrlInDefView(HWND defView) {
    if (!defView) return nullptr;
    HWND h = FindWindowExW(defView, nullptr, L"DirectUIHWND", nullptr);
    if (h) return h;
    return FindWindowExW(defView, nullptr, L"SysListView32", nullptr);
}

HWND FindDesktopDefView() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (progman) {
        HWND def = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
        if (def) return def;
    }
    HWND worker = nullptr;
    while ((worker = FindWindowExW(nullptr, worker, L"WorkerW", nullptr)) != nullptr) {
        HWND def = FindWindowExW(worker, nullptr, L"SHELLDLL_DefView", nullptr);
        if (def) return def;
    }
    return nullptr;
}

struct DefViewHitSearch {
    POINT pt;
    HWND foundDefView = nullptr;
    HWND foundListCtrl = nullptr;
};

BOOL CALLBACK EnumDefViewAtPointProc(HWND h, LPARAM lParam) {
    auto* ctx = reinterpret_cast<DefViewHitSearch*>(lParam);
    if (!IsWindowVisible(h)) return TRUE;
    if (EqualsClass(h, L"SHELLDLL_DefView")) {
        RECT rc = {};
        if (GetWindowRect(h, &rc) && PtInRect(&rc, ctx->pt)) {
            ctx->foundDefView = h;
            ctx->foundListCtrl = FindListCtrlInDefView(h);
            return FALSE;
        }
    }
    return TRUE;
}

bool IsSafeNonEditableFocus(HWND focus) {
    if (!focus) return true;
    if (EqualsClass(focus, L"DirectUIHWND")) {
        return FindAncestorClass(focus, L"SHELLDLL_DefView", 4) != nullptr;
    }
    return EqualsClass(focus, L"SysListView32") ||
           EqualsClass(focus, L"SysTreeView32") ||
           EqualsClass(focus, L"SHELLDLL_DefView") ||
           EqualsClass(focus, L"ShellTabWindowClass") ||
           EqualsClass(focus, L"CabinetWClass") ||
           EqualsClass(focus, L"ExploreWClass") ||
           EqualsClass(focus, L"Progman") ||
           EqualsClass(focus, L"WorkerW");
}

std::wstring NormalizeCompareName(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        // Strip invisible Unicode bidi control characters sometimes inserted by Shell/UIA
        if (ch == 0x200E || ch == 0x200F || (ch >= 0x202A && ch <= 0x202E)) {
            continue;
        }
        out.push_back(ch);
    }
    while (!out.empty() && std::iswspace(out.front())) out.erase(out.begin());
    while (!out.empty() && std::iswspace(out.back())) out.pop_back();
    return out;
}

std::vector<uint8_t> CopyChildPidl(PCUITEMID_CHILD pidl) {
    std::vector<uint8_t> out;
    if (!pidl) return out;
    UINT sz = ILGetSize(pidl);
    if (sz >= 2) {
        out.resize(sz);
        std::memcpy(out.data(), pidl, sz);
    }
    return out;
}

std::wstring GetPidlName(IShellFolder* folder, PCUITEMID_CHILD pidl, SHGDNF flags) {
    if (!folder || !pidl) return {};
    STRRET str = {};
    if (FAILED(folder->GetDisplayNameOf(pidl, flags, &str))) {
        return {};
    }
    wchar_t buf[MAX_PATH * 4] = {};
    if (FAILED(StrRetToBufW(&str, pidl, buf, MAX_PATH * 4))) {
        return {};
    }
    return buf;
}

std::wstring ExtractFileName(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

std::wstring ExtractFileStem(const std::wstring& fileName) {
    size_t dot = fileName.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) return fileName;
    return fileName.substr(0, dot);
}

bool AcquireActiveViews(
    const ShellFocusInfo& focus,
    IShellView** outShellView,
    IFolderView** outFolderView) {
    *outShellView = nullptr;
    *outFolderView = nullptr;
    if (!focus.isSupportedContext) return false;

    IShellWindows* shellWindows = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&shellWindows))) || !shellWindows) {
        return false;
    }

    auto tryDispatch = [&](IDispatch* disp, bool requireExactDefView) -> bool {
        if (!disp) return false;
        IServiceProvider* sp = nullptr;
        if (FAILED(disp->QueryInterface(IID_PPV_ARGS(&sp))) || !sp) return false;

        bool found = false;
        IShellBrowser* browser = nullptr;
        if (SUCCEEDED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) && browser) {
            IShellView* view = nullptr;
            if (SUCCEEDED(browser->QueryActiveShellView(&view)) && view) {
                HWND viewHwnd = nullptr;
                view->GetWindow(&viewHwnd);

                bool matched = !requireExactDefView || (focus.defViewHwnd && viewHwnd == focus.defViewHwnd);
                if (!matched && !focus.defViewHwnd && viewHwnd && IsWindowVisible(viewHwnd)) {
                    matched = true;
                }

                if (matched) {
                    IFolderView* folderView = nullptr;
                    if (SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&folderView))) && folderView) {
                        *outShellView = view;
                        *outFolderView = folderView;
                        view = nullptr;
                        found = true;
                    }
                }
                if (view) view->Release();
            }
            browser->Release();
        }
        sp->Release();
        return found;
    };

    bool ok = false;
    if (focus.isDesktop) {
        VARIANT vtEmpty;
        VariantInit(&vtEmpty);
        long hwndDesktop = 0;
        IDispatch* disp = nullptr;
        if (SUCCEEDED(shellWindows->FindWindowSW(&vtEmpty, &vtEmpty, SWC_DESKTOP, &hwndDesktop, SWFO_NEEDDISPATCH, &disp)) && disp) {
            ok = tryDispatch(disp, false);
            disp->Release();
        }
    } else {
        long count = 0;
        if (SUCCEEDED(shellWindows->get_Count(&count))) {
            for (int pass = 0; pass < 2 && !ok; ++pass) {
                for (long i = 0; i < count; ++i) {
                    VARIANT idx;
                    VariantInit(&idx);
                    idx.vt = VT_I4;
                    idx.lVal = i;
                    IDispatch* disp = nullptr;
                    if (SUCCEEDED(shellWindows->Item(idx, &disp)) && disp) {
                        IWebBrowserApp* webApp = nullptr;
                        if (SUCCEEDED(disp->QueryInterface(IID_PPV_ARGS(&webApp))) && webApp) {
                            SHANDLE_PTR rawHwnd = 0;
                            if (SUCCEEDED(webApp->get_HWND(&rawHwnd)) &&
                                reinterpret_cast<HWND>(rawHwnd) == focus.topHwnd) {
                                if (tryDispatch(disp, pass == 0)) {
                                    ok = true;
                                    webApp->Release();
                                    disp->Release();
                                    break;
                                }
                            }
                            webApp->Release();
                        }
                        disp->Release();
                    }
                }
            }
        }
    }

    shellWindows->Release();
    return ok;
}

std::wstring GetSelectedPathFromFolderView(IFolderView* folderView) {
    if (!folderView) return {};

    int selCount = 0;
    if (FAILED(folderView->ItemCount(SVGIO_SELECTION, &selCount)) || selCount <= 0) {
        return {};
    }

    IShellItemArray* itemArray = nullptr;
    if (FAILED(folderView->Items(SVGIO_SELECTION, IID_PPV_ARGS(&itemArray))) || !itemArray) {
        return {};
    }

    std::wstring result;
    DWORD count = 0;
    if (SUCCEEDED(itemArray->GetCount(&count)) && count > 0) {
        std::wstring focusedPath;
        if (count > 1) {
            int focusedIdx = -1;
            if (SUCCEEDED(folderView->GetFocusedItem(&focusedIdx)) && focusedIdx >= 0) {
                PITEMID_CHILD pidl = nullptr;
                if (SUCCEEDED(folderView->Item(focusedIdx, &pidl)) && pidl) {
                    IShellFolder* folder = nullptr;
                    if (SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&folder))) && folder) {
                        focusedPath = GetPidlName(folder, pidl, SHGDN_FORPARSING);
                        folder->Release();
                    }
                    CoTaskMemFree(pidl);
                }
            }
        }

        for (DWORD i = 0; i < count; ++i) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(itemArray->GetItemAt(i, &item)) && item) {
                PWSTR fsPath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &fsPath)) && fsPath) {
                    std::wstring candidate(fsPath);
                    CoTaskMemFree(fsPath);
                    if (focusedPath.empty() || _wcsicmp(candidate.c_str(), focusedPath.c_str()) == 0) {
                        result = std::move(candidate);
                        item->Release();
                        break;
                    }
                    if (result.empty()) {
                        result = std::move(candidate);
                    }
                }
                item->Release();
            }
        }
    }

    itemArray->Release();
    return result;
}

struct HoveredItemInfo {
    bool hitListItem = false;
    std::wstring name;
    IUIAutomationElement* listItemElem = nullptr; // caller must Release()
};

// Strategy 1: UIA ElementFromPoint (fast when no tooltip is blocking).
HoveredItemInfo QueryHoveredByUiaPoint(POINT screenPt) {
    HoveredItemInfo info;
    if (!g_uia) return info;

    IUIAutomationElement* elem = nullptr;
    if (FAILED(g_uia->ElementFromPoint(screenPt, &elem)) || !elem) {
        return info;
    }

    IUIAutomationTreeWalker* walker = nullptr;
    g_uia->get_ControlViewWalker(&walker);

    IUIAutomationElement* cur = elem;
    elem = nullptr;

    for (int depth = 0; depth < 6 && cur; ++depth) {
        CONTROLTYPEID ct = 0;
        if (SUCCEEDED(cur->get_CurrentControlType(&ct)) &&
            (ct == UIA_ListItemControlTypeId || ct == UIA_DataItemControlTypeId)) {
            BSTR bName = nullptr;
            if (SUCCEEDED(cur->get_CurrentName(&bName)) && bName) {
                info.name = NormalizeCompareName(std::wstring(bName, SysStringLen(bName)));
                SysFreeString(bName);
            }
            if (!info.name.empty()) {
                info.hitListItem = true;
                info.listItemElem = cur;
                cur = nullptr;
            }
            break;
        }

        if (!walker) break;
        IUIAutomationElement* parent = nullptr;
        if (FAILED(walker->GetParentElement(cur, &parent))) {
            parent = nullptr;
        }
        cur->Release();
        cur = parent;
    }

    if (cur) cur->Release();
    if (walker) walker->Release();
    return info;
}

// Strategy 2: Single-RPC UIA FindAllBuildCache on the Explorer/Desktop file list HWND + PtInRect.
// Completely immune to Explorer hover tooltips (tooltips_class32) and DirectUIHWND ElementFromPoint quirks!
HoveredItemInfo QueryHoveredByListBounds(POINT screenPt, HWND listCtrlHwnd) {
    HoveredItemInfo info;
    if (!g_uia || !listCtrlHwnd) return info;

    IUIAutomationElement* root = nullptr;
    if (FAILED(g_uia->ElementFromHandle(listCtrlHwnd, &root)) || !root) {
        return info;
    }

    VARIANT vListItem;
    VariantInit(&vListItem);
    vListItem.vt = VT_I4;
    vListItem.lVal = UIA_ListItemControlTypeId;

    VARIANT vDataItem;
    VariantInit(&vDataItem);
    vDataItem.vt = VT_I4;
    vDataItem.lVal = UIA_DataItemControlTypeId;

    IUIAutomationCondition* c1 = nullptr;
    IUIAutomationCondition* c2 = nullptr;
    IUIAutomationCondition* cond = nullptr;
    g_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vListItem, &c1);
    g_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vDataItem, &c2);
    if (c1 && c2) {
        g_uia->CreateOrCondition(c1, c2, &cond);
    }

    IUIAutomationCacheRequest* cacheReq = nullptr;
    if (cond && SUCCEEDED(g_uia->CreateCacheRequest(&cacheReq)) && cacheReq) {
        cacheReq->AddProperty(UIA_NamePropertyId);
        cacheReq->AddProperty(UIA_BoundingRectanglePropertyId);
        cacheReq->AddProperty(UIA_LegacyIAccessibleNamePropertyId);

        IUIAutomationElementArray* arr = nullptr;
        if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, cond, cacheReq, &arr)) && arr) {
            int len = 0;
            arr->get_Length(&len);

            int64_t bestArea = INT64_MAX;
            IUIAutomationElement* bestElem = nullptr;
            std::wstring bestName;

            for (int i = 0; i < len; ++i) {
                IUIAutomationElement* item = nullptr;
                if (FAILED(arr->GetElement(i, &item)) || !item) continue;

                RECT rc = {};
                if (SUCCEEDED(item->get_CachedBoundingRectangle(&rc)) &&
                    rc.right > rc.left && rc.bottom > rc.top &&
                    PtInRect(&rc, screenPt)) {
                    int64_t area = static_cast<int64_t>(rc.right - rc.left) * static_cast<int64_t>(rc.bottom - rc.top);
                    if (area < bestArea) {
                        std::wstring name;
                        BSTR bName = nullptr;
                        if (SUCCEEDED(item->get_CachedName(&bName)) && bName) {
                            name = NormalizeCompareName(std::wstring(bName, SysStringLen(bName)));
                            SysFreeString(bName);
                        }
                        if (name.empty()) {
                            VARIANT vLegacy;
                            VariantInit(&vLegacy);
                            if (SUCCEEDED(item->GetCachedPropertyValue(UIA_LegacyIAccessibleNamePropertyId, &vLegacy)) &&
                                vLegacy.vt == VT_BSTR && vLegacy.bstrVal) {
                                name = NormalizeCompareName(std::wstring(vLegacy.bstrVal, SysStringLen(vLegacy.bstrVal)));
                            }
                            VariantClear(&vLegacy);
                        }
                        if (!name.empty()) {
                            if (bestElem) bestElem->Release();
                            bestArea = area;
                            bestElem = item;
                            bestName = std::move(name);
                            item = nullptr; // ownership transferred to bestElem
                        }
                    }
                }
                if (item) item->Release();
            }

            if (bestElem) {
                info.hitListItem = true;
                info.name = std::move(bestName);
                info.listItemElem = bestElem;
            }
            arr->Release();
        }
        cacheReq->Release();
    }

    if (cond) cond->Release();
    if (c1) c1->Release();
    if (c2) c2->Release();
    root->Release();
    return info;
}

// Strategy 3: MSAA AccessibleObjectFromPoint fallback.
HoveredItemInfo QueryHoveredByMsaa(POINT screenPt) {
    HoveredItemInfo info;
    IAccessible* acc = nullptr;
    VARIANT varChild;
    VariantInit(&varChild);
    if (FAILED(AccessibleObjectFromPoint(screenPt, &acc, &varChild)) || !acc) {
        return info;
    }

    auto readRole = [](IAccessible* a, VARIANT v) -> LONG {
        VARIANT vr;
        VariantInit(&vr);
        LONG role = 0;
        if (SUCCEEDED(a->get_accRole(v, &vr)) && vr.vt == VT_I4) {
            role = vr.lVal;
        }
        VariantClear(&vr);
        return role;
    };

    IAccessible* cur = acc;
    VARIANT curVar = varChild;
    for (int depth = 0; depth < 4 && cur; ++depth) {
        if (readRole(cur, curVar) == ROLE_SYSTEM_LISTITEM) {
            BSTR bName = nullptr;
            if (SUCCEEDED(cur->get_accName(curVar, &bName)) && bName) {
                info.name = NormalizeCompareName(std::wstring(bName, SysStringLen(bName)));
                SysFreeString(bName);
                info.hitListItem = !info.name.empty();
            }
            break;
        }
        if (curVar.vt == VT_I4 && curVar.lVal != CHILDID_SELF) {
            VariantClear(&curVar);
            curVar.vt = VT_I4;
            curVar.lVal = CHILDID_SELF;
            continue;
        }
        IDispatch* parentDisp = nullptr;
        IAccessible* parentAcc = nullptr;
        if (SUCCEEDED(cur->get_accParent(&parentDisp)) && parentDisp) {
            parentDisp->QueryInterface(IID_PPV_ARGS(&parentAcc));
            parentDisp->Release();
        }
        cur->Release();
        VariantClear(&curVar);
        curVar.vt = VT_I4;
        curVar.lVal = CHILDID_SELF;
        cur = parentAcc;
    }

    if (cur) cur->Release();
    VariantClear(&curVar);
    return info;
}

HoveredItemInfo QueryHoveredListItem(POINT screenPt, HWND listCtrlHwnd, HWND defViewHwnd) {
    // 1. Direct bounding-box check on the Explorer/Desktop file list HWND (tooltip-proof & Win11-proof!)
    if (listCtrlHwnd) {
        HoveredItemInfo byBounds = QueryHoveredByListBounds(screenPt, listCtrlHwnd);
        if (byBounds.hitListItem) return byBounds;
    }
    if (defViewHwnd && defViewHwnd != listCtrlHwnd) {
        HoveredItemInfo byDef = QueryHoveredByListBounds(screenPt, defViewHwnd);
        if (byDef.hitListItem) return byDef;
    }

    // 2. Fallback to UIA ElementFromPoint
    HoveredItemInfo byPoint = QueryHoveredByUiaPoint(screenPt);
    if (byPoint.hitListItem) return byPoint;

    // 3. Fallback to MSAA AccessibleObjectFromPoint
    return QueryHoveredByMsaa(screenPt);
}

bool MatchesHoveredName(const SiblingItem& item, const std::wstring& hoveredName) {
    if (!item.displayName.empty() && _wcsicmp(item.displayName.c_str(), hoveredName.c_str()) == 0) {
        return true;
    }
    std::wstring fileName = ExtractFileName(item.path);
    if (_wcsicmp(fileName.c_str(), hoveredName.c_str()) == 0) {
        return true;
    }
    std::wstring stem = ExtractFileStem(fileName);
    return _wcsicmp(stem.c_str(), hoveredName.c_str()) == 0;
}

} // namespace

void InitShellPicker() {
    if (!g_uia) {
        CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_uia));
    }
}

void ShutdownShellPicker() {
    if (g_uia) {
        g_uia->Release();
        g_uia = nullptr;
    }
}

ShellFocusInfo CheckShellFileListFocus() {
    ShellFocusInfo info;
    HWND fg = GetForegroundWindow();
    if (!fg) return info;

    bool isExplorer = EqualsClass(fg, L"CabinetWClass") || EqualsClass(fg, L"ExploreWClass");
    bool isDesktop  = EqualsClass(fg, L"Progman") || EqualsClass(fg, L"WorkerW");
    if (!isExplorer && !isDesktop) return info;

    DWORD threadId = GetWindowThreadProcessId(fg, nullptr);
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (!GetGUIThreadInfo(threadId, &gti)) return info;

    if (!IsSafeNonEditableFocus(gti.hwndFocus)) {
        return info;
    }

    POINT cursorPt = {};
    GetCursorPos(&cursorPt);
    info.cursorScreenPt = cursorPt;

    // 1. Check if cursorPt falls inside the visible SHELLDLL_DefView rect of the foreground Explorer/Desktop.
    //    Using DefView's bounding rect makes detection 100% immune to Explorer tooltips (tooltips_class32)!
    if (isDesktop) {
        HWND deskDefView = FindDesktopDefView();
        if (deskDefView && IsWindowVisible(deskDefView)) {
            RECT rc = {};
            if (GetWindowRect(deskDefView, &rc) && PtInRect(&rc, cursorPt)) {
                info.isSupportedContext = true;
                info.isDesktop = true;
                info.cursorOverFileList = true;
                info.topHwnd = fg;
                info.defViewHwnd = deskDefView;
                info.listCtrlHwnd = FindListCtrlInDefView(deskDefView);
                return info;
            }
        }
    } else {
        DefViewHitSearch search;
        search.pt = cursorPt;
        EnumChildWindows(fg, EnumDefViewAtPointProc, reinterpret_cast<LPARAM>(&search));
        if (search.foundDefView) {
            info.isSupportedContext = true;
            info.isDesktop = false;
            info.cursorOverFileList = true;
            info.topHwnd = fg;
            info.defViewHwnd = search.foundDefView;
            info.listCtrlHwnd = search.foundListCtrl;
            return info;
        }
    }

    // 2. Fallback: cursor is outside file list, check if keyboard focus is inside a file list.
    HWND focus = gti.hwndFocus;
    bool isFocusList = EqualsClass(focus, L"DirectUIHWND") || EqualsClass(focus, L"SysListView32");
    if (isFocusList) {
        HWND defView = FindAncestorClass(focus, L"SHELLDLL_DefView", 4);
        if (defView) {
            info.isSupportedContext = true;
            info.isDesktop = isDesktop;
            info.cursorOverFileList = false;
            info.topHwnd = fg;
            info.defViewHwnd = defView;
            info.listCtrlHwnd = focus;
        }
    }

    return info;
}

bool IsForegroundSourceShell(HWND sourceTopHwnd) {
    if (!sourceTopHwnd) return false;
    HWND fg = GetForegroundWindow();
    if (!fg) return false;

    bool match = (fg == sourceTopHwnd);
    if (!match) {
        bool srcDesk = EqualsClass(sourceTopHwnd, L"Progman") || EqualsClass(sourceTopHwnd, L"WorkerW");
        bool fgDesk  = EqualsClass(fg, L"Progman") || EqualsClass(fg, L"WorkerW");
        match = srcDesk && fgDesk;
    }
    if (!match) return false;

    DWORD threadId = GetWindowThreadProcessId(fg, nullptr);
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (!GetGUIThreadInfo(threadId, &gti)) return false;

    return IsSafeNonEditableFocus(gti.hwndFocus);
}

bool IsSupportedImageExtension(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= path.size()) return false;
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos && dot < slash) return false;

    std::wstring ext = path.substr(dot + 1);
    for (auto& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));

    static const wchar_t* kExts[] = {
        L"png", L"jpg", L"jpeg", L"jpe", L"jfif",
        L"bmp", L"dib", L"gif", L"tif", L"tiff",
        L"ico", L"webp", L"wdp", L"hdp", L"jxr",
        L"heic", L"heif", L"avif", L"dds"
    };
    for (const wchar_t* e : kExts) {
        if (ext == e) return true;
    }
    return false;
}

bool ResolvePreviewTarget(
    const ShellFocusInfo& focus,
    std::vector<SiblingItem>& outSiblings,
    size_t& outIndex,
    bool& outFromHover) {
    outSiblings.clear();
    outIndex = 0;
    outFromHover = false;

    if (!focus.isSupportedContext) return false;

    HoveredItemInfo hovered;
    if (focus.cursorOverFileList) {
        hovered = QueryHoveredListItem(focus.cursorScreenPt, focus.listCtrlHwnd, focus.defViewHwnd);
    }

    IShellView* shellView = nullptr;
    IFolderView* folderView = nullptr;
    if (!AcquireActiveViews(focus, &shellView, &folderView)) {
        if (hovered.listItemElem) hovered.listItemElem->Release();
        return false;
    }

    IShellFolder* folder = nullptr;
    if (FAILED(folderView->GetFolder(IID_PPV_ARGS(&folder))) || !folder) {
        if (hovered.listItemElem) hovered.listItemElem->Release();
        folderView->Release();
        shellView->Release();
        return false;
    }

    std::vector<SiblingItem> imageItems;
    std::vector<size_t> hoverMatches;

    auto processPidl = [&](PCUITEMID_CHILD pidl) {
        std::wstring path = GetPidlName(folder, pidl, SHGDN_FORPARSING);
        if (path.empty() || !IsSupportedImageExtension(path)) return;

        SiblingItem item;
        item.path = std::move(path);
        item.displayName = NormalizeCompareName(GetPidlName(folder, pidl, SHGDN_NORMAL));
        item.childPidl = CopyChildPidl(pidl);

        size_t idx = imageItems.size();
        if (hovered.hitListItem && MatchesHoveredName(item, hovered.name)) {
            hoverMatches.push_back(idx);
        }
        imageItems.push_back(std::move(item));
    };

    IEnumIDList* enumIds = nullptr;
    if (SUCCEEDED(folderView->Items(kSvgioAllViewOrder, IID_PPV_ARGS(&enumIds))) && enumIds) {
        PITEMID_CHILD pidl = nullptr;
        ULONG fetched = 0;
        while (enumIds->Next(1, &pidl, &fetched) == S_OK && fetched == 1 && pidl) {
            processPidl(pidl);
            CoTaskMemFree(pidl);
            pidl = nullptr;
        }
        enumIds->Release();
    } else {
        int count = 0;
        if (SUCCEEDED(folderView->ItemCount(SVGIO_ALLVIEW, &count)) && count > 0) {
            for (int i = 0; i < count; ++i) {
                PITEMID_CHILD pidl = nullptr;
                if (SUCCEEDED(folderView->Item(i, &pidl)) && pidl) {
                    processPidl(pidl);
                    CoTaskMemFree(pidl);
                }
            }
        }
    }

    bool resolved = false;

    if (hovered.hitListItem) {
        if (hoverMatches.size() == 1) {
            outIndex = hoverMatches[0];
            outFromHover = true;
            resolved = true;
        } else if (hoverMatches.size() > 1 && hovered.listItemElem) {
            ISelectionItemProvider* selProv = nullptr;
            if (SUCCEEDED(hovered.listItemElem->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&selProv))) && selProv) {
                selProv->Select();
                selProv->Release();
                std::wstring exactPath = GetSelectedPathFromFolderView(folderView);
                for (size_t idx : hoverMatches) {
                    if (_wcsicmp(imageItems[idx].path.c_str(), exactPath.c_str()) == 0) {
                        outIndex = idx;
                        outFromHover = true;
                        resolved = true;
                        break;
                    }
                }
            }
            if (!resolved) {
                outIndex = hoverMatches[0];
                outFromHover = true;
                resolved = true;
            }
        }
    } else {
        std::wstring selPath = GetSelectedPathFromFolderView(folderView);
        if (!selPath.empty() && IsSupportedImageExtension(selPath)) {
            for (size_t i = 0; i < imageItems.size(); ++i) {
                if (_wcsicmp(imageItems[i].path.c_str(), selPath.c_str()) == 0) {
                    outIndex = i;
                    outFromHover = false;
                    resolved = true;
                    break;
                }
            }
        }
    }

    if (resolved) {
        DWORD attr = GetFileAttributesW(imageItems[outIndex].path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            resolved = false;
        }
    }

    if (resolved) {
        outSiblings = std::move(imageItems);
    }

    if (hovered.listItemElem) hovered.listItemElem->Release();
    folder->Release();
    folderView->Release();
    shellView->Release();
    return resolved;
}

bool SelectShellSibling(const ShellFocusInfo& focus, const SiblingItem& item) {
    if (!focus.isSupportedContext) return false;

    IShellView* shellView = nullptr;
    IFolderView* folderView = nullptr;
    if (!AcquireActiveViews(focus, &shellView, &folderView)) {
        return false;
    }

    bool ok = false;
    constexpr UINT kSelectFlags =
        SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_FOCUSED | SVSI_ENSUREVISIBLE;

    if (!item.childPidl.empty()) {
        auto pidl = reinterpret_cast<PCUITEMID_CHILD>(item.childPidl.data());
        ok = SUCCEEDED(shellView->SelectItem(pidl, kSelectFlags));
    }

    if (!ok && !item.path.empty()) {
        IShellFolder* folder = nullptr;
        if (SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&folder))) && folder) {
            std::wstring name = ExtractFileName(item.path);
            PIDLIST_RELATIVE relPidl = nullptr;
            if (SUCCEEDED(folder->ParseDisplayName(nullptr, nullptr, const_cast<LPWSTR>(name.c_str()), nullptr, &relPidl, nullptr)) && relPidl) {
                ok = SUCCEEDED(shellView->SelectItem(relPidl, kSelectFlags));
                CoTaskMemFree(relPidl);
            }
            folder->Release();
        }
    }

    folderView->Release();
    shellView->Release();
    return ok;
}

bool MoveFileToRecycleBin(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring doubleNull = path;
    doubleNull.push_back(L'\0');
    doubleNull.push_back(L'\0');

    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = doubleNull.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;

    int res = SHFileOperationW(&op);
    if (res == 0 && !op.fAnyOperationsAborted) {
        return true;
    }
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
}

} // namespace spacepeek
