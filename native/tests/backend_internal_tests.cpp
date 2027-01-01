// Windows integration tests for the internal D3D12 backend.
// Requirements: an interactive Windows desktop session with D3D12, DirectComposition,
// and the WARP software adapter available. The tests create hidden Win32 windows and
// perform real D3D12/DirectComposition initialization using WDE_ADAPTER_FORCE_WARP.
// Failures before the first [PASS] lines usually indicate missing/unavailable graphics
// or desktop-composition support in the test environment, not a product bug.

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

void append_u32le(std::vector<uint8_t>& v, uint32_t u) {
    v.push_back(static_cast<uint8_t>(u & 0xFFu));
    v.push_back(static_cast<uint8_t>((u >> 8) & 0xFFu));
    v.push_back(static_cast<uint8_t>((u >> 16) & 0xFFu));
    v.push_back(static_cast<uint8_t>((u >> 24) & 0xFFu));
}

void append_f32le(std::vector<uint8_t>& v, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    append_u32le(v, bits);
}

std::vector<uint8_t> make_recovery_scene(uint32_t tex_id, const char* text) {
    const uint32_t text_len = static_cast<uint32_t>(std::strlen(text));
    const uint32_t padded_len = (text_len + 3u) & ~3u;
    std::vector<uint8_t> v;
    v.push_back('W'); v.push_back('D'); v.push_back('E'); v.push_back('2');
    append_u32le(v, 2u);
    append_u32le(v, 3u);

    append_u32le(v, WDE_CMD_CLEAR);
    append_f32le(v, 0.0f); append_f32le(v, 0.0f); append_f32le(v, 0.0f); append_f32le(v, 0.0f);

    append_u32le(v, WDE_CMD_TEXT_UTF8);
    append_f32le(v, 8.0f); append_f32le(v, 8.0f); append_f32le(v, 18.0f);
    append_f32le(v, 1.0f); append_f32le(v, 1.0f); append_f32le(v, 1.0f); append_f32le(v, 1.0f);
    append_u32le(v, text_len);
    for (uint32_t i = 0; i < text_len; ++i) v.push_back(static_cast<uint8_t>(text[i]));
    for (uint32_t i = text_len; i < padded_len; ++i) v.push_back(0);

    append_u32le(v, WDE_CMD_IMAGE);
    append_u32le(v, tex_id);
    append_f32le(v, 20.0f); append_f32le(v, 20.0f); append_f32le(v, 32.0f); append_f32le(v, 32.0f);
    append_f32le(v, 0.0f); append_f32le(v, 0.0f); append_f32le(v, 1.0f); append_f32le(v, 1.0f);
    append_f32le(v, 1.0f); append_f32le(v, 1.0f); append_f32le(v, 1.0f); append_f32le(v, 1.0f);
    return v;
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
    check(ctx.drain_gpu() == wde::GpuSyncResult::kComplete, "GPU drains before test target teardown");
    ctx.destroy_target_resources(&target);
    mock.Reset();
    real_swap_chain.Reset();

    // Synchronization failures on a healthy device must not be reported as device loss.
    {
        const wde::D3D12DeviceContext::TestSyncFault faults[] = {
            wde::D3D12DeviceContext::TestSyncFault::kSignal,
            wde::D3D12DeviceContext::TestSyncFault::kSetEventOnCompletion,
            wde::D3D12DeviceContext::TestSyncFault::kWait,
        };
        const char* labels[] = {
            "queue Signal failure",
            "SetEventOnCompletion failure",
            "WaitForSingleObject failure",
        };
        for (size_t i = 0; i < 3; ++i) {
            log.clear();
            ctx.set_test_sync_fault(faults[i]);
            const wde::GpuSyncResult drained = ctx.drain_gpu();
            const std::string label = labels[i];
            check(drained == wde::GpuSyncResult::kSyncFailed,
                  ("drain reports synchronization failure for " + label).c_str());
            check(!ctx.is_device_lost(),
                  ("healthy device remains non-lost after " + label).c_str());
            check(log_contains(log, wde::kLogError, "device not confirmed lost"),
                  ("drain logs unresolved sync explicitly for " + label).c_str());
            ctx.set_test_sync_fault(wde::D3D12DeviceContext::TestSyncFault::kNone);
            check(ctx.drain_gpu() == wde::GpuSyncResult::kComplete,
                  ("drain recovers after transient " + label).c_str());
        }
    }

    // Multi-target recovery: sync failure aborts without teardown; partial rebuild
    // failure rolls back and a second recovery attempt succeeds.
    HWND hwnd2 = create_test_window();
    check(hwnd2 != nullptr, "second hidden test window created");
    {
        wde::SwapChainTarget t1;
        wde::SwapChainTarget t2;
        const bool t1_ok = create_test_target(ctx, hwnd, t1);
        bool t2_ok = false;
        if (hwnd2 != nullptr) {
            t2_ok = create_test_target(ctx, hwnd2, t2);
        }

        // Recovery drain failure without confirmed device loss must not destroy targets.
        if (t1_ok) {
            Microsoft::WRL::ComPtr<IDXGISwapChain3> before_swap = t1.swap_chain;
            Microsoft::WRL::ComPtr<ID3D12Resource> before_bb = t1.back_buffers[0];
            ctx.set_test_sync_fault(wde::D3D12DeviceContext::TestSyncFault::kSignal);
            log.clear();
            err.clear();
            std::vector<wde::SwapChainTarget*> one_target{ &t1 };
            const bool recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, one_target, err);
            check(!recovered && err.find("synchronization failed") != std::string::npos,
                  "recovery aborts when GPU drain synchronization fails");
            check(!ctx.is_device_lost(),
                  "failed recovery drain does not mark device lost");
            check(t1.swap_chain == before_swap && t1.back_buffers[0] == before_bb,
                  "failed recovery drain leaves target resources untouched");
            check(log_contains(log, wde::kLogError, "aborting before resource teardown"),
                  "recovery logs explicit teardown abort on unresolved sync");
            ctx.set_test_sync_fault(wde::D3D12DeviceContext::TestSyncFault::kNone);
            check(ctx.drain_gpu() == wde::GpuSyncResult::kComplete,
                  "drain succeeds after clearing recovery drain fault");
        }

        if (t1_ok && t2_ok) {
            // Tear down t1's single-target resources before creating a clean pair.
            ctx.drain_gpu();
            ctx.destroy_target_resources(&t1);

            const bool pair_ok = create_test_target(ctx, hwnd, t1) && create_test_target(ctx, hwnd2, t2);
            check(pair_ok, "two recovery test targets created");
            if (pair_ok) {
                const uint8_t tex_pixels[4 * 4 * 4] = {
                    255, 0, 0, 255,  0, 255, 0, 255,  0, 0, 255, 255,  255, 255, 0, 255,
                    255, 0, 255, 255,  0, 255, 255, 255,  255, 255, 255, 255,  32, 64, 96, 255,
                    96, 32, 64, 255,  64, 96, 32, 255,  255, 128, 0, 255,  128, 0, 255, 255,
                    0, 128, 255, 255,  64, 64, 64, 255,  192, 192, 192, 255,  16, 32, 48, 255,
                };
                err.clear();
                check(ctx.upload_texture_rgba8(77, 4, 4, tex_pixels, sizeof(tex_pixels), err) &&
                      ctx.texture_count() == 1,
                      "texture uploaded before recovery retry");
                const std::vector<uint8_t> recovery_scene = make_recovery_scene(77, "Recovery");
                err.clear();
                check(ctx.decode_scene(&t1, recovery_scene.data(),
                                       static_cast<uint32_t>(recovery_scene.size()), err) &&
                      ctx.cached_glyph_count() > 0,
                      "scene text primes glyph atlas before recovery retry");

                // Leave target 1 valid so it rebuilds first; corrupt target 2's HWND so rebuilding it fails.
                t2.hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x1234));
                log.clear();
                err.clear();
                std::vector<wde::SwapChainTarget*> both{ &t1, &t2 };
                bool recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, both, err);
                check(!recovered && !err.empty(),
                      "multi-target recovery fails when rebuilding second target fails");
                check(!t1.swap_chain && !t1.back_buffers[0] && t1.dirty,
                      "recovery failure rolls back the previously rebuilt first target");
                check(!t2.swap_chain && !t2.back_buffers[0],
                      "recovery failure leaves the failed second target without resources");
                check(ctx.texture_count() == 1 &&
                      ctx.test_texture_cpu_copy_matches(77, tex_pixels, sizeof(tex_pixels)) &&
                      ctx.test_texture_has_gpu_resources(77),
                      "texture CPU copy and recreated GPU resources survive partial rebuild failure");
                check(ctx.cached_glyph_count() == 0,
                      "reinitialized device clears stale glyph atlas before resubmission");

                t2.hwnd = hwnd2;
                err.clear();
                recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, both, err);
                check(recovered && err.empty(),
                      "second recovery attempt succeeds after partial rebuild rollback");
                check(t1.swap_chain && t1.back_buffers[0] && t2.swap_chain && t2.back_buffers[0],
                      "both targets are rebuilt after recovery retry");
                check(t1.dcomp_target && t1.dcomp_visual && t1.rtv_heap && t1.cmd_list &&
                      t1.allocators[0] && t1.allocators[1] && t1.cb_upload[0] && t1.inst_upload[0] &&
                      t2.dcomp_target && t2.dcomp_visual && t2.rtv_heap && t2.cmd_list &&
                      t2.allocators[0] && t2.allocators[1] && t2.cb_upload[0] && t2.inst_upload[0],
                      "every original target is reconstructed with complete GPU resources");
                check(ctx.texture_count() == 1 &&
                      ctx.test_texture_cpu_copy_matches(77, tex_pixels, sizeof(tex_pixels)) &&
                      ctx.test_texture_has_gpu_resources(77),
                      "texture CPU copy and recreated GPU resources survive recovery retry");
                check(ctx.cached_glyph_count() == 0,
                      "glyph cache stays empty until scene resubmission after recovery");
                check(!ctx.is_device_lost(), "recovery retry clears device-lost state");
                err.clear();
                check(ctx.present_target(&t1, 0, err) == WDE_OK &&
                      ctx.present_target(&t2, 0, err) == WDE_OK,
                      "both rebuilt targets present after recovery retry");
                err.clear();
                check(ctx.decode_scene(&t1, recovery_scene.data(),
                                       static_cast<uint32_t>(recovery_scene.size()), err) &&
                      ctx.cached_glyph_count() > 0,
                      "scene resubmission repopulates glyph atlas after recovery retry");
                err.clear();
                check(ctx.present_target(&t1, 0, err) == WDE_OK &&
                      t1.last_atlas_rows > 0 && t1.atlas_upload_count > 0 &&
                      t1.last_draw_count > 0 && t1.last_clip_batches >= 2,
                      "resubmitted text and texture scene presents after recovery retry");
                err.clear();
                check(ctx.destroy_texture(77, err),
                      "recovery test texture destroyed cleanly");
                check(ctx.drain_gpu() == wde::GpuSyncResult::kComplete,
                      "GPU drains before multi-target teardown");
                ctx.destroy_target_resources(&t1);
                ctx.destroy_target_resources(&t2);
            }
        }
    }

    // Recovery initialization failure: forced pipeline/atlas initialization failures
    // leave the backend unavailable, then a healthy retry reconstructs and presents.
    {
        wde::SwapChainTarget t;
        if (create_test_target(ctx, hwnd, t)) {
            const wde::D3D12DeviceContext::TestInitFault init_faults[] = {
                wde::D3D12DeviceContext::TestInitFault::kPipelines,
                wde::D3D12DeviceContext::TestInitFault::kAtlasResources,
            };
            const char* init_labels[] = { "pipeline", "atlas resource" };
            for (size_t i = 0; i < 2; ++i) {
                ctx.mark_device_lost();
                ctx.set_test_init_fault(init_faults[i]);
                log.clear();
                err.clear();
                std::vector<wde::SwapChainTarget*> one{ &t };
                bool rec = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, one, err);
                const std::string label = init_labels[i];
                check(!rec && err.find("injected") != std::string::npos,
                      ("recovery fails when " + label + " initialization is forced to fail").c_str());
                check(ctx.is_device_lost(),
                      ("failed initialization leaves backend device-lost for " + label).c_str());
                check(!t.swap_chain && !t.back_buffers[0] && !t.rtv_heap && !t.cmd_list,
                      ("failed initialization leaves target without GPU resources for " + label).c_str());
                check(log_contains(log, wde::kLogError, "injected"),
                      ("failed initialization records error log for " + label).c_str());
                err.clear();
                check(ctx.present_target(&t, 0, err) == WDE_ERR_DEVICE_LOST,
                      ("failed initialization blocks presentation for " + label).c_str());
                ctx.set_test_init_fault(wde::D3D12DeviceContext::TestInitFault::kNone);
                err.clear();
                rec = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, one, err);
                check(rec && err.empty(),
                      ("recovery retry succeeds after " + label + " initialization failure").c_str());
                check(!ctx.is_device_lost() && t.swap_chain && t.back_buffers[0] && t.rtv_heap && t.cmd_list,
                      ("retry reconstructs target after " + label + " initialization failure").c_str());
                err.clear();
                check(ctx.present_target(&t, 0, err) == WDE_OK,
                      ("presentation succeeds after " + label + " initialization retry").c_str());
            }
            check(ctx.drain_gpu() == wde::GpuSyncResult::kComplete,
                  "GPU drains before initialization-failure test teardown");
            ctx.destroy_target_resources(&t);
        }
    }

    // Recovery drain handling: uninitialized vs confirmed-lost states.
    ctx.shutdown();
    log.clear();
    err.clear();
    std::vector<wde::SwapChainTarget*> no_targets;
    bool recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, no_targets, err);
    check(recovered && err.empty(), "recovery from stopped backend succeeds with no targets");
    check(log_contains(log, wde::kLogWarn,
                       "recover_all_targets: backend not initialized; rebuilding from scratch without GPU drain"),
          "recovery logs explicit uninitialized outcome");
    check(!ctx.is_device_lost(), "recovery clears device-lost state after reinitializing");

    ctx.shutdown();
    ctx.mark_device_lost();
    log.clear();
    err.clear();
    recovered = ctx.recover_all_targets(WDE_ADAPTER_FORCE_WARP, no_targets, err);
    check(recovered && err.empty(), "recovery from device-lost backend succeeds with no targets");
    check(log_contains(log, wde::kLogWarn,
                       "recover_all_targets: device removal confirmed; abandoning old-device resources and rebuilding"),
          "recovery logs confirmed device-removal outcome");
    check(!ctx.is_device_lost(), "recovery resets device-lost state after rebuilding");

    // shutdown() must not perform ordinary resource release when synchronization is unresolved.
    ctx.set_test_sync_fault(wde::D3D12DeviceContext::TestSyncFault::kSignal);
    log.clear();
    const wde::GpuSyncResult shutdown_result = ctx.shutdown();
    check(shutdown_result == wde::GpuSyncResult::kSyncFailed,
          "shutdown returns synchronization failure without confirmed device loss");
    check(!ctx.is_device_lost(), "shutdown sync failure does not mark device lost");
    check(log_contains(log, wde::kLogError, "abandoning GPU resources without release"),
          "shutdown abandons GPU resources safely when drain fails");
    ctx.set_test_sync_fault(wde::D3D12DeviceContext::TestSyncFault::kNone);
    check(ctx.shutdown() == wde::GpuSyncResult::kNotInitialized,
          "subsequent shutdown reports not initialized after abandonment");

    if (hwnd2 != nullptr) DestroyWindow(hwnd2);
    DestroyWindow(hwnd);

    if (g_failures > 0) {
        std::printf("=== Backend internal tests failed (%d failure(s)) ===\n", g_failures);
        return 1;
    }
    std::printf("=== Backend internal tests passed ===\n");
    return 0;
}
