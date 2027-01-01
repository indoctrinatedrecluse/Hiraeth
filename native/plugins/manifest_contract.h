#pragma once

#include <stdint.h>
#include <string>
#include <vector>

namespace wde {

// Shared widget.toml v1 contract limits. Used by the runtime, the standalone
// validator CLI, packaging/install tooling, and tests.
constexpr uint32_t kManifestSchemaVersion = 1u;
constexpr uint32_t kMaxElementsPerPlugin = 64u;
constexpr uint32_t kMaxTextLen = 256u;
constexpr uint32_t kMinRefreshMs = 100u;
constexpr uint32_t kMaxRefreshMs = 86400000u;
constexpr int32_t kMinWindowWidth = 64;
constexpr int32_t kMaxWindowWidth = 1600;
constexpr int32_t kMinWindowHeight = 48;
constexpr int32_t kMaxWindowHeight = 1200;
constexpr size_t kMaxManifestBytes = 1024u * 1024u;
constexpr size_t kMaxDiagnostics = 64u;
constexpr size_t kMaxScriptBytes = 64u * 1024u;
constexpr uint32_t kMaxZonesPerPlugin = 16u;
constexpr int32_t kPluginZoneIdBase = 5000;

// Fixed v1 distribution conventions: each widget is a directory plugins/<id>/
// containing a manifest named exactly widget.toml; optional behavior scripts
// use the .hscript extension; packaged bundles use .hwidget.
constexpr const char* kWidgetManifestFileName = "widget.toml";
constexpr const char* kWidgetScriptExtension = ".hscript";
constexpr const char* kWidgetPackageExtension = ".hwidget";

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

inline constexpr uint32_t kKnownPluginCaps =
    kCapClock | kCapSystemMetrics | kCapFilesystemRead | kCapNetwork | kCapMedia | kCapProcess | kCapBattery;

enum class ElementKind : uint32_t {
    RoundRect = 0,
    GradRect  = 1,
    Text      = 2,
    Bar       = 3,
    Line      = 4,
    Ring      = 5
};

struct PluginElement {
    std::string id;  // optional script target identifier, unique within manifest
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
    bool ignored = false;  // unknown element type: warned and excluded from renderable elements
};

struct PluginZone {
    std::string id;
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

struct ManifestDiagnostic {
    enum class Severity { Warning, Error };
    Severity severity = Severity::Warning;
    int line = 0;
    std::string section;
    std::string key;
    std::string message;
};

struct ManifestValidationResult {
    bool ok = true;
    uint32_t dropped_errors = 0;
    uint32_t dropped_warnings = 0;
    std::vector<ManifestDiagnostic> diagnostics;

    void add(ManifestDiagnostic::Severity severity, int line, std::string section, std::string key, std::string message);
    bool has_errors() const;
    uint32_t error_count() const;
    uint32_t warning_count() const;
};

struct PluginManifest {
    std::string id;
    std::string name;
    std::string version = "0.1.0";
    uint32_t schema_version = kManifestSchemaVersion;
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
    uint64_t last_write_time = 0;
    uint64_t last_script_write_time = 0;
    uint64_t last_render_ms = 0;  // runtime throttle state for [render].refresh_ms
    uint32_t warning_count = 0;
    std::vector<ManifestDiagnostic> diagnostics;
    std::vector<PluginElement> elements;
    std::vector<PluginZone> zones;
    std::string script_file;  // optional basename ending in .hscript inside dir_path
};

bool is_valid_plugin_id(const std::string& id);
bool is_valid_plugin_version(const std::string& version);
bool is_valid_ui_id(const std::string& id);
bool is_valid_script_filename(const std::string& filename);
uint32_t parse_capability_name(const std::string& name);
const char* capability_bit_name(uint32_t bit);

// Parses and validates a widget.toml v1 document. Always fills out_manifest with
// defaults/clamped values, and fills diagnostics with every error/warning found.
bool validate_manifest_text(const std::string& text, PluginManifest& out_manifest, ManifestValidationResult& diagnostics);
bool validate_manifest_file_utf8(const std::string& path, PluginManifest& out_manifest, ManifestValidationResult& diagnostics);

std::string format_manifest_diagnostics(const ManifestValidationResult& diagnostics, const std::string& path_prefix = std::string());
std::string first_manifest_error(const ManifestValidationResult& diagnostics);

}  // namespace wde
