#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>

namespace zort {

class Canvas {
public:
    bool initialize();
    bool begin(HWND window, UINT width, UINT height, float dpi);
    bool present();
    IDWriteFactory* text_factory() const { return text_.Get(); }
    ID2D1DeviceContext* context() const { return context_.Get(); }
    std::uint64_t device_generation() const { return device_generation_; }
    ID2D1SolidColorBrush* brush(D2D1_COLOR_F color) const;

private:
    bool create_device(HWND window, UINT width, UINT height);
    bool resize_target(UINT width, UINT height, float dpi);
    void release_device();

    Microsoft::WRL::ComPtr<IDWriteFactory> text_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2d_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swap_;
    UINT width_{};
    UINT height_{};
    float dpi_{};
    std::uint64_t device_generation_{};
};

}  // namespace zort
