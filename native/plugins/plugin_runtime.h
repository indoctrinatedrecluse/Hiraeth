#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace wde {

// Capability bitmask enforced at runtime for declarative plugins.
enum PluginCap : uint32_t {
    kCapNone           = 0,
    kCapClock          = 1u << 0,
    kCapSystemMetrics  = 1u << 1,
    kCapFilesystemRead = 1u << 2,
    kCapNetwork        = 1u << 3,
    kCapMedia          = 1u << 4,
    kCapProcess        = 1u << 5,
    kCapBattery        = 1u << 6
};

enum class ElementKind : uint32_t {
    RoundRect = 0,
    GradRect  = 1,
    Text      = 2,
    Bar       = 3,
    Line      = 4,
    Ring      = 5
};

struct PluginElement {
    ElementKind kind = ElementKind::RoundRect;
    float x = 0, y = 0, w = 0, h = 0, radius = 0;
    float x1 = 0, y1 = 0, thickness = 1.0f;
    float start_deg = 0.0f, sweep_deg = 360.0f;
    float r = 1, g = 1, b = 1, a = 1;
    float r1 = 0, g1 = 0, b1 = 0, a1 = 0;
    float border_w = 0;
    float font_size = 13.0f;
    float opacity = 1.0f;
    bool has_clip = false;
    float clip_x = 0, clip_y = 0, clip_w = 0, clip_h = 0;
    std::string text;      // template for Text element
    std::string value_key; // e.g. "cpu", "ram" for Bar/Ring element
};

struct PluginManifest {
    std::string id;
    std::string name;
    std::string version = "0.1.0";
    uint32_t schema_version = 1;
    std::string dir_path;
    std::string manifest_path;

    int32_t x = 40;
    int32_t y = 40;
    int32_t width = 260;
    int32_t height = 96;
    bool transparent = true;
    bool click_through = false;
    bool always_on_top = false;
    bool resizable = true;
    std::string frame_style = "glass";  // glass | minimal | pill | glow | none
    int32_t backdrop_mode = 0;          // 0=none, 1=acrylic, 2=mica
    uint32_t refresh_ms = 1000;

    uint32_t required_caps = kCapNone;
    uint32_t optional_caps = kCapNone;
    uint32_t granted_caps  = kCapNone;

    bool enabled = true;
    uint32_t denied_attempts = 0;
    FILETIME last_write_time{};
    std::vector<PluginElement> elements;
};

struct PluginSceneData {
    int32_t year = 2026, month = 1, day = 1;
    int32_t hour = 0, minute = 0, second = 0;
    int32_t cpu_pct = 0, ram_pct = 0, ram_used_mb = 0, ram_total_mb = 0;
    int32_t battery_pct = 100, battery_charging = 1, has_battery = 0;
    int32_t net_down_kbps = 0, net_up_kbps = 0;
    bool dark_mode = true;
    int32_t frame_w = 0, frame_h = 0;  // live window logical size (0 = use manifest width/height)
};

class PluginManager {
public:
    static constexpr uint32_t kMaxElementsPerPlugin = 64;
    static constexpr uint32_t kMaxTextLen = 256;
    static constexpr uint32_t kMinRefreshMs = 100;

    // Scans dir_utf8/*/widget.toml and loads/validates manifests with default grants
    // (safe read-only capabilities clock + system.metrics granted by default;
    //  network/filesystem.read/media/process require explicit user grant).
    int32_t scan_directory(const std::string& dir_utf8, std::string& err_out);

    int32_t count() const { return static_cast<int32_t>(plugins_.size()); }
    PluginManifest* get(int32_t index);
    const PluginManifest* get(int32_t index) const;

    bool set_enabled(int32_t index, bool enabled);
    bool set_capability_grant(int32_t index, uint32_t cap_bit, bool granted);

    // Evaluates template tokens under enforced capabilities and writes packed 'WDE1' bytes.
    bool build_scene_bytes(int32_t index, const PluginSceneData& data, std::vector<uint8_t>& out_bytes);

    // Returns number of plugin manifests whose file timestamp changed and were reloaded.
    int32_t check_hot_reload();

    // Helper exposed for tests & manifest diagnostics.
    std::string format_info(int32_t index) const;
    static uint32_t parse_cap_name(const std::string& name);

private:
    bool load_manifest_file(const std::string& path, PluginManifest& out, uint32_t preserve_grants, bool has_preserve);
    std::string resolve_template(PluginManifest& plugin, const std::string& tmpl, const PluginSceneData& data);
    int32_t resolve_metric_percent(PluginManifest& plugin, const std::string& key, const PluginSceneData& data);

    std::string last_scan_dir_;
    std::vector<PluginManifest> plugins_;
};

}  // namespace wde
