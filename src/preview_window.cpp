#include "preview_window.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace spacepeek {

namespace {

constexpr UINT_PTR kAnimTimerId = 1001;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwcpRound = 2;
constexpr DWORD kDwmwaBorderColor = 34;

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

} // namespace

PreviewWindow::PreviewWindow() = default;

PreviewWindow::~PreviewWindow() {
    Destroy();
}

float PreviewWindow::DpiScale() const {
    if (!hwnd_) return 1.0f;
    UINT dpi = GetDpiForWindow(hwnd_);
    return (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
}

bool PreviewWindow::Create(HINSTANCE hInst, HWND ownerDispatchHwnd) {
    ownerHwnd_ = ownerDispatchHwnd;
    darkMode_ = IsSystemDarkMode();

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwriteFactory_)))) {
        return false;
    }

    dwriteFactory_->CreateTextFormat(
        L"Microsoft YaHei UI", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        15.0f, L"zh-CN", &msgFont_);
    if (msgFont_) {
        msgFont_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        msgFont_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPreviewWndClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kPreviewWndClass,
        L"SpacePeek Preview",
        WS_POPUP,
        CW_USEDEFAULT, CW_USEDEFAULT, 640, 480,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    // Enable Windows 11 rounded corners and subtle border
    DWORD cornerPref = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &cornerPref, sizeof(cornerPref));
    COLORREF borderCol = RGB(70, 70, 78);
    DwmSetWindowAttribute(hwnd_, kDwmwaBorderColor, &borderCol, sizeof(borderCol));

    return true;
}

void PreviewWindow::Destroy() {
    Hide();
    DiscardDirect2DResources();
    SafeRelease(msgFont_);
    SafeRelease(dwriteFactory_);
    SafeRelease(d2dFactory_);
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void PreviewWindow::SetBgStyle(BgStyle style) {
    bgStyle_ = style;
    if (rt_) {
        RebuildCheckerBrush();
        if (visible_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

bool PreviewWindow::EnsureDirect2DResources() {
    if (!hwnd_ || !d2dFactory_) return false;
    if (rt_) return true;

    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU(
        std::max<UINT>(1, static_cast<UINT>(rc.right - rc.left)),
        std::max<UINT>(1, static_cast<UINT>(rc.bottom - rc.top)));

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
    UINT dpi = GetDpiForWindow(hwnd_);
    if (dpi > 0) {
        rtProps.dpiX = static_cast<float>(dpi);
        rtProps.dpiY = static_cast<float>(dpi);
    }

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps =
        D2D1::HwndRenderTargetProperties(hwnd_, sz, D2D1_PRESENT_OPTIONS_NONE);

    if (FAILED(d2dFactory_->CreateHwndRenderTarget(rtProps, hwndProps, &rt_)) || !rt_) {
        return false;
    }

    rt_->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, 0.96f), &textBrush_);
    rt_->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.08f, 0.10f, 0.80f), &hudBgBrush_);
    rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f), &borderBrush_);
    rt_->CreateSolidColorBrush(D2D1::ColorF(0.28f, 0.62f, 1.0f, 0.95f), &accentBrush_);
    RebuildCheckerBrush();

    if (image_) {
        UploadCurrentImageBitmaps();
    }
    return true;
}

void PreviewWindow::DiscardDirect2DResources() {
    ReleaseImageBitmaps();
    SafeRelease(checkerBrush_);
    SafeRelease(accentBrush_);
    SafeRelease(borderBrush_);
    SafeRelease(hudBgBrush_);
    SafeRelease(textBrush_);
    SafeRelease(rt_);
}

void PreviewWindow::RebuildCheckerBrush() {
    SafeRelease(checkerBrush_);
    if (!rt_) return;

    // 16x16 subtle checkerboard tile
    constexpr UINT tile = 16;
    constexpr UINT half = 8;
    uint32_t pixels[tile * tile];
    // Dark-ish neutral checkerboard looks clean on both light and dark images
    uint32_t c1 = darkMode_ ? 0xFF23252A : 0xFFE6E8EC;
    uint32_t c2 = darkMode_ ? 0xFF2D3037 : 0xFFD4D7DE;
    for (UINT y = 0; y < tile; ++y) {
        for (UINT x = 0; x < tile; ++x) {
            bool odd = ((x < half) ^ (y < half));
            pixels[y * tile + x] = odd ? c1 : c2;
        }
    }

    ID2D1Bitmap* tileBmp = nullptr;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (SUCCEEDED(rt_->CreateBitmap(D2D1::SizeU(tile, tile), pixels, tile * 4, props, &tileBmp)) && tileBmp) {
        D2D1_BITMAP_BRUSH_PROPERTIES bProps =
            D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        rt_->CreateBitmapBrush(tileBmp, bProps, &checkerBrush_);
        tileBmp->Release();
    }
}

void PreviewWindow::ReleaseImageBitmaps() {
    for (auto* bmp : frameBitmaps_) {
        if (bmp) bmp->Release();
    }
    frameBitmaps_.clear();
}

void PreviewWindow::UploadCurrentImageBitmaps() {
    ReleaseImageBitmaps();
    if (!rt_ || !image_ || image_->frames.empty()) return;

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

    frameBitmaps_.reserve(image_->frames.size());
    for (const auto& f : image_->frames) {
        ID2D1Bitmap* bmp = nullptr;
        if (!f.pixels.empty() &&
            SUCCEEDED(rt_->CreateBitmap(
                D2D1::SizeU(f.width, f.height),
                f.pixels.data(),
                f.width * 4,
                props,
                &bmp)) && bmp) {
            frameBitmaps_.push_back(bmp);
        } else {
            frameBitmaps_.push_back(nullptr);
        }
    }
}

void PreviewWindow::PositionWindowForImage(HWND anchorWindow, UINT imgW, UINT imgH) {
    HMONITOR hMon = nullptr;
    if (anchorWindow && IsWindow(anchorWindow)) {
        hMon = MonitorFromWindow(anchorWindow, MONITOR_DEFAULTTONEAREST);
    } else {
        POINT pt = {};
        GetCursorPos(&pt);
        hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    }

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);
    RECT work = mi.rcWork;

    int workW = work.right - work.left;
    int workH = work.bottom - work.top;
    int maxW = static_cast<int>(workW * 0.84);
    int maxH = static_cast<int>(workH * 0.84);
    int minW = std::min(280, maxW);
    int minH = std::min(200, maxH);

    int targetW = std::min(420, maxW);
    int targetH = std::min(300, maxH);

    if (imgW > 0 && imgH > 0) {
        double scale = std::min(
            static_cast<double>(maxW) / static_cast<double>(imgW),
            static_cast<double>(maxH) / static_cast<double>(imgH));
        if (scale < 1.0) {
            targetW = std::max(minW, static_cast<int>(std::round(imgW * scale)));
            targetH = std::max(minH, static_cast<int>(std::round(imgH * scale)));
        } else {
            // Fit tightly to image pixels without extra border padding; keep min frame for tiny icons
            targetW = std::clamp(static_cast<int>(imgW), minW, maxW);
            targetH = std::clamp(static_cast<int>(imgH), minH, maxH);
        }
    }

    int x = work.left + (workW - targetW) / 2;
    int y = work.top + (workH - targetH) / 2;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, targetW, targetH, SWP_NOACTIVATE);
    if (rt_) {
        UINT dpi = GetDpiForWindow(hwnd_);
        if (dpi > 0) rt_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
        rt_->Resize(D2D1::SizeU(static_cast<UINT>(targetW), static_cast<UINT>(targetH)));
    }
}

void PreviewWindow::FitImageToViewport() {
    if (!image_ || image_->decodedWidth == 0 || image_->decodedHeight == 0 || !hwnd_) {
        zoom_ = fitZoom_ = 1.0;
        panX_ = panY_ = 0.0;
        return;
    }

    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    float scale = DpiScale();
    double viewW = std::max(1.0, (rc.right - rc.left) / static_cast<double>(scale));
    double viewH = std::max(1.0, (rc.bottom - rc.top) / static_cast<double>(scale));

    // Convert decoded pixels to DIPs at 100% physical pixel ratio: 1 image px = 1/scale DIP
    double imgDipW = image_->decodedWidth / static_cast<double>(scale);
    double imgDipH = image_->decodedHeight / static_cast<double>(scale);

    double sx = viewW / imgDipW;
    double sy = viewH / imgDipH;
    fitZoom_ = std::min(1.0, std::min(sx, sy));
    zoom_ = fitZoom_;
    panX_ = 0.0;
    panY_ = 0.0;
}

void PreviewWindow::ClampPan() {
    if (!image_ || !hwnd_) return;

    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    float scale = DpiScale();
    double viewW = std::max(1.0, (rc.right - rc.left) / static_cast<double>(scale));
    double viewH = std::max(1.0, (rc.bottom - rc.top) / static_cast<double>(scale));

    double drawW = (image_->decodedWidth / static_cast<double>(scale)) * zoom_;
    double drawH = (image_->decodedHeight / static_cast<double>(scale)) * zoom_;

    if (drawW <= viewW) {
        panX_ = 0.0;
    } else {
        double maxPanX = (drawW - viewW) * 0.5 + 40.0;
        panX_ = std::clamp(panX_, -maxPanX, maxPanX);
    }

    if (drawH <= viewH) {
        panY_ = 0.0;
    } else {
        double maxPanY = (drawH - viewH) * 0.5 + 40.0;
        panY_ = std::clamp(panY_, -maxPanY, maxPanY);
    }
}

void PreviewWindow::ShowLoading(HWND anchorWindow, const std::wstring& fileName) {
    if (!hwnd_) return;
    darkMode_ = IsSystemDarkMode();
    anchorMonitorHwnd_ = anchorWindow;
    loading_ = true;
    statusText_ = L"正在加载 " + fileName + L" ...";

    if (!visible_) {
        KillTimer(hwnd_, kAnimTimerId);
        ReleaseImageBitmaps();
        image_.reset();
        PositionWindowForImage(anchorWindow, 0, 0);
        visible_ = true;
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewWindow::SetImage(
    std::shared_ptr<DecodedImage> image,
    bool resizeWindow) {
    if (!hwnd_ || !image) return;

    darkMode_ = IsSystemDarkMode();
    KillTimer(hwnd_, kAnimTimerId);

    image_ = std::move(image);
    currentFrame_ = 0;
    loading_ = false;
    statusText_.clear();

    if (resizeWindow || !visible_) {
        PositionWindowForImage(anchorMonitorHwnd_, image_->decodedWidth, image_->decodedHeight);
    }

    EnsureDirect2DResources();
    RebuildCheckerBrush();
    UploadCurrentImageBitmaps();
    FitImageToViewport();

    if (!visible_) {
        visible_ = true;
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }

    if (image_->isAnimated && image_->frames.size() > 1) {
        SetTimer(hwnd_, kAnimTimerId, image_->frames[0].delayMs, nullptr);
    }

    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewWindow::ShowError(const std::wstring& message) {
    if (!hwnd_) return;
    KillTimer(hwnd_, kAnimTimerId);
    loading_ = false;
    ReleaseImageBitmaps();
    image_.reset();
    statusText_ = message;
    if (visible_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void PreviewWindow::Hide() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kAnimTimerId);
    if (draggingImage_ || draggingWindow_) {
        ReleaseCapture();
        draggingImage_ = false;
        draggingWindow_ = false;
    }
    visible_ = false;
    pinned_ = false;
    loading_ = false;
    hoverCloseBtn_ = false;
    ShowWindow(hwnd_, SW_HIDE);

    // Release heavy pixel/GPU buffers immediately so background RAM stays tiny.
    ReleaseImageBitmaps();
    image_.reset();
}

void PreviewWindow::SetPinned(bool pinned) {
    pinned_ = pinned;
    if (visible_) {
        if (pinned_) {
            SetForegroundWindow(hwnd_);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void PreviewWindow::TogglePinned() {
    SetPinned(!pinned_);
}

void PreviewWindow::ZoomByWheel(short wheelDelta, POINT screenPt) {
    if (!visible_ || !image_ || wheelDelta == 0) return;

    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    float scale = DpiScale();
    double viewW = std::max(1.0, (rc.right - rc.left) / static_cast<double>(scale));
    double viewH = std::max(1.0, (rc.bottom - rc.top) / static_cast<double>(scale));

    POINT clientPt = screenPt;
    ScreenToClient(hwnd_, &clientPt);
    bool inside = (clientPt.x >= rc.left && clientPt.x <= rc.right &&
                   clientPt.y >= rc.top && clientPt.y <= rc.bottom);

    double anchorX = inside ? (clientPt.x / static_cast<double>(scale)) : (viewW * 0.5);
    double anchorY = inside ? (clientPt.y / static_cast<double>(scale)) : (viewH * 0.5);

    double oldZoom = zoom_;
    double factor = std::pow(1.16, static_cast<double>(wheelDelta) / static_cast<double>(WHEEL_DELTA));
    double minZoom = std::min(0.1, fitZoom_ * 0.5);
    double newZoom = std::clamp(oldZoom * factor, minZoom, 16.0);

    // Keep the image point under cursor stationary
    double imgX = (anchorX - viewW * 0.5 - panX_) / oldZoom;
    double imgY = (anchorY - viewH * 0.5 - panY_) / oldZoom;

    zoom_ = newZoom;
    panX_ = anchorX - viewW * 0.5 - imgX * newZoom;
    panY_ = anchorY - viewH * 0.5 - imgY * newZoom;

    ClampPan();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewWindow::ZoomStep(bool zoomIn) {
    RECT rc = {};
    GetWindowRect(hwnd_, &rc);
    POINT center = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
    ZoomByWheel(zoomIn ? WHEEL_DELTA : -WHEEL_DELTA, center);
}

void PreviewWindow::ResetZoomToFit() {
    FitImageToViewport();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewWindow::ToggleFitOrActual(POINT clientPt) {
    if (!image_ || !hwnd_) return;

    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    float scale = DpiScale();
    double viewW = std::max(1.0, (rc.right - rc.left) / static_cast<double>(scale));
    double viewH = std::max(1.0, (rc.bottom - rc.top) / static_cast<double>(scale));

    if (std::abs(zoom_ - fitZoom_) < 0.025 && fitZoom_ < 0.98) {
        double anchorX = clientPt.x / static_cast<double>(scale);
        double anchorY = clientPt.y / static_cast<double>(scale);
        double oldZoom = zoom_;
        double imgX = (anchorX - viewW * 0.5 - panX_) / oldZoom;
        double imgY = (anchorY - viewH * 0.5 - panY_) / oldZoom;

        zoom_ = 1.0;
        panX_ = anchorX - viewW * 0.5 - imgX * zoom_;
        panY_ = anchorY - viewH * 0.5 - imgY * zoom_;
        ClampPan();
    } else {
        FitImageToViewport();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool PreviewWindow::HitTestCloseButton(float dipX, float dipY) const {
    if (!pinned_ || !hwnd_) return false;
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    float scale = DpiScale();
    float viewW = (rc.right - rc.left) / scale;
    float cx = viewW - 22.0f;
    float cy = 22.0f;
    float dx = dipX - cx;
    float dy = dipY - cy;
    return (dx * dx + dy * dy) <= (14.0f * 14.0f);
}

void PreviewWindow::AdvanceAnimationFrame() {
    if (!visible_ || !image_ || !image_->isAnimated || image_->frames.size() <= 1) {
        KillTimer(hwnd_, kAnimTimerId);
        return;
    }
    currentFrame_ = (currentFrame_ + 1) % image_->frames.size();
    SetTimer(hwnd_, kAnimTimerId, image_->frames[currentFrame_].delayMs, nullptr);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewWindow::Render() {
    if (!EnsureDirect2DResources() || !rt_) return;

    rt_->BeginDraw();

    D2D1_SIZE_F sz = rt_->GetSize();
    float viewW = sz.width;
    float viewH = sz.height;

    // Background fill
    if (bgStyle_ == BgStyle::Checkerboard && checkerBrush_) {
        rt_->FillRectangle(D2D1::RectF(0, 0, viewW, viewH), checkerBrush_);
    } else if (bgStyle_ == BgStyle::Light) {
        rt_->Clear(D2D1::ColorF(0.95f, 0.96f, 0.97f, 1.0f));
    } else {
        rt_->Clear(D2D1::ColorF(0.11f, 0.115f, 0.13f, 1.0f));
    }

    // Draw image bitmap
    if (image_ && currentFrame_ < frameBitmaps_.size() && frameBitmaps_[currentFrame_]) {
        float scale = DpiScale();
        double drawW = (image_->decodedWidth / static_cast<double>(scale)) * zoom_;
        double drawH = (image_->decodedHeight / static_cast<double>(scale)) * zoom_;
        float left = static_cast<float>(viewW * 0.5 + panX_ - drawW * 0.5);
        float top  = static_cast<float>(viewH * 0.5 + panY_ - drawH * 0.5);

        D2D1_RECT_F dstRect = D2D1::RectF(left, top, static_cast<float>(left + drawW), static_cast<float>(top + drawH));
        // Use nearest-neighbor at >= 300% zoom so pixels stay crisp when inspecting details
        D2D1_BITMAP_INTERPOLATION_MODE interp =
            (zoom_ >= 3.0) ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        rt_->DrawBitmap(frameBitmaps_[currentFrame_], dstRect, 1.0f, interp);
    } else if (!statusText_.empty() && msgFont_ && textBrush_ && hudBgBrush_) {
        float pillW = std::min(viewW - 40.0f, 360.0f);
        float pillH = 44.0f;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF((viewW - pillW) * 0.5f, (viewH - pillH) * 0.5f, (viewW + pillW) * 0.5f, (viewH + pillH) * 0.5f),
            10.0f, 10.0f);
        rt_->FillRoundedRectangle(rr, hudBgBrush_);
        rt_->DrawRoundedRectangle(rr, borderBrush_, 1.0f);
        rt_->DrawText(statusText_.c_str(), static_cast<UINT32>(statusText_.size()), msgFont_, rr.rect, textBrush_);
    }

    // Top-right close button when pinned
    if (pinned_ && hudBgBrush_ && textBrush_ && borderBrush_) {
        float cx = viewW - 22.0f;
        float cy = 22.0f;
        D2D1_ELLIPSE ellipse = D2D1::Ellipse(D2D1::Point2F(cx, cy), 13.0f, 13.0f);
        rt_->FillEllipse(ellipse, hoverCloseBtn_ ? accentBrush_ : hudBgBrush_);
        rt_->DrawEllipse(ellipse, borderBrush_, 1.0f);

        float r = 4.5f;
        rt_->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), textBrush_, 1.6f);
        rt_->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), textBrush_, 1.6f);
    }

    // Subtle 1px inner frame border (accent tint when pinned)
    if (pinned_ && accentBrush_) {
        rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, viewW - 0.5f, viewH - 0.5f), accentBrush_, 1.5f);
    } else if (borderBrush_) {
        rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, viewW - 0.5f, viewH - 0.5f), borderBrush_, 1.0f);
    }

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDirect2DResources();
    }
}

LRESULT CALLBACK PreviewWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PreviewWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<PreviewWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<PreviewWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT PreviewWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            BeginPaint(hwnd_, &ps);
            Render();
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_SIZE: {
            if (rt_) {
                UINT w = LOWORD(lParam);
                UINT h = HIWORD(lParam);
                if (w > 0 && h > 0) {
                    rt_->Resize(D2D1::SizeU(w, h));
                }
            }
            return 0;
        }

        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(
                    hwnd_, nullptr,
                    suggested->left, suggested->top,
                    suggested->right - suggested->left, suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (rt_) {
                UINT dpi = HIWORD(wParam);
                rt_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case WM_TIMER:
            if (wParam == kAnimTimerId) {
                AdvanceAnimationFrame();
                return 0;
            }
            break;

        case WM_LBUTTONDOWN: {
            float scale = DpiScale();
            float dipX = GET_X_LPARAM(lParam) / scale;
            float dipY = GET_Y_LPARAM(lParam) / scale;

            if (HitTestCloseButton(dipX, dipY)) {
                PostMessageW(ownerHwnd_, WM_APP_PREVIEW_KEY, VK_ESCAPE, 0);
                return 0;
            }

            if (pinned_) {
                SetForegroundWindow(hwnd_);
            }

            GetCursorPos(&dragStartScreen_);
            RECT rc = {};
            GetClientRect(hwnd_, &rc);
            double viewW = (rc.right - rc.left) / static_cast<double>(scale);
            double viewH = (rc.bottom - rc.top) / static_cast<double>(scale);
            double drawW = image_ ? (image_->decodedWidth / static_cast<double>(scale)) * zoom_ : 0.0;
            double drawH = image_ ? (image_->decodedHeight / static_cast<double>(scale)) * zoom_ : 0.0;

            if (drawW > viewW + 1.0 || drawH > viewH + 1.0) {
                draggingImage_ = true;
                dragStartPanX_ = panX_;
                dragStartPanY_ = panY_;
                SetCapture(hwnd_);
            } else if (pinned_) {
                draggingWindow_ = true;
                GetWindowRect(hwnd_, &dragStartWndRect_);
                SetCapture(hwnd_);
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            float scale = DpiScale();
            float dipX = GET_X_LPARAM(lParam) / scale;
            float dipY = GET_Y_LPARAM(lParam) / scale;

            if (!trackingMouse_) {
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                trackingMouse_ = true;
            }

            if (draggingImage_) {
                POINT cur = {};
                GetCursorPos(&cur);
                panX_ = dragStartPanX_ + (cur.x - dragStartScreen_.x) / static_cast<double>(scale);
                panY_ = dragStartPanY_ + (cur.y - dragStartScreen_.y) / static_cast<double>(scale);
                ClampPan();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (draggingWindow_) {
                POINT cur = {};
                GetCursorPos(&cur);
                int nx = dragStartWndRect_.left + (cur.x - dragStartScreen_.x);
                int ny = dragStartWndRect_.top + (cur.y - dragStartScreen_.y);
                SetWindowPos(hwnd_, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }

            bool hover = HitTestCloseButton(dipX, dipY);
            if (hover != hoverCloseBtn_) {
                hoverCloseBtn_ = hover;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hoverCloseBtn_) {
                hoverCloseBtn_ = false;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP:
            if (draggingImage_ || draggingWindow_) {
                ReleaseCapture();
                draggingImage_ = false;
                draggingWindow_ = false;
            }
            return 0;

        case WM_LBUTTONDBLCLK: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ToggleFitOrActual(pt);
            return 0;
        }

        case WM_MBUTTONDOWN: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ToggleFitOrActual(pt);
            return 0;
        }

        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                if (draggingImage_) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                    return TRUE;
                }
                POINT pt = {};
                GetCursorPos(&pt);
                ScreenToClient(hwnd_, &pt);
                float scale = DpiScale();
                if (HitTestCloseButton(pt.x / scale, pt.y / scale)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                RECT rc = {};
                GetClientRect(hwnd_, &rc);
                double viewW = (rc.right - rc.left) / static_cast<double>(scale);
                double viewH = (rc.bottom - rc.top) / static_cast<double>(scale);
                double drawW = image_ ? (image_->decodedWidth / static_cast<double>(scale)) * zoom_ : 0.0;
                double drawH = image_ ? (image_->decodedHeight / static_cast<double>(scale)) * zoom_ : 0.0;
                if (drawW > viewW + 1.0 || drawH > viewH + 1.0) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            break;
        }
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace spacepeek
