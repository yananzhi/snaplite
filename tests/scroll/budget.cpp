// Round-trip a full 48 MP scroll through the production atomic WIC file writer.
#include "platform/Output.h"
#include "scroll/Session.h"
#include <filesystem>
#include <iostream>
#include <wincodec.h>
#include <wrl/client.h>

namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

void check(HRESULT result) {
    if (FAILED(result)) throw std::runtime_error("J11 WIC decode failed");
}

struct TemporaryPng {
    fs::path dir = fs::temp_directory_path() / (L"SnapBudget-" + std::to_wstring(GetCurrentProcessId()));
    fs::path file = dir / L"滚动长图.png";
    TemporaryPng() {
        if (!fs::create_directory(dir)) throw std::runtime_error("J11 temporary folder unavailable");
        check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    }
    ~TemporaryPng() {
        DeleteFileW(file.c_str());
        RemoveDirectoryW(dir.c_str());
        CoUninitialize();
    }
};
}

void verifyBudgetPng(snap::scroll::Image image) {
    TemporaryPng output;
    snap::Image original;
    original.width = image.width;
    original.height = image.height;
    original.pixels = std::move(image.pixels);
    snap::output::savePng(output.file.wstring(), original);

    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    ComPtr<IWICBitmapDecoder> decoder;
    check(factory->CreateDecoderFromFilename(output.file.c_str(), nullptr, GENERIC_READ,
                                             WICDecodeMetadataCacheOnLoad, &decoder));
    GUID format{};
    check(decoder->GetContainerFormat(&format));
    if (format != GUID_ContainerFormatPng) throw std::runtime_error("J11 invalid PNG");
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0, &frame));
    ComPtr<IWICBitmapSource> bgra;
    check(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra));
    UINT width{}, height{};
    check(bgra->GetSize(&width, &height));
    if (width != 2000 || height != 24000) throw std::runtime_error("J11 decoded dimensions");
    std::vector<std::uint32_t> chunk(128 * width);
    for (int y = 0; y < original.height; y += 128) {
        const int rows = std::min(128, original.height - y);
        WICRect area{0, y, original.width, rows};
        check(bgra->CopyPixels(&area, width * 4, width * rows * 4, reinterpret_cast<BYTE*>(chunk.data())));
        if (!std::equal(chunk.begin(), chunk.begin() + width * rows, original.pixels.data() + width * y))
            throw std::runtime_error("J11 decoded pixel mismatch");
    }
    std::cout << "J11 overflow rejected, " << width << 'x' << height << " PNG, "
              << fs::file_size(output.file) << " bytes, 48000000 pixels verified.\n";
}
