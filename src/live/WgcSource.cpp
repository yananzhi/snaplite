#include "Capture.h"
#include <d3d11.h>
#include <cstring>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

namespace snap::live {
namespace {
using namespace winrt;
using namespace winrt::Windows::Graphics;
using namespace winrt::Windows::Graphics::Capture;
using DXAccess = ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;

struct Apartment {
    Apartment() { init_apartment(apartment_type::single_threaded); }
    ~Apartment() { uninit_apartment(); }
};

com_ptr<IDXGIAdapter> adapterFor(HMONITOR monitor) {
    com_ptr<IDXGIFactory> factory;
    check_hresult(CreateDXGIFactory(__uuidof(IDXGIFactory), factory.put_void()));
    for (UINT i = 0; ; ++i) {
        com_ptr<IDXGIAdapter> adapter;
        HRESULT status = factory->EnumAdapters(i, adapter.put());
        if (status == DXGI_ERROR_NOT_FOUND) return nullptr;
        check_hresult(status);
        for (UINT j = 0; ; ++j) {
            com_ptr<IDXGIOutput> display;
            status = adapter->EnumOutputs(j, display.put());
            if (status == DXGI_ERROR_NOT_FOUND) break;
            check_hresult(status);
            DXGI_OUTPUT_DESC info{};
            check_hresult(display->GetDesc(&info));
            if (info.Monitor == monitor) return adapter;
        }
    }
}

class GpuCapture final : public FrameSource {
    Apartment apartment_;
    com_ptr<ID3D11Device> device_;
    com_ptr<ID3D11DeviceContext> context_;
    com_ptr<ID3D11Texture2D> staging_;
    GraphicsCaptureItem item_{nullptr};
    Direct3D11CaptureFramePool pool_{nullptr};
    GraphicsCaptureSession session_{nullptr};
    std::shared_ptr<std::atomic_bool> closed_ = std::make_shared<std::atomic_bool>(false);
    GraphicsCaptureItem::Closed_revoker closedEvent_;
    D3D11_BOX crop_{};
    SizeInt32 desktop_{};
public:
    void start(const RECT& area, bool mouse) {
        if (!GraphicsCaptureSession::IsSupported()) throw hresult_not_implemented();
        auto monitor = MonitorFromRect(&area, MONITOR_DEFAULTTONULL);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        check_bool(GetMonitorInfoW(monitor, &info));
        auto interop = get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        check_hresult(interop->CreateForMonitor(monitor, guid_of<GraphicsCaptureItem>(), put_abi(item_)));
        // A closed item can leave the pool empty forever. Empty polls alone
        // cannot distinguish that state from a legitimately static screen.
        closedEvent_ = item_.Closed(auto_revoke, [flag = closed_](const auto&, const auto&) noexcept {
            flag->store(true);
        });
        desktop_ = item_.Size();
        const RECT& m = info.rcMonitor;
        if (desktop_.Width != m.right - m.left || desktop_.Height != m.bottom - m.top)
            throw hresult_invalid_argument();
        crop_ = {UINT(area.left - m.left), UINT(area.top - m.top), 0,
                 UINT(area.right - m.left), UINT(area.bottom - m.top), 1};
        auto adapter = adapterFor(monitor);
        check_hresult(D3D11CreateDevice(adapter.get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
            nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            device_.put(), nullptr, context_.put()));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = crop_.right - crop_.left;
        desc.Height = crop_.bottom - crop_.top;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check_hresult(device_->CreateTexture2D(&desc, nullptr, staging_.put()));
        com_ptr<::IInspectable> bridge;
        check_hresult(CreateDirect3D11DeviceFromDXGIDevice(device_.as<IDXGIDevice>().get(), bridge.put()));
        namespace dx = winrt::Windows::Graphics::DirectX;
        pool_ = Direct3D11CaptureFramePool::CreateFreeThreaded(bridge.as<dx::Direct3D11::IDirect3DDevice>(),
            dx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, desktop_);
        session_ = pool_.CreateCaptureSession(item_);
        session_.IsCursorCaptureEnabled(mouse);
        session_.StartCapture();
    }

    ~GpuCapture() override {
        closedEvent_.revoke();
        try { if (session_) session_.Close(); } catch (...) {}
        try { if (pool_) pool_.Close(); } catch (...) {}
    }

    bool read(Surface& output, int64_t& capturedMs) override {
        check_hresult(device_->GetDeviceRemovedReason());
        if (closed_->load()) throw hresult_error(RO_E_CLOSED);
        // The event touches only the flag. All D3D work stays on this thread.
        auto frame = pool_.TryGetNextFrame();
        if (!frame) return false;
        if (auto latest = pool_.TryGetNextFrame()) {
            frame.Close();
            frame = std::move(latest);
        }
        const auto size = frame.ContentSize();
        if (size.Width != desktop_.Width || size.Height != desktop_.Height)
            throw hresult_invalid_argument();
        auto source = frame.Surface().as<DXAccess>();
        com_ptr<ID3D11Texture2D> texture;
        check_hresult(source->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
        context_->CopySubresourceRegion(staging_.get(), 0, 0, 0, 0, texture.get(), 0, &crop_);
        const auto ms = frame.SystemRelativeTime().count() / 10000;
        frame.Close();
        D3D11_MAPPED_SUBRESOURCE map{};
        check_hresult(context_->Map(staging_.get(), 0, D3D11_MAP_READ, 0, &map));
        for (int y = 0; y < output.size.height; ++y) {
            std::memcpy(output.bits + size_t(y) * output.size.width,
                        static_cast<uint8_t*>(map.pData) + size_t(y) * map.RowPitch, size_t(output.size.width) * 4);
        }
        context_->Unmap(staging_.get(), 0);
        capturedMs = ms;
        return true;
    }
};
}

std::unique_ptr<FrameSource> FrameSource::open(const RECT& area, bool mouse) {
    auto source = std::make_unique<GpuCapture>();
    source->start(area, mouse);
    return source;
}

} // namespace snap::live
