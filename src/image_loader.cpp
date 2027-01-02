#include "image_loader.h"

#include <ole2.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <algorithm>
#include <cstring>

namespace spacepeek {

namespace {

constexpr UINT kMaxStaticDimension = 8192;
constexpr UINT kMaxGifDimension = 4096;
constexpr UINT kMaxGifFrames = 240;
constexpr uint64_t kMaxMemStreamBytes = 128ULL * 1024ULL * 1024ULL;

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

void ApplyExifOrientationPBGRA(
    std::vector<uint8_t>& pixels,
    UINT& width,
    UINT& height,
    USHORT orientation) {
    if (orientation <= 1 || orientation > 8 || width == 0 || height == 0) return;

    const UINT w = width;
    const UINT h = height;
    const auto* src = reinterpret_cast<const uint32_t*>(pixels.data());

    const bool swapsDims = (orientation >= 5);
    const UINT dw = swapsDims ? h : w;
    const UINT dh = swapsDims ? w : h;

    std::vector<uint8_t> outBytes(static_cast<size_t>(dw) * dh * 4);
    auto* dst = reinterpret_cast<uint32_t*>(outBytes.data());

    constexpr UINT kTile = 32;
    for (UINT ty = 0; ty < h; ty += kTile) {
        const UINT ye = std::min(ty + kTile, h);
        for (UINT tx = 0; tx < w; tx += kTile) {
            const UINT xe = std::min(tx + kTile, w);
            for (UINT y = ty; y < ye; ++y) {
                const uint32_t* sRow = src + static_cast<size_t>(y) * w;
                switch (orientation) {
                    case 2: // Flip horizontal
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(y) * dw + (w - 1 - x)] = sRow[x];
                        break;
                    case 3: // Rotate 180
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(h - 1 - y) * dw + (w - 1 - x)] = sRow[x];
                        break;
                    case 4: // Flip vertical
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(h - 1 - y) * dw + x] = sRow[x];
                        break;
                    case 5: // Transpose
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(x) * dw + y] = sRow[x];
                        break;
                    case 6: // Rotate 90 CW
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(x) * dw + (h - 1 - y)] = sRow[x];
                        break;
                    case 7: // Transverse
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(w - 1 - x) * dw + (h - 1 - y)] = sRow[x];
                        break;
                    case 8: // Rotate 270 CW (90 CCW)
                        for (UINT x = tx; x < xe; ++x)
                            dst[static_cast<size_t>(w - 1 - x) * dw + y] = sRow[x];
                        break;
                    default:
                        break;
                }
            }
        }
    }

    pixels.swap(outBytes);
    width = dw;
    height = dh;
}

USHORT ReadExifOrientation(IWICBitmapFrameDecode* frame) {
    if (!frame) return 1;
    IWICMetadataQueryReader* reader = nullptr;
    if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader) return 1;

    USHORT orientation = 1;
    const wchar_t* kQueries[] = {
        L"/app1/ifd/{ushort=274}",
        L"/ifd/{ushort=274}",
        L"/xmp/tiff:Orientation",
    };

    for (const wchar_t* query : kQueries) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(reader->GetMetadataByName(query, &pv))) {
            if (pv.vt == VT_UI2) {
                orientation = pv.uiVal;
                PropVariantClear(&pv);
                break;
            }
            if (pv.vt == VT_UI4) {
                orientation = static_cast<USHORT>(pv.ulVal);
                PropVariantClear(&pv);
                break;
            }
            PropVariantClear(&pv);
        }
    }

    reader->Release();
    return orientation;
}

bool ReadMetadataUShort(IWICMetadataQueryReader* reader, const wchar_t* name, USHORT& outVal) {
    if (!reader) return false;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    bool ok = false;
    if (SUCCEEDED(reader->GetMetadataByName(name, &pv))) {
        if (pv.vt == VT_UI2) {
            outVal = pv.uiVal;
            ok = true;
        } else if (pv.vt == VT_UI1) {
            outVal = pv.bVal;
            ok = true;
        } else if (pv.vt == VT_UI4) {
            outVal = static_cast<USHORT>(pv.ulVal);
            ok = true;
        }
        PropVariantClear(&pv);
    }
    return ok;
}

void AlphaBlendPBGRA(
    std::vector<uint8_t>& canvas, UINT canvasW, UINT canvasH,
    const std::vector<uint8_t>& src, UINT srcW, UINT srcH,
    UINT offsetX, UINT offsetY) {
    for (UINT y = 0; y < srcH; ++y) {
        UINT dy = offsetY + y;
        if (dy >= canvasH) break;
        const uint8_t* sRow = src.data() + static_cast<size_t>(y) * srcW * 4;
        uint8_t* dRow = canvas.data() + static_cast<size_t>(dy) * canvasW * 4;
        for (UINT x = 0; x < srcW; ++x) {
            UINT dx = offsetX + x;
            if (dx >= canvasW) break;
            const uint8_t* s = sRow + x * 4;
            uint8_t* d = dRow + dx * 4;
            uint32_t sa = s[3];
            if (sa == 255) {
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = 255;
            } else if (sa > 0) {
                uint32_t invA = 255 - sa;
                d[0] = static_cast<uint8_t>(std::min<uint32_t>(255, s[0] + (d[0] * invA + 127) / 255));
                d[1] = static_cast<uint8_t>(std::min<uint32_t>(255, s[1] + (d[1] * invA + 127) / 255));
                d[2] = static_cast<uint8_t>(std::min<uint32_t>(255, s[2] + (d[2] * invA + 127) / 255));
                d[3] = static_cast<uint8_t>(std::min<uint32_t>(255, sa + (d[3] * invA + 127) / 255));
            }
        }
    }
}

void ClearRectPBGRA(std::vector<uint8_t>& canvas, UINT canvasW, UINT canvasH, UINT ox, UINT oy, UINT rw, UINT rh) {
    for (UINT y = 0; y < rh; ++y) {
        UINT dy = oy + y;
        if (dy >= canvasH) break;
        UINT startX = std::min(ox, canvasW);
        UINT endX = std::min(ox + rw, canvasW);
        if (endX > startX) {
            std::memset(canvas.data() + (static_cast<size_t>(dy) * canvasW + startX) * 4, 0, (endX - startX) * 4);
        }
    }
}

std::wstring ExtractFileName(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

} // namespace

ImageLoader::ImageLoader() = default;

ImageLoader::~ImageLoader() {
    Stop();
}

void ImageLoader::Start(HWND notifyHwnd) {
    notifyHwnd_ = notifyHwnd;
    stopping_ = false;
    worker_ = std::thread(&ImageLoader::WorkerLoop, this);
}

void ImageLoader::Stop() {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        stopping_ = true;
        hasPending_ = false;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

uint64_t ImageLoader::RequestLoad(const std::wstring& path) {
    uint64_t id = nextReqId_.fetch_add(1);
    activeReqId_.store(id);
    {
        std::lock_guard<std::mutex> lock(mtx_);
        pendingPath_ = path;
        pendingReqId_ = id;
        hasPending_ = true;
    }
    cv_.notify_one();
    return id;
}

void ImageLoader::CancelAll() {
    activeReqId_.store(nextReqId_.fetch_add(1));
    {
        std::lock_guard<std::mutex> lock(mtx_);
        hasPending_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(resultMtx_);
        latestResult_.reset();
    }
}

std::shared_ptr<DecodedImage> ImageLoader::TakeCompletedImage(uint64_t requestId) {
    std::lock_guard<std::mutex> lock(resultMtx_);
    if (latestResult_ && latestResult_->requestId == requestId) {
        return std::move(latestResult_);
    }
    return nullptr;
}

void ImageLoader::WorkerLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* factory = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));

    for (;;) {
        std::wstring path;
        uint64_t reqId = 0;
        {
            std::unique_lock<std::mutex> lock(mtx_);
            cv_.wait(lock, [this]() { return stopping_ || hasPending_; });
            if (stopping_) break;
            path = std::move(pendingPath_);
            reqId = pendingReqId_;
            hasPending_ = false;
        }

        if (reqId != activeReqId_.load() || !factory) continue;

        auto img = DecodeFile(path, reqId, factory);
        if (reqId != activeReqId_.load()) continue;

        if (img && !img->frames.empty()) {
            {
                std::lock_guard<std::mutex> lock(resultMtx_);
                latestResult_ = std::move(img);
            }
            if (notifyHwnd_) {
                PostMessageW(notifyHwnd_, WM_APP_IMAGE_LOADED, static_cast<WPARAM>(reqId), 0);
            }
        } else {
            if (notifyHwnd_) {
                PostMessageW(notifyHwnd_, WM_APP_IMAGE_FAILED, static_cast<WPARAM>(reqId), 0);
            }
        }
    }

    SafeRelease(factory);
    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
}

std::shared_ptr<DecodedImage> ImageLoader::DecodeFile(const std::wstring& path, uint64_t reqId, void* factoryRaw) {
    auto* factory = static_cast<IWICImagingFactory*>(factoryRaw);
    if (!factory) return nullptr;

    // Read file metadata & stream into memory (avoids keeping file locked while pinned).
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return nullptr;
    }
    uint64_t fileSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    if (fileSize == 0) return nullptr;

    IWICBitmapDecoder* decoder = nullptr;
    IStream* memStream = nullptr;

    if (fileSize <= kMaxMemStreamBytes) {
        HANDLE hFile = CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
            nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            std::vector<uint8_t> raw(static_cast<size_t>(fileSize));
            DWORD totalRead = 0;
            bool readOk = true;
            while (totalRead < fileSize) {
                DWORD chunk = 0;
                DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(fileSize - totalRead, 4ULL * 1024 * 1024));
                if (!ReadFile(hFile, raw.data() + totalRead, toRead, &chunk, nullptr) || chunk == 0) {
                    readOk = false;
                    break;
                }
                totalRead += chunk;
            }
            CloseHandle(hFile);

            if (readOk) {
                memStream = SHCreateMemStream(raw.data(), static_cast<UINT>(raw.size()));
                if (memStream) {
                    factory->CreateDecoderFromStream(
                        memStream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
                }
            }
        }
    }

    if (!decoder) {
        HRESULT hr = factory->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
        if (FAILED(hr) || !decoder) {
            SafeRelease(memStream);
            return nullptr;
        }
    }

    UINT frameCount = 0;
    if (FAILED(decoder->GetFrameCount(&frameCount)) || frameCount == 0) {
        SafeRelease(decoder);
        SafeRelease(memStream);
        return nullptr;
    }

    GUID containerFmt = {};
    decoder->GetContainerFormat(&containerFmt);
    bool isGifAnim = (frameCount > 1 && IsEqualGUID(containerFmt, GUID_ContainerFormatGif));

    auto result = std::make_shared<DecodedImage>();
    result->requestId = reqId;
    result->path = path;
    result->fileName = ExtractFileName(path);
    result->fileSizeBytes = fileSize;

    if (isGifAnim) {
        result->isAnimated = true;

        UINT canvasW = 0, canvasH = 0;
        IWICMetadataQueryReader* globalMeta = nullptr;
        if (SUCCEEDED(decoder->GetMetadataQueryReader(&globalMeta)) && globalMeta) {
            USHORT gw = 0, gh = 0;
            if (ReadMetadataUShort(globalMeta, L"/logscrdesc/Width", gw) &&
                ReadMetadataUShort(globalMeta, L"/logscrdesc/Height", gh) &&
                gw > 0 && gh > 0) {
                canvasW = gw;
                canvasH = gh;
            }
            globalMeta->Release();
        }

        // Fallback to first frame dimensions if global logical screen descriptor missing.
        if (canvasW == 0 || canvasH == 0) {
            IWICBitmapFrameDecode* f0 = nullptr;
            if (SUCCEEDED(decoder->GetFrame(0, &f0)) && f0) {
                f0->GetSize(&canvasW, &canvasH);
                f0->Release();
            }
        }

        if (canvasW == 0 || canvasH == 0 || canvasW > kMaxGifDimension || canvasH > kMaxGifDimension) {
            isGifAnim = false; // fallback to single static frame decode below
            result->isAnimated = false;
        } else {
            result->originalWidth = canvasW;
            result->originalHeight = canvasH;
            result->decodedWidth = canvasW;
            result->decodedHeight = canvasH;

            std::vector<uint8_t> canvas(static_cast<size_t>(canvasW) * canvasH * 4, 0);
            std::vector<uint8_t> prevCanvas;
            UINT maxFrames = std::min(frameCount, kMaxGifFrames);

            for (UINT i = 0; i < maxFrames; ++i) {
                if (reqId != activeReqId_.load()) {
                    SafeRelease(decoder);
                    SafeRelease(memStream);
                    return nullptr;
                }

                IWICBitmapFrameDecode* frame = nullptr;
                if (FAILED(decoder->GetFrame(i, &frame)) || !frame) continue;

                UINT fw = 0, fh = 0;
                frame->GetSize(&fw, &fh);

                USHORT left = 0, top = 0, delayCs = 10, disposal = 0;
                IWICMetadataQueryReader* meta = nullptr;
                if (SUCCEEDED(frame->GetMetadataQueryReader(&meta)) && meta) {
                    ReadMetadataUShort(meta, L"/imgdesc/Left", left);
                    ReadMetadataUShort(meta, L"/imgdesc/Top", top);
                    ReadMetadataUShort(meta, L"/grctlext/Delay", delayCs);
                    ReadMetadataUShort(meta, L"/grctlext/Disposal", disposal);
                    meta->Release();
                }

                UINT delayMs = static_cast<UINT>(delayCs) * 10;
                if (delayMs < 20) delayMs = 100;

                IWICFormatConverter* conv = nullptr;
                if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
                    if (SUCCEEDED(conv->Initialize(
                            frame, GUID_WICPixelFormat32bppPBGRA,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
                        std::vector<uint8_t> framePixels(static_cast<size_t>(fw) * fh * 4);
                        if (SUCCEEDED(conv->CopyPixels(nullptr, fw * 4, static_cast<UINT>(framePixels.size()), framePixels.data()))) {
                            if (disposal == 3) {
                                prevCanvas = canvas;
                            }

                            AlphaBlendPBGRA(canvas, canvasW, canvasH, framePixels, fw, fh, left, top);

                            ImageFrame outFrame;
                            outFrame.width = canvasW;
                            outFrame.height = canvasH;
                            outFrame.delayMs = delayMs;
                            outFrame.pixels = canvas;
                            result->frames.push_back(std::move(outFrame));

                            if (disposal == 2) {
                                ClearRectPBGRA(canvas, canvasW, canvasH, left, top, fw, fh);
                            } else if (disposal == 3 && !prevCanvas.empty()) {
                                canvas = prevCanvas;
                            }
                        }
                    }
                    conv->Release();
                }
                frame->Release();
            }
        }
    }

    if (!isGifAnim) {
        IWICBitmapFrameDecode* frame = nullptr;
        if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
            IWICBitmapSource* source = frame;
            source->AddRef();

            // Read EXIF orientation BEFORE scaling/converting, then rotate in RAM AFTER sequential decode.
            // Avoids Microsoft WIC's severe JPEG FlipRotator bug (which re-decodes strips and takes minutes!).
            USHORT orientation = ReadExifOrientation(frame);
            const bool swapsDims = (orientation >= 5 && orientation <= 8);

            UINT origW = 0, origH = 0;
            source->GetSize(&origW, &origH);
            result->originalWidth = swapsDims ? origH : origW;
            result->originalHeight = swapsDims ? origW : origH;

            UINT w = origW, h = origH;
            // Downscale ultra-large images safely for Direct2D GPU upload
            if (w > kMaxStaticDimension || h > kMaxStaticDimension) {
                double scale = std::min(
                    static_cast<double>(kMaxStaticDimension) / static_cast<double>(w),
                    static_cast<double>(kMaxStaticDimension) / static_cast<double>(h));
                UINT newW = std::max<UINT>(1, static_cast<UINT>(w * scale));
                UINT newH = std::max<UINT>(1, static_cast<UINT>(h * scale));
                IWICBitmapScaler* scaler = nullptr;
                if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler) {
                    if (SUCCEEDED(scaler->Initialize(source, newW, newH, WICBitmapInterpolationModeFant))) {
                        source->Release();
                        source = scaler;
                        w = newW;
                        h = newH;
                    } else {
                        scaler->Release();
                    }
                }
            }

            if (w > 0 && h > 0) {
                IWICFormatConverter* conv = nullptr;
                if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
                    if (SUCCEEDED(conv->Initialize(
                            source, GUID_WICPixelFormat32bppPBGRA,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
                        ImageFrame outFrame;
                        outFrame.width = w;
                        outFrame.height = h;
                        outFrame.delayMs = 0;
                        outFrame.pixels.resize(static_cast<size_t>(w) * h * 4);
                        if (SUCCEEDED(conv->CopyPixels(
                                nullptr, w * 4, static_cast<UINT>(outFrame.pixels.size()), outFrame.pixels.data()))) {
                            if (reqId == activeReqId_.load()) {
                                ApplyExifOrientationPBGRA(outFrame.pixels, outFrame.width, outFrame.height, orientation);
                                result->decodedWidth = outFrame.width;
                                result->decodedHeight = outFrame.height;
                                result->frames.push_back(std::move(outFrame));
                            }
                        }
                    }
                    conv->Release();
                }
            }

            source->Release();
            frame->Release();
        }
    }

    SafeRelease(decoder);
    SafeRelease(memStream);
    return result;
}

} // namespace spacepeek
