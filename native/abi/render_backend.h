#pragma once

#include <stdint.h>
#include <string>
#include <vector>

namespace wde {

class LogRing;
struct SwapChainTarget;

// Result of a GPU synchronization primitive (fence wait or queue drain).
// Only kDeviceLost proves that old-device GPU work has stopped; kSyncFailed
// leaves completion unknown. On kSyncFailed, backends intentionally abandon
// (leak) affected GPU references rather than release them while in-flight work
// may still reference them; callers must treat shutdown/destroy as degraded.
enum class GpuSyncResult {
    kComplete,        // Fence reached/drained; tracked GPU work is complete.
    kNotInitialized,  // No queue/fence/event exists, so no GPU work can be in flight.
    kDeviceLost,      // Device removal/reset confirmed; old-device resources may be abandoned.
    kSyncFailed,      // Synchronization failed without confirmed device removal; completion unknown.
};

// Abstract renderer backend interface decoupling the C ABI façade from D3D12
// so future backends (D3D11On12, Vulkan, or headless test backend) can swap in
// without altering Win32 hosting, plugin logic, or Sailfin FFI bindings.
class IRenderBackend {
public:
    virtual ~IRenderBackend() = default;

    virtual bool initialize(uint32_t adapter_flags, LogRing* log, std::string& err_out) = 0;
    virtual GpuSyncResult shutdown() = 0;
    virtual GpuSyncResult drain_gpu() = 0;

    virtual uint32_t capabilities() const = 0;
    virtual bool is_device_lost() const = 0;
    virtual void mark_device_lost() = 0;
    virtual bool is_warp() const = 0;
    virtual const std::string& adapter_name() const = 0;
    virtual int32_t get_debug_error_count() const = 0;
    virtual uint32_t cached_glyph_count() const = 0;
    virtual uint32_t texture_count() const = 0;

    virtual bool create_target(SwapChainTarget* target, void* native_hwnd, uint32_t phys_w, uint32_t phys_h, float dpi_scale, std::string& err_out) = 0;
    virtual bool resize_target(SwapChainTarget* target, uint32_t phys_w, uint32_t phys_h, float dpi_scale, std::string& err_out) = 0;
    virtual bool set_target_opacity(SwapChainTarget* target, float alpha, std::string& err_out) = 0;
    virtual void destroy_target_resources(SwapChainTarget* target) = 0;

    virtual bool upload_texture_rgba8(uint32_t tex_id, uint32_t width, uint32_t height, const uint8_t* rgba, uint32_t byte_len, std::string& err_out) = 0;
    virtual bool destroy_texture(uint32_t tex_id, std::string& err_out) = 0;

    virtual bool decode_scene(SwapChainTarget* target, const uint8_t* bytes, uint32_t byte_len, std::string& err_out) = 0;
    virtual int32_t present_target(SwapChainTarget* target, uint32_t sync_interval, std::string& err_out) = 0;
    virtual void begin_present_batch() = 0;
    virtual int32_t end_present_batch(std::string& err_out) = 0;
    virtual uint32_t dcomp_commit_count() const = 0;
    virtual uint32_t dcomp_coalesced_count() const = 0;

    virtual bool recover_all_targets(uint32_t adapter_flags, const std::vector<SwapChainTarget*>& targets, std::string& err_out) = 0;
};

}  // namespace wde
