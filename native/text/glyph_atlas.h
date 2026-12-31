#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace wde {

struct GlyphQuad {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
};

struct AtlasEntry {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    int32_t offset_x = 0;
    int32_t offset_y = 0;
};

// Pure-D3D12 DirectWrite grayscale alpha glyph atlas.
// Uses IDWriteGlyphRunAnalysis::CreateAlphaTexture(CLEARTYPE_3x1) averaged to
// grayscale coverage for smooth anti-aliasing with zero ClearType fringes on
// transparent premultiplied surfaces.
class GlyphAtlas {
public:
    static constexpr uint32_t kAtlasSize = 1024;

    GlyphAtlas();
    ~GlyphAtlas();

    bool initialize(std::string& err_out);
    void reset_cache();

    // Shapes UTF-8 text at (origin_x, origin_y) in physical pixels and emits
    // textured glyph quads referencing this atlas.
    void layout_text(
        const char* utf8,
        uint32_t utf8_len,
        float origin_x,
        float origin_y,
        float font_size_px,
        std::vector<GlyphQuad>& out_quads);

    bool is_dirty() const { return dirty_; }
    bool needs_reset() const { return needs_reset_; }
    uint32_t dirty_min_row() const { return dirty_min_row_; }
    uint32_t dirty_max_row() const { return dirty_max_row_; }
    void clear_dirty() {
        dirty_ = false;
        dirty_min_row_ = kAtlasSize;
        dirty_max_row_ = 0;
    }
    // Marks only the rows actually uploaded as clean so a failed Present retries them.
    void clear_dirty_range(uint32_t start_row, uint32_t row_count) {
        const uint32_t end_row = std::min(kAtlasSize, start_row + row_count);
        if (start_row <= dirty_min_row_ && end_row > dirty_max_row_) {
            clear_dirty();
            return;
        }
        if (start_row <= dirty_min_row_) {
            dirty_min_row_ = end_row;
            return;
        }
        if (end_row > dirty_max_row_) {
            dirty_max_row_ = (start_row > 0u) ? (start_row - 1u) : 0u;
        }
    }
    const uint8_t* pixels() const { return pixels_.data(); }
    uint32_t size() const { return kAtlasSize; }
    uint32_t cached_glyph_count() const { return static_cast<uint32_t>(cache_.size()); }

private:
    struct GlyphKey {
        uintptr_t font_face = 0;
        uint16_t glyph_index = 0;
        uint16_t size_tenths = 0;
        bool operator==(const GlyphKey& o) const {
            return font_face == o.font_face && glyph_index == o.glyph_index && size_tenths == o.size_tenths;
        }
    };
    struct GlyphKeyHash {
        size_t operator()(const GlyphKey& k) const noexcept {
            size_t h = static_cast<size_t>(k.font_face);
            h ^= (static_cast<size_t>(k.glyph_index) << 16) ^ static_cast<size_t>(k.size_tenths);
            h *= 1099511628211ull;
            return h;
        }
    };

    // Keeps the IDWriteFontFace alive with each cached glyph so pointer-keyed
    // entries cannot dangle or collide with a recycled address.
    struct CachedGlyph {
        AtlasEntry entry{};
        Microsoft::WRL::ComPtr<IDWriteFontFace> face;
    };

    const AtlasEntry* get_or_rasterize(
        IDWriteFontFace* face,
        uint16_t glyph_index,
        float font_size_px);

    bool pack_rect(uint32_t w, uint32_t h, uint32_t& out_x, uint32_t& out_y);
    IDWriteTextFormat* get_or_create_format(float font_size_px);

    Microsoft::WRL::ComPtr<IDWriteFactory> factory_;
    std::vector<uint8_t> pixels_;
    std::unordered_map<GlyphKey, CachedGlyph, GlyphKeyHash> cache_;
    std::unordered_map<int, Microsoft::WRL::ComPtr<IDWriteTextFormat>> format_cache_;
    uint32_t shelf_x_ = 1;
    uint32_t shelf_y_ = 1;
    uint32_t shelf_h_ = 0;
    uint32_t dirty_min_row_ = kAtlasSize;
    uint32_t dirty_max_row_ = 0;
    bool dirty_ = false;
    bool needs_reset_ = false;
};

}  // namespace wde
