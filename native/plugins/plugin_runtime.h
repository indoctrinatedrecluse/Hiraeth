#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <stdint.h>
#include <memory>
#include <string>
#include <vector>

#include "behavior_script.h"
#include "manifest_contract.h"

namespace wde {

struct PluginSceneData {
    int32_t year = 2026, month = 1, day = 1;
    int32_t hour = 0, minute = 0, second = 0;
    int32_t cpu_pct = 0, ram_pct = 0, ram_used_mb = 0, ram_total_mb = 0;
    int32_t battery_pct = 100, battery_charging = 1, has_battery = 0;
    int32_t net_down_kbps = 0, net_up_kbps = 0;
    bool dark_mode = true;
    int32_t frame_w = 0, frame_h = 0;  // live window logical size (0 = use manifest width/height)
};

// One widget.toml that failed validation during a directory scan or hot reload.
struct PluginIssue {
    std::string dir_name;
    std::string dir_path;
    std::string manifest_path;
    std::string summary;
    uint32_t error_count = 0;
    uint32_t warning_count = 0;
    std::vector<ManifestDiagnostic> diagnostics;
};

class PluginManager {
public:
    static constexpr uint32_t kMaxElementsPerPlugin = wde::kMaxElementsPerPlugin;
    static constexpr uint32_t kMaxTextLen = wde::kMaxTextLen;
    static constexpr uint32_t kMinRefreshMs = wde::kMinRefreshMs;

    // Scans dir_utf8/*/widget.toml and loads/validates manifests with default grants
    // (safe read-only capabilities clock + system.metrics + battery auto-granted;
    //  network/filesystem.read/media/process require explicit user grant).
    int32_t scan_directory(const std::string& dir_utf8, std::string& err_out);

    int32_t count() const { return static_cast<int32_t>(plugins_.size()); }
    PluginManifest* get(int32_t index);
    const PluginManifest* get(int32_t index) const;

    int32_t issue_count() const { return static_cast<int32_t>(issues_.size()); }
    const PluginIssue* issue(int32_t index) const;

    bool set_enabled(int32_t index, bool enabled);
    bool set_capability_grant(int32_t index, uint32_t cap_bit, bool granted);
    bool set_capability_mask(int32_t index, uint32_t mask);

    // Evaluates template tokens under enforced capabilities, runs the optional
    // behavior script's on_tick handler, applies element overrides and writes
    // packed 'WDE2' bytes.
    bool build_scene_bytes(int32_t index, const PluginSceneData& data, std::vector<uint8_t>& out_bytes);

    // Invokes the optional behavior script's on_click handler for a named zone.
    bool run_click(int32_t index, const std::string& zone_id, float x, float y, const PluginSceneData& data);

    // Returns number of plugin manifests whose file timestamp changed and were reloaded.
    int32_t check_hot_reload();

    // Helper exposed for tests & manifest diagnostics.
    std::string format_info(int32_t index) const;
    static uint32_t parse_cap_name(const std::string& name);

private:
    struct BehaviorState {
        BehaviorProgram program;
        BehaviorContext context;
        bool active = false;
        std::string last_error;
    };

    bool load_manifest_file(const std::string& path, PluginManifest& out, uint32_t preserve_grants, bool has_preserve, ManifestValidationResult* diag_out = nullptr);
    void record_issue(const std::string& dir_path, const std::string& manifest_path, const ManifestValidationResult& diag);
    void clear_issue_for_manifest(const std::string& manifest_path);
    std::string resolve_template(PluginManifest& plugin, const std::string& tmpl, const PluginSceneData& data);
    int32_t resolve_metric_percent(PluginManifest& plugin, const std::string& key, const PluginSceneData& data);

    BehaviorState* behavior_for(int32_t index);
    const BehaviorState* behavior_for(int32_t index) const;
    void rebuild_behavior_states();
    void init_behavior_state(size_t idx);
    std::unique_ptr<BehaviorState> build_behavior_state(PluginManifest& pm);
    static PluginIssue make_issue(const std::string& dir_path, const std::string& manifest_path, const ManifestValidationResult& diag);
    static void upsert_issue(std::vector<PluginIssue>& issues, PluginIssue issue);

    std::string last_scan_dir_;
    std::vector<PluginManifest> plugins_;
    std::vector<PluginIssue> issues_;
    std::vector<std::unique_ptr<BehaviorState>> behavior_;
};

}  // namespace wde
