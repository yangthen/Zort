#include "windows/canvas.h"

namespace zort {

using Microsoft::WRL::ComPtr;

bool Canvas::initialize() {
    return SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(text_.GetAddressOf()))) &&
           SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()));
}

bool Canvas::create_device(HWND window, UINT width, UINT height) {
    ComPtr<ID3D11Device> d3d;
    auto hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID2D1Device> device;
    if (FAILED(hr) || FAILED(d3d.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))) || FAILED(d2d_->CreateDevice(dxgi.Get(), &device)) ||
        FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_))) return false;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(factory->CreateSwapChainForHwnd(d3d.Get(), window, &desc, nullptr, nullptr, &swap_))) return false;
    factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    width_ = width;
    height_ = height;
    if (FAILED(context_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brush_))) return false;
    ++device_generation_;
    return true;
}

bool Canvas::resize_target(UINT width, UINT height, float dpi) {
    context_->SetTarget(nullptr);
    target_.Reset();
    if ((width != width_ || height != height_) &&
        FAILED(swap_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) return false;
    ComPtr<IDXGISurface> surface;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;
    const auto properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(context_->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &target_))) return false;
    context_->SetTarget(target_.Get());
    context_->SetDpi(dpi, dpi);
    context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    width_ = width;
    height_ = height;
    dpi_ = dpi;
    return true;
}

bool Canvas::begin(HWND window, UINT width, UINT height, float dpi) {
    if (!width || !height) return false;
    if ((!swap_ && !create_device(window, width, height)) ||
        ((!target_ || width != width_ || height != height_ || dpi != dpi_) && !resize_target(width, height, dpi))) {
        release_device();
        return false;
    }
    context_->BeginDraw();
    return true;
}

bool Canvas::present() {
    if (SUCCEEDED(context_->EndDraw()) && SUCCEEDED(swap_->Present(0, 0))) return true;
    release_device();
    return false;
}

ID2D1SolidColorBrush* Canvas::brush(D2D1_COLOR_F color) const {
    brush_->SetColor(color);
    return brush_.Get();
}

void Canvas::release_device() {
    if (context_) context_->SetTarget(nullptr);
    brush_.Reset();
    target_.Reset();
    context_.Reset();
    swap_.Reset();
}

}  // namespace zort
