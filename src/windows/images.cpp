#include "windows/images.h"
#include "document/document.h"
#include "markdown/syntax.h"

#include <d2d1_3.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace zort {
namespace {

using Microsoft::WRL::ComPtr;
constexpr UINT max_preview_dimension = 1280;
constexpr std::size_t max_cached_images = 16;

int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::shared_ptr<ImageAsset> decode(IWICImagingFactory& factory, const std::filesystem::path& path) {
    if ((GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_DIRECTORY) != 0) return {};
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width{}, height{};
    if (FAILED(factory.CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                 &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || !width || !height) return {};
    if (static_cast<std::uint64_t>(width) * height > 100'000'000) return {};

    ComPtr<IWICBitmapSource> source = frame;
    const auto largest = std::max(width, height);
    if (largest > max_preview_dimension) {
        const auto ratio = static_cast<double>(max_preview_dimension) / largest;
        width = std::max(1U, static_cast<UINT>(std::lround(width * ratio)));
        height = std::max(1U, static_cast<UINT>(std::lround(height * ratio)));
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory.CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source.Get(), width, height, WICBitmapInterpolationModeFant))) return {};
        source = scaler;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory.CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) return {};
    auto result = std::make_shared<ImageAsset>();
    result->width = width;
    result->height = height;
    const auto stride = width * 4;
    result->pixels.resize(static_cast<std::size_t>(stride) * height);
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(result->pixels.size()),
                                     result->pixels.data()))) return {};
    return result;
}

ComPtr<ID2D1DeviceContext5> create_svg_context() {
    ComPtr<ID3D11Device> d3d;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1Device> device;
    ComPtr<ID2D1DeviceContext> context;
    ComPtr<ID2D1DeviceContext5> svg;
    if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                    nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr)) &&
        SUCCEEDED(d3d.As(&dxgi)) &&
        SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) &&
        SUCCEEDED(factory->CreateDevice(dxgi.Get(), &device)) &&
        SUCCEEDED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) {
        context.As(&svg);
    }
    return svg;
}

float svg_length(ID2D1SvgElement& root, const wchar_t* name) {
    D2D1_SVG_LENGTH length{};
    if (FAILED(root.GetAttributeValue(name, &length)) || length.units != D2D1_SVG_LENGTH_UNITS_NUMBER ||
        !std::isfinite(length.value) || length.value <= 0.0f) return 0.0f;
    return length.value;
}

std::shared_ptr<ImageAsset> decode_svg(IWICImagingFactory& factory, ID2D1DeviceContext5& context,
                                       const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file) ||
        (file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || file.nFileSizeHigh || file.nFileSizeLow > 4 * 1024 * 1024) return {};
    ComPtr<IWICStream> stream;
    ComPtr<ID2D1SvgDocument> svg;
    ComPtr<ID2D1SvgElement> root;
    if (FAILED(factory.CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_READ)) ||
        FAILED(context.CreateSvgDocument(stream.Get(), D2D1::SizeF(300.0f, 150.0f), &svg))) return {};
    svg->GetRoot(&root);
    if (!root) return {};

    auto width = svg_length(*root.Get(), L"width");
    auto height = svg_length(*root.Get(), L"height");
    D2D1_SVG_VIEWBOX view{};
    if (SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &view, sizeof(view))) &&
        view.width > 0.0f && view.height > 0.0f &&
        std::isfinite(view.width) && std::isfinite(view.height)) {
        if (!width) width = height ? height * view.width / view.height : view.width;
        if (!height) height = width * view.height / view.width;
    }
    if (!width) width = 300.0f;
    if (!height) height = 150.0f;
    if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0f || height <= 0.0f ||
        FAILED(svg->SetViewportSize(D2D1::SizeF(width, height)))) return {};

    const auto scale = std::min(1.0f, max_preview_dimension / std::max(width, height));
    const auto size = D2D1::SizeU(std::max(1U, static_cast<UINT>(std::lround(width * scale))),
                                 std::max(1U, static_cast<UINT>(std::lround(height * scale))));
    const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    const auto target_properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, 96.0f, 96.0f);
    const auto read_properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format, 96.0f, 96.0f);
    ComPtr<ID2D1Bitmap1> target;
    ComPtr<ID2D1Bitmap1> reader;
    if (FAILED(context.CreateBitmap(size, nullptr, 0, target_properties, &target)) ||
        FAILED(context.CreateBitmap(size, nullptr, 0, read_properties, &reader))) return {};

    context.SetTarget(target.Get());
    context.BeginDraw();
    context.Clear(D2D1::ColorF(0, 0.0f));
    context.SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    context.DrawSvgDocument(svg.Get());
    const auto hr = context.EndDraw();
    context.SetTarget(nullptr);
    if (FAILED(hr) || FAILED(reader->CopyFromBitmap(nullptr, target.Get(), nullptr))) return {};

    auto result = std::make_shared<ImageAsset>();
    result->width = size.width;
    result->height = size.height;
    const auto stride = size.width * 4;
    result->pixels.resize(static_cast<std::size_t>(stride) * size.height);
    D2D1_MAPPED_RECT pixels{};
    if (FAILED(reader->Map(D2D1_MAP_OPTIONS_READ, &pixels))) return {};
    for (UINT y = 0; y < size.height; ++y) {
        std::memcpy(result->pixels.data() + static_cast<std::size_t>(y) * stride,
                    pixels.bits + static_cast<std::size_t>(y) * pixels.pitch, stride);
    }
    reader->Unmap();
    return result;
}

}  // namespace

std::filesystem::path local_image_path(std::string_view target, const std::filesystem::path& base) {
    const auto first = target.find_first_not_of(" \t");
    if (first == target.npos) return {};
    target.remove_prefix(first);
    if (target.starts_with('<')) {
        const auto close = target.find('>');
        if (close == target.npos) return {};
        target = target.substr(1, close - 1);
    } else {
        target = target.substr(0, target.find_first_of(" \t"));
    }
    if (target.empty() || target.size() > 32768) return {};

    std::string decoded;
    decoded.reserve(target.size());
    for (std::size_t i = 0; i < target.size(); ++i) {
        if (target[i] == '%' && i + 2 < target.size()) {
            const auto high = hex_digit(target[i + 1]);
            const auto low = hex_digit(target[i + 2]);
            if (high >= 0 && low >= 0) {
                decoded += static_cast<char>(high * 16 + low);
                i += 2;
                continue;
            }
        }
        if (target[i] == '\\' && i + 1 < target.size() && target[i + 1] != '\\' &&
            ascii_punctuation(target[i + 1])) ++i;
        decoded += target[i];
    }
    if (decoded.find('\0') != decoded.npos) return {};
    const auto colon = decoded.find(':');
    if (colon != decoded.npos && (colon != 1 || decoded.find(':', colon + 1) != decoded.npos)) return {};
    std::filesystem::path path(to_utf16(decoded));
    if (!path.is_absolute()) {
        if (path.has_root_name()) return {};
        path = base / path;
    }
    std::error_code error;
    path = std::filesystem::absolute(path, error).lexically_normal();
    if (error) return {};
    const auto root = path.root_name().native();
    if (root.size() != 2 || root[1] != L':') return {};
    return path;
}

ID2D1Bitmap1* ImageAsset::bitmap(const Canvas& canvas) {
    if (device_ != canvas.device_generation()) {
        texture_.Reset();
        device_ = canvas.device_generation();
        const auto properties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        canvas.context()->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4, properties, &texture_);
    }
    return texture_.Get();
}

std::shared_ptr<ImageAsset> ImageCache::get(const std::filesystem::path& path, HWND owner, bool request) {
    if (path.empty()) return {};
    const auto found = std::ranges::find(entries_, path, &Entry::path);
    if (found != entries_.end()) {
        entries_.splice(entries_.begin(), entries_, found);
        return found->asset;
    }
    if (!request) return {};
    if (entries_.size() == max_cached_images) {
        auto oldest = std::find_if(entries_.rbegin(), entries_.rend(), [](const Entry& entry) { return !entry.pending; });
        if (oldest == entries_.rend()) return {};
        entries_.erase(std::next(oldest).base());
    }
    entries_.push_front({path, {}, true});
    if (!worker_.joinable()) worker_ = std::jthread([this, owner](std::stop_token stop) { load(stop, owner); });
    {
        const std::lock_guard lock(mutex_);
        requests_.push_back(path);
    }
    ready_.notify_one();
    return {};
}

void ImageCache::load(std::stop_token stop, HWND owner) {
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> factory;
    ComPtr<ID2D1DeviceContext5> svg;
    if (SUCCEEDED(com)) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    while (!stop.stop_requested()) {
        std::filesystem::path path;
        {
            std::unique_lock lock(mutex_);
            if (!ready_.wait(lock, stop, [this] { return !requests_.empty(); })) break;
            path = std::move(requests_.front());
            requests_.pop_front();
        }
        std::shared_ptr<ImageAsset> asset;
        if (factory) {
            if (CompareStringOrdinal(path.extension().c_str(), -1, L".svg", -1, TRUE) == CSTR_EQUAL) {
                if (!svg) svg = create_svg_context();
                if (svg) asset = decode_svg(*factory.Get(), *svg.Get(), path);
            } else {
                asset = decode(*factory.Get(), path);
            }
        }
        if (stop.stop_requested()) break;
        {
            const std::lock_guard lock(mutex_);
            results_.push_back({std::move(path), std::move(asset), false});
        }
        PostMessageW(owner, image_ready_message, 0, 0);
    }
    svg.Reset();
    factory.Reset();
    if (SUCCEEDED(com)) CoUninitialize();
}

bool ImageCache::collect() {
    std::deque<Entry> loaded;
    {
        const std::lock_guard lock(mutex_);
        loaded.swap(results_);
    }
    if (loaded.empty()) return false;
    for (auto& result : loaded) {
        const auto found = std::ranges::find(entries_, result.path, &Entry::path);
        if (found != entries_.end()) {
            found->asset = std::move(result.asset);
            found->pending = false;
        }
    }
    ++revision_;
    return true;
}

void ImageCache::stop() {
    if (!worker_.joinable()) return;
    worker_.request_stop();
    worker_.join();
}

}  // namespace zort
