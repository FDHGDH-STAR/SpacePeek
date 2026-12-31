#pragma once

#include "app_types.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace spacepeek {

class ImageLoader {
public:
    ImageLoader();
    ~ImageLoader();

    void Start(HWND notifyHwnd);
    void Stop();

    // Enqueues a decode request. Returns the unique requestId; any earlier queued work is superseded.
    uint64_t RequestLoad(const std::wstring& path);

    // Invalidates any in-flight load results.
    void CancelAll();

    // Takes ownership of the latest completed image (called on UI thread upon WM_APP_IMAGE_LOADED).
    std::shared_ptr<DecodedImage> TakeCompletedImage(uint64_t requestId);

private:
    void WorkerLoop();
    std::shared_ptr<DecodedImage> DecodeFile(const std::wstring& path, uint64_t reqId, void* factoryRaw);

    HWND notifyHwnd_ = nullptr;
    std::thread worker_;
    std::mutex mtx_;
    std::condition_variable cv_;

    bool stopping_ = false;
    bool hasPending_ = false;
    std::wstring pendingPath_;
    uint64_t pendingReqId_ = 0;

    std::atomic<uint64_t> nextReqId_{1};
    std::atomic<uint64_t> activeReqId_{0};

    std::mutex resultMtx_;
    std::shared_ptr<DecodedImage> latestResult_;
};

} // namespace spacepeek
