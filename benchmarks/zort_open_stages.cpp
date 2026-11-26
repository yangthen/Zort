#include "editor/projection.h"
#include "windows/files.h"

#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
using Microsoft::WRL::ComPtr;

double elapsed(Clock::time_point begin, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

ComPtr<IDWriteTextFormat> format(IDWriteFactory* factory, const wchar_t* family, float size) {
    ComPtr<IDWriteTextFormat> result;
    if (FAILED(factory->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &result))) return {};
    result->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return result;
}

bool first_viewport(const zort::Document& doc, IDWriteFactory* factory, IDWriteTextFormat* prose,
                    IDWriteTextFormat* mono) {
    for (std::size_t row = 0; row < std::min<std::size_t>(20, doc.size()); ++row) {
        const auto view = zort::project(doc.line(row), false);
        const auto length = static_cast<UINT32>(view.text.size());
        const auto base = view.kind == zort::RowKind::code ? mono : prose;
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(factory->CreateTextLayout(view.text.c_str(), length, base, 10000000.0f, 38.0f, &layout))) return false;
        if (view.heading && length) {
            constexpr float sizes[]{0, 29, 25, 22, 19, 17, 16};
            layout->SetFontSize(sizes[view.heading], {0, length});
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {0, length});
        }
        for (const auto& run : view.runs) {
            const DWRITE_TEXT_RANGE range{static_cast<UINT32>(run.start), static_cast<UINT32>(run.length)};
            if (run.style & zort::bold) layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
            if (run.style & zort::italic) layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
            if (run.style & zort::monospace) layout->SetFontFamilyName(L"Consolas", range);
        }
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics))) return false;
    }
    return true;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        std::cerr << "Usage: zort_open_stages file.md [file.md ...]\n";
        return 2;
    }
    ComPtr<IDWriteFactory> factory;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) return 1;
    const auto prose = format(factory.Get(), L"Segoe UI", 17.0f);
    const auto mono = format(factory.Get(), L"Consolas", 15.0f);
    if (!prose || !mono) return 1;

    std::cout << "case,trial,bytes,lines,read_ms,index_ms,first_20_rows_ms,insert_us,scanned_after_insert\n";
    std::cout << std::fixed << std::setprecision(3);
    for (int file = 1; file < argc; ++file) {
        const std::filesystem::path path(argv[file]);
        for (int trial = 0; trial <= 5; ++trial) {
            const auto start = Clock::now();
            const auto input = zort::read_file(path);
            const auto read = Clock::now();
            if (!input) return 1;
            zort::Document doc;
            if (!doc.reset(input->bytes)) return 1;
            const auto index = Clock::now();
            if (!first_viewport(doc, factory.Get(), prose.Get(), mono.Get())) return 1;
            const auto layout = Clock::now();
            const zort::Position at{doc.size() / 2, 0};
            const auto edit_start = Clock::now();
            if (!doc.replace({at, at}, at, at, "x")) return 1;
            const auto edited = Clock::now();
            if (trial > 0) {
                std::cout << path.stem().string() << ',' << trial << ',' << input->bytes.size() << ',' << doc.size()
                          << ',' << elapsed(start, read) << ',' << elapsed(read, index) << ',' << elapsed(index, layout)
                          << ',' << elapsed(edit_start, edited) * 1000.0 << ',' << doc.scanned_lines() << '\n';
            }
        }
    }
    return 0;
}
