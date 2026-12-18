#include "platform/Output.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <webp/decode.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace {
using namespace snap;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

struct Sandbox {
    fs::path root;
    Sandbox() {
        GUID id{};
        wchar_t name[40]{};
        require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 40), "test identifier");
        root = fs::temp_directory_path() / (std::wstring(L"LightSnap-Autosave-") + name);
        require(fs::create_directory(root), "test folder");
    }
    ~Sandbox() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

Image chart() {
    // Odd stride and a partial final scanline batch. Each channel varies on
    // a different axis so swapped colours or reversed rows cannot pass.
    Image image(97, 259);
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x) {
            const int red = 18 + x * 2, green = 23 + y * 3 / 4, blue = 200 - (x + y) / 2;
            image.pixels[y * image.width + x] = 0xff000000u | (red << 16) | (green << 8) | blue;
        }
    return image;
}

std::vector<BYTE> contents(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    require(file.good(), "open saved image");
    return {std::istreambuf_iterator<char>(file), {}};
}

Image decodeWebP(const fs::path& path, bool lossless) {
    const auto bytes = contents(path);
    WebPBitstreamFeatures features{};
    require(WebPGetFeatures(bytes.data(), bytes.size(), &features) == VP8_STATUS_OK &&
            features.format == (lossless ? 2 : 1), "incorrect WebP compression mode");
    Image decoded(features.width, features.height);
    require(WebPDecodeBGRAInto(bytes.data(), bytes.size(), reinterpret_cast<BYTE*>(decoded.pixels.data()),
                               decoded.pixels.size() * 4, decoded.width * 4) != nullptr, "decode WebP");
    return decoded;
}

Image decodeWic(const fs::path& path, const GUID& expected) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> source;
    GUID container{};
    UINT w{}, h{};
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                         WICDecodeMetadataCacheOnLoad, &decoder)) &&
            SUCCEEDED(decoder->GetContainerFormat(&container)) && container == expected &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &source)) &&
            SUCCEEDED(source->GetSize(&w, &h)), "WIC container or frame");
    Image decoded(w, h);
    require(SUCCEEDED(source->CopyPixels(nullptr, w * 4, w * h * 4,
                                         reinterpret_cast<BYTE*>(decoded.pixels.data()))), "WIC pixels");
    return decoded;
}

void compare(const Image& decoded, const Image& original, bool lossless) {
    require(decoded.width == original.width && decoded.height == original.height, "wrong dimensions");
    if (lossless) {
        require(decoded.pixels == original.pixels, "lossless pixels changed");
        return;
    }
    uint64_t error = 0;
    for (size_t i = 0; i < decoded.pixels.size(); ++i) {
        const uint32_t p = decoded.pixels[i], q = original.pixels[i];
        require(p >> 24 == 255, "unexpected transparency");
        for (int shift : {0, 8, 16})
            error += std::abs(int((p >> shift) & 255) - int((q >> shift) & 255));
    }
    require(error > 0 && error < 3 * 5 * decoded.pixels.size(), "lossy RGB error out of bounds");
}

std::wstring today() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t date[16]{};
    swprintf_s(date, L"%04u-%02u-%02u", t.wYear, t.wMonth, t.wDay);
    return date;
}

void exercise(const fs::path& root) {
    Settings s;
    const auto images = root / L"普通 图片", scroll = root / L"长图", video = root / L"录制";
    s.directory = images.wstring();
    s.scrollDirectory = scroll.wstring();
    s.recordDirectory = video.wstring();
    s.pattern = L"测试 截图";
    const Image original = chart();

    s.format = Format::WebP;
    s.webpLossless = true;
    const fs::path first = output::autoSave(s, original);
    require(first == images / L"测试 截图.webp", "unexpected filename");
    const auto encoded = contents(first);
    compare(decodeWebP(first, true), original, true);
    s.webpLossless = false;
    s.quality = 92;
    const fs::path second = output::autoSave(s, original);
    require(second != first && second.parent_path() == images && second.extension() == L".webp" &&
            contents(first) == encoded, "same-name output replaced the first file");
    compare(decodeWebP(second, false), original, false);

    s.format = Format::PNG;
    const fs::path png = output::autoSave(s, original);
    require(png == images / L"测试 截图.png", "PNG filename");
    compare(decodeWic(png, GUID_ContainerFormatPng), original, true);
    s.format = Format::JPEG;
    const fs::path jpeg = output::autoSave(s, original);
    require(jpeg == images / L"测试 截图.jpg", "JPEG filename");
    compare(decodeWic(jpeg, GUID_ContainerFormatJpeg), original, false);

    s.dateFolder = true;
    s.pattern = L"图_{yyyy}-{MM}-{dd}";
    s.scrollFormat = int(Format::BMP);
    const auto before = today();
    const fs::path longFile = output::autoSave(s, original, true);
    const fs::path recording = output::saveRecording(s, encoded.data(), encoded.size());
    const auto after = today();
    const auto checkDate = [&](const fs::path& file, const fs::path& base, const wchar_t* ext) {
        const auto date = file.parent_path().filename().wstring();
        require(file.parent_path().parent_path() == base && (date == before || date == after) &&
                (file.filename() == L"图_" + before + ext || file.filename() == L"图_" + after + ext),
                "date folder, naming template or destination override");
    };
    checkDate(longFile, scroll, L".bmp");
    compare(decodeWic(longFile, GUID_ContainerFormatBmp), original, true);
    checkDate(recording, video, L".webp");
    require(contents(recording) == encoded, "recording bytes changed");
}
} // namespace

int main() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    int result = 0;
    try {
        Sandbox sandbox;
        exercise(sandbox.root);
        std::cout << "Automatic output, unique filenames, format decoding and dated destinations passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    CoUninitialize();
    return result;
}
