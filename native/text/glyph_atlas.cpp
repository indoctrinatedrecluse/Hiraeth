#include "glyph_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace wde {
namespace {

std::wstring utf8_to_wide(const char* s, uint32_t len) {
    if (s == nullptr || len == 0u) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), out.data(), n);
    return out;
}

class AtlasTextRenderer final : public IDWriteTextRenderer {
public:
    using Callback = void (*)(void* ctx, FLOAT baseline_x, FLOAT baseline_y, const DWRITE_GLYPH_RUN* run);

    AtlasTextRenderer(Callback cb, void* ctx) : cb_(cb), ctx_(ctx) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWritePixelSnapping) || riid == __uuidof(IDWriteTextRenderer)) {
            *ppv = this;
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* is_disabled) override {
        *is_disabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
        *transform = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixels_per_dip) override {
        *pixels_per_dip = 1.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void*,
        FLOAT baseline_x,
        FLOAT baseline_y,
        DWRITE_MEASURING_MODE,
        const DWRITE_GLYPH_RUN* glyph_run,
        const DWRITE_GLYPH_RUN_DESCRIPTION*,
        IUnknown*) override {
        if (cb_ != nullptr && glyph_run != nullptr) {
            cb_(ctx_, baseline_x, baseline_y, glyph_run);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }

private:
    Callback cb_;
    void* ctx_;
};

}  // namespace

GlyphAtlas::GlyphAtlas() = default;
GlyphAtlas::~GlyphAtlas() = default;

bool GlyphAtlas::initialize(std::string& err_out) {
    HRESULT hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(factory_.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        err_out = "DWriteCreateFactory failed";
        return false;
    }
    pixels_.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize, 0u);
    cache_.clear();
    format_cache_.clear();
    shelf_x_ = 1;
    shelf_y_ = 1;
    shelf_h_ = 0;
    dirty_ = true;
    dirty_min_row_ = 0;
    dirty_max_row_ = kAtlasSize - 1;
    needs_reset_ = false;
    return true;
}

void GlyphAtlas::reset_cache() {
    std::fill(pixels_.begin(), pixels_.end(), static_cast<uint8_t>(0));
    cache_.clear();
    shelf_x_ = 1;
    shelf_y_ = 1;
    shelf_h_ = 0;
    dirty_ = true;
    dirty_min_row_ = 0;
    dirty_max_row_ = kAtlasSize - 1;
    needs_reset_ = false;
}

bool GlyphAtlas::pack_rect(uint32_t w, uint32_t h, uint32_t& out_x, uint32_t& out_y) {
    const uint32_t pad = 1u;
    if (w == 0u || h == 0u) {
        out_x = 0;
        out_y = 0;
        return true;
    }
    // A single glyph larger than the atlas can never be packed.
    if (w + pad * 2u >= kAtlasSize || h + pad * 2u >= kAtlasSize) {
        return false;
    }
    if (shelf_x_ + w + pad >= kAtlasSize) {
        shelf_x_ = 1u;
        shelf_y_ += shelf_h_ + pad;
        shelf_h_ = 0u;
    }
    if (shelf_y_ + h + pad >= kAtlasSize) {
        return false;
    }
    out_x = shelf_x_;
    out_y = shelf_y_;
    shelf_x_ += w + pad;
    shelf_h_ = std::max(shelf_h_, h);
    return true;
}

IDWriteTextFormat* GlyphAtlas::get_or_create_format(float font_size_px) {
    const int key = static_cast<int>(std::lround(font_size_px * 10.0f));
    auto it = format_cache_.find(key);
    if (it != format_cache_.end()) {
        return it->second.Get();
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    HRESULT hr = factory_->CreateTextFormat(
        L"Segoe UI",
        nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        font_size_px,
        L"en-us",
        format.GetAddressOf());
    if (FAILED(hr) || !format) return nullptr;
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextFormat* raw = format.Get();
    format_cache_.emplace(key, std::move(format));
    return raw;
}

const AtlasEntry* GlyphAtlas::get_or_rasterize(IDWriteFontFace* face, uint16_t glyph_index, float font_size_px) {
    if (face == nullptr) return nullptr;
    if (needs_reset_) return nullptr;
    constexpr size_t kMaxCachedGlyphs = 16384;
    if (cache_.size() >= kMaxCachedGlyphs) {
        needs_reset_ = true;
        return nullptr;
    }
    const uint16_t size_tenths = static_cast<uint16_t>(std::clamp(std::lround(font_size_px * 10.0f), 10L, 65000L));
    const GlyphKey key{ reinterpret_cast<uintptr_t>(face), glyph_index, size_tenths };
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        return &it->second.entry;
    }

    DWRITE_GLYPH_RUN run{};
    run.fontFace = face;
    run.fontEmSize = font_size_px;
    run.glyphCount = 1;
    FLOAT advance = 0.0f;
    DWRITE_GLYPH_OFFSET offset{ 0.0f, 0.0f };
    run.glyphIndices = &glyph_index;
    run.glyphAdvances = &advance;
    run.glyphOffsets = &offset;
    run.isSideways = FALSE;
    run.bidiLevel = 0;

    Microsoft::WRL::ComPtr<IDWriteGlyphRunAnalysis> analysis;
    HRESULT hr = factory_->CreateGlyphRunAnalysis(
        &run,
        1.0f,
        nullptr,
        DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
        DWRITE_MEASURING_MODE_NATURAL,
        0.0f,
        0.0f,
        analysis.GetAddressOf());
    if (FAILED(hr) || !analysis) {
        return nullptr;
    }

    RECT bounds{};
    hr = analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds);
    if (FAILED(hr)) {
        return nullptr;
    }

    const int32_t bw = bounds.right - bounds.left;
    const int32_t bh = bounds.bottom - bounds.top;

    AtlasEntry entry{};
    entry.offset_x = bounds.left;
    entry.offset_y = bounds.top;

    if (bw > 0 && bh > 0) {
        const uint32_t w = static_cast<uint32_t>(bw);
        const uint32_t h = static_cast<uint32_t>(bh);
        uint32_t px = 0;
        uint32_t py = 0;
        if (!pack_rect(w, h, px, py)) {
            // Defer the full atlas reset until the next scene so quads already
            // emitted earlier in this scene keep valid atlas coordinates.
            needs_reset_ = true;
            return nullptr;
        }
        std::vector<uint8_t> rgb(static_cast<size_t>(w) * h * 3u);
        hr = analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds, rgb.data(), static_cast<UINT32>(rgb.size()));
        if (FAILED(hr)) {
            return nullptr;
        }
        for (uint32_t row = 0; row < h; ++row) {
            uint8_t* dst = pixels_.data() + static_cast<size_t>(py + row) * kAtlasSize + px;
            const uint8_t* src = rgb.data() + static_cast<size_t>(row) * w * 3u;
            for (uint32_t col = 0; col < w; ++col) {
                // Average RGB subpixel coverage into clean grayscale alpha (zero color fringes).
                const uint32_t r = src[col * 3u + 0u];
                const uint32_t g = src[col * 3u + 1u];
                const uint32_t b = src[col * 3u + 2u];
                dst[col] = static_cast<uint8_t>((r + g + b) / 3u);
            }
        }
        entry.x = px;
        entry.y = py;
        entry.w = w;
        entry.h = h;
        dirty_ = true;
        dirty_min_row_ = std::min(dirty_min_row_, py);
        dirty_max_row_ = std::max(dirty_max_row_, std::min(kAtlasSize - 1u, py + h - 1u));
    }

    CachedGlyph cached{};
    cached.entry = entry;
    cached.face = face;
    auto [ins, ok] = cache_.emplace(key, std::move(cached));
    return &ins->second.entry;
}

void GlyphAtlas::layout_text(
    const char* utf8,
    uint32_t utf8_len,
    float origin_x,
    float origin_y,
    float font_size_px,
    std::vector<GlyphQuad>& out_quads) {
    if (!factory_ || utf8 == nullptr || utf8_len == 0u || font_size_px <= 1.0f) return;

    const std::wstring wtext = utf8_to_wide(utf8, utf8_len);
    if (wtext.empty()) return;

    IDWriteTextFormat* format = get_or_create_format(font_size_px);
    if (format == nullptr) return;

    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    HRESULT hr = factory_->CreateTextLayout(wtext.c_str(), static_cast<UINT32>(wtext.size()), format, 4096.0f, 512.0f, layout.GetAddressOf());
    if (FAILED(hr) || !layout) return;

    struct DrawCtx {
        GlyphAtlas* atlas;
        float ox;
        float oy;
        std::vector<GlyphQuad>* quads;
    } ctx{ this, origin_x, origin_y, &out_quads };

    auto cb = [](void* raw_ctx, FLOAT baseline_x, FLOAT baseline_y, const DWRITE_GLYPH_RUN* run) {
        auto* c = reinterpret_cast<DrawCtx*>(raw_ctx);
        float pen_x = c->ox + baseline_x;
        const float pen_y = c->oy + baseline_y;
        const float inv = 1.0f / static_cast<float>(kAtlasSize);

        for (UINT32 i = 0; i < run->glyphCount; ++i) {
            const float adv = run->glyphAdvances ? run->glyphAdvances[i] : 0.0f;
            const float off_x = run->glyphOffsets ? run->glyphOffsets[i].advanceOffset : 0.0f;
            const float off_y = run->glyphOffsets ? run->glyphOffsets[i].ascenderOffset : 0.0f;
            const AtlasEntry* e = c->atlas->get_or_rasterize(run->fontFace, run->glyphIndices[i], run->fontEmSize);
            if (e != nullptr && e->w > 0u && e->h > 0u) {
                GlyphQuad q{};
                q.x0 = std::floor(pen_x + off_x) + static_cast<float>(e->offset_x);
                q.y0 = std::floor(pen_y - off_y) + static_cast<float>(e->offset_y);
                q.x1 = q.x0 + static_cast<float>(e->w);
                q.y1 = q.y0 + static_cast<float>(e->h);
                q.u0 = static_cast<float>(e->x) * inv;
                q.v0 = static_cast<float>(e->y) * inv;
                q.u1 = static_cast<float>(e->x + e->w) * inv;
                q.v1 = static_cast<float>(e->y + e->h) * inv;
                c->quads->push_back(q);
            }
            pen_x += adv;
        }
    };

    AtlasTextRenderer renderer(cb, &ctx);
    layout->Draw(nullptr, &renderer, 0.0f, 0.0f);
}

}  // namespace wde
