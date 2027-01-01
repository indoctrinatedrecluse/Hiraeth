#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wrl/client.h>

#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "../abi/render_backend.h"
#include "../common/log_ring.h"
#include "../text/glyph_atlas.h"

namespace wde {

static constexpr uint32_t kFrameCount = 2;
static constexpr uint32_t kInitialInstancesPerFrame = 256;
static constexpr uint32_t kMaxInstancesPerFrame = 4096;
static constexpr uint32_t kMaxUserTextures = 64;

struct GpuInstance {
    float p0[4];     // rect: x,y,w,h | line: x0,y0,x1,y1 | glyph/img: x0,y0,x1,y1 | ring: cx,cy,radius,thickness
    float p1[4];     // rect/grad: radius,border_w,0,0 | line: thickness,0,0,0 | glyph/img: u0,v0,u1,v1 | ring: start_rad,sweep_rad,0,0
    float color0[4]; // primary RGBA
    float color1[4]; // border or gradient bottom RGBA
    uint32_t kind;   // 0=round_rect, 1=grad_rect, 2=glyph, 3=line, 4=image, 5=circle_ring
    uint32_t pad[3];
};

struct DrawBatch {
    uint32_t start = 0;
    uint32_t count = 0;
    uint32_t tex_slot = 0;  // 0 = default atlas slot (unused for non-image ops), 1..64 = user texture SRV
    D3D12_RECT scissor{};
};

struct FrameConstants {
    float viewport_w;
    float viewport_h;
    float pad0;
    float pad1;
};

struct TextureEntry {
    uint32_t id = 0;
    uint32_t slot = 0;  // SRV heap index 1..kMaxUserTextures
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> cpu_copy;  // Retained for seamless device-loss recreation!
    Microsoft::WRL::ComPtr<ID3D12Resource> gpu_tex;
    Microsoft::WRL::ComPtr<ID3D12Resource> upload_buf;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
};

struct SwapChainTarget {
    IRenderBackend* backend = nullptr;
    HWND hwnd = nullptr;
    uint32_t phys_w = 1;
    uint32_t phys_h = 1;
    float dpi_scale = 1.0f;
    float opacity = 1.0f;

    Microsoft::WRL::ComPtr<IDXGISwapChain3> swap_chain;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcomp_target;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcomp_visual;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap;
    uint32_t rtv_descriptor_size = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource> back_buffers[kFrameCount];
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocators[kFrameCount];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd_list;
    uint64_t fence_values[kFrameCount]{};

    Microsoft::WRL::ComPtr<ID3D12Resource> cb_upload[kFrameCount];
    Microsoft::WRL::ComPtr<ID3D12Resource> inst_upload[kFrameCount];
    uint8_t* cb_mapped[kFrameCount]{};
    GpuInstance* inst_mapped[kFrameCount]{};
    uint32_t instance_capacity = 0;
    uint32_t upload_bytes = 0;

    float clear_color[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
    std::vector<GpuInstance> pending_instances;
    std::vector<DrawBatch> pending_batches;
    std::vector<uint8_t> last_scene;  // last successfully decoded scene bytes for no-op skipping
    bool dirty = true;

    // Stats.
    uint32_t present_count = 0;
    uint32_t last_draw_count = 0;
    uint32_t atlas_upload_count = 0;
    uint32_t last_atlas_rows = 0;
    uint32_t truncated_instances = 0;
    uint32_t last_clip_batches = 0;
};

class D3D12DeviceContext final : public IRenderBackend {
public:
    D3D12DeviceContext();
    ~D3D12DeviceContext() override;

    bool initialize(uint32_t adapter_flags, LogRing* log, std::string& err_out) override;
    GpuSyncResult shutdown() override;
    GpuSyncResult drain_gpu() override;

    uint32_t capabilities() const override;
    bool is_device_lost() const override { return device_lost_; }
    void mark_device_lost() override { device_lost_ = true; }
    bool is_warp() const override { return is_warp_; }
    const std::string& adapter_name() const override { return adapter_name_; }
    int32_t get_debug_error_count() const override;
    uint32_t cached_glyph_count() const override { return atlas_.cached_glyph_count(); }
    uint32_t texture_count() const override { return static_cast<uint32_t>(textures_.size()); }

    bool create_target(SwapChainTarget* target, void* native_hwnd, uint32_t phys_w, uint32_t phys_h, float dpi_scale, std::string& err_out) override;
    bool resize_target(SwapChainTarget* target, uint32_t phys_w, uint32_t phys_h, float dpi_scale, std::string& err_out) override;
    bool set_target_opacity(SwapChainTarget* target, float alpha, std::string& err_out) override;
    void destroy_target_resources(SwapChainTarget* target) override;

    bool upload_texture_rgba8(uint32_t tex_id, uint32_t width, uint32_t height, const uint8_t* rgba, uint32_t byte_len, std::string& err_out) override;
    bool destroy_texture(uint32_t tex_id, std::string& err_out) override;

    bool decode_scene(SwapChainTarget* target, const uint8_t* bytes, uint32_t byte_len, std::string& err_out) override;
    int32_t present_target(SwapChainTarget* target, uint32_t sync_interval, std::string& err_out) override;
    void begin_present_batch() override;
    int32_t end_present_batch(std::string& err_out) override;
    uint32_t dcomp_commit_count() const override { return composition_commit_count_; }
    uint32_t dcomp_coalesced_count() const override { return composition_coalesced_count_; }

    bool recover_all_targets(uint32_t adapter_flags, const std::vector<SwapChainTarget*>& targets, std::string& err_out) override;

#ifdef WDE_BACKEND_TESTING
    enum class TestSyncFault { kNone, kSignal, kSetEventOnCompletion, kWait };
    enum class TestInitFault { kNone, kPipelines, kAtlasResources };
    void set_test_sync_fault(TestSyncFault fault) { test_sync_fault_ = fault; }
    void set_test_init_fault(TestInitFault fault) { test_init_fault_ = fault; }
    bool test_texture_has_gpu_resources(uint32_t tex_id) const;
    bool test_texture_cpu_copy_matches(uint32_t tex_id, const uint8_t* expected, size_t len) const;
#endif

private:
    bool create_pipelines(std::string& err_out);
    bool create_atlas_gpu_resources(std::string& err_out);
    bool create_gpu_texture_for_entry(TextureEntry& entry, std::string& err_out);
    bool record_atlas_upload_if_dirty(ID3D12GraphicsCommandList* cmd, uint32_t& out_start_row, uint32_t& out_rows, std::string& err_out);
    bool create_target_rtvs(SwapChainTarget* target, std::string& err_out);
    void release_target_rtvs(SwapChainTarget* target);
    bool create_instance_upload_buffers(SwapChainTarget* target, uint32_t capacity, std::string& err_out);
    bool ensure_instance_capacity(SwapChainTarget* target, uint32_t needed, std::string& err_out);
    uint32_t upload_bytes_for_capacity(uint32_t capacity) const;
    bool commit_composition_locked(bool force, const char* op, std::string& err_out);
    GpuSyncResult wait_for_fence(uint64_t value, std::string& err_out);
    bool device_removal_confirmed(HRESULT hr) const;
    void abandon_target_gpu_resources(SwapChainTarget* target);
    void abandon_context_gpu_resources();
    void log_msg(uint32_t level, const std::string& msg) const;
    uint32_t alloc_texture_slot();
    void free_texture_slot(uint32_t slot);
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu_handle(uint32_t slot) const;
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu_handle(uint32_t slot) const;
    void append_instance(SwapChainTarget* target, const GpuInstance& inst, uint32_t tex_slot, const D3D12_RECT& scissor);

    LogRing* log_ = nullptr;
    bool debug_enabled_ = false;
    bool device_lost_ = false;
    bool gpu_sync_unresolved_ = false;
    bool is_warp_ = false;
#ifdef WDE_BACKEND_TESTING
    TestSyncFault test_sync_fault_ = TestSyncFault::kNone;
    TestInitFault test_init_fault_ = TestInitFault::kNone;
#endif
    std::string adapter_name_;

    Microsoft::WRL::ComPtr<IDXGIFactory6> dxgi_factory_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> info_queue_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> cmd_queue_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcomp_device_;

    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    uint64_t next_fence_value_ = 1;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_sig_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srv_heap_;
    uint32_t srv_descriptor_size_ = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource> atlas_tex_;
    Microsoft::WRL::ComPtr<ID3D12Resource> atlas_upload_;
    D3D12_RESOURCE_STATES atlas_state_ = D3D12_RESOURCE_STATE_COMMON;
    uint64_t atlas_upload_pitch_ = 0;

    std::unordered_map<uint32_t, TextureEntry> textures_;
    std::vector<bool> slot_used_;

    uint32_t composition_batch_depth_ = 0;
    uint32_t composition_pending_presents_ = 0;
    uint32_t composition_commit_count_ = 0;
    uint32_t composition_coalesced_count_ = 0;
    bool composition_dirty_ = false;

    GlyphAtlas atlas_;
};

}  // namespace wde
