#include "platform/Output.h"
#include <webp/encode.h>
#include <filesystem>
#include "platform/AtomicFile.h"
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <cstring>
#include <cwchar>
#include <memory>

namespace snap {
namespace {
using Microsoft::WRL::ComPtr;
using Dib = std::unique_ptr<std::remove_pointer_t<HGLOBAL>, decltype(&GlobalFree)>;

void check(HRESULT result) {
    if (FAILED(result)) throw std::runtime_error("Windows image output failed");
}

void validate(const Image& image) {
    if (pixelCount(image.width, image.height) != image.pixels.size())
        throw std::invalid_argument("invalid image buffer");
}

uint32_t opaque(uint32_t pixel) { return pixel | 0xff000000u; }

Dib makeDib(const Image& image, bool v5) {
    const auto bytes = static_cast<DWORD>(image.pixels.size() * sizeof(uint32_t));
    const DWORD headerSize = v5 ? sizeof(BITMAPV5HEADER) : sizeof(BITMAPINFOHEADER);
    Dib block(GlobalAlloc(GMEM_MOVEABLE, headerSize + bytes), &GlobalFree);
    if (!block) return block;
    auto* buffer = static_cast<BYTE*>(GlobalLock(block.get()));
    if (!buffer) {
        block.reset();
        return block;
    }
    // The first 40 bytes have the BITMAPINFOHEADER layout. Positive height
    // keeps both representations compatible with bottom-up DIB readers.
    BITMAPV5HEADER header{};
    header.bV5Size = headerSize;
    header.bV5Width = image.width;
    header.bV5Height = image.height;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = v5 ? BI_BITFIELDS : BI_RGB;
    header.bV5SizeImage = bytes;
    header.bV5RedMask = 0x00ff0000;
    header.bV5GreenMask = 0x0000ff00;
    header.bV5BlueMask = 0x000000ff;
    header.bV5AlphaMask = 0xff000000;
    header.bV5CSType = LCS_sRGB;
    header.bV5Intent = LCS_GM_IMAGES;
    std::memcpy(buffer, &header, headerSize);
    auto* dst = reinterpret_cast<uint32_t*>(buffer + headerSize);
    for (int y = image.height - 1; y >= 0; --y) {
        const auto* src = image.pixels.data() + size_t(y) * image.width;
        dst = std::transform(src, src + image.width, dst, opaque);
    }
    GlobalUnlock(block.get());
    return block;
}

struct SystemClipboard final : output::Clipboard {
    HWND owner;
    explicit SystemClipboard(HWND window) : owner(window) {}
    bool open() noexcept override {
#ifdef SNAP_TEST_DESKTOP
        // A private desktop still shares the user's clipboard.
        return false;
#else
        return owner && OpenClipboard(owner);
#endif
    }
    bool clear() noexcept override { return EmptyClipboard() != FALSE; }
    bool publish(UINT format, HGLOBAL data) noexcept override {
        return SetClipboardData(format, data) != nullptr;
    }
    void close() noexcept override { CloseClipboard(); }
    void wait(DWORD ms) noexcept override { Sleep(ms); }
};

bool largeImage(const Image& image) {
    return image.pixels.size() > 128u * 1024 * 1024 / sizeof(uint32_t);
}

// WIC needs a seekable stream. Keep writing directly to the file handle
// so large PNGs need no second full-sized memory buffer or path reopen.
class PngStream final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IStream> {
    HANDLE file;
public:
    explicit PngStream(HANDLE handle) noexcept : file(handle) {}
    STDMETHODIMP Write(const void* bytes, ULONG size, ULONG* count) override {
        DWORD done = 0;
        const bool ok = WriteFile(file, bytes, size, &done, nullptr) != FALSE;
        if (count) *count = done;
        return ok && done == size ? S_OK : STG_E_WRITEFAULT;
    }
    STDMETHODIMP Seek(LARGE_INTEGER delta, DWORD origin, ULARGE_INTEGER* position) override {
        LARGE_INTEGER result{};
        if (!SetFilePointerEx(file, delta, &result, origin)) return STG_E_SEEKERROR;
        if (position) position->QuadPart = result.QuadPart;
        return S_OK;
    }
    STDMETHODIMP SetSize(ULARGE_INTEGER length) override {
        FILE_END_OF_FILE_INFO size{};
        size.EndOfFile.QuadPart = length.QuadPart;
        return SetFileInformationByHandle(file, FileEndOfFileInfo, &size, sizeof(size)) ?
               S_OK : STG_E_WRITEFAULT;
    }
    STDMETHODIMP Stat(STATSTG* stat, DWORD) override {
        if (!stat) return STG_E_INVALIDPOINTER;
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size)) return STG_E_READFAULT;
        *stat = {};
        stat->type = STGTY_STREAM;
        stat->grfMode = STGM_WRITE | STGM_SHARE_EXCLUSIVE;
        stat->cbSize.QuadPart = size.QuadPart;
        return S_OK;
    }
    STDMETHODIMP Commit(DWORD) override { return FlushFileBuffers(file) ? S_OK : STG_E_WRITEFAULT; }
    STDMETHODIMP Read(void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP Revert() override { return E_NOTIMPL; }
    STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(IStream**) override { return E_NOTIMPL; }
};

void writeWic(IStream* stream, const Image& image, Format type=Format::PNG,int quality=90) {
    validate(image);
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&factory)));
    ComPtr<IWICBitmapEncoder> encoder;
    auto container=type==Format::JPEG ? GUID_ContainerFormatJpeg :
                   type==Format::BMP ? GUID_ContainerFormatBmp : GUID_ContainerFormatPng;
    check(factory->CreateEncoder(container, nullptr, &encoder));
    check(encoder->Initialize(stream, WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    check(encoder->CreateNewFrame(&frame, &options));
    if(type==Format::JPEG && options) {
        PROPBAG2 option{};
        option.pstrName=const_cast<wchar_t*>(L"ImageQuality");
        VARIANT value{};
        value.vt=VT_R4;
        value.fltVal=quality/100.f;
        check(options->Write(1,&option,&value));
    }
    check(frame->Initialize(options.Get()));
    check(frame->SetSize(image.width, image.height));
    const bool rgb=type!=Format::PNG;
    WICPixelFormatGUID format = rgb?GUID_WICPixelFormat24bppBGR:GUID_WICPixelFormat32bppBGRA;
    const auto expected=format;
    check(frame->SetPixelFormat(&format));
    if (format != expected) throw std::runtime_error("unsupported WIC format");
    const UINT stride = UINT(image.width) * (rgb?3:4);
    const int chunk = std::min(image.height, 128);
    std::vector<uint32_t> rows(size_t(chunk) * image.width);
    for (int y = 0; y < image.height; y += chunk) {
        const int n = std::min(chunk, image.height - y);
        const auto* src = image.pixels.data() + size_t(y) * image.width;
        if(rgb) {
            auto dst=reinterpret_cast<BYTE*>(rows.data());
            for(int i=0;i<n*image.width;++i) {
                *dst++=BYTE(src[i]); *dst++=BYTE(src[i]>>8); *dst++=BYTE(src[i]>>16);
            }
        } else std::transform(src, src + size_t(n) * image.width, rows.data(), opaque);
        check(frame->WritePixels(n, stride, n * stride, reinterpret_cast<BYTE*>(rows.data())));
    }
    check(frame->Commit());
    check(encoder->Commit());
}

std::wstring choosePath(HWND owner,Format& type) {
    ComPtr<IFileSaveDialog> dialog;
    check(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&dialog)));
    constexpr GUID saveDialogId{0x65ec1b06, 0xd5d4, 0x4700, {0xab,0xa9,0x1a,0xcc,0xc8,0x0a,0x89,0x4c}};
    check(dialog->SetClientGuid(saveDialogId));
    FILEOPENDIALOGOPTIONS flags{};
    check(dialog->GetOptions(&flags));
    check(dialog->SetOptions(flags | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                             FOS_NOCHANGEDIR | FOS_DONTADDTORECENT | FOS_STRICTFILETYPES));
    ComPtr<IShellItem> pictures;
    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_Pictures, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&pictures))))
        dialog->SetDefaultFolder(pictures.Get());
    const COMDLG_FILTERSPEC filters[]={{L"PNG 图片",L"*.png"},{L"WebP 图片",L"*.webp"},
        {L"JPEG 图片",L"*.jpg;*.jpeg"},{L"BMP 图片",L"*.bmp"}};
    check(dialog->SetFileTypes(4,filters));
    check(dialog->SetDefaultExtension(L"png"));
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t name[64]{};
    std::swprintf(name, 64, L"截图_%04d%02d%02d_%02d%02d%02d_%03d.png",
                  time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
    check(dialog->SetFileName(name));
    check(dialog->SetTitle(L"保存截图"));
    const HRESULT result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    check(result);
    ComPtr<IShellItem> file;
    check(dialog->GetResult(&file));
    UINT index{};
    check(dialog->GetFileTypeIndex(&index));
    type=index==2?Format::WebP:index==3?Format::JPEG:index==4?Format::BMP:Format::PNG;
    PWSTR path{};
    check(file->GetDisplayName(SIGDN_FILESYSPATH, &path));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> hold(path, &CoTaskMemFree);
    return path;
}
} // namespace

output::CopyResult output::publishImage(Clipboard& destination, const Image& image) {
    validate(image);
    auto primary = makeDib(image, true);
    auto fallback = !largeImage(image) || !primary ? makeDib(image, false) : Dib(nullptr, &GlobalFree);
    if (!primary && !fallback) return CopyResult::Failed;
    // Prepare both representations before touching the current clipboard.
    bool opened = destination.open();
    for (const DWORD delay : {20u, 40u, 80u, 160u}) {
        if (opened) break;
        destination.wait(delay);
        opened = destination.open();
    }
    if (!opened) return CopyResult::Busy;
    bool copied = false;
    if (destination.clear()) {
        if (primary && destination.publish(CF_DIBV5, primary.get())) {
            primary.release();
            copied = true;
        }
        if (fallback && destination.publish(CF_DIB, fallback.get())) {
            fallback.release();
            copied = true;
        }
    }
    destination.close();
    return copied ? CopyResult::Copied : CopyResult::Failed;
}

bool copyImage(HWND owner, const Image& image) {
    try {
        if (largeImage(image) && MessageBoxW(owner, L"图片超过 128 MiB，建议保存为 PNG。仍要复制吗？",
                                 L"SnapLite", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_TOPMOST) != IDYES)
            return false;
        SystemClipboard clipboard(owner);
        const auto result = output::publishImage(clipboard, image);
        if (result == output::CopyResult::Copied) return true;
        if (result == output::CopyResult::Busy) {
            MessageBoxW(owner, L"剪贴板正忙，请稍后重试或另存为 PNG。", L"SnapLite", MB_ICONWARNING | MB_TOPMOST);
            return false;
        }
    } catch (...) {
        // The existing selection stays available for a retry.
    }
    MessageBoxW(owner, L"无法复制图片，请缩小选区或另存为 PNG。", L"SnapLite", MB_ICONWARNING | MB_TOPMOST);
    return false;
}

std::vector<unsigned char> encodePng(const Image& image) {
    ComPtr<IStream> stream;
    check(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
    writeWic(stream.Get(), image);
    STATSTG info{};
    check(stream->Stat(&info, STATFLAG_NONAME));
    if (info.cbSize.QuadPart > 32u * 1024 * 1024)
        throw std::length_error("PNG exceeds OCR payload limit");
    std::vector<unsigned char> png(info.cbSize.LowPart);
    check(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    ULONG read = 0;
    check(stream->Read(png.data(), info.cbSize.LowPart, &read));
    if (read != png.size()) throw std::runtime_error("incomplete PNG");
    return png;
}

void output::writeAtomically(const std::wstring& path, const std::function<void(IStream*)>& write, bool replace) {
    AtomicFile file(path,replace);
    auto stream = Microsoft::WRL::Make<PngStream>(file.handle());
    if (!stream) throw std::bad_alloc();
    write(stream.Get());
    stream.Reset();
    file.commit();
}

void output::savePng(const std::wstring& path, const Image& image) {
    writeAtomically(path, [&image](IStream* stream) { writeWic(stream, image); });
}

bool saveImage(HWND owner, const Image& image) {
    try {
        std::wstring path;
        return output::saveAs(owner,image,Settings{},path);
    } catch (...) {
        MessageBoxW(owner, L"保存失败。请检查剩余空间和文件夹权限，或换一个位置重试。",
                    L"SnapLite", MB_ICONWARNING | MB_TOPMOST);
        return false;
    }
}

namespace output {
namespace fs=std::filesystem;
std::wstring folderFor(const Settings& s,Mode mode) {
    fs::path dir=s.directory;
    if(mode==Scroll && !s.scrollDirectory.empty()) dir=s.scrollDirectory;
    if(mode==Record && !s.recordDirectory.empty()) dir=s.recordDirectory;
    if(s.dateFolder) {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t date[16]{};
        swprintf_s(date,L"%04u-%02u-%02u",t.wYear,t.wMonth,t.wDay);
        dir/=date;
    }
    return dir.wstring();
}

static void writeImage(const std::wstring& path,const Image& image,const Settings& s,bool replace) {
    validate(image);
    writeAtomically(path,[&](IStream* stream) {
        if(s.format!=Format::WebP) return writeWic(stream,image,s.format,s.quality);
        if(image.width>WEBP_MAX_DIMENSION || image.height>WEBP_MAX_DIMENSION)
            throw std::length_error("WebP size limit");
        const auto pixels=reinterpret_cast<const uint8_t*>(image.pixels.data());
        uint8_t* raw=nullptr;
        auto n=s.webpLossless?WebPEncodeLosslessBGRA(pixels,image.width,image.height,image.width*4,&raw)
                             :WebPEncodeBGRA(pixels,image.width,image.height,image.width*4,float(s.quality),&raw);
        std::unique_ptr<uint8_t,decltype(&WebPFree)> bytes(raw,&WebPFree);
        if(!n || n>MAXDWORD) throw std::runtime_error("WebP encoder");
        ULONG written{};
        check(stream->Write(raw,ULONG(n),&written));
        if(written!=n) throw std::runtime_error("short WebP write");
    },replace);
}

template<class Writer>
static std::wstring uniqueFile(const Settings& settings, Mode mode, Writer write) {
    const fs::path dir=folderFor(settings,mode);
    const fs::path file=sampleName(settings);
    if(!dir.is_absolute() || file.has_parent_path() || file.wstring().find_first_of(L"<>:\"/\\|?*")!=std::wstring::npos)
        throw std::runtime_error("invalid output path");
    fs::create_directories(dir);
    for(unsigned n=0;n<10000;++n) {
        auto path=dir/(n?fs::path(file.stem().wstring()+L" ("+std::to_wstring(n)+L")"+file.extension().wstring()):file);
        if(fs::exists(path)) continue;
        // The commit itself also disallows replacement if another process won the race.
        try { write(path.wstring()); }
        catch(...) { if(fs::exists(path)) continue; throw; }
        return path.wstring();
    }
    throw std::runtime_error("name collision");
}

std::wstring autoSave(const Settings& settings,const Image& image,bool longImage) {
    Settings s=settings;
    if(longImage && s.scrollFormat>=0) s.format=static_cast<Format>(s.scrollFormat);
    return uniqueFile(s,longImage?Scroll:Capture,[&](const std::wstring& path){writeImage(path,image,s,false);});
}

std::wstring saveRecording(const Settings& settings,const unsigned char* buffer,size_t n) {
    if(!buffer || !n || n>MAXDWORD) throw std::runtime_error("invalid recording");
    Settings s=settings;
    s.format=Format::WebP;
    return uniqueFile(s,Record,[&](const std::wstring& path) {
        AtomicFile file(path,false);
        DWORD written{};
        if(!WriteFile(file.handle(),buffer,DWORD(n),&written,nullptr) || written!=n)
            throw std::runtime_error("short recording write");
        file.commit();
    });
}

bool saveAs(HWND owner,const Image& image,const Settings& settings,std::wstring& result) {
    auto s=settings;
    const auto path=choosePath(owner,s.format);
    if(path.empty()) return false;
    try { writeImage(path,image,s,true); }
    catch(const std::exception& e) {
        const bool tooLarge=dynamic_cast<const std::length_error*>(&e)!=nullptr;
        MessageBoxW(owner,tooLarge?L"保存失败。WebP 单边不能超过 16383 像素，请改用 PNG。":
            L"保存失败。请检查目标文件是否被占用、文件夹权限和磁盘空间，或换个位置重试。",
            L"SnapLite · 保存图片",MB_TOPMOST|MB_ICONWARNING);
        return false;
    }
    result=path;
    return true;
}
}
} // namespace snap
