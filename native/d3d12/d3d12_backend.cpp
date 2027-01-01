#include "d3d12_backend.h"
#include "../abi/renderer_api.h"

#include <d3dcompiler.h>
#include <d3dx12.h>
#include <dcomp.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace wde {
namespace {

constexpr uint8_t kMagicV1[4] = { 'W', 'D', 'E', '1' };
constexpr uint8_t kMagicV2[4] = { 'W', 'D', 'E', '2' };
constexpr uint32_t kSceneHeaderBytes = 12;
constexpr uint32_t kMaxSceneBytes = 8u * 1024u * 1024u;
constexpr uint32_t kMaxSceneTextBytes = 65536u;
constexpr uint32_t kMaxClipStackDepth = 64u;
constexpr uint32_t kMaxOpacityStackDepth = 64u;
constexpr float kTwoPi = 6.283185307179586f;
constexpr float kDegToRad = 0.017453292519943295f;

const char* kUberShaderHLSL = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 g_viewport;
    float2 g_pad;
};

struct InstanceData {
    float4 p0;
    float4 p1;
    float4 color0;
    float4 color1;
    uint   kind;
    uint3  pad;
};

StructuredBuffer<InstanceData> g_instances : register(t0);
Texture2D<float>               g_atlas     : register(t1);
Texture2D<float4>              g_user_tex  : register(t2);
SamplerState                   g_sampler   : register(s0);

struct VSOut {
    float4 pos    : SV_POSITION;
    float2 px     : TEXCOORD0;
    float2 uv     : TEXCOORD1;
    nointerpolation uint inst_id : TEXCOORD2;
    nointerpolation float xf_ang : TEXCOORD3;
    nointerpolation float2 xf_org : TEXCOORD4;
};

VSOut VSMain(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    static const float2 kCorners[4] = {
        float2(0.0, 0.0),
        float2(1.0, 0.0),
        float2(0.0, 1.0),
        float2(1.0, 1.0)
    };
    float2 c = kCorners[vid];
    InstanceData inst = g_instances[iid];

    float2 min_p, max_p;
    float2 uv = c;

    if (inst.kind == 3u) {
        float margin = inst.p1.x * 0.5 + 2.0;
        min_p = min(inst.p0.xy, inst.p0.zw) - margin;
        max_p = max(inst.p0.xy, inst.p0.zw) + margin;
    } else if (inst.kind == 2u || inst.kind == 4u) {
        min_p = inst.p0.xy;
        max_p = inst.p0.zw;
        uv = lerp(inst.p1.xy, inst.p1.zw, c);
    } else if (inst.kind == 5u) {
        float extent = inst.p0.z + inst.p0.w * 0.5 + 2.0;
        min_p = inst.p0.xy - extent;
        max_p = inst.p0.xy + extent;
    } else {
        min_p = inst.p0.xy - 1.5;
        max_p = inst.p0.xy + inst.p0.zw + 1.5;
    }

    float2 px = lerp(min_p, max_p, c);
    float ang = asfloat(inst.pad.x);
    float2 org = float2(asfloat(inst.pad.y), asfloat(inst.pad.z));
    if (ang != 0.0) {
        float cs = cos(ang);
        float sn = sin(ang);
        float2 r = px - org;
        px = org + float2(r.x * cs - r.y * sn, r.x * sn + r.y * cs);
    }
    float2 ndc = float2(
        (px.x / max(g_viewport.x, 1.0)) * 2.0 - 1.0,
        1.0 - (px.y / max(g_viewport.y, 1.0)) * 2.0
    );

    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    o.px = px;
    o.uv = uv;
    o.inst_id = iid;
    o.xf_ang = ang;
    o.xf_org = org;
    return o;
}

float sdRoundBox(float2 p, float2 half_size, float r) {
    float2 q = abs(p) - half_size + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float sdSegment(float2 p, float2 a, float2 b) {
    float2 pa = p - a;
    float2 ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-5));
    return length(pa - ba * h);
}

float4 premul(float4 c) {
    return float4(c.rgb * c.a, c.a);
}

float4 PSMain(VSOut inp) : SV_TARGET {
    InstanceData inst = g_instances[inp.inst_id];

    float2 lp = inp.px;
    if (inp.xf_ang != 0.0) {
        float cs = cos(inp.xf_ang);
        float sn = sin(inp.xf_ang);
        float2 r = inp.px - inp.xf_org;
        lp = inp.xf_org + float2(r.x * cs + r.y * sn, -r.x * sn + r.y * cs);
    }

    if (inst.kind == 2u) {
        float cov = g_atlas.Sample(g_sampler, inp.uv);
        float a = inst.color0.a * cov;
        return float4(inst.color0.rgb * a, a);
    }

    if (inst.kind == 4u) {
        float4 tex = g_user_tex.Sample(g_sampler, inp.uv);
        float4 tinted = tex * inst.color0;
        return premul(tinted);
    }

    if (inst.kind == 5u) {
        float2 rel = lp - inst.p0.xy;
        float dist = length(rel);
        float ring_d = abs(dist - inst.p0.z) - (inst.p0.w * 0.5);
        float radial_cov = saturate(0.5 - ring_d);
        if (radial_cov <= 0.001) discard;

        // Clockwise angle from 12 o'clock in [0, 2*PI).
        float ang = atan2(rel.x, -rel.y);
        if (ang < 0.0) ang += 6.28318530718;
        float start_a = inst.p1.x;
        float sweep_a = inst.p1.y;
        float diff = ang - start_a;
        diff = diff - 6.28318530718 * floor(diff / 6.28318530718);

        if (sweep_a < 6.283 && diff > sweep_a) discard;
        float4 c = inst.color0;
        c.a *= radial_cov;
        return premul(c);
    }

    if (inst.kind == 3u) {
        float d = sdSegment(lp, inst.p0.xy, inst.p0.zw) - (inst.p1.x * 0.5);
        float alpha = saturate(0.5 - d);
        float4 c = inst.color0;
        c.a *= alpha;
        return premul(c);
    }

    float2 half_size = inst.p0.zw * 0.5;
    float2 center = inst.p0.xy + half_size;
    float r = clamp(inst.p1.x, 0.0, min(half_size.x, half_size.y));
    float d = sdRoundBox(lp - center, half_size, r);

    float outer_cov = saturate(0.5 - d);
    if (outer_cov <= 0.001) discard;

    if (inst.kind == 1u) {
        float t = saturate((lp.y - inst.p0.y) / max(inst.p0.w, 1.0));
        float4 fill = lerp(inst.color0, inst.color1, t);
        fill.a *= outer_cov;
        return premul(fill);
    }

    float border_w = inst.p1.y;
    float4 out_col = premul(inst.color0);
    if (border_w > 0.0 && inst.color1.a > 0.0) {
        float inner_cov = saturate(0.5 - (d + border_w));
        float4 border_pm = premul(inst.color1);
        out_col = lerp(border_pm, out_col, inner_cov);
    }
    return out_col * outer_cov;
}
)HLSL";

std::string hr_msg(const char* op, HRESULT hr) {
    char buf[128]{};
    std::snprintf(buf, sizeof(buf), "%s failed (HRESULT 0x%08lX)", op, static_cast<unsigned long>(hr));
    return buf;
}

std::string wide_to_utf8(const wchar_t* s) {
    if (s == nullptr || s[0] == L'\0') return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n - 1, nullptr, nullptr);
    return out;
}

uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

float read_f32_le(const uint8_t* p) {
    uint32_t bits = read_u32_le(p);
    float val = 0.0f;
    std::memcpy(&val, &bits, sizeof(float));
    return val;
}

float read_scene_f32_le(const uint8_t* p) {
    const float v = read_f32_le(p);
    return std::isfinite(v) ? v : 0.0f;
}

uint32_t align_up(uint32_t v, uint32_t a) {
    return (v + (a - 1u)) & ~(a - 1u);
}

bool rect_eq(const D3D12_RECT& a, const D3D12_RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool is_device_removal_hr(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
}

D3D12_RECT intersect_rect(const D3D12_RECT& a, const D3D12_RECT& b) {
    D3D12_RECT r{
        std::max(a.left, b.left),
        std::max(a.top, b.top),
        std::min(a.right, b.right),
        std::min(a.bottom, b.bottom)
    };
    if (r.right < r.left) r.right = r.left;
    if (r.bottom < r.top) r.bottom = r.top;
    return r;
}

}  // namespace

D3D12DeviceContext::D3D12DeviceContext() {
    slot_used_.assign(kMaxUserTextures + 1u, false);
    slot_used_[0] = true;  // Slot 0 reserved for DirectWrite glyph atlas.
}

D3D12DeviceContext::~D3D12DeviceContext() {
    shutdown();
}

void D3D12DeviceContext::log_msg(uint32_t level, const std::string& msg) const {
    if (log_ != nullptr) {
        log_->push(level, msg);
    }
}

uint32_t D3D12DeviceContext::capabilities() const {
    uint32_t caps = WDE_CAP_D3D12 | WDE_CAP_DCOMP | WDE_CAP_DWRITE_ATLAS |
                    WDE_CAP_PER_MONITOR_DPI_V2 | WDE_CAP_PLUGIN_RUNTIME |
                    WDE_CAP_CLIP_RECT | WDE_CAP_TEXTURES | WDE_CAP_TRANSFORMS |
                    WDE_CAP_OPACITY | WDE_CAP_CIRCLE_RING;
    if (!is_warp_) caps |= WDE_CAP_LOW_POWER_ADAPTER;
    if (debug_enabled_) caps |= WDE_CAP_DEBUG_LAYER;
    return caps;
}

D3D12_GPU_DESCRIPTOR_HANDLE D3D12DeviceContext::srv_gpu_handle(uint32_t slot) const {
    D3D12_GPU_DESCRIPTOR_HANDLE h = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(slot) * srv_descriptor_size_;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12DeviceContext::srv_cpu_handle(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * srv_descriptor_size_;
    return h;
}

uint32_t D3D12DeviceContext::alloc_texture_slot() {
    for (uint32_t i = 1; i <= kMaxUserTextures; ++i) {
        if (!slot_used_[i]) {
            slot_used_[i] = true;
            return i;
        }
    }
    return 0;
}

void D3D12DeviceContext::free_texture_slot(uint32_t slot) {
    if (slot >= 1 && slot <= kMaxUserTextures) {
        slot_used_[slot] = false;
    }
}

bool D3D12DeviceContext::initialize(uint32_t adapter_flags, LogRing* log, std::string& err_out) {
    log_ = log;
    device_lost_ = false;
    gpu_sync_unresolved_ = false;
    is_warp_ = false;
    adapter_name_.clear();

    UINT dxgi_flags = 0;
#if defined(_DEBUG)
    Microsoft::WRL::ComPtr<ID3D12Debug> debug_ctrl;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_ctrl)))) {
        debug_ctrl->EnableDebugLayer();
        dxgi_flags |= DXGI_CREATE_FACTORY_DEBUG;
        debug_enabled_ = true;
    }
#endif

    HRESULT hr = CreateDXGIFactory2(dxgi_flags, IID_PPV_ARGS(&dxgi_factory_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateDXGIFactory2", hr);
        log_msg(kLogError, err_out);
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter1> chosen_adapter;
    const bool force_warp = (adapter_flags & WDE_ADAPTER_FORCE_WARP) != 0u;
    const DXGI_GPU_PREFERENCE pref = ((adapter_flags & WDE_ADAPTER_HIGH_PERF) != 0u)
        ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE
        : DXGI_GPU_PREFERENCE_MINIMUM_POWER;

    if (!force_warp) {
        for (UINT idx = 0;; ++idx) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> cand;
            const HRESULT ehr = dxgi_factory_->EnumAdapterByGpuPreference(idx, pref, IID_PPV_ARGS(&cand));
            if (FAILED(ehr) || !cand) break;
            DXGI_ADAPTER_DESC1 desc{};
            cand->GetDesc1(&desc);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u) continue;
            if (SUCCEEDED(D3D12CreateDevice(cand.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) {
                chosen_adapter = cand;
                adapter_name_ = wide_to_utf8(desc.Description);
                break;
            }
        }
    }

    if (!chosen_adapter) {
        hr = dxgi_factory_->EnumWarpAdapter(IID_PPV_ARGS(&chosen_adapter));
        if (FAILED(hr)) {
            err_out = hr_msg("EnumWarpAdapter", hr);
            log_msg(kLogError, err_out);
            return false;
        }
        DXGI_ADAPTER_DESC1 desc{};
        chosen_adapter->GetDesc1(&desc);
        adapter_name_ = wide_to_utf8(desc.Description) + " (WARP)";
        is_warp_ = true;
    }

    hr = D3D12CreateDevice(chosen_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
        err_out = hr_msg("D3D12CreateDevice", hr);
        log_msg(kLogError, err_out);
        return false;
    }

#if defined(_DEBUG)
    if (SUCCEEDED(device_.As(&info_queue_))) {
        D3D12_MESSAGE_SEVERITY deny_sev[] = { D3D12_MESSAGE_SEVERITY_INFO };
        D3D12_INFO_QUEUE_FILTER filter{};
        filter.DenyList.NumSeverities = 1;
        filter.DenyList.pSeverityList = deny_sev;
        info_queue_->PushStorageFilter(&filter);
    }
#endif

    D3D12_COMMAND_QUEUE_DESC qdesc{};
    qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = device_->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&cmd_queue_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommandQueue", hr);
        log_msg(kLogError, err_out);
        return false;
    }

    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateFence", hr);
        log_msg(kLogError, err_out);
        return false;
    }
    fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fence_event_ == nullptr) {
        err_out = "CreateEventW for D3D12 fence failed";
        log_msg(kLogError, err_out);
        return false;
    }
    next_fence_value_ = 1;

    hr = DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&dcomp_device_));
    if (FAILED(hr)) {
        err_out = hr_msg("DCompositionCreateDevice", hr);
        log_msg(kLogError, err_out);
        return false;
    }

    if (!atlas_.initialize(err_out)) return false;
#ifdef WDE_BACKEND_TESTING
    if (test_init_fault_ == TestInitFault::kPipelines) {
        err_out = "initialize: injected pipeline initialization failure";
        log_msg(kLogError, err_out);
        return false;
    }
#endif
    if (!create_pipelines(err_out)) return false;
#ifdef WDE_BACKEND_TESTING
    if (test_init_fault_ == TestInitFault::kAtlasResources) {
        err_out = "initialize: injected atlas resource initialization failure";
        log_msg(kLogError, err_out);
        return false;
    }
#endif
    if (!create_atlas_gpu_resources(err_out)) return false;

    // Recreate any retained user textures after device recovery.
    for (auto& kv : textures_) {
        if (!create_gpu_texture_for_entry(kv.second, err_out)) {
            log_msg(kLogWarn, "Texture recreate warning: " + err_out);
        }
    }

    log_msg(kLogInfo, "D3D12 initialized on " + adapter_name_ + (debug_enabled_ ? " [debug layer]" : ""));
    return true;
}

bool D3D12DeviceContext::create_pipelines(std::string& err_out) {
    // Root parameters:
    //   0: Root CBV (b0) FrameConstants
    //   1: Root SRV (t0) StructuredBuffer<InstanceData>
    //   2: Descriptor table (t1) glyph atlas R8_UNORM
    //   3: Descriptor table (t2) active user texture RGBA8
    CD3DX12_DESCRIPTOR_RANGE1 atlas_range{};
    atlas_range.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1);
    CD3DX12_DESCRIPTOR_RANGE1 user_tex_range{};
    user_tex_range.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2);

    CD3DX12_ROOT_PARAMETER1 params[4]{};
    params[0].InitAsConstantBufferView(0, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE, D3D12_SHADER_VISIBILITY_VERTEX);
    params[1].InitAsShaderResourceView(0, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE, D3D12_SHADER_VISIBILITY_ALL);
    params[2].InitAsDescriptorTable(1, &atlas_range, D3D12_SHADER_VISIBILITY_PIXEL);
    params[3].InitAsDescriptorTable(1, &user_tex_range, D3D12_SHADER_VISIBILITY_PIXEL);

    CD3DX12_STATIC_SAMPLER_DESC sampler(
        0,
        D3D12_FILTER_MIN_MAG_MIP_LINEAR,
        D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
        D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
        D3D12_TEXTURE_ADDRESS_MODE_CLAMP);

    CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC rs_desc{};
    rs_desc.Init_1_1(4, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE);

    Microsoft::WRL::ComPtr<ID3DBlob> sig_blob, err_blob;
    HRESULT hr = D3DX12SerializeVersionedRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1_1, &sig_blob, &err_blob);
    if (FAILED(hr)) {
        err_out = err_blob ? std::string(static_cast<const char*>(err_blob->GetBufferPointer()), err_blob->GetBufferSize())
                           : hr_msg("D3DX12SerializeVersionedRootSignature", hr);
        return false;
    }
    hr = device_->CreateRootSignature(0, sig_blob->GetBufferPointer(), sig_blob->GetBufferSize(), IID_PPV_ARGS(&root_sig_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateRootSignature", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> vs_blob, ps_blob;
    UINT flags = 0;
#if defined(_DEBUG)
    flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
    hr = D3DCompile(kUberShaderHLSL, std::strlen(kUberShaderHLSL), "wde_uber_v2.hlsl", nullptr, nullptr, "VSMain", "vs_5_1", flags, 0, &vs_blob, &err_blob);
    if (FAILED(hr)) {
        err_out = err_blob ? std::string(static_cast<const char*>(err_blob->GetBufferPointer()), err_blob->GetBufferSize())
                           : hr_msg("D3DCompile(VS)", hr);
        return false;
    }
    hr = D3DCompile(kUberShaderHLSL, std::strlen(kUberShaderHLSL), "wde_uber_v2.hlsl", nullptr, nullptr, "PSMain", "ps_5_1", flags, 0, &ps_blob, &err_blob);
    if (FAILED(hr)) {
        err_out = err_blob ? std::string(static_cast<const char*>(err_blob->GetBufferPointer()), err_blob->GetBufferSize())
                           : hr_msg("D3DCompile(PS)", hr);
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc{};
    pso_desc.pRootSignature = root_sig_.Get();
    pso_desc.VS = CD3DX12_SHADER_BYTECODE(vs_blob.Get());
    pso_desc.PS = CD3DX12_SHADER_BYTECODE(ps_blob.Get());

    CD3DX12_BLEND_DESC blend(D3D12_DEFAULT);
    auto& rt = blend.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D12_BLEND_ONE;
    rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D12_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D12_BLEND_ONE;
    rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    pso_desc.BlendState = blend;
    pso_desc.SampleMask = UINT_MAX;

    CD3DX12_RASTERIZER_DESC rast(D3D12_DEFAULT);
    rast.CullMode = D3D12_CULL_MODE_NONE;
    pso_desc.RasterizerState = rast;

    CD3DX12_DEPTH_STENCIL_DESC ds(D3D12_DEFAULT);
    ds.DepthEnable = FALSE;
    ds.StencilEnable = FALSE;
    pso_desc.DepthStencilState = ds;

    pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso_desc.NumRenderTargets = 1;
    pso_desc.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
    pso_desc.SampleDesc.Count = 1;

    hr = device_->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateGraphicsPipelineState", hr);
        return false;
    }
    return true;
}

bool D3D12DeviceContext::create_atlas_gpu_resources(std::string& err_out) {
    D3D12_DESCRIPTOR_HEAP_DESC srv_desc{};
    srv_desc.NumDescriptors = kMaxUserTextures + 1u;
    srv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srv_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    HRESULT hr = device_->CreateDescriptorHeap(&srv_desc, IID_PPV_ARGS(&srv_heap_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateDescriptorHeap(SRV)", hr);
        return false;
    }
    srv_descriptor_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    const uint32_t sz = atlas_.size();
    CD3DX12_HEAP_PROPERTIES default_heap(D3D12_HEAP_TYPE_DEFAULT);
    CD3DX12_RESOURCE_DESC tex_desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8_UNORM, sz, sz, 1, 1);
    hr = device_->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&atlas_tex_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommittedResource(atlas)", hr);
        return false;
    }
    atlas_state_ = D3D12_RESOURCE_STATE_COMMON;

    const UINT64 upload_size = GetRequiredIntermediateSize(atlas_tex_.Get(), 0, 1);
    CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
    CD3DX12_RESOURCE_DESC upload_desc = CD3DX12_RESOURCE_DESC::Buffer(upload_size);
    hr = device_->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&atlas_upload_));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommittedResource(atlas_upload)", hr);
        return false;
    }
    atlas_upload_pitch_ = align_up(sz, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);

    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Format = DXGI_FORMAT_R8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(atlas_tex_.Get(), &view, srv_cpu_handle(0));

    // Populate default null SRVs for user texture slots 1..kMaxUserTextures so bindings are always valid.
    D3D12_SHADER_RESOURCE_VIEW_DESC null_view{};
    null_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    null_view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    null_view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    null_view.Texture2D.MipLevels = 1;
    for (uint32_t i = 1; i <= kMaxUserTextures; ++i) {
        device_->CreateShaderResourceView(nullptr, &null_view, srv_cpu_handle(i));
    }
    return true;
}

bool D3D12DeviceContext::create_gpu_texture_for_entry(TextureEntry& entry, std::string& err_out) {
    if (entry.width == 0 || entry.height == 0 || entry.cpu_copy.empty()) return false;

    CD3DX12_HEAP_PROPERTIES default_heap(D3D12_HEAP_TYPE_DEFAULT);
    CD3DX12_RESOURCE_DESC tex_desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM, entry.width, entry.height, 1, 1);
    HRESULT hr = device_->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&entry.gpu_tex));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommittedResource(user_tex)", hr);
        return false;
    }

    const UINT64 pitch = align_up(entry.width * 4u, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const UINT64 up_size = pitch * entry.height;
    CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
    CD3DX12_RESOURCE_DESC up_desc = CD3DX12_RESOURCE_DESC::Buffer(up_size);
    hr = device_->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &up_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&entry.upload_buf));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommittedResource(user_tex_upload)", hr);
        entry.gpu_tex.Reset();
        return false;
    }

    uint8_t* mapped = nullptr;
    D3D12_RANGE none{ 0, 0 };
    hr = entry.upload_buf->Map(0, &none, reinterpret_cast<void**>(&mapped));
    if (FAILED(hr)) {
        err_out = hr_msg("Map(user_tex_upload)", hr);
        entry.upload_buf.Reset();
        entry.gpu_tex.Reset();
        return false;
    }
    const uint32_t row_bytes = entry.width * 4u;
    for (uint32_t y = 0; y < entry.height; ++y) {
        std::memcpy(mapped + static_cast<size_t>(y) * pitch, entry.cpu_copy.data() + static_cast<size_t>(y) * row_bytes, row_bytes);
    }
    entry.upload_buf->Unmap(0, nullptr);

    // One-shot upload command list on the shared queue.
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> alloc;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd;
    hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommandAllocator(tex)", hr);
        entry.upload_buf.Reset();
        entry.gpu_tex.Reset();
        return false;
    }
    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));
    if (FAILED(hr)) {
        err_out = hr_msg("CreateCommandList(tex)", hr);
        entry.upload_buf.Reset();
        entry.gpu_tex.Reset();
        return false;
    }

    auto b1 = CD3DX12_RESOURCE_BARRIER::Transition(entry.gpu_tex.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->ResourceBarrier(1, &b1);

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = entry.gpu_tex.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = entry.upload_buf.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset = 0;
    src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    src.PlacedFootprint.Footprint.Width = entry.width;
    src.PlacedFootprint.Footprint.Height = entry.height;
    src.PlacedFootprint.Footprint.Depth = 1;
    src.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(pitch);

    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    auto b2 = CD3DX12_RESOURCE_BARRIER::Transition(entry.gpu_tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->ResourceBarrier(1, &b2);
    cmd->Close();

    ID3D12CommandList* lists[] = { cmd.Get() };
    cmd_queue_->ExecuteCommandLists(1, lists);
    const GpuSyncResult drain = drain_gpu();
    if (drain != GpuSyncResult::kComplete) {
        err_out = (drain == GpuSyncResult::kDeviceLost)
            ? "create_gpu_texture_for_entry: device lost after texture upload"
            : "create_gpu_texture_for_entry: GPU synchronization failed after texture upload";
        if (drain != GpuSyncResult::kDeviceLost) {
            // GPU completion is unproven; leave submitted resources unreleased.
            entry.gpu_tex.Detach();
            entry.upload_buf.Detach();
            alloc.Detach();
            cmd.Detach();
        }
        return false;
    }
    entry.upload_buf.Reset();
    entry.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(entry.gpu_tex.Get(), &view, srv_cpu_handle(entry.slot));
    return true;
}

bool D3D12DeviceContext::upload_texture_rgba8(uint32_t tex_id, uint32_t width, uint32_t height, const uint8_t* rgba, uint32_t byte_len, std::string& err_out) {
    if (device_lost_) { err_out = "Device is lost"; return false; }
    if (tex_id == 0 || width == 0 || height == 0 || width > 4096 || height > 4096 || rgba == nullptr) {
        err_out = "upload_texture_rgba8: invalid arguments";
        return false;
    }
    const uint64_t expected = static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4ull;
    if (byte_len < expected) {
        err_out = "upload_texture_rgba8: buffer smaller than width*height*4";
        return false;
    }

    const GpuSyncResult drain = drain_gpu();
    if (drain != GpuSyncResult::kComplete) {
        err_out = (drain == GpuSyncResult::kDeviceLost)
            ? "upload_texture_rgba8: device lost"
            : "upload_texture_rgba8: GPU synchronization failed";
        return false;
    }
    auto it = textures_.find(tex_id);
    uint32_t slot = 0;
    if (it != textures_.end()) {
        slot = it->second.slot;
    } else {
        slot = alloc_texture_slot();
        if (slot == 0) {
            err_out = "upload_texture_rgba8: texture slot limit reached";
            return false;
        }
    }

    TextureEntry entry{};
    entry.id = tex_id;
    entry.slot = slot;
    entry.width = width;
    entry.height = height;
    entry.cpu_copy.assign(rgba, rgba + static_cast<size_t>(expected));
    if (!create_gpu_texture_for_entry(entry, err_out)) {
        if (it == textures_.end()) free_texture_slot(slot);
        return false;
    }
    textures_[tex_id] = std::move(entry);
    return true;
}

bool D3D12DeviceContext::destroy_texture(uint32_t tex_id, std::string& err_out) {
    auto it = textures_.find(tex_id);
    if (it == textures_.end()) {
        err_out = "destroy_texture: texture id not found";
        return false;
    }
    const GpuSyncResult drain = drain_gpu();
    if (drain != GpuSyncResult::kComplete) {
        err_out = (drain == GpuSyncResult::kDeviceLost)
            ? "destroy_texture: device lost"
            : "destroy_texture: GPU synchronization failed";
        return false;
    }
    const uint32_t slot = it->second.slot;
    if (device_ && srv_heap_) {
        D3D12_SHADER_RESOURCE_VIEW_DESC null_view{};
        null_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        null_view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        null_view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        null_view.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(nullptr, &null_view, srv_cpu_handle(slot));
    }
    free_texture_slot(slot);
    textures_.erase(it);
    return true;
}

bool D3D12DeviceContext::record_atlas_upload_if_dirty(ID3D12GraphicsCommandList* cmd, uint32_t& out_start_row, uint32_t& out_rows, std::string& err_out) {
    out_rows = 0;
    out_start_row = 0;
    if (!atlas_.is_dirty() || !atlas_tex_ || !atlas_upload_) return true;

    if (atlas_state_ != D3D12_RESOURCE_STATE_COMMON) {
        const GpuSyncResult drain = drain_gpu();
        if (drain != GpuSyncResult::kComplete) {
            err_out = (drain == GpuSyncResult::kDeviceLost)
                ? "record_atlas_upload_if_dirty: device lost before staging update"
                : "record_atlas_upload_if_dirty: GPU synchronization failed before staging update";
            return false;
        }
    }

    const uint32_t sz = atlas_.size();
    const uint32_t min_row = std::min(atlas_.dirty_min_row(), sz - 1u);
    const uint32_t max_row = std::min(atlas_.dirty_max_row(), sz - 1u);
    const uint32_t row_count = (max_row >= min_row) ? (max_row - min_row + 1u) : sz;
    const uint32_t copy_start = (max_row >= min_row) ? min_row : 0u;

    uint8_t* mapped = nullptr;
    D3D12_RANGE read_none{ 0, 0 };
    HRESULT map_hr = atlas_upload_->Map(0, &read_none, reinterpret_cast<void**>(&mapped));
    if (FAILED(map_hr)) {
        err_out = hr_msg("Map(AtlasUpload)", map_hr);
        return false;
    }
    const uint8_t* src = atlas_.pixels();
    for (uint32_t r = 0; r < row_count; ++r) {
        std::memcpy(
            mapped + static_cast<size_t>(r) * atlas_upload_pitch_,
            src + static_cast<size_t>(copy_start + r) * sz,
            sz);
    }
    atlas_upload_->Unmap(0, nullptr);

    if (atlas_state_ != D3D12_RESOURCE_STATE_COPY_DEST) {
        auto b = CD3DX12_RESOURCE_BARRIER::Transition(atlas_tex_.Get(), atlas_state_, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->ResourceBarrier(1, &b);
        atlas_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    }

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = atlas_tex_.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION src_loc{};
    src_loc.pResource = atlas_upload_.Get();
    src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src_loc.PlacedFootprint.Offset = 0;
    src_loc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8_UNORM;
    src_loc.PlacedFootprint.Footprint.Width = sz;
    src_loc.PlacedFootprint.Footprint.Height = row_count;
    src_loc.PlacedFootprint.Footprint.Depth = 1;
    src_loc.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(atlas_upload_pitch_);

    D3D12_BOX box{ 0, 0, 0, sz, row_count, 1 };
    cmd->CopyTextureRegion(&dst, 0, copy_start, 0, &src_loc, &box);

    auto b2 = CD3DX12_RESOURCE_BARRIER::Transition(atlas_tex_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->ResourceBarrier(1, &b2);
    atlas_state_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    // Dirty rows are cleared only after ExecuteCommandLists + Signal succeed so a failed
    // submission re-uploads the glyph band instead of leaving stale/blank pixels.
    out_start_row = copy_start;
    out_rows = row_count;
    return true;
}

bool D3D12DeviceContext::create_instance_upload_buffers(SwapChainTarget* target, uint32_t capacity, std::string& err_out) {
    if (target == nullptr || capacity == 0u || capacity > kMaxInstancesPerFrame) {
        err_out = "create_instance_upload_buffers: invalid capacity";
        return false;
    }
    CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
    const uint32_t inst_size = static_cast<uint32_t>(sizeof(GpuInstance) * capacity);
    CD3DX12_RESOURCE_DESC inst_desc = CD3DX12_RESOURCE_DESC::Buffer(inst_size);
    Microsoft::WRL::ComPtr<ID3D12Resource> new_upload[kFrameCount];
    GpuInstance* new_mapped[kFrameCount]{};
    D3D12_RANGE none{ 0, 0 };

    auto cleanup = [&]() {
        for (uint32_t i = 0; i < kFrameCount; ++i) {
            if (new_upload[i] && new_mapped[i]) {
                new_upload[i]->Unmap(0, nullptr);
            }
            new_mapped[i] = nullptr;
            new_upload[i].Reset();
        }
    };

    for (uint32_t i = 0; i < kFrameCount; ++i) {
        HRESULT hr = device_->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &inst_desc,
                                                       D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                       IID_PPV_ARGS(&new_upload[i]));
        if (FAILED(hr)) {
            err_out = hr_msg("CreateCommittedResource(Instances)", hr);
            cleanup();
            return false;
        }
        hr = new_upload[i]->Map(0, &none, reinterpret_cast<void**>(&new_mapped[i]));
        if (FAILED(hr)) {
            err_out = hr_msg("Map(Instances)", hr);
            cleanup();
            return false;
        }
    }

    for (uint32_t i = 0; i < kFrameCount; ++i) {
        if (target->inst_upload[i] && target->inst_mapped[i]) {
            target->inst_upload[i]->Unmap(0, nullptr);
        }
        target->inst_upload[i] = new_upload[i];
        target->inst_mapped[i] = new_mapped[i];
    }
    target->instance_capacity = capacity;
    target->upload_bytes = upload_bytes_for_capacity(capacity);
    return true;
}

bool D3D12DeviceContext::ensure_instance_capacity(SwapChainTarget* target, uint32_t needed, std::string& err_out) {
    if (target == nullptr) {
        err_out = "ensure_instance_capacity: null target";
        return false;
    }
    if (needed <= target->instance_capacity) return true;

    const GpuSyncResult drain = drain_gpu();
    if (drain != GpuSyncResult::kComplete) {
        err_out = (drain == GpuSyncResult::kDeviceLost)
            ? "ensure_instance_capacity: device lost before resizing upload buffers"
            : "ensure_instance_capacity: GPU synchronization failed before resizing upload buffers";
        return false;
    }
    uint32_t cap = std::max(target->instance_capacity, kInitialInstancesPerFrame);
    while (cap < needed && cap < kMaxInstancesPerFrame) cap *= 2u;
    if (cap > kMaxInstancesPerFrame) cap = kMaxInstancesPerFrame;
    if (cap < needed) {
        err_out = "ensure_instance_capacity: instance capacity exceeded";
        return false;
    }
    if (!create_instance_upload_buffers(target, cap, err_out)) return false;
    log_msg(kLogInfo, "Instance upload buffers resized to " + std::to_string(cap) + " instances");
    return true;
}

uint32_t D3D12DeviceContext::upload_bytes_for_capacity(uint32_t capacity) const {
    const uint32_t cb_size = align_up(static_cast<uint32_t>(sizeof(FrameConstants)), 256u);
    const uint32_t inst_size = static_cast<uint32_t>(sizeof(GpuInstance) * capacity);
    return (cb_size + inst_size) * kFrameCount;
}

bool D3D12DeviceContext::commit_composition_locked(bool force, const char* op, std::string& err_out) {
    if (!dcomp_device_) return true;
    if (!force && !composition_dirty_) return true;

    const uint32_t pending = composition_pending_presents_;
    const HRESULT hr = dcomp_device_->Commit();
    if (FAILED(hr)) {
        // Preserve dirty/pending state so the commit can be retried.
        err_out = hr_msg(op != nullptr ? op : "dcomp_device_->Commit()", hr);
        log_msg(kLogWarn, err_out);
        return false;
    }
    composition_dirty_ = false;
    composition_pending_presents_ = 0;
    composition_commit_count_++;
    if (pending > 1u) {
        composition_coalesced_count_ += pending - 1u;
    }
    return true;
}

void D3D12DeviceContext::begin_present_batch() {
    composition_batch_depth_++;
}

int32_t D3D12DeviceContext::end_present_batch(std::string& err_out) {
    if (composition_batch_depth_ == 0u) {
        err_out = "end_present_batch: no active present batch";
        return WDE_ERR_INVALID_ARG;
    }
    composition_batch_depth_--;
    if (composition_batch_depth_ == 0u && composition_dirty_) {
        if (!commit_composition_locked(false, "dcomp_device_->Commit() (present batch)", err_out)) {
            return WDE_ERR_D3D12;
        }
    }
    return WDE_OK;
}

bool D3D12DeviceContext::device_removal_confirmed(HRESULT hr) const {
    if (is_device_removal_hr(hr)) return true;
    if (device_ && device_->GetDeviceRemovedReason() != S_OK) return true;
    return false;
}

GpuSyncResult D3D12DeviceContext::wait_for_fence(uint64_t value, std::string& err_out) {
    if (device_ && device_->GetDeviceRemovedReason() != S_OK) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        const HRESULT reason = device_->GetDeviceRemovedReason();
        err_out = hr_msg("wait_for_fence (device lost)", reason);
        log_msg(kLogError, err_out);
        return GpuSyncResult::kDeviceLost;
    }
    if (value == 0u) return GpuSyncResult::kComplete;
    if (!fence_ || fence_event_ == nullptr) {
        gpu_sync_unresolved_ = true;
        err_out = "wait_for_fence: fence or event handle is unavailable";
        log_msg(kLogError, err_out);
        return GpuSyncResult::kSyncFailed;
    }
    const UINT64 completed = fence_->GetCompletedValue();
    if (completed == UINT64_MAX) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
            ? device_->GetDeviceRemovedReason() : DXGI_ERROR_DEVICE_REMOVED;
        err_out = hr_msg("ID3D12Fence::GetCompletedValue (device lost)", reason);
        log_msg(kLogError, err_out);
        return GpuSyncResult::kDeviceLost;
    }
#ifdef WDE_BACKEND_TESTING
    if (completed >= value &&
        test_sync_fault_ != TestSyncFault::kSetEventOnCompletion &&
        test_sync_fault_ != TestSyncFault::kWait) {
        return GpuSyncResult::kComplete;
    }
#else
    if (completed >= value) return GpuSyncResult::kComplete;
#endif

    HRESULT hr = S_OK;
#ifdef WDE_BACKEND_TESTING
    if (test_sync_fault_ == TestSyncFault::kSetEventOnCompletion) {
        hr = E_FAIL;
    } else
#endif
    {
        // Clear any stale auto-reset signal (e.g. from a prior aborted wait) so the
        // wait below only completes when this fence value is actually reached.
        ResetEvent(fence_event_);
        hr = fence_->SetEventOnCompletion(value, fence_event_);
    }
    if (FAILED(hr)) {
        if (device_removal_confirmed(hr)) {
            device_lost_ = true;
            gpu_sync_unresolved_ = false;
            const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
                ? device_->GetDeviceRemovedReason() : hr;
            err_out = hr_msg("SetEventOnCompletion (device lost)", reason);
            log_msg(kLogError, err_out);
            return GpuSyncResult::kDeviceLost;
        }
        gpu_sync_unresolved_ = true;
        err_out = hr_msg("ID3D12Fence::SetEventOnCompletion", hr);
        log_msg(kLogError, err_out);
        return GpuSyncResult::kSyncFailed;
    }

    DWORD wait_rc = WAIT_FAILED;
#ifdef WDE_BACKEND_TESTING
    if (test_sync_fault_ == TestSyncFault::kWait) {
        wait_rc = WAIT_FAILED;
    } else
#endif
    {
        wait_rc = WaitForSingleObject(fence_event_, INFINITE);
    }
    if (wait_rc != WAIT_OBJECT_0) {
        const UINT64 after_fail = fence_->GetCompletedValue();
        if ((device_ && device_->GetDeviceRemovedReason() != S_OK) || after_fail == UINT64_MAX) {
            device_lost_ = true;
            gpu_sync_unresolved_ = false;
            const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
                ? device_->GetDeviceRemovedReason() : DXGI_ERROR_DEVICE_REMOVED;
            err_out = hr_msg("WaitForSingleObject(fence_event_) (device lost)", reason);
            log_msg(kLogError, err_out);
            return GpuSyncResult::kDeviceLost;
        }
        gpu_sync_unresolved_ = true;
        err_out = "WaitForSingleObject(fence_event_) failed (rc=" + std::to_string(wait_rc) + ")";
        log_msg(kLogError, err_out);
        return GpuSyncResult::kSyncFailed;
    }
    const UINT64 after = fence_->GetCompletedValue();
    if (after == UINT64_MAX) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
            ? device_->GetDeviceRemovedReason() : DXGI_ERROR_DEVICE_REMOVED;
        err_out = hr_msg("ID3D12Fence::GetCompletedValue after wait (device lost)", reason);
        log_msg(kLogError, err_out);
        return GpuSyncResult::kDeviceLost;
    }
    if (after < value) {
        gpu_sync_unresolved_ = true;
        err_out = "wait_for_fence: fence signaled before reaching target value";
        log_msg(kLogError, err_out);
        return GpuSyncResult::kSyncFailed;
    }
    return GpuSyncResult::kComplete;
}

GpuSyncResult D3D12DeviceContext::drain_gpu() {
    if (!cmd_queue_ || !fence_ || fence_event_ == nullptr) {
        return device_lost_ ? GpuSyncResult::kDeviceLost : GpuSyncResult::kNotInitialized;
    }
    if (device_ && device_->GetDeviceRemovedReason() != S_OK) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        const HRESULT reason = device_->GetDeviceRemovedReason();
        log_msg(kLogError, hr_msg("drain_gpu: device removed", reason));
        return GpuSyncResult::kDeviceLost;
    }
    if (fence_->GetCompletedValue() == UINT64_MAX) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
            ? device_->GetDeviceRemovedReason() : DXGI_ERROR_DEVICE_REMOVED;
        log_msg(kLogError, hr_msg("drain_gpu: fence reported device removal", reason));
        return GpuSyncResult::kDeviceLost;
    }
    const uint64_t v = next_fence_value_++;
    HRESULT hr = S_OK;
#ifdef WDE_BACKEND_TESTING
    if (test_sync_fault_ == TestSyncFault::kSignal) {
        hr = E_FAIL;
    } else
#endif
    {
        hr = cmd_queue_->Signal(fence_.Get(), v);
    }
    if (FAILED(hr)) {
        if (device_removal_confirmed(hr)) {
            device_lost_ = true;
            gpu_sync_unresolved_ = false;
            const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
                ? device_->GetDeviceRemovedReason() : hr;
            log_msg(kLogError, hr_msg("drain_gpu: CommandQueue::Signal failed (device lost)", reason));
            return GpuSyncResult::kDeviceLost;
        }
        gpu_sync_unresolved_ = true;
        log_msg(kLogError, hr_msg("drain_gpu: CommandQueue::Signal failed (synchronization failed; device not confirmed lost)", hr));
        return GpuSyncResult::kSyncFailed;
    }
    std::string wait_err;
    const GpuSyncResult wait_result = wait_for_fence(v, wait_err);
    if (wait_result == GpuSyncResult::kComplete) {
        gpu_sync_unresolved_ = false;
        return GpuSyncResult::kComplete;
    }
    if (wait_result == GpuSyncResult::kDeviceLost) {
        return GpuSyncResult::kDeviceLost;
    }
    gpu_sync_unresolved_ = true;
    log_msg(kLogError, "drain_gpu: " + wait_err + " (synchronization failed; device not confirmed lost)");
    return GpuSyncResult::kSyncFailed;
}

bool D3D12DeviceContext::create_target_rtvs(SwapChainTarget* target, std::string& err_out) {
    D3D12_CPU_DESCRIPTOR_HANDLE handle = target->rtv_heap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        HRESULT hr = target->swap_chain->GetBuffer(i, IID_PPV_ARGS(&target->back_buffers[i]));
        if (FAILED(hr)) {
            err_out = hr_msg("IDXGISwapChain::GetBuffer", hr);
            // Roll back any buffers already acquired so a failed reconstruction
            // never leaves a mixed set of old/new RTV resources behind.
            release_target_rtvs(target);
            return false;
        }
        device_->CreateRenderTargetView(target->back_buffers[i].Get(), nullptr, handle);
        handle.ptr += target->rtv_descriptor_size;
    }
    return true;
}

void D3D12DeviceContext::release_target_rtvs(SwapChainTarget* target) {
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        target->back_buffers[i].Reset();
    }
}

bool D3D12DeviceContext::create_target(SwapChainTarget* target, void* native_hwnd, uint32_t phys_w, uint32_t phys_h, float dpi_scale, std::string& err_out) {
    HWND hwnd = reinterpret_cast<HWND>(native_hwnd);
    target->backend = this;
    target->hwnd = hwnd;
    target->phys_w = std::max(1u, phys_w);
    target->phys_h = std::max(1u, phys_h);
    target->dpi_scale = (dpi_scale > 0.0f) ? dpi_scale : 1.0f;

    auto fail = [&](const std::string& msg) {
        err_out = msg;
        destroy_target_resources(target);
        return false;
    };

    DXGI_SWAP_CHAIN_DESC1 sc_desc{};
    sc_desc.Width = target->phys_w;
    sc_desc.Height = target->phys_h;
    sc_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount = kFrameCount;
    sc_desc.Scaling = DXGI_SCALING_STRETCH;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = dxgi_factory_->CreateSwapChainForComposition(cmd_queue_.Get(), &sc_desc, nullptr, &sc1);
    if (FAILED(hr)) return fail(hr_msg("CreateSwapChainForComposition", hr));
    hr = sc1.As(&target->swap_chain);
    if (FAILED(hr)) return fail(hr_msg("QueryInterface(IDXGISwapChain3)", hr));

    hr = dcomp_device_->CreateTargetForHwnd(hwnd, TRUE, &target->dcomp_target);
    if (FAILED(hr)) return fail(hr_msg("CreateTargetForHwnd", hr));
    hr = dcomp_device_->CreateVisual(&target->dcomp_visual);
    if (FAILED(hr)) return fail(hr_msg("CreateVisual", hr));
    target->dcomp_visual->SetContent(target->swap_chain.Get());
    target->dcomp_target->SetRoot(target->dcomp_visual.Get());
    {
        std::string commit_err;
        if (!commit_composition_locked(true, "dcomp_device_->Commit() in create_target", commit_err)) {
            return fail(commit_err);
        }
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
    rtv_desc.NumDescriptors = kFrameCount;
    rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hr = device_->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&target->rtv_heap));
    if (FAILED(hr)) return fail(hr_msg("CreateDescriptorHeap(RTV)", hr));
    target->rtv_descriptor_size = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (!create_target_rtvs(target, err_out)) return fail(err_out);

    CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
    const uint32_t cb_size = align_up(static_cast<uint32_t>(sizeof(FrameConstants)), 256u);
    CD3DX12_RESOURCE_DESC cb_desc = CD3DX12_RESOURCE_DESC::Buffer(cb_size);
    D3D12_RANGE none{ 0, 0 };

    target->instance_capacity = 0;
    target->upload_bytes = 0;
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&target->allocators[i]));
        if (FAILED(hr)) return fail(hr_msg("CreateCommandAllocator", hr));
        hr = device_->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &cb_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&target->cb_upload[i]));
        if (FAILED(hr)) return fail(hr_msg("CreateCommittedResource(CB)", hr));
        hr = target->cb_upload[i]->Map(0, &none, reinterpret_cast<void**>(&target->cb_mapped[i]));
        if (FAILED(hr)) return fail(hr_msg("Map(CB)", hr));
        target->fence_values[i] = 0;
    }
    if (!create_instance_upload_buffers(target, kInitialInstancesPerFrame, err_out)) return fail(err_out);

    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, target->allocators[0].Get(), pso_.Get(), IID_PPV_ARGS(&target->cmd_list));
    if (FAILED(hr)) return fail(hr_msg("CreateCommandList", hr));
    hr = target->cmd_list->Close();
    if (FAILED(hr)) return fail(hr_msg("CommandList::Close in create_target", hr));
    target->dirty = true;
    return true;
}

bool D3D12DeviceContext::resize_target(SwapChainTarget* target, uint32_t phys_w, uint32_t phys_h, float dpi_scale, std::string& err_out) {
    if (device_lost_) { err_out = "Device is lost"; return false; }
    const uint32_t nw = std::max(1u, phys_w);
    const uint32_t nh = std::max(1u, phys_h);
    const float ndpi = (dpi_scale > 0.0f) ? dpi_scale : 1.0f;

    if (target == nullptr) { err_out = "resize_target: null target"; return false; }
    if (!target->swap_chain || !target->rtv_heap || !target->cmd_list) {
        err_out = "resize_target: swap chain target is not initialized";
        return false;
    }
    auto resources_ready = [&]() {
        for (uint32_t i = 0; i < kFrameCount; ++i) {
            if (!target->back_buffers[i] || !target->allocators[i] ||
                !target->cb_upload[i] || !target->inst_upload[i]) {
                return false;
            }
        }
        return true;
    };

    // No-op fast path: avoids redundant ResizeBuffers churn on identical WM_SIZE events,
    // but only when RTV/back-buffer resources are actually present.
    if (nw == target->phys_w && nh == target->phys_h &&
        std::fabs(ndpi - target->dpi_scale) < 0.001f && resources_ready()) {
        return true;
    }

    const GpuSyncResult drain = drain_gpu();
    if (drain != GpuSyncResult::kComplete) {
        err_out = (drain == GpuSyncResult::kDeviceLost)
            ? "resize_target: device lost before ResizeBuffers"
            : (drain == GpuSyncResult::kNotInitialized)
                ? "resize_target: backend not initialized before ResizeBuffers"
                : "resize_target: GPU synchronization failed before ResizeBuffers";
        return false;
    }

    for (uint32_t i = 0; i < kFrameCount; ++i) {
        if (!target->allocators[i] || !target->cb_upload[i] || !target->inst_upload[i]) {
            err_out = "resize_target: allocator or upload buffers are not initialized";
            return false;
        }
    }

    if (nw == target->phys_w && nh == target->phys_h &&
        std::fabs(ndpi - target->dpi_scale) < 0.001f) {
        target->last_scene.clear();
        if (!create_target_rtvs(target, err_out)) return false;
        target->dirty = true;
        return true;
    }

    release_target_rtvs(target);
    HRESULT hr = target->swap_chain->ResizeBuffers(kFrameCount, nw, nh, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    if (FAILED(hr)) {
        if (device_removal_confirmed(hr)) {
            device_lost_ = true;
            gpu_sync_unresolved_ = false;
            const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
                ? device_->GetDeviceRemovedReason() : hr;
            log_msg(kLogError, hr_msg("ResizeBuffers device removed reason", reason));
        } else {
            // ResizeBuffers failed without device loss: old buffers remain valid,
            // so restore the RTVs and previous size instead of leaving the target broken.
            std::string restore_err;
            if (!create_target_rtvs(target, restore_err)) {
                log_msg(kLogWarn, "resize_target: restore RTVs after failed ResizeBuffers: " + restore_err);
            }
        }
        err_out = hr_msg("ResizeBuffers", hr);
        return false;
    }
    target->phys_w = nw;
    target->phys_h = nh;
    target->dpi_scale = ndpi;
    target->last_scene.clear();
    if (!create_target_rtvs(target, err_out)) return false;
    for (uint32_t i = 0; i < kFrameCount; ++i) target->fence_values[i] = 0;
    target->dirty = true;
    return true;
}

bool D3D12DeviceContext::set_target_opacity(SwapChainTarget* target, float alpha, std::string& err_out) {
    if (target == nullptr) { err_out = "null target"; return false; }
    if (!std::isfinite(alpha)) { err_out = "set_target_opacity: non-finite alpha"; return false; }
    const float clamped = std::clamp(alpha, 0.0f, 1.0f);
    if (clamped != target->opacity) {
        target->opacity = clamped;
        // Opacity multiplies baked instance alpha; force a rebake of an unchanged scene.
        target->last_scene.clear();
    }
    target->dirty = true;
    return true;
}

void D3D12DeviceContext::abandon_target_gpu_resources(SwapChainTarget* target) {
    log_msg(kLogError, "destroy_target_resources: GPU synchronization unresolved; abandoning swap-chain resources without release");
    // Intentionally detach COM pointers instead of releasing resources that in-flight GPU work may still reference.
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        target->cb_upload[i].Detach();
        target->inst_upload[i].Detach();
        target->allocators[i].Detach();
        target->back_buffers[i].Detach();
        target->cb_mapped[i] = nullptr;
        target->inst_mapped[i] = nullptr;
        target->fence_values[i] = 0;
    }
    target->instance_capacity = 0;
    target->upload_bytes = 0;
    target->rtv_descriptor_size = 0;
    target->cmd_list.Detach();
    target->rtv_heap.Detach();
    target->dcomp_visual.Detach();
    target->dcomp_target.Detach();
    target->swap_chain.Detach();
    target->pending_instances.clear();
    target->pending_batches.clear();
    target->last_scene.clear();
}

void D3D12DeviceContext::abandon_context_gpu_resources() {
    log_msg(kLogError, "D3D12DeviceContext: GPU synchronization unresolved; abandoning GPU resources without release");
    for (auto& kv : textures_) {
        kv.second.gpu_tex.Detach();
        kv.second.upload_buf.Detach();
    }
    atlas_upload_.Detach();
    atlas_tex_.Detach();
    srv_heap_.Detach();
    pso_.Detach();
    root_sig_.Detach();
    dcomp_device_.Detach();
    // Leave the fence event handle open rather than racing any pending registration.
    fence_event_ = nullptr;
    fence_.Detach();
    cmd_queue_.Detach();
    info_queue_.Detach();
    device_.Detach();
    dxgi_factory_.Detach();
    next_fence_value_ = 1;
    composition_batch_depth_ = 0;
    composition_dirty_ = false;
    composition_pending_presents_ = 0;
}

void D3D12DeviceContext::destroy_target_resources(SwapChainTarget* target) {
    if (target == nullptr) return;
    if (gpu_sync_unresolved_) {
        abandon_target_gpu_resources(target);
        return;
    }
    if (target->dcomp_target) {
        target->dcomp_target->SetRoot(nullptr);
    }
    if (target->dcomp_visual) {
        target->dcomp_visual->SetContent(nullptr);
    }
    if (dcomp_device_) {
        std::string commit_err;
        commit_composition_locked(true, "dcomp_device_->Commit() in destroy_target_resources", commit_err);
    }
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        if (target->cb_upload[i] && target->cb_mapped[i]) {
            target->cb_upload[i]->Unmap(0, nullptr);
            target->cb_mapped[i] = nullptr;
        }
        if (target->inst_upload[i] && target->inst_mapped[i]) {
            target->inst_upload[i]->Unmap(0, nullptr);
            target->inst_mapped[i] = nullptr;
        }
        target->cb_upload[i].Reset();
        target->inst_upload[i].Reset();
        target->allocators[i].Reset();
        target->back_buffers[i].Reset();
        target->fence_values[i] = 0;
    }
    target->instance_capacity = 0;
    target->upload_bytes = 0;
    target->cmd_list.Reset();
    target->rtv_heap.Reset();
    target->dcomp_visual.Reset();
    target->dcomp_target.Reset();
    target->swap_chain.Reset();
}

void D3D12DeviceContext::append_instance(SwapChainTarget* target, const GpuInstance& inst, uint32_t tex_slot, const D3D12_RECT& scissor) {
    if (target->pending_instances.size() >= kMaxInstancesPerFrame) {
        target->truncated_instances++;
        return;
    }
    const uint32_t idx = static_cast<uint32_t>(target->pending_instances.size());
    target->pending_instances.push_back(inst);

    if (!target->pending_batches.empty()) {
        auto& last = target->pending_batches.back();
        if (last.tex_slot == tex_slot && rect_eq(last.scissor, scissor)) {
            last.count++;
            return;
        }
    }
    target->pending_batches.push_back(DrawBatch{ idx, 1u, tex_slot, scissor });
}

bool D3D12DeviceContext::decode_scene(SwapChainTarget* target, const uint8_t* bytes, uint32_t byte_len, std::string& err_out) {
    if (target == nullptr || bytes == nullptr || byte_len < kSceneHeaderBytes) {
        err_out = "Scene target or buffer null or shorter than 12-byte header";
        return false;
    }
    if (byte_len > kMaxSceneBytes) {
        err_out = "Scene buffer exceeds maximum size";
        return false;
    }
    const bool is_v1 = (std::memcmp(bytes, kMagicV1, 4) == 0);
    const bool is_v2 = (std::memcmp(bytes, kMagicV2, 4) == 0);
    if (!is_v1 && !is_v2) {
        err_out = "Invalid scene magic (expected 'WDE1' or 'WDE2')";
        return false;
    }
    const uint32_t version = read_u32_le(bytes + 4);
    if ((is_v1 && version != 1u) || (is_v2 && version != 2u)) {
        err_out = "Scene magic/version mismatch (expected WDE1/1 or WDE2/2)";
        return false;
    }
    const uint32_t cmd_count = read_u32_le(bytes + 8);
    const float s = target->dpi_scale;

    bool atlas_reset = false;
    if (atlas_.needs_reset()) {
        atlas_.reset_cache();
        atlas_reset = true;
    }
    if (!atlas_reset && target->last_scene.size() == byte_len &&
        std::memcmp(target->last_scene.data(), bytes, byte_len) == 0) {
        return true;
    }
    target->last_scene.clear();

    target->clear_color[0] = target->clear_color[1] = target->clear_color[2] = target->clear_color[3] = 0.0f;
    target->pending_instances.clear();
    target->pending_batches.clear();
    target->truncated_instances = 0;

    const D3D12_RECT full_rect{ 0, 0, static_cast<LONG>(target->phys_w), static_cast<LONG>(target->phys_h) };
    std::vector<D3D12_RECT> clip_stack{ full_rect };
    std::vector<float> opacity_stack{ target->opacity };
    float tx = 0.0f, ty = 0.0f, sx = 1.0f, sy = 1.0f, xf_ang = 0.0f;

    uint32_t off = kSceneHeaderBytes;
    std::vector<GlyphQuad> glyph_quads;
    auto need = [&](uint64_t n) -> bool {
        return off <= byte_len && n <= static_cast<uint64_t>(byte_len - off);
    };

    auto cur_opacity = [&]() -> float { return opacity_stack.back(); };
    auto cur_clip = [&]() -> const D3D12_RECT& { return clip_stack.back(); };
    auto set_xform = [&](GpuInstance& inst) {
        const float ox = tx * s;
        const float oy = ty * s;
        uint32_t ba = 0, bx = 0, by = 0;
        std::memcpy(&ba, &xf_ang, sizeof(float));
        std::memcpy(&bx, &ox, sizeof(float));
        std::memcpy(&by, &oy, sizeof(float));
        inst.pad[0] = ba;
        inst.pad[1] = bx;
        inst.pad[2] = by;
    };

    for (uint32_t i = 0; i < cmd_count; ++i) {
        if (!need(4u)) { err_out = "Truncated scene command opcode"; return false; }
        const uint32_t cmd = read_u32_le(bytes + off);
        off += 4u;

        if (cmd == WDE_CMD_CLEAR) {
            if (!need(16u)) { err_out = "Truncated CMD_CLEAR"; return false; }
            target->clear_color[0] = read_scene_f32_le(bytes + off + 0);
            target->clear_color[1] = read_scene_f32_le(bytes + off + 4);
            target->clear_color[2] = read_scene_f32_le(bytes + off + 8);
            target->clear_color[3] = read_scene_f32_le(bytes + off + 12) * cur_opacity();
            off += 16u;
        } else if (cmd == WDE_CMD_ROUND_RECT) {
            if (!need(56u)) { err_out = "Truncated CMD_ROUND_RECT"; return false; }
            GpuInstance inst{};
            inst.kind = 0u;
            inst.p0[0] = (read_scene_f32_le(bytes + off + 0) * sx + tx) * s;
            inst.p0[1] = (read_scene_f32_le(bytes + off + 4) * sy + ty) * s;
            inst.p0[2] = read_scene_f32_le(bytes + off + 8) * sx * s;
            inst.p0[3] = read_scene_f32_le(bytes + off + 12) * sy * s;
            inst.p1[0] = read_scene_f32_le(bytes + off + 16) * std::min(sx, sy) * s;
            inst.color0[0] = read_scene_f32_le(bytes + off + 20);
            inst.color0[1] = read_scene_f32_le(bytes + off + 24);
            inst.color0[2] = read_scene_f32_le(bytes + off + 28);
            inst.color0[3] = read_scene_f32_le(bytes + off + 32) * cur_opacity();
            inst.p1[1] = read_scene_f32_le(bytes + off + 36) * std::min(sx, sy) * s;
            inst.color1[0] = read_scene_f32_le(bytes + off + 40);
            inst.color1[1] = read_scene_f32_le(bytes + off + 44);
            inst.color1[2] = read_scene_f32_le(bytes + off + 48);
            inst.color1[3] = read_scene_f32_le(bytes + off + 52) * cur_opacity();
            off += 56u;
            set_xform(inst);
            append_instance(target, inst, 0u, cur_clip());
        } else if (cmd == WDE_CMD_GRADIENT_RECT) {
            if (!need(52u)) { err_out = "Truncated CMD_GRADIENT_RECT"; return false; }
            GpuInstance inst{};
            inst.kind = 1u;
            inst.p0[0] = (read_scene_f32_le(bytes + off + 0) * sx + tx) * s;
            inst.p0[1] = (read_scene_f32_le(bytes + off + 4) * sy + ty) * s;
            inst.p0[2] = read_scene_f32_le(bytes + off + 8) * sx * s;
            inst.p0[3] = read_scene_f32_le(bytes + off + 12) * sy * s;
            inst.p1[0] = read_scene_f32_le(bytes + off + 16) * std::min(sx, sy) * s;
            inst.color0[0] = read_scene_f32_le(bytes + off + 20);
            inst.color0[1] = read_scene_f32_le(bytes + off + 24);
            inst.color0[2] = read_scene_f32_le(bytes + off + 28);
            inst.color0[3] = read_scene_f32_le(bytes + off + 32) * cur_opacity();
            inst.color1[0] = read_scene_f32_le(bytes + off + 36);
            inst.color1[1] = read_scene_f32_le(bytes + off + 40);
            inst.color1[2] = read_scene_f32_le(bytes + off + 44);
            inst.color1[3] = read_scene_f32_le(bytes + off + 48) * cur_opacity();
            off += 52u;
            set_xform(inst);
            append_instance(target, inst, 0u, cur_clip());
        } else if (cmd == WDE_CMD_TEXT_UTF8) {
            if (!need(32u)) { err_out = "Truncated CMD_TEXT_UTF8 header"; return false; }
            const float rx = (read_scene_f32_le(bytes + off + 0) * sx + tx) * s;
            const float ry = (read_scene_f32_le(bytes + off + 4) * sy + ty) * s;
            const float fsize = read_scene_f32_le(bytes + off + 8) * std::min(sx, sy) * s;
            const float cr = read_scene_f32_le(bytes + off + 12);
            const float cg = read_scene_f32_le(bytes + off + 16);
            const float cb = read_scene_f32_le(bytes + off + 20);
            const float ca = read_scene_f32_le(bytes + off + 24) * cur_opacity();
            const uint32_t slen = read_u32_le(bytes + off + 28);
            off += 32u;
            if (slen > kMaxSceneTextBytes) { err_out = "CMD_TEXT_UTF8 payload exceeds limit"; return false; }
            const uint64_t aligned64 = (static_cast<uint64_t>(slen) + 3ull) & ~3ull;
            if (!need(aligned64)) { err_out = "Truncated CMD_TEXT_UTF8 payload"; return false; }
            const uint32_t aligned = static_cast<uint32_t>(aligned64);

            glyph_quads.clear();
            atlas_.layout_text(reinterpret_cast<const char*>(bytes + off), slen, rx, ry, fsize, glyph_quads);
            for (const auto& q : glyph_quads) {
                GpuInstance inst{};
                inst.kind = 2u;
                inst.p0[0] = q.x0; inst.p0[1] = q.y0; inst.p0[2] = q.x1; inst.p0[3] = q.y1;
                inst.p1[0] = q.u0; inst.p1[1] = q.v0; inst.p1[2] = q.u1; inst.p1[3] = q.v1;
                inst.color0[0] = cr; inst.color0[1] = cg; inst.color0[2] = cb; inst.color0[3] = ca;
                set_xform(inst);
                append_instance(target, inst, 0u, cur_clip());
            }
            off += aligned;
        } else if (cmd == WDE_CMD_LINE) {
            if (!need(36u)) { err_out = "Truncated CMD_LINE"; return false; }
            GpuInstance inst{};
            inst.kind = 3u;
            inst.p0[0] = (read_scene_f32_le(bytes + off + 0) * sx + tx) * s;
            inst.p0[1] = (read_scene_f32_le(bytes + off + 4) * sy + ty) * s;
            inst.p0[2] = (read_scene_f32_le(bytes + off + 8) * sx + tx) * s;
            inst.p0[3] = (read_scene_f32_le(bytes + off + 12) * sy + ty) * s;
            inst.p1[0] = read_scene_f32_le(bytes + off + 16) * std::min(sx, sy) * s;
            inst.color0[0] = read_scene_f32_le(bytes + off + 20);
            inst.color0[1] = read_scene_f32_le(bytes + off + 24);
            inst.color0[2] = read_scene_f32_le(bytes + off + 28);
            inst.color0[3] = read_scene_f32_le(bytes + off + 32) * cur_opacity();
            off += 36u;
            set_xform(inst);
            append_instance(target, inst, 0u, cur_clip());
        } else if (cmd == WDE_CMD_PUSH_CLIP) {
            if (!need(16u)) { err_out = "Truncated CMD_PUSH_CLIP"; return false; }
            const float cx = (read_scene_f32_le(bytes + off + 0) * sx + tx) * s;
            const float cy = (read_scene_f32_le(bytes + off + 4) * sy + ty) * s;
            const float cw = read_scene_f32_le(bytes + off + 8) * sx * s;
            const float ch = read_scene_f32_le(bytes + off + 12) * sy * s;
            off += 16u;
            D3D12_RECT nr{
                static_cast<LONG>(std::floor(cx)),
                static_cast<LONG>(std::floor(cy)),
                static_cast<LONG>(std::ceil(cx + cw)),
                static_cast<LONG>(std::ceil(cy + ch))
            };
            if (clip_stack.size() >= kMaxClipStackDepth) {
                err_out = "CMD_PUSH_CLIP nesting limit exceeded";
                return false;
            }
            clip_stack.push_back(intersect_rect(clip_stack.back(), nr));
        } else if (cmd == WDE_CMD_POP_CLIP) {
            if (clip_stack.size() > 1) clip_stack.pop_back();
        } else if (cmd == WDE_CMD_IMAGE) {
            if (!need(52u)) { err_out = "Truncated CMD_IMAGE"; return false; }
            const uint32_t tex_id = read_u32_le(bytes + off + 0);
            const float x = (read_scene_f32_le(bytes + off + 4) * sx + tx) * s;
            const float y = (read_scene_f32_le(bytes + off + 8) * sy + ty) * s;
            const float w = read_scene_f32_le(bytes + off + 12) * sx * s;
            const float h = read_scene_f32_le(bytes + off + 16) * sy * s;
            const float u0 = read_scene_f32_le(bytes + off + 20);
            const float v0 = read_scene_f32_le(bytes + off + 24);
            const float u1 = read_scene_f32_le(bytes + off + 28);
            const float v1 = read_scene_f32_le(bytes + off + 32);
            const float cr = read_scene_f32_le(bytes + off + 36);
            const float cg = read_scene_f32_le(bytes + off + 40);
            const float cb = read_scene_f32_le(bytes + off + 44);
            const float ca = read_scene_f32_le(bytes + off + 48) * cur_opacity();
            off += 52u;
            auto it = textures_.find(tex_id);
            if (it != textures_.end()) {
                GpuInstance inst{};
                inst.kind = 4u;
                inst.p0[0] = x; inst.p0[1] = y; inst.p0[2] = x + w; inst.p0[3] = y + h;
                inst.p1[0] = u0; inst.p1[1] = v0; inst.p1[2] = u1; inst.p1[3] = v1;
                inst.color0[0] = cr; inst.color0[1] = cg; inst.color0[2] = cb; inst.color0[3] = ca;
                set_xform(inst);
                append_instance(target, inst, it->second.slot, cur_clip());
            }
        } else if (cmd == WDE_CMD_CIRCLE_RING) {
            if (!need(40u)) { err_out = "Truncated CMD_CIRCLE_RING"; return false; }
            GpuInstance inst{};
            inst.kind = 5u;
            inst.p0[0] = (read_scene_f32_le(bytes + off + 0) * sx + tx) * s;
            inst.p0[1] = (read_scene_f32_le(bytes + off + 4) * sy + ty) * s;
            inst.p0[2] = read_scene_f32_le(bytes + off + 8) * std::min(sx, sy) * s;
            inst.p0[3] = read_scene_f32_le(bytes + off + 12) * std::min(sx, sy) * s;
            float start_rad = read_scene_f32_le(bytes + off + 16) * kDegToRad;
            if (!std::isfinite(start_rad)) start_rad = 0.0f;
            start_rad = std::fmod(start_rad, kTwoPi);
            if (start_rad < 0.0f) start_rad += kTwoPi;
            inst.p1[0] = start_rad;
            float sweep_rad = read_scene_f32_le(bytes + off + 20) * kDegToRad;
            if (!std::isfinite(sweep_rad)) sweep_rad = 0.0f;
            inst.p1[1] = std::clamp(sweep_rad, 0.0f, kTwoPi);
            inst.color0[0] = read_scene_f32_le(bytes + off + 24);
            inst.color0[1] = read_scene_f32_le(bytes + off + 28);
            inst.color0[2] = read_scene_f32_le(bytes + off + 32);
            inst.color0[3] = read_scene_f32_le(bytes + off + 36) * cur_opacity();
            off += 40u;
            if (inst.p1[1] > 0.001f) {
                set_xform(inst);
                append_instance(target, inst, 0u, cur_clip());
            }
        } else if (cmd == WDE_CMD_PUSH_OPACITY) {
            if (!need(4u)) { err_out = "Truncated CMD_PUSH_OPACITY"; return false; }
            const float a = std::clamp(read_scene_f32_le(bytes + off + 0), 0.0f, 1.0f);
            off += 4u;
            if (opacity_stack.size() >= kMaxOpacityStackDepth) {
                err_out = "CMD_PUSH_OPACITY nesting limit exceeded";
                return false;
            }
            opacity_stack.push_back(opacity_stack.back() * a);
        } else if (cmd == WDE_CMD_POP_OPACITY) {
            if (opacity_stack.size() > 1) opacity_stack.pop_back();
        } else if (cmd == WDE_CMD_SET_TRANSFORM) {
            if (!need(20u)) { err_out = "Truncated CMD_SET_TRANSFORM"; return false; }
            tx = read_scene_f32_le(bytes + off + 0);
            ty = read_scene_f32_le(bytes + off + 4);
            sx = std::clamp(read_scene_f32_le(bytes + off + 8), 0.01f, 1024.0f);
            sy = std::clamp(read_scene_f32_le(bytes + off + 12), 0.01f, 1024.0f);
            xf_ang = read_scene_f32_le(bytes + off + 16);
            if (!std::isfinite(xf_ang)) xf_ang = 0.0f;
            off += 20u;
        } else {
            err_out = "Unknown scene command opcode";
            return false;
        }
    }

    if (target->truncated_instances > 0u) {
        log_msg(kLogWarn, "Scene exceeded kMaxInstancesPerFrame; truncated=" + std::to_string(target->truncated_instances));
    }

    target->last_clip_batches = static_cast<uint32_t>(target->pending_batches.size());
    target->last_scene.assign(bytes, bytes + byte_len);
    target->dirty = true;
    return true;
}

int32_t D3D12DeviceContext::present_target(SwapChainTarget* target, uint32_t sync_interval, std::string& err_out) {
    if (device_lost_) { err_out = "GPU device is lost"; return WDE_ERR_DEVICE_LOST; }
    if (target == nullptr) { err_out = "null target"; return WDE_ERR_INVALID_ARG; }
    if (gpu_sync_unresolved_) {
        const GpuSyncResult drain = drain_gpu();
        if (drain != GpuSyncResult::kComplete) {
            if (drain == GpuSyncResult::kDeviceLost) {
                err_out = "GPU device is lost";
                return WDE_ERR_DEVICE_LOST;
            }
            err_out = "present_target: previous GPU synchronization failure is unresolved";
            return WDE_ERR_D3D12;
        }
    }
    if (!target->dirty) return WDE_OK;
    if (!target->swap_chain || !target->cmd_list || !target->rtv_heap) {
        err_out = "present_target: swap chain target is not initialized";
        return WDE_ERR_D3D12;
    }

    const uint32_t inst_count = static_cast<uint32_t>(target->pending_instances.size());
    if (!ensure_instance_capacity(target, inst_count, err_out)) return WDE_ERR_D3D12;

    const uint32_t frame_idx = target->swap_chain->GetCurrentBackBufferIndex();
    if (frame_idx >= kFrameCount || !target->back_buffers[frame_idx] || !target->allocators[frame_idx] ||
        !target->cb_upload[frame_idx] || !target->inst_upload[frame_idx]) {
        err_out = "present_target: back buffer resources unavailable";
        return WDE_ERR_D3D12;
    }
    const GpuSyncResult wait_result = wait_for_fence(target->fence_values[frame_idx], err_out);
    if (wait_result != GpuSyncResult::kComplete) {
        return (wait_result == GpuSyncResult::kDeviceLost) ? WDE_ERR_DEVICE_LOST : WDE_ERR_D3D12;
    }

    HRESULT hr = target->allocators[frame_idx]->Reset();
    if (FAILED(hr)) { err_out = hr_msg("CommandAllocator::Reset", hr); return WDE_ERR_D3D12; }
    hr = target->cmd_list->Reset(target->allocators[frame_idx].Get(), pso_.Get());
    if (FAILED(hr)) { err_out = hr_msg("CommandList::Reset", hr); return WDE_ERR_D3D12; }

    uint32_t uploaded_start = 0;
    uint32_t uploaded_rows = 0;
    if (!record_atlas_upload_if_dirty(target->cmd_list.Get(), uploaded_start, uploaded_rows, err_out)) {
        target->cmd_list->Close();
        return device_lost_ ? WDE_ERR_DEVICE_LOST : WDE_ERR_D3D12;
    }

    auto to_rt = CD3DX12_RESOURCE_BARRIER::Transition(target->back_buffers[frame_idx].Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    target->cmd_list->ResourceBarrier(1, &to_rt);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = target->rtv_heap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(frame_idx) * target->rtv_descriptor_size;

    target->cmd_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    target->cmd_list->ClearRenderTargetView(rtv, target->clear_color, 0, nullptr);

    D3D12_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(target->phys_w), static_cast<float>(target->phys_h), 0.0f, 1.0f };
    target->cmd_list->RSSetViewports(1, &vp);

    if (inst_count > 0u && !target->pending_batches.empty()) {
        if (inst_count > target->instance_capacity) {
            err_out = "present_target: instance count exceeds upload buffer capacity";
            target->cmd_list->Close();
            return WDE_ERR_D3D12;
        }
        FrameConstants fc{ static_cast<float>(target->phys_w), static_cast<float>(target->phys_h), 0.0f, 0.0f };
        std::memcpy(target->cb_mapped[frame_idx], &fc, sizeof(fc));
        std::memcpy(target->inst_mapped[frame_idx], target->pending_instances.data(), static_cast<size_t>(inst_count) * sizeof(GpuInstance));

        ID3D12DescriptorHeap* heaps[] = { srv_heap_.Get() };
        target->cmd_list->SetDescriptorHeaps(1, heaps);
        target->cmd_list->SetGraphicsRootSignature(root_sig_.Get());
        target->cmd_list->SetGraphicsRootConstantBufferView(0, target->cb_upload[frame_idx]->GetGPUVirtualAddress());
        target->cmd_list->SetGraphicsRootShaderResourceView(1, target->inst_upload[frame_idx]->GetGPUVirtualAddress());
        target->cmd_list->SetGraphicsRootDescriptorTable(2, srv_gpu_handle(0));
        target->cmd_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

        uint32_t draw_calls = 0;
        for (const auto& batch : target->pending_batches) {
            if (batch.scissor.right <= batch.scissor.left || batch.scissor.bottom <= batch.scissor.top) continue;
            target->cmd_list->RSSetScissorRects(1, &batch.scissor);
            target->cmd_list->SetGraphicsRootDescriptorTable(3, srv_gpu_handle(batch.tex_slot == 0 ? 1u : batch.tex_slot));
            target->cmd_list->DrawInstanced(4, batch.count, 0, batch.start);
            draw_calls++;
        }
        target->last_draw_count = draw_calls;
    } else {
        target->last_draw_count = 0;
    }

    auto to_present = CD3DX12_RESOURCE_BARRIER::Transition(target->back_buffers[frame_idx].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    target->cmd_list->ResourceBarrier(1, &to_present);

    hr = target->cmd_list->Close();
    if (FAILED(hr)) { err_out = hr_msg("CommandList::Close", hr); return WDE_ERR_D3D12; }

    ID3D12CommandList* lists[] = { target->cmd_list.Get() };
    cmd_queue_->ExecuteCommandLists(1, lists);

    // Signal immediately after ExecuteCommandLists and BEFORE Present so any
    // submitted command list has a tracked completion fence even if Present fails.
    const uint64_t sig = next_fence_value_++;
    const HRESULT sig_hr = cmd_queue_->Signal(fence_.Get(), sig);
    if (FAILED(sig_hr)) {
        if (device_removal_confirmed(sig_hr)) {
            device_lost_ = true;
            gpu_sync_unresolved_ = false;
            const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
                ? device_->GetDeviceRemovedReason() : sig_hr;
            err_out = hr_msg("CommandQueue::Signal (device lost)", reason);
            log_msg(kLogError, err_out);
            return WDE_ERR_DEVICE_LOST;
        }
        gpu_sync_unresolved_ = true;
        err_out = hr_msg("CommandQueue::Signal (synchronization failed; device not confirmed lost)", sig_hr);
        log_msg(kLogError, err_out);
        return WDE_ERR_D3D12;
    }
    target->fence_values[frame_idx] = sig;

    if (uploaded_rows > 0) {
        target->atlas_upload_count++;
        target->last_atlas_rows = uploaded_rows;
        atlas_.clear_dirty_range(uploaded_start, uploaded_rows);
    }

    hr = target->swap_chain->Present(sync_interval, 0);
    if (device_removal_confirmed(hr)) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        const HRESULT reason = (device_ && device_->GetDeviceRemovedReason() != S_OK)
            ? device_->GetDeviceRemovedReason() : hr;
        err_out = hr_msg("SwapChain::Present (device lost)", reason);
        log_msg(kLogError, err_out);
        return WDE_ERR_DEVICE_LOST;
    }
    if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) { err_out = hr_msg("SwapChain::Present", hr); return WDE_ERR_D3D12; }

    composition_dirty_ = true;
    composition_pending_presents_++;
    if (composition_batch_depth_ == 0u) {
        std::string commit_err;
        if (!commit_composition_locked(false, "dcomp_device_->Commit() after Present", commit_err)) {
            err_out = commit_err;
            return WDE_ERR_D3D12;
        }
    }

    target->dirty = false;
    target->present_count++;
    return (hr == DXGI_STATUS_OCCLUDED) ? WDE_STATUS_OCCLUDED : WDE_OK;
}

bool D3D12DeviceContext::recover_all_targets(uint32_t adapter_flags, const std::vector<SwapChainTarget*>& targets, std::string& err_out) {
    log_msg(kLogWarn, "Starting D3D12 device recovery for " + std::to_string(targets.size()) + " targets");
    const GpuSyncResult drain = drain_gpu();
    if (drain == GpuSyncResult::kSyncFailed) {
        err_out = "recover_all_targets: GPU synchronization failed without confirmed device removal; aborting before resource teardown";
        log_msg(kLogError, err_out);
        return false;
    }
    if (drain == GpuSyncResult::kDeviceLost) {
        log_msg(kLogWarn, "recover_all_targets: device removal confirmed; abandoning old-device resources and rebuilding");
    } else if (drain == GpuSyncResult::kNotInitialized) {
        log_msg(kLogWarn, "recover_all_targets: backend not initialized; rebuilding from scratch without GPU drain");
    }
    for (auto* t : targets) destroy_target_resources(t);
    for (auto& kv : textures_) {
        kv.second.gpu_tex.Reset();
        kv.second.upload_buf.Reset();
    }
    const GpuSyncResult shutdown_result = shutdown();
    if (shutdown_result == GpuSyncResult::kSyncFailed) {
        err_out = "recover_all_targets: GPU synchronization failed during shutdown; aborting recovery";
        log_msg(kLogError, err_out);
        return false;
    }
    if (!initialize(adapter_flags, log_, err_out)) {
        device_lost_ = true;
        gpu_sync_unresolved_ = false;
        return false;
    }
    std::vector<SwapChainTarget*> rebuilt;
    rebuilt.reserve(targets.size());
    for (auto* t : targets) {
        if (!create_target(t, t->hwnd, t->phys_w, t->phys_h, t->dpi_scale, err_out)) {
            // Roll back partially recreated targets so recovery remains safely retryable.
            for (auto* r : rebuilt) destroy_target_resources(r);
            // Recovery is incomplete; presenters must keep reporting lost until a retry succeeds.
            device_lost_ = true;
            gpu_sync_unresolved_ = false;
            return false;
        }
        // The recreated atlas is empty; drop stale glyph quads so a present before
        // the next scene resubmission draws a clean frame instead of garbage UVs.
        t->pending_instances.clear();
        t->pending_batches.clear();
        t->last_scene.clear();
        t->last_draw_count = 0;
        t->last_clip_batches = 0;
        t->dirty = true;
        rebuilt.push_back(t);
    }
    log_msg(kLogInfo, "D3D12 device recovery completed successfully");
    return true;
}

int32_t D3D12DeviceContext::get_debug_error_count() const {
    if (!info_queue_) return 0;
    const UINT64 count = info_queue_->GetNumStoredMessagesAllowedByRetrievalFilter();
    int32_t errs = 0;
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T len = 0;
        if (FAILED(info_queue_->GetMessage(i, nullptr, &len)) || len == 0) continue;
        std::vector<uint8_t> buf(len);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (SUCCEEDED(info_queue_->GetMessage(i, msg, &len))) {
            if (msg->Severity == D3D12_MESSAGE_SEVERITY_ERROR || msg->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) {
                errs++;
            }
        }
    }
    return errs;
}

#ifdef WDE_BACKEND_TESTING
bool D3D12DeviceContext::test_texture_has_gpu_resources(uint32_t tex_id) const {
    auto it = textures_.find(tex_id);
    return it != textures_.end() && it->second.gpu_tex != nullptr;
}

bool D3D12DeviceContext::test_texture_cpu_copy_matches(uint32_t tex_id, const uint8_t* expected, size_t len) const {
    auto it = textures_.find(tex_id);
    if (it == textures_.end() || it->second.cpu_copy.size() != len) return false;
    return len == 0 || std::memcmp(it->second.cpu_copy.data(), expected, len) == 0;
}
#endif

GpuSyncResult D3D12DeviceContext::shutdown() {
    composition_batch_depth_ = 0;
    composition_dirty_ = false;
    composition_pending_presents_ = 0;
    const GpuSyncResult drain = drain_gpu();
    if (drain == GpuSyncResult::kSyncFailed) {
        abandon_context_gpu_resources();
        return GpuSyncResult::kSyncFailed;
    }
    if (drain == GpuSyncResult::kDeviceLost) {
        log_msg(kLogWarn, "shutdown: device removal confirmed; releasing old-device resources");
    }
    for (auto& kv : textures_) {
        kv.second.gpu_tex.Reset();
        kv.second.upload_buf.Reset();
    }
    atlas_upload_.Reset();
    atlas_tex_.Reset();
    srv_heap_.Reset();
    pso_.Reset();
    root_sig_.Reset();
    dcomp_device_.Reset();
    if (fence_event_ != nullptr) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
    fence_.Reset();
    cmd_queue_.Reset();
    info_queue_.Reset();
    device_.Reset();
    dxgi_factory_.Reset();
    gpu_sync_unresolved_ = false;
    return drain;
}

}  // namespace wde
