#include "abi/renderer_api.h"
#include "d3d12/d3d12_backend.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool condition, const char* message) {
    if (condition) {
        std::printf("  [PASS] %s\n", message);
    } else {
        std::printf("  [FAIL] %s\n", message);
        ++g_failures;
    }
}

bool log_contains(wde::LogRing& log, uint32_t level, const std::string& needle) {
    bool found = false;
    uint32_t entry_level = 0;
    std::string message;
    while (log.pop(entry_level, message)) {
        if (entry_level == level && message.find(needle) != std::string::npos) {
            found = true;
        }
    }
    return found;
}

class FailingSwapChain final : public IDXGISwapChain3 {
public:
    explicit FailingSwapChain(IDXGISwapChain3* inner) : inner_(inner) {}

    int fail_get_buffer_index = -1;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == __uuidof(IUnknown) ||
            riid == __uuidof(IDXGIObject) ||
            riid == __uuidof(IDXGIDeviceSubObject) ||
            riid == __uuidof(IDXGISwapChain) ||
            riid == __uuidof(IDXGISwapChain1) ||
            riid == __uuidof(IDXGISwapChain2) ||
            riid == __uuidof(IDXGISwapChain3)) {
            *ppv = static_cast<IDXGISwapChain3*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_count_; }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --ref_count_;
        if (count == 0) delete this;
        return count;
    }

    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID Name, UINT DataSize, const void* pData) override {
        return inner_ ? inner_->SetPrivateData(Name, DataSize, pData) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID Name, const IUnknown* pUnknown) override {
        return inner_ ? inner_->SetPrivateDataInterface(Name, pUnknown) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID Name, UINT* pDataSize, void* pData) override {
        return inner_ ? inner_->GetPrivateData(Name, pDataSize, pData) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** ppParent) override {
        return inner_ ? inner_->GetParent(riid, ppParent) : E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** ppDevice) override {
        return inner_ ? inner_->GetDevice(riid, ppDevice) : E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Present(UINT SyncInterval, UINT Flags) override {
        return inner_ ? inner_->Present(SyncInterval, Flags) : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE GetBuffer(UINT Buffer, REFIID riid, void** ppSurface) override {
        if (static_cast<int>(Buffer) == fail_get_buffer_index) {
            if (ppSurface) *ppSurface = nullptr;
            return E_FAIL;
        }
        return inner_ ? inner_->GetBuffer(Buffer, riid, ppSurface) : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL Fullscreen, IDXGIOutput* pTarget) override {
        return inner_ ? inner_->SetFullscreenState(Fullscreen, pTarget) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* pFullscreen, IDXGIOutput** ppTarget) override {
        return inner_ ? inner_->GetFullscreenState(pFullscreen, ppTarget) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* pDesc) override {
        return inner_ ? inner_->GetDesc(pDesc) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags) override {
        return inner_ ? inner_->ResizeBuffers(BufferCount, Width, Height, NewFormat, SwapChainFlags) : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* pNewTargetParameters) override {
        return inner_ ? inner_->ResizeTarget(pNewTargetParameters) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** ppOutput) override {
        return inner_ ? inner_->GetContainingOutput(ppOutput) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* pStats) override {
        return inner_ ? inner_->GetFrameStatistics(pStats) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* pLastPresentCount) override {
        return inner_ ? inner_->GetLastPresentCount(pLastPresentCount) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* pDesc) override {
        return inner_ ? inner_->GetDesc1(pDesc) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pDesc) override {
        return inner_ ? inner_->GetFullscreenDesc(pDesc) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* pHwnd) override {
        return inner_ ? inner_->GetHwnd(pHwnd) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID refiid, void** ppUnk) override {
        return inner_ ? inner_->GetCoreWindow(refiid, ppUnk) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE Present1(UINT SyncInterval, UINT PresentFlags, const DXGI_PRESENT_PARAMETERS* pPresentParameters) override {
        return inner_ ? inner_->Present1(SyncInterval, PresentFlags, pPresentParameters) : E_NOTIMPL;
    }

    BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override {
        return inner_ ? inner_->IsTemporaryMonoSupported() : FALSE;
    }

    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** ppRestrictToOutput) override {
        return inner_ ? inner_->GetRestrictToOutput(ppRestrictToOutput) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* pColor) override {
        return inner_ ? inner_->SetBackgroundColor(pColor) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* pColor) override {
        return inner_ ? inner_->GetBackgroundColor(pColor) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION Rotation) override {
        return inner_ ? inner_->SetRotation(Rotation) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* pRotation) override {
        return inner_ ? inner_->GetRotation(pRotation) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetSourceSize(UINT Width, UINT Height) override {
        return inner_ ? inner_->SetSourceSize(Width, Height) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* pWidth, UINT* pHeight) override {
        return inner_ ? inner_->GetSourceSize(pWidth, pHeight) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT MaxLatency) override {
        return inner_ ? inner_->SetMaximumFrameLatency(MaxLatency) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* pMaxLatency) override {
        return inner_ ? inner_->GetMaximumFrameLatency(pMaxLatency) : E_NOTIMPL;
    }

    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override {
        return inner_ ? inner_->GetFrameLatencyWaitableObject() : nullptr;
    }

    HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F* pMatrix) override {
        return inner_ ? inner_->SetMatrixTransform(pMatrix) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F* pMatrix) override {
        return inner_ ? inner_->GetMatrixTransform(pMatrix) : E_NOTIMPL;
    }

    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override {
        return inner_ ? inner_->GetCurrentBackBufferIndex() : 0u;
    }

    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE ColorSpace, UINT* pColorSpaceSupport) override {
        return inner_ ? inner_->CheckColorSpaceSupport(ColorSpace, pColorSpaceSupport) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE ColorSpace) override {
        return inner_ ? inner_->SetColorSpace1(ColorSpace) : E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT Format, UINT SwapChainFlags,
                                              const UINT* pCreationNodeMask, IUnknown* const* ppPresentQueue) override {
        return inner_ ? inner_->ResizeBuffers1(BufferCount, Width, Height, Format, SwapChainFlags, pCreationNodeMask, ppPresentQueue) : E_NOTIMPL;
    }

private:
    std::atomic<ULONG> ref_count_{ 1 };
    IDXGISwapChain3* inner_ = nullptr;
};

HWND create_test_window() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"HiraethBackendInternalTestWindow";
    RegisterClassExW(&wc);
    return CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW,
                           wc.lpszClassName, L"", WS_POPUP,
                           0, 0, 128, 96, nullptr, nullptr, wc.hInstance, nullptr);
}

bool create_test_target(wde::D3D12DeviceContext& ctx, HWND hwnd, wde::SwapChainTarget& target) {
    std::string err;
    const bool ok = ctx.create_target(&target, hwnd, 128, 96, 1.0f, err);
    check(ok, "test swap chain target created");
    if (!ok) {
        std::printf("    create_target error: %s\n", err.c_str());
    }
    return ok;
}

bool check_guard_rejects(wde::D3D12DeviceContext& ctx, wde::SwapChainTarget& target, const char* message) {
    Microsoft::WRL::ComPtr<ID3D12Resource> before0 = target.back_buffers[0];
    Microsoft::WRL::ComPtr<ID3D12Resource> before1 = target.back_buffers[1];
    std::string err;
    const bool ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
    const bool rolled = !ok && err == "resize_target: allocator or upload buffers are not initialized" &&
                        target.back_buffers[0].Get() == before0.Get() &&
                        target.back_buffers[1].Get() == before1.Get();
    check(rolled, message);
    return rolled;
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    HWND hwnd = create_test_window();
    check(hwnd != nullptr, "hidden test window created");
    if (!hwnd) return 1;

    wde::LogRing log;
    wde::D3D12DeviceContext ctx;
    std::string err;
    const bool initialized = ctx.initialize(WDE_ADAPTER_FORCE_WARP, &log, err);
    check(initialized && ctx.is_warp(), "WARP D3D12 backend initialized");
    if (!initialized) {
        std::printf("    initialize error: %s\n", err.c_str());
        DestroyWindow(hwnd);
        return 1;
    }

    // Guard tests: each missing allocator/upload buffer must be rejected without
    // touching the existing RTV/back-buffer set.
    {
        wde::SwapChainTarget target;
        if (create_test_target(ctx, hwnd, target)) {
            target.allocators[1].Reset();
            check_guard_rejects(ctx, target, "resize_target rejects missing allocator without touching RTVs");
            ctx.destroy_target_resources(&target);
        }
    }
    {
        wde::SwapChainTarget target;
        if (create_test_target(ctx, hwnd, target)) {
            if (target.cb_upload[0] && target.cb_mapped[0]) {
                target.cb_upload[0]->Unmap(0, nullptr);
                target.cb_mapped[0] = nullptr;
            }
            target.cb_upload[0].Reset();
            check_guard_rejects(ctx, target, "resize_target rejects missing constant buffer upload without touching RTVs");
            ctx.destroy_target_resources(&target);
        }
    }
    {
        wde::SwapChainTarget target;
        if (create_test_target(ctx, hwnd, target)) {
            if (target.inst_upload[1] && target.inst_mapped[1]) {
                target.inst_upload[1]->Unmap(0, nullptr);
                target.inst_mapped[1] = nullptr;
            }
            target.inst_upload[1].Reset();
            check_guard_rejects(ctx, target, "resize_target rejects missing instance upload without touching RTVs");
            ctx.destroy_target_resources(&target);
        }
    }

    // Partial RTV reconstruction failure tests via a wrapped swap chain.
    wde::SwapChainTarget target;
    Microsoft::WRL::ComPtr<FailingSwapChain> mock;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> wrapped;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> real_swap_chain;
    bool target_ok = create_test_target(ctx, hwnd, target);
    if (target_ok) {
        real_swap_chain = target.swap_chain;
        mock.Attach(new FailingSwapChain(real_swap_chain.Get()));
        const HRESULT qi_hr = mock->QueryInterface(IID_PPV_ARGS(&wrapped));
        check(SUCCEEDED(qi_hr) && wrapped != nullptr, "failing swap chain wrapper exposes IDXGISwapChain3");
        if (SUCCEEDED(qi_hr) && wrapped != nullptr) {
            target.swap_chain = wrapped;
            wrapped.Reset();

            // Same-size reconstruction, failure on the second buffer.
            mock->fail_get_buffer_index = 1;
            target.back_buffers[1].Reset();
            err.clear();
            bool ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
            check(!ok && err.find("IDXGISwapChain::GetBuffer") != std::string::npos &&
                  !target.back_buffers[0] && !target.back_buffers[1],
                  "same-size RTV failure at buffer 1 rolls back partial buffers");
            mock->fail_get_buffer_index = -1;
            err.clear();
            ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
            check(ok && target.back_buffers[0] && target.back_buffers[1],
                  "same-size RTV retry after failure succeeds");
            err.clear();
            check(ctx.present_target(&target, 0, err) == WDE_OK,
                  "present succeeds after same-size RTV recovery");

            // Same-size reconstruction, failure on the first buffer.
            mock->fail_get_buffer_index = 0;
            target.back_buffers[1].Reset();
            err.clear();
            ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
            check(!ok && err.find("IDXGISwapChain::GetBuffer") != std::string::npos &&
                  !target.back_buffers[0] && !target.back_buffers[1],
                  "same-size RTV failure at buffer 0 leaves no stale buffers");
            mock->fail_get_buffer_index = -1;
            err.clear();
            ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
            check(ok && target.back_buffers[0] && target.back_buffers[1],
                  "same-size RTV retry after buffer 0 failure succeeds");
            err.clear();
            check(ctx.present_target(&target, 0, err) == WDE_OK,
                  "present succeeds after buffer 0 recovery");

            // Size-change reconstruction, failure on the second buffer.
            mock->fail_get_buffer_index = 1;
            err.clear();
            ok = ctx.resize_target(&target, 192, 144, 1.0f, err);
            check(!ok && err.find("IDXGISwapChain::GetBuffer") != std::string::npos &&
                  !target.back_buffers[0] && !target.back_buffers[1] &&
                  target.phys_w == 192 && target.phys_h == 144,
                  "size-change RTV failure at buffer 1 rolls back partial buffers");
            mock->fail_get_buffer_index = -1;
            err.clear();
            ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
            check(ok && target.back_buffers[0] && target.back_buffers[1],
                  "size-change RTV retry after failure succeeds");
            err.clear();
            check(ctx.present_target(&target, 0, err) == WDE_OK,
                  "present succeeds after size-change RTV recovery");

            // Size-change reconstruction, failure on the first buffer.
            mock->fail_get_buffer_index = 0;
            err.clear();
            ok = ctx.resize_target(&target, 160, 120, 1.0f, err);
            check(!ok && err.find("IDXGISwapChain::GetBuffer") != std::string::npos &&
                  !target.back_buffers[0] && !target.back_buffers[1] &&
                  target.phys_w == 160 && target.phys_h == 120,
                  "size-change RTV failure at buffer 0 leaves no stale buffers");
            mock->fail_get_buffer_index = -1;
            err.clear();
            ok = ctx.resize_target(&target, target.phys_w, target.phys_h, target.dpi_scale, err);
            check(ok && target.back_buffers[0] && target.back_buffers[1],
                  "size-change RTV retry after buffer 0 failure succeeds");
            err.clear();
            check(ctx.present_target(&target, 0, err) == WDE_OK,
                  "present succeeds after buffer 0 size-change recovery");
        }
    }
    check(ctx.drain_gpu(), "GPU drains before test target teardown");
    ctx.destroy_target_resources(&target);
    mock.Reset();
    real_swap_chain.Reset();

    // Recovery drain handling: explicit warnings for uninitialized vs lost devices.
    ctx.shutdown();
    log.clear();
    err.clear();
    std::vector<wde::SwapChainTarget*> no_targets;
    bool recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, no_targets, err);
    check(recovered && err.empty(), "recovery from stopped backend succeeds with no targets");
    check(log_contains(log, wde::kLogWarn,
                       "recover_all_targets: GPU drain failed (backend not initialized); rebuilding from scratch"),
          "recovery logs explicit warning for failed drain on uninitialized backend");
    check(!ctx.is_device_lost(), "recovery clears device-lost state after reinitializing");

    ctx.shutdown();
    ctx.mark_device_lost();
    log.clear();
    err.clear();
    recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, no_targets, err);
    check(recovered && err.empty(), "recovery from device-lost backend succeeds with no targets");
    check(log_contains(log, wde::kLogWarn,
                       "recover_all_targets: GPU drain failed (device lost); continuing with teardown"),
          "recovery logs explicit warning for failed drain on lost device");
    check(!ctx.is_device_lost(), "recovery resets device-lost state after rebuilding");

    ctx.shutdown();
    DestroyWindow(hwnd);

    if (g_failures > 0) {
        std::printf("=== Backend internal tests failed (%d failure(s)) ===\n", g_failures);
        return 1;
    }
    std::printf("=== Backend internal tests passed ===\n");
    return 0;
}
