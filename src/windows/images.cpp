#include "windows/images.h"
#include "document/document.h"
#include "markdown/syntax.h"
#include "windows/files.h"

#include <d2d1_3.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>

namespace zort {
namespace {

using Microsoft::WRL::ComPtr;
constexpr UINT max_preview_dimension = 1280;
constexpr std::size_t max_cached_images = 16;
using Path = std::filesystem::path;

bool supported_image_extension(std::wstring_view extension) {
    constexpr std::wstring_view extensions[]{L".png", L".jpg", L".jpeg", L".gif", L".webp", L".bmp", L".svg"};
    return std::ranges::any_of(extensions, [extension](auto allowed) { return workspace_name_equal(extension, allowed); });
}

bool supported_image(const Path& path) {
    return supported_image_extension(path.extension().native());
}

HRESULT image_system_error() {
    const auto error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

HRESULT encode_png(const Path& path, IWICBitmap& bitmap) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    UINT width{}, height{};
    auto format = GUID_WICPixelFormat24bppBGR;
    HRESULT result{};
    if (FAILED(result = bitmap.GetSize(&width, &height)) ||
        FAILED(result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(result = factory->CreateStream(&stream)) ||
        FAILED(result = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(result = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(result = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(result = encoder->CreateNewFrame(&frame, nullptr)) || FAILED(result = frame->Initialize(nullptr)) ||
        FAILED(result = frame->SetSize(width, height)) || FAILED(result = frame->SetPixelFormat(&format)) ||
        FAILED(result = frame->WriteSource(&bitmap, nullptr)) || FAILED(result = frame->Commit())) return result;
    return encoder->Commit();
}

template<class Write>
ImageImportResult store_image_asset(const Path& root, const Path& extension, const wchar_t* operation, Write write) {
    if (root.empty()) return {{}, L"确定图片保存目录", E_INVALIDARG};
    const auto directory = root / image_assets_folder;
    auto attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            return {{}, L"创建 .assets 目录", image_system_error()};
        }
        attributes = GetFileAttributesW(directory.c_str());
    }
    if (attributes == INVALID_FILE_ATTRIBUTES) return {{}, L"访问 .assets 目录", image_system_error()};
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return {{}, L"访问 .assets 目录", HRESULT_FROM_WIN32(ERROR_DIRECTORY)};
    }

    GUID guid{};
    wchar_t id[39]{};
    const auto naming = CoCreateGuid(&guid);
    if (FAILED(naming)) return {{}, L"生成图片文件名", naming};
    if (!StringFromGUID2(guid, id, static_cast<int>(std::size(id)))) return {{}, L"生成图片文件名", E_FAIL};
    const auto name = L"image-" + std::wstring(id + 1, 36);
    auto target = directory / name;
    target += extension;
    // Publish complete files into .assets, so an active Git job cannot pick up a partial image.
    const auto temp = root / (L".zort-" + name + L".tmp");
    if (const auto result = write(temp); FAILED(result)) {
        DeleteFileW(temp.c_str());
        return {{}, operation, result};
    }
    if (MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return {std::move(target)};
    const auto result = image_system_error();
    DeleteFileW(temp.c_str());
    return {{}, L"将图片保存到 .assets", result};
}

int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string decode_image_reference(std::string_view target) {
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
        if (target[i] == '\\' && i + 1 < target.size() && target[i + 1] != '\\' && ascii_punctuation(target[i + 1])) ++i;
        decoded += target[i];
    }
    return decoded;
}

struct FileNameLess {
    using is_transparent = void;
    bool operator()(std::wstring_view a, std::wstring_view b) const {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_LESS_THAN;
    }
};

using AssetNames = std::map<std::size_t, std::set<std::wstring, FileNameLess>>;

void preserve_image_names(AssetNames& unused, std::wstring_view text) {
    // A filename in a note may be used in a reference definition, wiki link, or embedded HTML.
    for (auto dot = text.find(L'.'); dot != text.npos; dot = text.find(L'.', dot + 1)) {
        auto end = dot + 1;
        while (end < text.size() && ((text[end] >= L'a' && text[end] <= L'z') ||
                                     (text[end] >= L'A' && text[end] <= L'Z'))) ++end;
        if (!supported_image_extension(text.substr(dot, end - dot))) continue;
        for (auto& [length, names] : unused) {
            if (length > end || names.empty()) continue;
            const auto mentioned = names.find(text.substr(end - length, length));
            if (mentioned != names.end()) names.erase(mentioned);
        }
    }
}

void preserve_mentioned_images(AssetNames& unused, std::string_view source) {
    const auto decoded = to_utf16(decode_image_reference(source));
    preserve_image_names(unused, decoded);
    if (decoded.find(L'&') == decoded.npos) return;

    std::wstring html;
    for (std::size_t i = 0; i < decoded.size();) {
        const std::wstring_view rest(decoded.data() + i, decoded.size() - i);
        if (rest.starts_with(L"&amp;")) { html += L'&'; i += 5; continue; }
        if (rest.starts_with(L"&apos;")) { html += L'\''; i += 6; continue; }
        if (rest.starts_with(L"&#")) {
            const auto end = rest.find(L';');
            const bool hex = rest.starts_with(L"&#x") || rest.starts_with(L"&#X");
            const std::size_t digits = hex ? 3 : 2;
            if (end > digits && end <= digits + 7) {
                unsigned value = 0;
                bool valid = true;
                for (auto at = digits; at < end; ++at) {
                    const auto ch = rest[at];
                    const auto digit = ch < 128 ? hex_digit(static_cast<char>(ch)) : -1;
                    if (digit < 0 || (!hex && digit >= 10)) { valid = false; break; }
                    value = value * (hex ? 16 : 10) + digit;
                }
                if (valid && value && value <= 0x10ffff) {
                    if (value > 0xffff) {
                        value -= 0x10000;
                        html += static_cast<wchar_t>(0xd800 + (value >> 10));
                        value = 0xdc00 + (value & 0x3ff);
                    }
                    html += static_cast<wchar_t>(value);
                    i += end + 1;
                    continue;
                }
            }
        }
        html += decoded[i++];
    }
    preserve_image_names(unused, html);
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

ClipboardImages read_clipboard_images() {
    ClipboardImages images;
    if (const auto drop = static_cast<HDROP>(GetClipboardData(CF_HDROP))) {
        const auto count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            const auto size = DragQueryFileW(drop, i, nullptr, 0);
            if (!size) continue;
            std::wstring name(static_cast<std::size_t>(size) + 1, L'\0');
            if (DragQueryFileW(drop, i, name.data(), size + 1) != size) continue;
            name.resize(size);
            Path path(std::move(name));
            const auto attributes = GetFileAttributesW(path.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY) &&
                supported_image(path)) images.files.push_back(std::move(path));
        }
    }
    if (!images.files.empty()) return images;

    static const auto png = RegisterClipboardFormatW(L"PNG");
    constexpr std::array<unsigned char, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
    if (const auto block = png ? GetClipboardData(png) : nullptr) {
        const auto size = GlobalSize(block);
        if (const auto* data = static_cast<const char*>(GlobalLock(block))) {
            if (size >= signature.size() && std::memcmp(data, signature.data(), signature.size()) == 0) {
                images.png.assign(data, size);
            }
            GlobalUnlock(block);
        }
    }
    if (!images.png.empty()) return images;

    // Windows also supplies CF_BITMAP for clipboard data published as CF_DIB or CF_DIBV5.
    if (const auto bitmap = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP))) {
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            const auto palette = static_cast<HPALETTE>(GetClipboardData(CF_PALETTE));
            factory->CreateBitmapFromHBITMAP(bitmap, palette, WICBitmapIgnoreAlpha, &images.bitmap);
        }
    }
    return images;
}

ImageImportResult copy_image_asset(const Path& root, const Path& source) {
    if (!supported_image(source)) return {{}, L"识别源图片格式", HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)};
    return store_image_asset(root, source.extension(), L"复制源图片", [&source](const Path& temp) {
        if (!CopyFileW(source.c_str(), temp.c_str(), TRUE)) return image_system_error();
        const auto attributes = GetFileAttributesW(temp.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) return image_system_error();
        if (attributes & FILE_ATTRIBUTE_READONLY) {
            if (!SetFileAttributesW(temp.c_str(), FILE_ATTRIBUTE_NORMAL)) return image_system_error();
        }
        return S_OK;
    });
}

ImageImportResult save_clipboard_image(const Path& root, const ClipboardImages& image) {
    return store_image_asset(root, L".png", L"写入剪贴板图片", [&image](const Path& temp) {
        if (!image.png.empty()) return write_file(temp, image.png, {}) == SaveResult::saved ? S_OK : STG_E_WRITEFAULT;
        return image.bitmap ? encode_png(temp, *image.bitmap.Get()) : E_INVALIDARG;
    });
}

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

    const auto decoded = decode_image_reference(target);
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

AssetCleanupScan scan_unused_images(const Path& workspace, const Path& notes_root, std::string_view current_document) {
    const auto directory = workspace / image_assets_folder;
    const auto attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
            ? AssetCleanupScan{} : AssetCleanupScan{{}, directory};
    }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {{}, directory};

    AssetCleanupScan result;
    AssetNames names;
    std::error_code error;
    const std::filesystem::recursive_directory_iterator end;
    for (std::filesystem::recursive_directory_iterator item(directory, error); !error && item != end; item.increment(error)) {
        const auto& path = item->path();
        const auto flags = GetFileAttributesW(path.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES) return {{}, path};
        if (flags & FILE_ATTRIBUTE_REPARSE_POINT) {
            item.disable_recursion_pending();
            continue;
        }
        if ((flags & FILE_ATTRIBUTE_DIRECTORY) || !supported_image(path)) continue;
        const auto stamp = file_stamp(path);
        if (!stamp) return {{}, path};
        auto name = path.filename().wstring();
        names[name.size()].insert(std::move(name));
        result.unused.push_back({path, *stamp});
    }
    if (error) return {{}, directory};
    if (result.unused.empty()) return result;

    preserve_mentioned_images(names, current_document);
    for (std::filesystem::recursive_directory_iterator item(notes_root, error); !error && item != end; item.increment(error)) {
        const auto& path = item->path();
        const auto flags = GetFileAttributesW(path.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES) return {{}, path};
        if (flags & FILE_ATTRIBUTE_DIRECTORY) {
            if ((flags & FILE_ATTRIBUTE_REPARSE_POINT) || workspace_name_equal(path.filename().native(), L".git")) {
                item.disable_recursion_pending();
            }
            continue;
        }
        const auto extension = path.extension();
        if (!workspace_name_equal(extension.native(), L".md") && !workspace_name_equal(extension.native(), L".markdown")) continue;
        const auto note = read_file(path);
        if (!note || note->bytes.find('\0') != note->bytes.npos ||
            note->bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return {{}, path};
        if (!note->bytes.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, note->bytes.data(),
                static_cast<int>(note->bytes.size()), nullptr, 0)) return {{}, path};
        preserve_mentioned_images(names, note->bytes);
    }
    if (error) return {{}, notes_root};

    std::erase_if(result.unused, [&](const auto& image) {
        const auto name = image.path.filename().wstring();
        return !names.at(name.size()).contains(name);
    });
    return result;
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
