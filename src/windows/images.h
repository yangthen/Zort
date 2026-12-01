#pragma once

#include "windows/canvas.h"
#include "windows/files.h"

#include <wincodec.h>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace zort {

inline constexpr UINT image_ready_message = WM_APP + 4;
inline constexpr wchar_t image_assets_folder[] = L".assets";

struct ClipboardImages {
    std::vector<std::filesystem::path> files;
    std::string png;
    Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
    bool empty() const { return files.empty() && png.empty() && !bitmap; }
};

struct ImageImportResult {
    std::filesystem::path file;
    const wchar_t* operation{};
    HRESULT error{S_OK};
};

// Clipboard data is copied while the caller holds the clipboard open.
ClipboardImages read_clipboard_images();
ImageImportResult copy_image_asset(const std::filesystem::path& root, const std::filesystem::path& source);
ImageImportResult save_clipboard_image(const std::filesystem::path& root, const ClipboardImages& image);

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

struct AssetCleanupScan {
    struct Image {
        std::filesystem::path path;
        FileStamp stamp;
    };
    std::vector<Image> unused;
    std::filesystem::path unreadable;
};

AssetCleanupScan scan_unused_images(const std::filesystem::path& workspace, const std::filesystem::path& notes_root,
                                   std::string_view current_document);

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
