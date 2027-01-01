#include "manager_panel.h"
#include "widget_docs.h"
#include "../abi/renderer_api.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>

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

size_t utf8_step(const std::string& s, size_t i) {
    if (i >= s.size()) return 0;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t len = 1;
    if ((c & 0xE0u) == 0xC0u) len = 2;
    else if ((c & 0xF0u) == 0xE0u) len = 3;
    else if ((c & 0xF8u) == 0xF0u) len = 4;
    if (i + len > s.size()) len = 1;
    return len;
}

std::string fit_text(const std::string& s, size_t max_chars) {
    if (max_chars == 0) return {};
    size_t count = 0;
    size_t i = 0;
    while (i < s.size()) {
        size_t len = utf8_step(s, i);
        if (len == 0) break;
        if (count + 1 > max_chars) break;
        ++count;
        i += len;
    }
    if (i >= s.size()) return s;
    if (max_chars <= 3) return std::string("...").substr(0, max_chars);
    size_t prefix = 0;
    size_t j = 0;
    while (j < s.size() && prefix < max_chars - 3) {
        size_t len = utf8_step(s, j);
        if (len == 0) break;
        j += len;
        ++prefix;
    }
    return s.substr(0, j) + "...";
}

size_t utf8_count(const std::string& s) {
    size_t count = 0;
    size_t i = 0;
    while (i < s.size()) {
        size_t len = utf8_step(s, i);
        if (len == 0) break;
        ++count;
        i += len;
    }
    return count;
}

std::vector<std::string> wrap_text(const std::string& text, size_t max_cols,
                                   const std::string& first_prefix,
                                   const std::string& cont_prefix) {
    std::vector<std::string> out;
    if (text.empty()) {
        out.push_back(first_prefix);
        return out;
    }
    size_t pos = 0;
    bool first = true;
    while (pos < text.size()) {
        const std::string& prefix = first ? first_prefix : cont_prefix;
        size_t cols = utf8_count(prefix);
        size_t end = pos;
        while (end < text.size()) {
            const size_t len = utf8_step(text, end);
            if (len == 0) break;
            if (cols >= max_cols) break;
            end += len;
            ++cols;
        }
        if (end < text.size() && end > pos) {
            const size_t sp = text.rfind(' ', end - 1);
            if (sp != std::string::npos && sp > pos) {
                end = sp;
            }
        }
        std::string chunk = text.substr(pos, end - pos);
        while (!chunk.empty() && chunk.back() == ' ') chunk.pop_back();
        size_t next = end;
        while (next < text.size() && text[next] == ' ') ++next;
        if (chunk.empty()) {
            const size_t len = utf8_step(text, pos);
            if (len == 0) break;
            chunk = text.substr(pos, len);
            next = pos + len;
        }
        out.push_back(prefix + chunk);
        pos = next;
        first = false;
    }
    return out;
}

std::vector<DocLine> build_display_lines(const DocSection& section) {
    std::vector<DocLine> out;
    for (size_t i = 0; i < section.lines.size(); ++i) {
        const DocLine& line = section.lines[i];
        const bool prev_code = (i > 0 && section.lines[i - 1].kind == DocLineKind::Code);
        const bool next_code = (i + 1 < section.lines.size() && section.lines[i + 1].kind == DocLineKind::Code);
        if (line.kind == DocLineKind::Code) {
            if (!prev_code) out.push_back(DocLine{ DocLineKind::Paragraph, "" });
            for (const std::string& chunk : wrap_text(line.text, 60, "  ", "  ")) {
                out.push_back(DocLine{ DocLineKind::Code, chunk });
            }
            if (!next_code) out.push_back(DocLine{ DocLineKind::Paragraph, "" });
        } else if (line.kind == DocLineKind::Bullet) {
            for (const std::string& chunk : wrap_text(line.text, 64, "• ", "  ")) {
                out.push_back(DocLine{ DocLineKind::Bullet, chunk });
            }
        } else {
            for (const std::string& chunk : wrap_text(line.text, 66, "", "")) {
                out.push_back(DocLine{ DocLineKind::Paragraph, chunk });
            }
            out.push_back(DocLine{ DocLineKind::Paragraph, "" });
        }
    }
    return out;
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
        const uint64_t aligned64 = (static_cast<uint64_t>(slen) + 3ull) & ~3ull;
        if (aligned64 > (std::numeric_limits<size_t>::max)() - b.size()) throw std::bad_alloc();
        const size_t aligned = static_cast<size_t>(aligned64);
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
    ManagerPanelModel& model,
    std::vector<uint8_t>& out_scene_bytes,
    int32_t& out_logical_h) {
    if (!host || !panel_win) return false;

    const int32_t panel_w = kManagerPanelWidth;
    const int32_t row_h = kManagerRowHeight;
    const int32_t body_y = kManagerHeaderHeight + kManagerFilterBarHeight;
    const bool issues_view = (model.filter == kManagerFilterIssues);
    const bool docs_view = (model.filter == kManagerFilterDocs);
    const int32_t raw_issue_count = wde_plugins_issue_count(host);
    const int32_t visible_issues = issues_view
        ? std::clamp(raw_issue_count, 0, kManagerMaxVisibleIssues)
        : 0;
    const int32_t entry_count = static_cast<int32_t>(entries.size());
    const int32_t max_list_scroll = std::max<int32_t>(0, entry_count - kManagerMaxVisibleRows);
    model.list_scroll = std::clamp(model.list_scroll, 0, max_list_scroll);
    const int32_t visible_entries = std::min<int32_t>(entry_count, kManagerMaxVisibleRows);
    const int32_t vis_rows = issues_view
        ? std::max<int32_t>(1, visible_issues)
        : std::max<int32_t>(1, visible_entries);
    const int32_t body_h = docs_view ? kManagerDocsBodyHeight : vis_rows * row_h;
    const int32_t panel_h = body_y + body_h + kManagerFooterHeight;
    out_logical_h = panel_h;

    out_scene_bytes.clear();
    out_scene_bytes.resize(12, 0);
    out_scene_bytes[0] = 'W'; out_scene_bytes[1] = 'D'; out_scene_bytes[2] = 'E'; out_scene_bytes[3] = '2';
    write_u32_at(out_scene_bytes, 4, 2u);

    wde_window_clear_hit_zones(panel_win);
    // Title bar drag handle (leaving space for close button on right).
    wde_window_add_hit_zone(panel_win, 1, 0, 0, panel_w - 48, kManagerHeaderHeight, WDE_ZONE_DRAG);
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
    std::string summary = std::to_string(model.total_widgets) + " widgets  •  " +
                          std::to_string(model.plugin_count) + " plugins";
    if (model.issue_count > 0) {
        summary += "  •  " + std::to_string(model.issue_count) +
                   (model.issue_count == 1 ? " issue" : " issues");
    }
    summary += "  •  ABI v8";
    em.text(286.0f, 19.0f, 10.0f, model.issue_count > 0 ? 0.95f : 0.58f,
            model.issue_count > 0 ? 0.72f : 0.72f, model.issue_count > 0 ? 0.40f : 0.86f,
            0.88f, fit_text(summary, 48));

    // Close button ('x').
    em.round_rect(static_cast<float>(panel_w - 42), 12.0f, 28.0f, 26.0f, 7.0f,
                  0.16f, 0.22f, 0.30f, 0.85f, 1.0f, 0.45f, 0.55f, 0.68f, 0.35f);
    em.text(static_cast<float>(panel_w - 32), 16.0f, 12.0f, 0.90f, 0.94f, 0.98f, 0.95f, "x");

    // Header divider.
    em.round_rect(16.0f, static_cast<float>(kManagerHeaderHeight - 4), static_cast<float>(panel_w - 32), 1.0f, 0.5f,
                  0.36f, 0.52f, 0.68f, 0.30f);

    // Filter tabs: All / Plugins / Built-in / Issues / Docs.
    struct TabDef { int32_t zone; int32_t filter; float x; float w; std::string label; };
    const TabDef tabs[5] = {
        { ManagerZone::kFilterAll,     kManagerFilterAll,     14.0f, 92.0f,
          "All (" + std::to_string(model.total_widgets) + ")" },
        { ManagerZone::kFilterPlugins, kManagerFilterPlugins, 111.0f, 104.0f,
          "Plugins (" + std::to_string(model.plugin_count) + ")" },
        { ManagerZone::kFilterBuiltin, kManagerFilterBuiltin, 220.0f, 104.0f,
          "Built-in (" + std::to_string(model.builtin_count) + ")" },
        { ManagerZone::kFilterIssues,  kManagerFilterIssues,  329.0f, 104.0f,
          "Issues (" + std::to_string(model.issue_count) + ")" },
        { ManagerZone::kFilterDocs,    kManagerFilterDocs,    438.0f, 128.0f,
          "Docs" }
    };
    for (const auto& tab : tabs) {
        const bool active = (model.filter == tab.filter);
        const float ty = static_cast<float>(kManagerHeaderHeight) + 6.0f;
        wde_window_add_hit_zone(panel_win, tab.zone, static_cast<int32_t>(tab.x),
                                static_cast<int32_t>(ty), static_cast<int32_t>(tab.w), 24, WDE_ZONE_BUTTON);
        if (active) {
            em.round_rect(tab.x, ty, tab.w, 24.0f, 7.0f, 0.16f, 0.46f, 0.58f, 0.95f,
                          1.0f, 0.44f, 0.78f, 0.94f, 0.55f);
        } else if (tab.filter == kManagerFilterIssues && model.issue_count > 0) {
            em.round_rect(tab.x, ty, tab.w, 24.0f, 7.0f, 0.34f, 0.20f, 0.12f, 0.88f,
                          1.0f, 0.72f, 0.44f, 0.24f, 0.40f);
        } else if (tab.filter == kManagerFilterDocs) {
            em.round_rect(tab.x, ty, tab.w, 24.0f, 7.0f, 0.13f, 0.20f, 0.34f, 0.88f,
                          1.0f, 0.42f, 0.60f, 0.88f, 0.36f);
        } else {
            em.round_rect(tab.x, ty, tab.w, 24.0f, 7.0f, 0.10f, 0.15f, 0.22f, 0.85f,
                          1.0f, 0.28f, 0.38f, 0.52f, 0.30f);
        }
        em.text(tab.x + 10.0f, ty + 7.0f, 10.0f, active ? 0.97f : 0.80f,
                active ? 0.99f : 0.88f, active ? 1.0f : 0.94f, active ? 0.98f : 0.86f, tab.label);
    }
    // Filter bar divider.
    em.round_rect(16.0f, static_cast<float>(body_y - 4), static_cast<float>(panel_w - 32), 1.0f, 0.5f,
                  0.36f, 0.52f, 0.68f, 0.24f);

    auto call_utf8 = [&](auto&& fn, int32_t index) -> std::string {
        uint8_t buf[256] = {};
        uint32_t len = 0;
        if (fn(host, index, buf, static_cast<uint32_t>(sizeof(buf)), &len) != WDE_OK) return {};
        const uint32_t n = std::min<uint32_t>(len, static_cast<uint32_t>(sizeof(buf) - 1));
        return std::string(reinterpret_cast<const char*>(buf), n);
    };

    if (docs_view) {
        const auto& all_sections = widget_docs_sections();
        const std::vector<int> docs_matches = widget_docs_search(model.docs_query);
        int32_t docs_sel = model.docs_section;
        if (docs_matches.empty()) {
            docs_sel = -1;
            model.docs_scroll = 0;
        } else {
            const bool still_matches = docs_sel >= 0 &&
                docs_sel < static_cast<int32_t>(all_sections.size()) &&
                std::find(docs_matches.begin(), docs_matches.end(), docs_sel) != docs_matches.end();
            if (!still_matches) docs_sel = docs_matches.front();
        }
        model.docs_section = docs_sel;

        std::vector<DocLine> docs_display;
        if (docs_sel >= 0 && docs_sel < static_cast<int32_t>(all_sections.size())) {
            docs_display = build_display_lines(all_sections[static_cast<size_t>(docs_sel)]);
        }
        const int32_t docs_total_lines = static_cast<int32_t>(docs_display.size());
        const int32_t docs_max_scroll = std::max<int32_t>(0, docs_total_lines - kManagerDocsPageLines);
        model.docs_scroll = std::clamp(model.docs_scroll, 0, docs_max_scroll);

        const int32_t side_x = 14;
        const int32_t side_w = 154;
        const int32_t content_x = 176;
        const int32_t content_w = 390;
        const int32_t main_y = body_y + 46;
        const int32_t main_h = kManagerDocsBodyHeight - 46 - 44;
        const int32_t main_bottom = main_y + main_h;

        // Search bar.
        const float sy = static_cast<float>(body_y + 6);
        const bool has_query = !model.docs_query.empty();
        em.round_rect(14.0f, sy, static_cast<float>(panel_w - 28), 30.0f, 8.0f,
                      has_query ? 0.10f : 0.07f, has_query ? 0.16f : 0.10f, has_query ? 0.26f : 0.16f, 0.92f,
                      1.0f, has_query ? 0.42f : 0.28f, has_query ? 0.66f : 0.38f, has_query ? 0.88f : 0.52f, 0.48f);
        std::string search_display;
        if (!has_query) {
            search_display = "Search docs: manifest, elements, script, zones, packaging...";
            em.text(26.0f, sy + 8.0f, 10.0f, 0.52f, 0.62f, 0.74f, 0.82f, fit_text(search_display, 66));
        } else {
            search_display = fit_text(model.docs_query, 62) + "|";
            em.text(26.0f, sy + 8.0f, 10.0f, 0.92f, 0.96f, 1.0f, 0.98f, fit_text(search_display, 66));
        }
        wde_window_add_hit_zone(panel_win, ManagerZone::kDocsSearchField, 14,
                                static_cast<int32_t>(sy), panel_w - 28, 30, WDE_ZONE_BUTTON);
        if (has_query) {
            wde_window_add_hit_zone(panel_win, ManagerZone::kDocsSearchClear,
                                    panel_w - 44, static_cast<int32_t>(sy) + 4, 32, 22, WDE_ZONE_BUTTON);
            em.round_rect(static_cast<float>(panel_w - 44), sy + 4.0f, 32.0f, 22.0f, 6.0f,
                          0.30f, 0.16f, 0.18f, 0.90f, 1.0f, 0.68f, 0.34f, 0.30f, 0.42f);
            em.text(static_cast<float>(panel_w - 36), sy + 9.0f, 8.5f, 0.96f, 0.88f, 0.88f, 0.95f, "CLR");
        }

        // Section sidebar.
        em.round_rect(static_cast<float>(side_x), static_cast<float>(main_y),
                      static_cast<float>(side_w), static_cast<float>(main_h), 10.0f,
                      0.07f, 0.10f, 0.16f, 0.82f, 1.0f, 0.28f, 0.38f, 0.52f, 0.28f);
        em.text(static_cast<float>(side_x + 10), static_cast<float>(main_y + 9), 8.5f,
                0.62f, 0.76f, 0.88f, 0.90f,
                "SECTIONS (" + std::to_string(docs_matches.size()) + ")");
        const int32_t docs_list_y = main_y + 28;
        const int32_t docs_visible_rows = std::min<int32_t>(
            static_cast<int32_t>(docs_matches.size()), kManagerMaxVisibleDocRows);
        for (int32_t r = 0; r < docs_visible_rows; ++r) {
            const int32_t sec_idx = docs_matches[static_cast<size_t>(r)];
            if (sec_idx < 0 || sec_idx >= static_cast<int32_t>(all_sections.size())) continue;
            const float ry = static_cast<float>(docs_list_y + r * 28);
            const bool active = (sec_idx == docs_sel);
            wde_window_add_hit_zone(panel_win, ManagerZone::kDocsSectionBase + r * ManagerZone::kDocsSectionStride,
                                    side_x + 6, static_cast<int32_t>(ry), side_w - 12, 25, WDE_ZONE_BUTTON);
            if (active) {
                em.round_rect(static_cast<float>(side_x + 6), ry, static_cast<float>(side_w - 12), 25.0f, 6.0f,
                              0.16f, 0.42f, 0.56f, 0.94f, 1.0f, 0.42f, 0.76f, 0.92f, 0.50f);
            } else {
                em.round_rect(static_cast<float>(side_x + 6), ry, static_cast<float>(side_w - 12), 25.0f, 6.0f,
                              0.11f, 0.15f, 0.22f, 0.68f);
            }
            em.text(static_cast<float>(side_x + 14), ry + 7.0f, 9.3f,
                    active ? 0.97f : 0.80f, active ? 0.99f : 0.87f, active ? 1.0f : 0.94f,
                    active ? 0.98f : 0.86f,
                    fit_text(all_sections[static_cast<size_t>(sec_idx)].title, 20));
        }
        if (docs_matches.empty()) {
            em.text(static_cast<float>(side_x + 12), static_cast<float>(docs_list_y + 10), 9.0f,
                    0.76f, 0.62f, 0.62f, 0.88f, fit_text("No matching sections", 22));
        } else if (static_cast<int32_t>(docs_matches.size()) > kManagerMaxVisibleDocRows) {
            const int32_t extra = static_cast<int32_t>(docs_matches.size()) - kManagerMaxVisibleDocRows;
            em.text(static_cast<float>(side_x + 12),
                    static_cast<float>(docs_list_y + docs_visible_rows * 28 + 6), 8.5f,
                    0.72f, 0.66f, 0.56f, 0.88f,
                    fit_text("+" + std::to_string(extra) + " more - narrow search", 23));
        }

        // Content panel.
        em.round_rect(static_cast<float>(content_x), static_cast<float>(main_y),
                      static_cast<float>(content_w), static_cast<float>(main_h), 10.0f,
                      0.075f, 0.105f, 0.165f, 0.86f, 1.0f, 0.28f, 0.38f, 0.52f, 0.28f);
        if (docs_sel < 0 || docs_sel >= static_cast<int32_t>(all_sections.size())) {
            em.text(static_cast<float>(content_x + 16), static_cast<float>(main_y + 20), 14.0f,
                    0.94f, 0.90f, 0.84f, 0.96f, "No matching documentation");
            em.text(static_cast<float>(content_x + 16), static_cast<float>(main_y + 46), 9.5f,
                    0.72f, 0.78f, 0.86f, 0.90f,
                    fit_text("Nothing matches \"" + model.docs_query + "\".", 56));
            em.text(static_cast<float>(content_x + 16), static_cast<float>(main_y + 64), 9.5f,
                    0.68f, 0.76f, 0.84f, 0.88f,
                    fit_text("Try fewer or shorter keywords, or clear the search.", 56));
        } else {
            const DocSection& sec = all_sections[static_cast<size_t>(docs_sel)];
            em.text(static_cast<float>(content_x + 14), static_cast<float>(main_y + 12), 14.0f,
                    0.94f, 0.97f, 1.0f, 0.98f, fit_text(sec.title, 40));
            const std::vector<std::string> summary_lines = wrap_text(sec.summary, 62, "", "");
            for (size_t s = 0; s < summary_lines.size() && s < 2u; ++s) {
                em.text(static_cast<float>(content_x + 14),
                        static_cast<float>(main_y + 34) + static_cast<float>(s) * 12.0f, 9.0f,
                        0.64f, 0.78f, 0.88f, 0.92f, fit_text(summary_lines[s], 64));
            }
            em.round_rect(static_cast<float>(content_x + 14), static_cast<float>(main_y + 64),
                          static_cast<float>(content_w - 28), 1.0f, 0.5f,
                          0.36f, 0.52f, 0.68f, 0.24f);

            const float lines_y = static_cast<float>(main_y + 76);
            for (int32_t line_i = 0; line_i < kManagerDocsPageLines; ++line_i) {
                const int32_t idx = model.docs_scroll + line_i;
                if (idx < 0 || idx >= docs_total_lines) break;
                const DocLine& dl = docs_display[static_cast<size_t>(idx)];
                if (dl.text.empty()) continue;
                const float ly = lines_y + static_cast<float>(line_i) * 14.0f;
                if (dl.kind == DocLineKind::Code) {
                    em.text(static_cast<float>(content_x + 20), ly, 8.7f,
                            0.72f, 0.92f, 0.86f, 0.96f, fit_text(dl.text, 62));
                } else if (dl.kind == DocLineKind::Bullet) {
                    em.text(static_cast<float>(content_x + 14), ly, 9.2f,
                            0.84f, 0.91f, 0.98f, 0.95f, fit_text(dl.text, 66));
                } else {
                    em.text(static_cast<float>(content_x + 14), ly, 9.2f,
                            0.88f, 0.91f, 0.95f, 0.94f, fit_text(dl.text, 66));
                }
            }
            if (docs_total_lines > kManagerDocsPageLines) {
                const float track_x = static_cast<float>(content_x + content_w - 8);
                const float track_y = static_cast<float>(main_y + 74);
                const float track_h = static_cast<float>(main_h - 88);
                em.round_rect(track_x, track_y, 3.0f, track_h, 1.5f, 0.20f, 0.28f, 0.36f, 0.55f);
                const float thumb_h = std::max(20.0f, track_h *
                    static_cast<float>(kManagerDocsPageLines) / static_cast<float>(docs_total_lines));
                const float thumb_t = (docs_max_scroll > 0)
                    ? static_cast<float>(model.docs_scroll) / static_cast<float>(docs_max_scroll)
                    : 0.0f;
                const float thumb_y = track_y + (track_h - thumb_h) * std::clamp(thumb_t, 0.0f, 1.0f);
                em.round_rect(track_x, thumb_y, 3.0f, thumb_h, 1.5f, 0.44f, 0.72f, 0.88f, 0.85f);
            }
        }

        // Prev / Next page controls.
        const float nav_y = static_cast<float>(main_bottom + 6);
        const bool can_prev = docs_sel >= 0 && model.docs_scroll > 0;
        const bool can_next = docs_sel >= 0 && model.docs_scroll < docs_max_scroll;
        auto nav_btn = [&](int32_t zid, float bx, float bw, const char* label, bool enabled) {
            wde_window_add_hit_zone(panel_win, zid, static_cast<int32_t>(bx),
                                    static_cast<int32_t>(nav_y), static_cast<int32_t>(bw), 28, WDE_ZONE_BUTTON);
            em.round_rect(bx, nav_y, bw, 28.0f, 7.0f,
                          enabled ? 0.16f : 0.10f, enabled ? 0.34f : 0.14f,
                          enabled ? 0.44f : 0.20f, 0.90f,
                          1.0f, enabled ? 0.40f : 0.24f, enabled ? 0.62f : 0.32f,
                          enabled ? 0.80f : 0.42f, 0.30f);
            em.text(bx + 22.0f, nav_y + 8.0f, 9.5f,
                    enabled ? 0.95f : 0.52f, enabled ? 0.98f : 0.58f, enabled ? 1.0f : 0.64f,
                    enabled ? 0.96f : 0.72f, label);
        };
        nav_btn(ManagerZone::kDocsPrev, static_cast<float>(content_x), 84.0f, "PREV", can_prev);
        nav_btn(ManagerZone::kDocsNext, static_cast<float>(content_x + content_w - 84), 84.0f, "NEXT", can_next);
        std::string page_text;
        if (docs_sel >= 0 && docs_total_lines > 0) {
            const int32_t first = model.docs_scroll + 1;
            const int32_t last = std::min<int32_t>(docs_total_lines, model.docs_scroll + kManagerDocsPageLines);
            page_text = "Lines " + std::to_string(first) + "-" + std::to_string(last) +
                        " of " + std::to_string(docs_total_lines);
        } else {
            page_text = "No results";
        }
        const float page_x = static_cast<float>(content_x) +
                             (static_cast<float>(content_w) - static_cast<float>(page_text.size()) * 5.2f) * 0.5f;
        em.text(page_x, nav_y + 8.0f, 9.0f, 0.64f, 0.78f, 0.88f, 0.90f, page_text);
    } else if (issues_view) {
        if (raw_issue_count <= 0) {
            const float ry = static_cast<float>(body_y);
            em.round_rect(14.0f, ry + 3.0f, static_cast<float>(panel_w - 28), static_cast<float>(row_h - 8), 9.0f,
                          0.09f, 0.15f, 0.17f, 0.78f, 1.0f, 0.24f, 0.42f, 0.44f, 0.34f);
            em.text(42.0f, ry + 15.0f, 10.5f, 0.62f, 0.82f, 0.76f, 0.90f,
                    "No manifest issues - all discovered plugins passed validation.");
        } else {
            for (int32_t i = 0; i < visible_issues; ++i) {
                const float ry = static_cast<float>(body_y + i * row_h);
                const std::string name = call_utf8(
                    [](WidgetHost* h, int32_t idx, uint8_t* b, uint32_t c, uint32_t* l) {
                        return wde_plugin_get_issue_name_utf8(h, idx, b, c, l);
                    }, i);
                const std::string detail = call_utf8(
                    [](WidgetHost* h, int32_t idx, uint8_t* b, uint32_t c, uint32_t* l) {
                        return wde_plugin_get_issue_summary_utf8(h, idx, b, c, l);
                    }, i);
                em.round_rect(14.0f, ry + 3.0f, static_cast<float>(panel_w - 28), static_cast<float>(row_h - 8), 9.0f,
                              0.17f, 0.11f, 0.11f, 0.82f, 1.0f, 0.70f, 0.34f, 0.24f, 0.42f);
                em.round_rect(26.0f, ry + 19.0f, 8.0f, 8.0f, 4.0f, 0.95f, 0.56f, 0.24f, 1.0f);
                em.text(42.0f, ry + 7.0f, 12.0f, 0.96f, 0.86f, 0.78f, 0.96f,
                        fit_text(name.empty() ? "invalid plugin" : name, 34));
                em.text(42.0f, ry + 24.0f, 9.5f, 0.92f, 0.72f, 0.52f, 0.90f,
                        fit_text(detail.empty() ? "manifest validation failed" : detail, 78));

                const int32_t base_z = ManagerZone::kIssueRowBase + i * ManagerZone::kIssueRowStride;
                wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kIssueColOpen, 522,
                                        static_cast<int32_t>(ry) + 11, 44, 22, WDE_ZONE_BUTTON);
                em.round_rect(522.0f, ry + 11.0f, 44.0f, 22.0f, 6.0f, 0.34f, 0.22f, 0.14f, 0.92f,
                              1.0f, 0.72f, 0.46f, 0.28f, 0.40f);
                em.text(533.0f, ry + 15.0f, 9.5f, 0.96f, 0.94f, 0.90f, 0.96f, "OPEN");
            }
        }
    } else {
        for (int32_t view_row = 0; view_row < visible_entries; ++view_row) {
            const int32_t i = model.list_scroll + view_row;
            if (i < 0 || i >= entry_count) break;
            const auto& e = entries[static_cast<size_t>(i)];
            const float ry = static_cast<float>(body_y + view_row * row_h);

            em.round_rect(14.0f, ry + 3.0f, static_cast<float>(panel_w - 28), static_cast<float>(row_h - 8), 9.0f,
                          0.10f, 0.14f, 0.21f, 0.78f, 1.0f, 0.28f, 0.38f, 0.52f, 0.30f);

            // Status dot.
            if (e.enabled) {
                em.round_rect(26.0f, ry + 19.0f, 8.0f, 8.0f, 4.0f, 0.28f, 0.86f, 0.62f, 1.0f);
            } else {
                em.round_rect(26.0f, ry + 19.0f, 8.0f, 8.0f, 4.0f, 0.42f, 0.48f, 0.56f, 0.75f);
            }

            // Name & metadata.
            em.text(42.0f, ry + 7.0f, 12.0f, 0.92f, 0.96f, 1.0f, e.enabled ? 0.96f : 0.55f,
                    fit_text(e.name, 30));
            std::string meta = "BUILT-IN";
            int32_t denied = 0;
            int32_t warnings = 0;
            if (e.is_plugin && e.plugin_index >= 0) {
                denied = wde_plugin_get_denied_count(host, e.plugin_index);
                warnings = wde_plugin_get_warning_count(host, e.plugin_index);
                const int32_t elements = wde_plugin_get_element_count(host, e.plugin_index);
                const std::string version = call_utf8(
                    [](WidgetHost* h, int32_t idx, uint8_t* b, uint32_t c, uint32_t* l) {
                        return wde_plugin_get_version_utf8(h, idx, b, c, l);
                    }, e.plugin_index);
                meta = fit_text(e.id, 14);
                if (!version.empty()) meta += " v" + version;
                meta += " • " + std::to_string(elements) + "el";
                if (denied > 0) meta += " D:" + std::to_string(denied);
                if (warnings > 0) meta += " W:" + std::to_string(warnings);
            }
            const float meta_r = denied > 0 ? 0.95f : (warnings > 0 ? 0.93f : 0.56f);
            const float meta_g = denied > 0 ? 0.70f : (warnings > 0 ? 0.80f : 0.72f);
            const float meta_b = denied > 0 ? 0.36f : (warnings > 0 ? 0.42f : 0.86f);
            em.text(42.0f, ry + 24.0f, 9.5f, meta_r, meta_g, meta_b, 0.88f, fit_text(meta, 38));

            const int32_t flags = e.window ? wde_window_get_mode(e.window) : 0;
            const bool ct = (flags & WDE_WIN_CLICK_THROUGH) != 0;
            const bool top = (flags & WDE_WIN_ALWAYS_ON_TOP) != 0;

            const int32_t base_z = ManagerZone::kRowBase + i * ManagerZone::kRowStride;
            const float btn_y = ry + 11.0f;
            const float txt_y = ry + 15.0f;

            wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColEnable, 260, static_cast<int32_t>(btn_y), 44, 22, WDE_ZONE_BUTTON);
            em.round_rect(260.0f, btn_y, 44.0f, 22.0f, 6.0f,
                          e.enabled ? 0.16f : 0.18f, e.enabled ? 0.52f : 0.22f, e.enabled ? 0.42f : 0.30f, 0.92f);
            em.text(e.enabled ? 271.0f : 269.0f, txt_y, 10.0f, 0.95f, 0.98f, 1.0f, 0.96f, e.enabled ? "ON" : "OFF");

            wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColCT, 310, static_cast<int32_t>(btn_y), 38, 22, WDE_ZONE_BUTTON);
            em.round_rect(310.0f, btn_y, 38.0f, 22.0f, 6.0f,
                          ct ? 0.62f : 0.18f, ct ? 0.44f : 0.24f, ct ? 0.12f : 0.34f, 0.90f);
            em.text(321.0f, txt_y, 10.0f, 0.95f, 0.98f, 1.0f, 0.95f, "CT");

            wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColTop, 354, static_cast<int32_t>(btn_y), 42, 22, WDE_ZONE_BUTTON);
            em.round_rect(354.0f, btn_y, 42.0f, 22.0f, 6.0f,
                          top ? 0.18f : 0.18f, top ? 0.48f : 0.24f, top ? 0.68f : 0.34f, 0.90f);
            em.text(364.0f, txt_y, 10.0f, 0.95f, 0.98f, 1.0f, 0.95f, "TOP");

            wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColOpacity, 402, static_cast<int32_t>(btn_y), 52, 22, WDE_ZONE_BUTTON);
            em.round_rect(402.0f, btn_y, 52.0f, 22.0f, 6.0f, 0.16f, 0.24f, 0.36f, 0.90f);
            em.text(412.0f, txt_y, 10.0f, 0.85f, 0.92f, 0.98f, 0.95f, "ALPHA");

            if (e.is_plugin) {
                wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColCapToggle, 460, static_cast<int32_t>(btn_y), 56, 22, WDE_ZONE_BUTTON);
                em.round_rect(460.0f, btn_y, 56.0f, 22.0f, 6.0f,
                              denied > 0 ? 0.48f : 0.16f, denied > 0 ? 0.30f : 0.38f, denied > 0 ? 0.12f : 0.30f, 0.90f);
                em.text(469.0f, txt_y, 9.5f, 0.95f, 0.98f, 1.0f, 0.95f, denied > 0 ? "GRANT" : "CAPS");

                wde_window_add_hit_zone(panel_win, base_z + ManagerZone::kColOpenFolder, 522, static_cast<int32_t>(btn_y), 44, 22, WDE_ZONE_BUTTON);
                em.round_rect(522.0f, btn_y, 44.0f, 22.0f, 6.0f, 0.14f, 0.26f, 0.40f, 0.90f,
                              1.0f, 0.36f, 0.50f, 0.66f, 0.30f);
                em.text(533.0f, txt_y, 9.5f, 0.86f, 0.94f, 1.0f, 0.95f, "DIR");
            }
        }
        if (entry_count > kManagerMaxVisibleRows) {
            const float track_y = static_cast<float>(body_y + 4);
            const float track_h = static_cast<float>(visible_entries * row_h - 8);
            em.round_rect(static_cast<float>(panel_w - 12), track_y, 4.0f, track_h, 2.0f,
                          0.16f, 0.22f, 0.32f, 0.70f);
            const float thumb_h = std::max<float>(18.0f, track_h * static_cast<float>(visible_entries) / static_cast<float>(entry_count));
            const float thumb_range = std::max<float>(0.0f, track_h - thumb_h);
            const float thumb_y = track_y + (max_list_scroll > 0 ? thumb_range * static_cast<float>(model.list_scroll) / static_cast<float>(max_list_scroll) : 0.0f);
            em.round_rect(static_cast<float>(panel_w - 12), thumb_y, 4.0f, thumb_h, 2.0f,
                          0.52f, 0.72f, 0.96f, 0.92f);
        }
        if (entries.empty()) {
            const float ry = static_cast<float>(body_y);
            em.round_rect(14.0f, ry + 3.0f, static_cast<float>(panel_w - 28), static_cast<float>(row_h - 8), 9.0f,
                          0.10f, 0.14f, 0.21f, 0.70f, 1.0f, 0.28f, 0.38f, 0.52f, 0.24f);
            const char* empty_text = "No widgets registered.";
            if (model.filter == kManagerFilterPlugins) empty_text = "No valid plugins loaded - check the Issues tab or click Reload All.";
            else if (model.filter == kManagerFilterBuiltin) empty_text = "No built-in widgets registered.";
            em.text(42.0f, ry + 15.0f, 10.5f, 0.60f, 0.74f, 0.86f, 0.88f, empty_text);
        }
    }

    // Footer action bar (two rows).
    const float body_end = static_cast<float>(body_y + body_h);
    const float fy1 = body_end + 8.0f;
    const float fy2 = fy1 + 38.0f;
    auto footer_btn = [&](int32_t zid, float bx, float by, float bw, const std::string& label, float r, float g, float bl) {
        wde_window_add_hit_zone(panel_win, zid, static_cast<int32_t>(bx), static_cast<int32_t>(by), static_cast<int32_t>(bw), 30, WDE_ZONE_BUTTON);
        em.round_rect(bx, by, bw, 30.0f, 8.0f, r, g, bl, 0.90f, 1.0f, 0.50f, 0.65f, 0.80f, 0.30f);
        em.text(bx + 10.0f, by + 8.0f, 10.0f, 0.95f, 0.98f, 1.0f, 0.96f, label);
    };

    const bool auto_on = (wde_sys_get_autostart() != 0);
    footer_btn(ManagerZone::kOpenPluginsDir, 14.0f,  fy1, 128.0f, "Open Folder",  0.14f, 0.30f, 0.40f);
    footer_btn(ManagerZone::kReloadPlugins,  148.0f, fy1, 112.0f, "Reload All",   0.14f, 0.34f, 0.46f);
    footer_btn(ManagerZone::kResetPositions, 266.0f, fy1, 108.0f, "Reset Pos",    0.16f, 0.26f, 0.38f);
    footer_btn(ManagerZone::kResetCT,        380.0f, fy1, 108.0f, "Reset CT",     0.20f, 0.28f, 0.40f);
    footer_btn(ManagerZone::kQuit,           494.0f, fy1, 72.0f,  "Quit",         0.48f, 0.16f, 0.20f);
    footer_btn(ManagerZone::kAutostart,      14.0f,  fy2, 148.0f, auto_on ? "Autostart: ON" : "Autostart: OFF",
               auto_on ? 0.16f : 0.20f, auto_on ? 0.48f : 0.24f, auto_on ? 0.38f : 0.32f);

    std::string status_text = std::to_string(model.plugin_count) +
                              (model.plugin_count == 1 ? " plugin loaded" : " plugins loaded");
    if (model.issue_count > 0) {
        status_text += " • " + std::to_string(model.issue_count) +
                       (model.issue_count == 1 ? " invalid manifest - see Issues"
                                               : " invalid manifests - see Issues");
    } else {
        status_text += " • no manifest issues";
    }
    em.text(174.0f, fy2 + 9.0f, 10.0f,
            model.issue_count > 0 ? 0.95f : 0.62f,
            model.issue_count > 0 ? 0.74f : 0.80f,
            model.issue_count > 0 ? 0.42f : 0.74f, 0.88f, fit_text(status_text, 62));

    write_u32_at(out_scene_bytes, 8, em.count);
    return true;
}

}  // namespace wde
