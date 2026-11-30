#pragma once

#include "windows/canvas.h"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace zort {

inline constexpr UINT image_ready_message = WM_APP + 4;

struct ImageAsset {
    UINT width{};
    UINT height{};
    std::vector<BYTE> pixels;

    ID2D1Bitmap1* bitmap(const Canvas& canvas);

private:
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> texture_;
    std::uint64_t device_{};
};

std::filesystem::path local_image_path(std::string_view target, const std::filesystem::path& base);

class ImageCache {
public:
    std::shared_ptr<ImageAsset> get(const std::filesystem::path& path, HWND owner, bool request);
    bool collect();
    void stop();
    std::uint64_t revision() const { return revision_; }

private:
    struct Entry {
        std::filesystem::path path;
        std::shared_ptr<ImageAsset> asset;
        bool pending{};
    };

    void load(std::stop_token stop, HWND owner);

    std::list<Entry> entries_;
    std::uint64_t revision_{};
    std::mutex mutex_;
    std::condition_variable_any ready_;
    std::deque<std::filesystem::path> requests_;
    std::deque<Entry> results_;
    std::jthread worker_;
};

}  // namespace zort
