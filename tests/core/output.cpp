#include "platform/Output.h"
#include "platform/AtomicFile.h"
#include "ui/Painter.h"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <wincodec.h>
#include <wrl/client.h>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using namespace snap;

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

std::vector<uint32_t> verifyPng(std::vector<unsigned char> bytes, const Image& original) {
    ComPtr<IWICImagingFactory> factory;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&factory))), "WIC factory");
    ComPtr<IWICStream> stream;
    require(SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))), "PNG stream");
    ComPtr<IWICBitmapDecoder> decoder;
    require(SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                      &decoder)), "decode");
    GUID format{};
    require(SUCCEEDED(decoder->GetContainerFormat(&format)) && format == GUID_ContainerFormatPng, "PNG container");
    ComPtr<IWICBitmapFrameDecode> frame;
    require(SUCCEEDED(decoder->GetFrame(0, &frame)), "frame 0");
    UINT w{}, h{};
    require(SUCCEEDED(frame->GetSize(&w, &h)) && w == UINT(original.width) && h == UINT(original.height), "size");
    ComPtr<IWICBitmapSource> bgra;
    require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra)), "BGRA");
    std::vector<uint32_t> pixels(w * h);
    require(SUCCEEDED(bgra->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(pixels.data()))), "pixels");
    for (size_t i = 0; i < pixels.size(); ++i)
        require(pixels[i] == (original.pixels[i] | 0xff000000), "PNG channel or row mismatch");
    return pixels;
}

// Never open the user's clipboard. Exercise the actual delayed retries and
// movable HGLOBAL ownership transfer through a deterministic receiver.
struct Receiver final : output::Clipboard {
    DWORD busyUntil = 0, elapsed = 0;
    bool canClear = true;
    bool accept[2]{true, true};
    int opened = 0, cleared = 0, attempts = 0, closed = 0;
    HGLOBAL offered[2]{};
    HGLOBAL owned[2]{};
    ~Receiver() override {
        for (auto block : owned) if (block) GlobalFree(block);
    }
    bool open() noexcept override { ++opened; return elapsed >= busyUntil; }
    void wait(DWORD ms) noexcept override { elapsed += ms; }
    bool clear() noexcept override { ++cleared; return canClear; }
    bool publish(UINT format, HGLOBAL block) noexcept override {
        const int slot = attempts++;
        if (slot >= 2 || format != UINT(slot ? CF_DIB : CF_DIBV5)) return false;
        offered[slot] = block;
        if (accept[slot]) owned[slot] = block;
        return accept[slot];
    }
    void close() noexcept override { ++closed; }
};

Image annotated() {
    Image image(47, 257);
    for (size_t i = 0; i < image.pixels.size(); ++i)
        image.pixels[i] = 2654435761u * static_cast<uint32_t>(i);
    Document marks;
    marks.put({Tool::Box, {0xff0000u, 4}, {{4, 30}, {40, 160}}});
    marks.put({Tool::Pen, {0x0000ffu, 8}, {{5, 120}, {42, 190}}});
    flatten(image, {}, marks);
    const uint32_t chart[] = {0x00ff0000u, 0x0000ff00u, 0x000000ffu, 0u, 0x00ffffffu};
    std::copy_n(chart, 5, image.pixels.begin());
    return image;
}

std::vector<uint32_t> decodeDib(std::span<const BYTE> bytes, const Image& reference, bool v5) {
    const size_t header = v5 ? sizeof(BITMAPV5HEADER) : sizeof(BITMAPINFOHEADER);
    const size_t length = reference.pixels.size() * 4;
    require(bytes.size() >= header + length, "I01 truncated DIB");
    BITMAPV5HEADER h{};
    std::memcpy(&h, bytes.data(), header);
    require(h.bV5Size == header && h.bV5Width == reference.width && h.bV5Height == reference.height &&
            h.bV5Planes == 1 && h.bV5BitCount == 32 && h.bV5SizeImage == length &&
            h.bV5Compression == DWORD(v5 ? BI_BITFIELDS : BI_RGB) && !h.bV5ClrUsed, "I01 DIB layout");
    if (v5) {
        require(h.bV5RedMask == 0xff0000 && h.bV5GreenMask == 0xff00 && h.bV5BlueMask == 0xff &&
                h.bV5AlphaMask == 0xff000000 && h.bV5CSType == LCS_sRGB, "I01 DIBV5 channel masks");
    }
    std::vector<uint32_t> pixels(reference.pixels.size());
    for (int y = 0; y < reference.height; ++y) {
        const BYTE* row = bytes.data() + header + size_t(reference.height - 1 - y) * reference.width * 4;
        for (int x = 0; x < reference.width; ++x) {
            const BYTE* p = row + 4 * x;
            require(p[3] == 255, "I01 transparency");
            pixels[size_t(y) * reference.width + x] = 0xff000000u | (p[2] << 16) | (p[1] << 8) | p[0];
        }
    }
    return pixels;
}

void checkReceiver() {
    using output::CopyResult;
    const auto image = annotated();
    const auto expected = verifyPng(encodePng(image), image);
    Receiver busy;
    busy.busyUntil = 2000;
    require(output::publishImage(busy, image) == CopyResult::Busy && busy.opened == 5 &&
            busy.elapsed == 300 && !busy.cleared && !busy.attempts && !busy.closed,
            "I02 busy clipboard must remain untouched");
    Receiver denied;
    denied.canClear = false;
    require(output::publishImage(denied, image) == CopyResult::Failed && denied.cleared == 1 &&
            !denied.attempts && denied.closed == 1, "I02 clear failure");
    for (int accepted = 0; accepted < 4; ++accepted) {
        Receiver receiver;
        receiver.busyUntil = 50;
        receiver.accept[0] = (accepted & 1) != 0;
        receiver.accept[1] = (accepted & 2) != 0;
        auto result = output::publishImage(receiver, image);
        require(result == (accepted ? CopyResult::Copied : CopyResult::Failed) && receiver.opened == 3 &&
                receiver.elapsed == 60 && receiver.cleared == 1 && receiver.attempts == 2 &&
                receiver.closed == 1, "I02 retry or format fallback");
        for (int i = 0; i < 2; ++i) {
            auto block = receiver.offered[i];
            require(block != nullptr, "I01 unexpected publishing order");
            if (!receiver.accept[i]) {
                require(GlobalFlags(block) == GMEM_INVALID_HANDLE, "rejected DIB leaked");
                continue;
            }
            const auto* data = static_cast<const BYTE*>(GlobalLock(block));
            require(data != nullptr, "accepted DIB freed too soon");
            const auto pixels = decodeDib({data, GlobalSize(block)}, image, i == 0);
            GlobalUnlock(block);
            require(pixels == expected, "I05 PNG and DIB mismatch");
        }
    }
}

// The receiving process retains a page-file-backed copy. The parent only
// reads it after the publisher has exited. No file or OS clipboard is used.
struct Snapshot {
    DWORD size[2];
    BYTE data[2][65536];
};
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using View = std::unique_ptr<Snapshot, decltype(&UnmapViewOfFile)>;

void publishToParent(const wchar_t* name) {
    Handle memory(OpenFileMappingW(FILE_MAP_WRITE, FALSE, name), &CloseHandle);
    require(bool(memory), "open test mapping");
    View view(static_cast<Snapshot*>(MapViewOfFile(memory.get(), FILE_MAP_WRITE, 0, 0, sizeof(Snapshot))),
              &UnmapViewOfFile);
    require(bool(view), "map child view");
    Receiver receiver;
    require(output::publishImage(receiver, annotated()) == output::CopyResult::Copied, "publish");
    for (int i = 0; i < 2; ++i) {
        const auto block = receiver.owned[i];
        const auto size = GlobalSize(block);
        require(size > 0 && size <= sizeof(view->data[i]), "invalid DIB size");
        auto* bytes = GlobalLock(block);
        require(bytes != nullptr, "receiver lost ownership");
        view->size[i] = static_cast<DWORD>(size);
        std::memcpy(view->data[i], bytes, size);
        GlobalUnlock(block);
    }
}

void afterExit() {
    GUID guid{};
    wchar_t id[40]{};
    require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, id, 40), "test id");
    const std::wstring name = std::wstring(L"Local\\LightSnap-DIB-") + id;
    Handle memory(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                     sizeof(Snapshot), name.c_str()), &CloseHandle);
    require(memory && GetLastError() != ERROR_ALREADY_EXISTS, "create private mapping");
    wchar_t exe[32768]{};
    require(GetModuleFileNameW(nullptr, exe, 32768) != 0, "test executable");
    std::wstring command = std::wstring(L"\"") + exe + L"\" " + name;
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &start, &child) != FALSE, "start publisher");
    CloseHandle(child.hThread);
    Handle process(child.hProcess, &CloseHandle);
    DWORD code = 1;
    require(WaitForSingleObject(process.get(), 10000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(process.get(), &code) && code == 0, "publisher failed");
    View view(static_cast<Snapshot*>(MapViewOfFile(memory.get(), FILE_MAP_READ, 0, 0, sizeof(Snapshot))),
              &UnmapViewOfFile);
    require(bool(view), "map receiver view");
    const auto image = annotated();
    const auto expected = verifyPng(encodePng(image), image);
    for (int i = 0; i < 2; ++i) {
        require(view->size[i] <= sizeof(view->data[i]), "invalid mapping size");
        require(decodeDib({view->data[i], view->size[i]}, image, i == 0) == expected, "post-exit pixels");
    }
}

std::vector<unsigned char> readBytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    require(in.good(), "could not read output");
    return {std::istreambuf_iterator<char>(in), {}};
}

void crashWriter(const fs::path& path, bool afterCommit) {
    if (!afterCommit) {
        output::writeAtomically(path.wstring(), [](IStream* stream) {
            ULONG bytes{};
            require(SUCCEEDED(stream->Write("partial", 7, &bytes)) && bytes == 7, "Z02 partial write");
            TerminateProcess(GetCurrentProcess(), 71); // bypass all destructors
        });
    } else {
        output::AtomicFile file(path.wstring());
        DWORD written{};
        require(WriteFile(file.handle(), "done", 4, &written, nullptr) && written == 4, "Z02 payload");
        file.commit();
        BY_HANDLE_FILE_INFORMATION state{};
        require(GetFileInformationByHandle(file.handle(), &state), "Z02 committed file");
        TerminateProcess(GetCurrentProcess(), state.nNumberOfLinks > 1 ? 72 : 73);
    }
}

DWORD interrupt(const fs::path& path, bool afterCommit) {
    wchar_t exe[32768]{};
    require(GetModuleFileNameW(nullptr, exe, 32768) != 0, "Z02 executable");
    std::wstring cmd = std::wstring(L"\"") + exe + (afterCommit ? L"\" --commit \"" : L"\" --partial \"") +
                       path.wstring() + L"\"";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &start, &child) != FALSE, "Z02 start writer");
    CloseHandle(child.hThread);
    Handle process(child.hProcess, &CloseHandle);
    DWORD code = 0;
    require(WaitForSingleObject(process.get(), 10000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(process.get(), &code), "Z02 wait for writer");
    return code;
}

void checkCrash(const fs::path& folder) {
    const auto path = folder / L"录制 截图.webp";
    const auto unrelated = folder / L".LightSnap-{00000000-0000-0000-0000-000000000000}.tmp";
    const std::vector<unsigned char> original{'o', 'l', 'd'};
    const std::vector<unsigned char> complete{'d', 'o', 'n', 'e'};
    std::ofstream(unrelated, std::ios::binary) << "old";
    output::saveBytes(path.wstring(), original.data(), original.size());
    require(interrupt(path, false) == 71 && readBytes(path) == original, "Z02 old file damaged");
    const auto code = interrupt(path, true);
    require((code == 72 || code == 73) && readBytes(path) == complete, "Z02 new file lost on crash");
    require(readBytes(unrelated) == original, "Z02 unrelated file touched");
    for (const auto& entry : fs::directory_iterator(folder))
        require(entry.path() == path || entry.path() == unrelated, "Z02 orphaned temporary file");
    fs::remove(path);
    fs::remove(unrelated);
    std::cout << "Z02 interrupted write and post-commit exit passed ("
              << (code == 72 ? "hard link" : "rename") << ").\n";
}

void test(const fs::path& folder) {
    Image image(47, 257); // odd width, spans three streaming chunks
    for (size_t i = 0; i < image.pixels.size(); ++i)
        image.pixels[i] = 2654435761u * static_cast<uint32_t>(i);
    auto original = image.pixels;
    verifyPng(encodePng(image), image);
    const fs::path file = folder / L"中文 空格.png";
    output::savePng(file.wstring(), image);
    const auto first = readBytes(file);
    verifyPng(first, image);
    require(image.pixels == original, "input changed by export");

    bool wrote = false;
    bool failed = false;
    try {
        output::writeAtomically(file.wstring(), [&](IStream* out) {
            ULONG count = 0;
            wrote = SUCCEEDED(out->Write("incomplete", 10, &count)) && count == 10;
            throw std::runtime_error("injected failure after partial write");
        });
    } catch (const std::runtime_error&) {
        failed = true;
    }
    require(wrote && failed && readBytes(file) == first, "I04 partial write damaged old file");

    auto lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "test lock");
    failed = false;
    try { output::savePng(file.wstring(), Image(1, 1)); }
    catch (const std::runtime_error&) { failed = true; }
    CloseHandle(lock);
    require(failed && readBytes(file) == first, "I04 failed rename damaged old file");
    const auto attributes=GetFileAttributesW(file.c_str());
    require(attributes!=INVALID_FILE_ATTRIBUTES &&
            SetFileAttributesW(file.c_str(),attributes|FILE_ATTRIBUTE_READONLY), "set up read-only target");
    bool denied=false;
    try { output::savePng(file.wstring(), Image(2, 2)); }
    catch (const std::runtime_error&) { denied=true; }
    require(SetFileAttributesW(file.c_str(),attributes)!=FALSE,"restore test attributes");
    require(denied && readBytes(file)==first, "I04 replaced a read-only target");
    for (const auto& entry : fs::directory_iterator(folder))
        require(entry.path() == file, "I04 orphaned temporary file");

    Image one(1, 1);
    one.pixels[0] = 0x00123456;
    output::savePng(file.wstring(), one);
    verifyPng(readBytes(file), one);
    fs::remove(file);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    int result = 0;
    try {
        if (argc == 3 && (std::wstring_view(argv[1]) == L"--partial" ||
                          std::wstring_view(argv[1]) == L"--commit")) {
            const fs::path path = argv[2];
            require(path.parent_path().parent_path() == fs::temp_directory_path().parent_path() &&
                    path.parent_path().filename().wstring().starts_with(L"LightSnap-Test-") &&
                    path.filename() == L"录制 截图.webp", "unsafe test path");
            crashWriter(path, std::wstring_view(argv[1]) == L"--commit");
        } else if (argc == 2 && std::wstring_view(argv[1]).starts_with(L"Local\\LightSnap-DIB-")) {
            publishToParent(argv[1]);
        } else {
            require(argc == 1, "unexpected arguments");
            checkReceiver();
            afterExit();
            const auto folder = fs::temp_directory_path() / (L"LightSnap-Test-" + std::to_wstring(GetCurrentProcessId()));
            require(fs::create_directory(folder), "test directory already exists");
            test(folder);
            checkCrash(folder);
            fs::remove(folder);
            std::cout << "DIBV5 and DIB matched annotated PNG, including after publisher exit. "
                         "Retries, format failures and atomic file output passed.\n";
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    CoUninitialize();
    return result;
}
