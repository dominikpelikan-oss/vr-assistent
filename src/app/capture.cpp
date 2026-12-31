#include "app/capture.h"

#include <dwmapi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <atomic>

namespace vra {

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgd = winrt::Windows::Graphics::DirectX;

struct Capture::Impl {
    wgd::Direct3D11::IDirect3DDevice device{nullptr};
    wgc::GraphicsCaptureItem item{nullptr};
    wgc::Direct3D11CaptureFramePool pool{nullptr};
    wgc::GraphicsCaptureSession session{nullptr};
    wgc::GraphicsCaptureItem::Closed_revoker closedRevoker;
    winrt::Windows::Graphics::SizeInt32 size{};
    std::atomic<bool> closed{false};
    wgc::Direct3D11CaptureFrame frame{nullptr};  // hält das zuletzt gelieferte Bild am Leben

    ~Impl() {
        closedRevoker.revoke();
        frame = nullptr;
        if (session) session.Close();
        if (pool) pool.Close();
    }
};

RECT targetRect(const CaptureTarget& target) {
    RECT rect{};
    if (target.window) {
        if (FAILED(DwmGetWindowAttribute(target.window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect)))) {
            GetWindowRect(target.window, &rect);
        }
    } else if (target.monitor) {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(target.monitor, &info)) rect = info.rcMonitor;
    }
    return rect;
}

Capture::Capture() = default;
Capture::~Capture() = default;

bool Capture::start(ID3D11Device* device, const CaptureTarget& target) {
    stop();
    try {
        auto impl = std::make_unique<Impl>();
        const auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        if (target.window) {
            winrt::check_hresult(interop->CreateForWindow(target.window, winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                          winrt::put_abi(impl->item)));
        } else {
            winrt::check_hresult(interop->CreateForMonitor(target.monitor, winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                                           winrt::put_abi(impl->item)));
        }
        ComPtr<IDXGIDevice> dxgi;
        winrt::check_hresult(device->QueryInterface(IID_PPV_ARGS(&dxgi)));
        winrt::com_ptr<::IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
        impl->device = inspectable.as<wgd::Direct3D11::IDirect3DDevice>();
        impl->size = impl->item.Size();
        impl->pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
            impl->device, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, impl->size);
        impl->session = impl->pool.CreateCaptureSession(impl->item);
        impl->closedRevoker = impl->item.Closed(winrt::auto_revoke, [p = impl.get()](auto&&, auto&&) { p->closed = true; });

        // Gelben Aufnahmerahmen ausblenden, wo Windows das erlaubt (ab Windows 11).
        using winrt::Windows::Foundation::Metadata::ApiInformation;
        if (ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired")) {
            try {
                impl->session.IsBorderRequired(false);
            } catch (const winrt::hresult_error&) {
            }
        }
        impl->session.StartCapture();
        m_impl = std::move(impl);
        return true;
    } catch (const winrt::hresult_error& e) {
        logLine("Bildschirmübertragung: 0x%08X %s", static_cast<unsigned>(e.code()), winrt::to_string(e.message()).c_str());
        return false;
    }
}

void Capture::stop() { m_impl.reset(); }

bool Capture::closed() const { return m_impl && m_impl->closed; }

ComPtr<ID3D11Texture2D> Capture::nextFrame(uint32_t& width, uint32_t& height) {
    if (!m_impl) return nullptr;
    try {
        wgc::Direct3D11CaptureFrame newest{nullptr};
        while (const auto frame = m_impl->pool.TryGetNextFrame()) newest = frame;
        if (!newest) return nullptr;
        m_impl->frame = newest;

        ComPtr<ID3D11Texture2D> texture;
        const auto access = newest.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(&texture)));
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        const auto content = newest.ContentSize();
        width = std::min(desc.Width, static_cast<UINT>(std::max(content.Width, 1)));
        height = std::min(desc.Height, static_cast<UINT>(std::max(content.Height, 1)));

        if (content.Width > 0 && content.Height > 0 &&
            (content.Width != m_impl->size.Width || content.Height != m_impl->size.Height)) {
            // Fenstergröße geändert: ab dem nächsten Bild in neuer Größe.
            m_impl->size = content;
            m_impl->pool.Recreate(m_impl->device, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, content);
        }
        return texture;
    } catch (const winrt::hresult_error& e) {
        logLine("Bildschirmübertragung unterbrochen: 0x%08X", static_cast<unsigned>(e.code()));
        m_impl->closed = true;
        return nullptr;
    }
}

}  // namespace vra
