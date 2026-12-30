#include "manager_panel.h"
#include "../abi/renderer_api.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace wde {
namespace {

void write_u32_at(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void push_u32(std::vector<uint8_t>& buf, uint32_t v) {
    size_t off = buf.size();
    buf.resize(off + 4);
    write_u32_at(buf, off, v);
}

void push_f32(std::vector<uint8_t>& buf, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    push_u32(buf, bits);
}

struct SceneEmitter {
    std::vector<uint8_t>& b;
    uint32_t count = 0;

    void clear(float r, float g, float bl, float a) {
        push_u32(b, WDE_CMD_CLEAR);
        push_f32(b, r); push_f32(b, g); push_f32(b, bl); push_f32(b, a);
        count++;
    }
    void grad_rect(float x, float y, float w, float h, float rad,
                   float r0, float g0, float b0, float a0,
                   float r1, float g1, float b1, float a1) {
        push_u32(b, WDE_CMD_GRADIENT_RECT);
        push_f32(b, x); push_f32(b, y); push_f32(b, w); push_f32(b, h); push_f32(b, rad);
        push_f32(b, r0); push_f32(b, g0); push_f32(b, b0); push_f32(b, a0);
        push_f32(b, r1); push_f32(b, g1); push_f32(b, b1); push_f32(b, a1);
        count++;
    }
    void round_rect(float x, float y, float w, float h, float rad,
                    float r, float g, float bl, float a,
                    float bw = 0.0f, float br = 0.0f, float bg = 0.0f, float bb = 0.0f, float ba = 0.0f) {
        push_u32(b, WDE_CMD_ROUND_RECT);
        push_f32(b, x); push_f32(b, y); push_f32(b, w); push_f32(b, h); push_f32(b, rad);
        push_f32(b, r); push_f32(b, g); push_f32(b, bl); push_f32(b, a);
        push_f32(b, bw); push_f32(b, br); push_f32(b, bg); push_f32(b, bb); push_f32(b, ba);
        count++;
    }
    void ring(float cx, float cy, float rad, float thick, float start_deg, float sweep_deg,
              float r, float g, float bl, float a) {
        push_u32(b, WDE_CMD_CIRCLE_RING);
        push_f32(b, cx); push_f32(b, cy); push_f32(b, rad); push_f32(b, thick);
        push_f32(b, start_deg); push_f32(b, sweep_deg);
        push_f32(b, r); push_f32(b, g); push_f32(b, bl); push_f32(b, a);
        count++;
    }
    void text(float x, float y, float fsize, float r, float g, float bl, float a, const std::string& s) {
        push_u32(b, WDE_CMD_TEXT_UTF8);
        push_f32(b, x); push_f32(b, y); push_f32(b, fsize);
        push_f32(b, r); push_f32(b, g); push_f32(b, bl); push_f32(b, a);
        const uint32_t slen = static_cast<uint32_t>(s.size());
        push_u32(b, slen);
        const uint32_t aligned = (slen + 3u) & ~3u;
        const size_t off = b.size();
        b.resize(off + aligned, 0);
        if (slen > 0) std::memcpy(b.data() + off, s.data(), slen);
        count++;
    }
};

}  // namespace

bool build_manager_panel_scene(
    WidgetHost* host,
    const std::vector<ManagedWidgetEntry>& entries,
    WidgetWindow* panel_win,
    std::vector<uint8_t>& out_scene_bytes,
    int32_t& out_logical_h) {
    if (!host || !panel_win) return false;

    const int32_t panel_w = 540;
    const int32_t row_h = 44;
    const int32_t header_h = 50;
    const int32_t footer_h = 54;
    const int32_t vis_rows = std::max<int32_t>(1, static_cast<int32_t>(entries.size()));
    const int32_t panel_h = header_h + vis_rows * row_h + footer_h;
    out_logical_h = panel_h;

    out_scene_bytes.clear();
    out_scene_bytes.resize(12, 0);
    out_scene_bytes[0] = 'W'; out_scene_bytes[1] = 'D'; out_scene_bytes[2] = 'E'; out_scene_bytes[3] = '2';
    write_u32_at(out_scene_bytes, 4, 2u);

    wde_window_clear_hit_zones(panel_win);
    // Title bar drag handle (leaving space for close button on right).
    wde_window_add_hit_zone(panel_win, 1, 0, 0, panel_w - 48, header_h, WDE_ZONE_DRAG);
    // Close button zone.
    wde_window_add_hit_zone(panel_win, ManagerZone::kClose, panel_w - 42, 12, 28, 26, WDE_ZONE_BUTTON);

    SceneEmitter em{ out_scene_bytes, 0 };
    em.clear(0.0f, 0.0f, 0.0f, 0.0f);

    // Outer glass shell.
    em.grad_rect(4.0f, 4.0f, static_cast<float>(panel_w - 8), static_cast<float>(panel_h - 8), 16.0f,
                 0.065f, 0.095f, 0.145f, 0.94f,
                 0.038f, 0.056f, 0.092f, 0.96f);
    em.round_rect(4.0f, 4.0f, static_cast<float>(panel_w - 8), static_cast<float>(panel_h - 8), 16.0f,
                  0.0f, 0.0f, 0.0f, 0.0f,
                  1.25f, 0.36f, 0.66f, 0.86f, 0.50f);

    // Header.
    em.ring(26.0f, 26.0f, 8.0f, 2.5f, 0.0f, 290.0f, 0.24f, 0.80f, 0.92f, 0.95f);
    em.text(44.0f, 16.0f, 14.0f, 0.94f, 0.97f, 1.0f, 0.98f, "HIRAETH WIDGET MANAGER");
    em.text(280.0f, 19.0f, 10.0f, 0.58f, 0.72f, 0.86f, 0.85f,
            std::to_string(entries.size()) + " widgets  •  ABI v7");

    // Close button ('X').
    em.round_rect(static_cast<float>(panel_w - 42), 12.0f, 28.0f, 26.0f, 7.0f,
                  0.16f, 0.22f, 0.30f, 0.85f, 1.0f, 0.45f, 0.55f, 0.68f, 0.35f);
    em.text(static_cast<float>(panel_w - 32), 16.0f, 12.0f, 0.90f, 0.94f, 0.98f, 0.95f, "x");

    // Header divider.
    em.round_rect(16.0f, static_cast<float>(header_h - 4), static_cast<float>(panel_w - 32), 1.0f, 0.5f,
                  0.36f, 0.52f, 0.68f, 0.30f);

    // Widget rows.
    for (int32_t i = 0; i < static_cast<int32_t>(entries.size()); ++i) {
        const auto& e = entries[static_cast<size_t>(i)];
        const float ry = static_cast<float>(header_h + i * row_h);

        em.round_rect(14.0f, ry + 3.0f, static_cast<float>(panel_w - 28), static_cast<float>(row_h - 8), 9.0f,
                      0.10f, 0.14f, 0.21f, 0.78f, 1.0f, 0.28f, 0.38f, 0.52f, 0.30f);

        // Status dot.
        if (e.enabled) {
            em.round_rect(26.0f, ry + 16.0f, 8.0f, 8.0f, 4.0f, 0.28f, 0.86f, 0.62f, 1.0f);
        } else {
            em.round_rect(26.0f, ry + 16.0f, 8.0f, 8.0f, 4.0f, 0.42f, 0.48f, 0.56f, 0.75f);
        }

        // Name & badge.
        em.text(42.0f, ry + 8.0f, 12.0f, 0.92f, 0.96f, 1.0f, e.enabled ? 0.96f : 0.55f, e.name);
        std::string meta = e.is_plugin ? "PLUGIN" : "BUILT-IN";
        int32_t denied = 0;
        if (e.is_plugin && e.plugin_index >= 0) {
            denied = wde_plugin_get_denied_count(host, e.plugin_index);
            if (denied > 0) meta += "  •  DENIED:" + std::to_string(denied);
        }
        em.text(42.0f, ry + 24.0f, 9.5f, denied > 0 ? 0.95f : 0.56f, denied > 0 ? 0.70f : 0.72f, denied > 0 ? 0.36f : 0.86f, 0.88f, meta);

        const int32_t flags = e.window ? wde_window_get_mode(e.window) : 0;
        const bool ct = (flags & WDE_WIN_CLICK_THROUGH) != 0;
        const bool top = (flags & WDE_WIN_ALWAYS_ON_TOP) != 0;

        // Interactive pills per row: ON/OFF, CT, TOP, ALPHA, optional CAP grant toggle.
        const int32_t base_z = ManagerZone::kRowBase + i * ManagerZone::kRowStride;

        wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColEnable, 260, static_cast<int32_t>(ry) + 9, 44, 22, WDE_ZONE_BUTTON);
        em.round_rect(260.0f, ry + 9.0f, 44.0f, 22.0f, 6.0f,
                      e.enabled ? 0.16f : 0.18f, e.enabled ? 0.52f : 0.22f, e.enabled ? 0.42f : 0.30f, 0.92f);
        em.text(e.enabled ? 271.0f : 269.0f, ry + 13.0f, 10.0f, 0.95f, 0.98f, 1.0f, 0.96f, e.enabled ? "ON" : "OFF");

        wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColCT, 310, static_cast<int32_t>(ry) + 9, 38, 22, WDE_ZONE_BUTTON);
        em.round_rect(310.0f, ry + 9.0f, 38.0f, 22.0f, 6.0f,
                      ct ? 0.62f : 0.18f, ct ? 0.44f : 0.24f, ct ? 0.12f : 0.34f, 0.90f);
        em.text(321.0f, ry + 13.0f, 10.0f, 0.95f, 0.98f, 1.0f, 0.95f, "CT");

        wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColTop, 354, static_cast<int32_t>(ry) + 9, 42, 22, WDE_ZONE_BUTTON);
        em.round_rect(354.0f, ry + 9.0f, 42.0f, 22.0f, 6.0f,
                      top ? 0.18f : 0.18f, top ? 0.48f : 0.24f, top ? 0.68f : 0.34f, 0.90f);
        em.text(364.0f, ry + 13.0f, 10.0f, 0.95f, 0.98f, 1.0f, 0.95f, "TOP");

        wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColOpacity, 402, static_cast<int32_t>(ry) + 9, 52, 22, WDE_ZONE_BUTTON);
        em.round_rect(402.0f, ry + 9.0f, 52.0f, 22.0f, 6.0f, 0.16f, 0.24f, 0.36f, 0.90f);
        em.text(412.0f, ry + 13.0f, 10.0f, 0.85f, 0.92f, 0.98f, 0.95f, "ALPHA");

        if (e.is_plugin) {
            wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColCapToggle, 460, static_cast<int32_t>(ry) + 9, 56, 22, WDE_ZONE_BUTTON);
            em.round_rect(460.0f, ry + 9.0f, 56.0f, 22.0f, 6.0f,
                          denied > 0 ? 0.48f : 0.16f, denied > 0 ? 0.30f : 0.38f, denied > 0 ? 0.12f : 0.30f, 0.90f);
            em.text(469.0f, ry + 13.0f, 9.5f, 0.95f, 0.98f, 1.0f, 0.95f, denied > 0 ? "GRANT" : "CAPS");
        }
    }

    // Footer action bar.
    const float fy = static_cast<float>(header_h + vis_rows * row_h + 8);
    auto footer_btn = [&](int32_t zid, float bx, float bw, const std::string& label, float r, float g, float bl) {
        wde_window_add_hit_zone(panel_win, zid, static_cast<int32_t>(bx), static_cast<int32_t>(fy), static_cast<int32_t>(bw), 30, WDE_ZONE_BUTTON);
        em.round_rect(bx, fy, bw, 30.0f, 8.0f, r, g, bl, 0.90f, 1.0f, 0.50f, 0.65f, 0.80f, 0.30f);
        em.text(bx + 10.0f, fy + 8.0f, 10.0f, 0.95f, 0.98f, 1.0f, 0.96f, label);
    };

    const bool auto_on = (wde_sys_get_autostart() != 0);
    footer_btn(ManagerZone::kReloadPlugins,  14.0f,  98.0f,  "Reload All",    0.14f, 0.34f, 0.46f);
    footer_btn(ManagerZone::kResetPositions, 118.0f, 96.0f,  "Reset Pos",     0.16f, 0.26f, 0.38f);
    footer_btn(ManagerZone::kResetCT,        220.0f, 108.0f, "Reset CT",      0.20f, 0.28f, 0.40f);
    footer_btn(ManagerZone::kAutostart,      334.0f, 112.0f, auto_on ? "Autostart: ON" : "Autostart: OFF",
               auto_on ? 0.16f : 0.20f, auto_on ? 0.48f : 0.24f, auto_on ? 0.38f : 0.32f);
    footer_btn(ManagerZone::kQuit,           452.0f, 74.0f,  "Quit",          0.48f, 0.16f, 0.20f);

    write_u32_at(out_scene_bytes, 8, em.count);
    return true;
}

}  // namespace wde
