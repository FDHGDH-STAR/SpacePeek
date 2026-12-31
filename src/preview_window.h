#pragma once

#include "app_types.h"

#include <d2d1.h>
#include <dwrite.h>
#include <memory>
#include <string>
#include <vector>

namespace spacepeek {

class PreviewWindow {
public:
    PreviewWindow();
    ~PreviewWindow();

    bool Create(HINSTANCE hInst, HWND ownerDispatchHwnd);
    void Destroy();

    HWND Hwnd() const { return hwnd_; }
    bool IsVisible() const { return visible_; }
    bool IsPinned() const { return pinned_; }

    void SetBgStyle(BgStyle style);

    // Shows preview window sized/positioned on the monitor of `anchorWindow`.
    void ShowLoading(HWND anchorWindow, const std::wstring& fileName);
    void SetImage(std::shared_ptr<DecodedImage> image, bool resizeWindow);
    void ShowError(const std::wstring& message);

    void Hide();
    void SetPinned(bool pinned);
    void TogglePinned();

    // View controls
    void ZoomByWheel(short wheelDelta, POINT screenPt);
    void ZoomStep(bool zoomIn);
    void ResetZoomToFit();
    void ToggleFitOrActual(POINT clientPt);

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool EnsureDirect2DResources();
    void DiscardDirect2DResources();
    void RebuildCheckerBrush();
    void UploadCurrentImageBitmaps();
    void ReleaseImageBitmaps();

    void PositionWindowForImage(HWND anchorWindow, UINT imgW, UINT imgH);
    void FitImageToViewport();
    void ClampPan();
    void Render();
    void AdvanceAnimationFrame();

    bool HitTestCloseButton(float dipX, float dipY) const;
    float DpiScale() const;

    HWND hwnd_ = nullptr;
    HWND ownerHwnd_ = nullptr;
    HWND anchorMonitorHwnd_ = nullptr;

    bool visible_ = false;
    bool pinned_ = false;
    bool loading_ = false;
    bool darkMode_ = true;
    BgStyle bgStyle_ = BgStyle::Checkerboard;
    std::wstring statusText_;

    std::shared_ptr<DecodedImage> image_;
    size_t currentFrame_ = 0;

    // View transform (in DIPs)
    double zoom_ = 1.0;
    double fitZoom_ = 1.0;
    double panX_ = 0.0;
    double panY_ = 0.0;

    // Mouse drag state
    bool draggingImage_ = false;
    bool draggingWindow_ = false;
    POINT dragStartScreen_ = {};
    double dragStartPanX_ = 0.0;
    double dragStartPanY_ = 0.0;
    RECT dragStartWndRect_ = {};
    bool hoverCloseBtn_ = false;
    bool trackingMouse_ = false;

    // Direct2D & DirectWrite
    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    IDWriteTextFormat* msgFont_ = nullptr;

    ID2D1HwndRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* textBrush_ = nullptr;
    ID2D1SolidColorBrush* hudBgBrush_ = nullptr;
    ID2D1SolidColorBrush* borderBrush_ = nullptr;
    ID2D1SolidColorBrush* accentBrush_ = nullptr;
    ID2D1BitmapBrush* checkerBrush_ = nullptr;
    std::vector<ID2D1Bitmap*> frameBitmaps_;
};

} // namespace spacepeek
