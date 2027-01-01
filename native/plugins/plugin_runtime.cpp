#include "plugin_runtime.h"
#include "../abi/renderer_api.h"
#include "../providers/sys_metrics.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace wde {
namespace {

constexpr uint32_t kSafeDefaultCaps = kCapClock | kCapSystemMetrics | kCapBattery;

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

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

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool get_file_write_time(const std::string& path_utf8, uint64_t& out) {
    std::wstring wp = utf8_to_wide(path_utf8);
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(wp.c_str(), GetFileExInfoStandard, &data)) return false;
    out = (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
          static_cast<uint64_t>(data.ftLastWriteTime.dwLowDateTime);
    return true;
}

bool file_exists_utf8(const std::string& path_utf8) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(utf8_to_wide(path_utf8).c_str(), GetFileExInfoStandard, &data)) return false;
    return (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::string dir_name_from_path(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return (slash != std::string::npos) ? path.substr(slash + 1) : path;
}

std::string pad2(int32_t v) {
    char b[16]{};
    std::snprintf(b, sizeof(b), "%02d", v);
    return b;
}

void note_denied(PluginManifest& plugin) {
    constexpr uint32_t kMaxDeniedCount = 999999u;
    if (plugin.denied_attempts < kMaxDeniedCount) plugin.denied_attempts++;
}

std::filesystem::path fs_path_from_utf8(const std::string& s) {
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return std::filesystem::path(u8);
}

bool read_script_file(const std::string& path_utf8, std::string& out) {
    out.clear();
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(utf8_to_wide(path_utf8).c_str(), GetFileExInfoStandard, &attr)) return false;
    if ((attr.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) return false;
    return sys_read_file_all_utf8(path_utf8, out, kMaxScriptBytes);
}

BehaviorData to_behavior_data(const PluginSceneData& d) {
    BehaviorData b;
    b.year = d.year; b.month = d.month; b.day = d.day;
    b.hour = d.hour; b.minute = d.minute; b.second = d.second;
    b.cpu_pct = d.cpu_pct; b.ram_pct = d.ram_pct;
    b.ram_used_mb = d.ram_used_mb; b.ram_total_mb = d.ram_total_mb;
    b.battery_pct = d.battery_pct; b.battery_charging = d.battery_charging; b.has_battery = d.has_battery;
    b.net_down_kbps = d.net_down_kbps; b.net_up_kbps = d.net_up_kbps;
    b.dark_mode = d.dark_mode;
    b.frame_w = d.frame_w; b.frame_h = d.frame_h;
    return b;
}

}  // namespace

uint32_t PluginManager::parse_cap_name(const std::string& name) {
    return parse_capability_name(name);
}

bool PluginManager::load_manifest_file(const std::string& path, PluginManifest& out, uint32_t preserve_grants, bool has_preserve, ManifestValidationResult* diag_out) {
    PluginManifest m{};
    ManifestValidationResult diag;
    const bool ok = validate_manifest_file_utf8(path, m, diag);
    if (diag_out) *diag_out = diag;
    if (!ok) return false;

    uint64_t ft = 0;
    if (get_file_write_time(path, ft)) m.last_write_time = ft;
    m.manifest_path = path;
    if (m.dir_path.empty()) {
        const size_t slash = path.find_last_of("\\/");
        m.dir_path = (slash != std::string::npos) ? path.substr(0, slash) : ".";
    }
    if (!m.script_file.empty()) {
        uint64_t sft = 0;
        const std::string script_path = m.dir_path + "\\" + m.script_file;
        if (get_file_write_time(script_path, sft)) m.last_script_write_time = sft;
    }
    if (has_preserve) {
        m.granted_caps = preserve_grants & (m.required_caps | m.optional_caps) & kKnownPluginCaps;
    } else {
        // Default safe grant policy: only explicitly requested safe read-only caps are auto-granted.
        m.granted_caps = (m.required_caps | m.optional_caps) & kSafeDefaultCaps;
    }

    out = std::move(m);
    return true;
}

PluginIssue PluginManager::make_issue(const std::string& dir_path, const std::string& manifest_path, const ManifestValidationResult& diag) {
    PluginIssue issue;
    issue.dir_path = dir_path;
    issue.manifest_path = manifest_path;
    issue.dir_name = dir_name_from_path(dir_path);
    issue.summary = first_manifest_error(diag);
    issue.error_count = diag.error_count();
    issue.warning_count = diag.warning_count();
    if (!diag.ok && issue.error_count == 0) issue.error_count = 1;
    issue.diagnostics = diag.diagnostics;
    return issue;
}

void PluginManager::upsert_issue(std::vector<PluginIssue>& issues, PluginIssue issue) {
    for (auto& existing : issues) {
        if (existing.manifest_path == issue.manifest_path) {
            existing = std::move(issue);
            return;
        }
    }
    if (issues.size() < kMaxDiagnostics) issues.push_back(std::move(issue));
}

void PluginManager::record_issue(const std::string& dir_path, const std::string& manifest_path, const ManifestValidationResult& diag) {
    upsert_issue(issues_, make_issue(dir_path, manifest_path, diag));
}

void PluginManager::clear_issue_for_manifest(const std::string& manifest_path) {
    issues_.erase(std::remove_if(issues_.begin(), issues_.end(), [&](const PluginIssue& i) {
        return i.manifest_path == manifest_path;
    }), issues_.end());
}

int32_t PluginManager::scan_directory(const std::string& dir_utf8, std::string& err_out) {
    const std::wstring wdir = utf8_to_wide(dir_utf8);
    if (wdir.empty()) {
        err_out = "Plugin directory path is empty or invalid UTF-8";
        return 0;
    }
    const DWORD dir_attrs = GetFileAttributesW(wdir.c_str());
    if (dir_attrs == INVALID_FILE_ATTRIBUTES || (dir_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (dir_attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        err_out = "Plugin directory not found: " + dir_utf8;
        return 0;
    }

    try {
        std::wstring pattern = wdir + L"\\*";
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) {
            err_out = "Plugin directory not found: " + dir_utf8;
            return 0;
        }
        struct FindCloser {
            HANDLE handle;
            ~FindCloser() { if (handle != INVALID_HANDLE_VALUE) FindClose(handle); }
        } closer{h};

        std::vector<std::string> sub_dirs;
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            // Skip symlinks/junctions so plugin discovery cannot escape PluginsDir.
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
            std::wstring dname(fd.cFileName);
            if (dname == L"." || dname == L"..") continue;
            sub_dirs.push_back(dir_utf8 + "\\" + wide_to_utf8(dname));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        closer.handle = INVALID_HANDLE_VALUE;
        std::sort(sub_dirs.begin(), sub_dirs.end());

        // Build all results into locals first; member state is only replaced once the
        // entire scan (including behavior compilation) succeeds.
        std::vector<PluginManifest> loaded_plugins;
        std::vector<PluginIssue> loaded_issues;

        for (const auto& sub_dir : sub_dirs) {
            const std::string manifest_path = sub_dir + "\\" + kWidgetManifestFileName;
            if (!file_exists_utf8(manifest_path)) continue;

            ManifestValidationResult diag;
            PluginManifest pm{};
            if (load_manifest_file(manifest_path, pm, 0, false, &diag)) {
                bool duplicate = false;
                std::string first_dir;
                for (const auto& existing : loaded_plugins) {
                    if (existing.id == pm.id) {
                        duplicate = true;
                        first_dir = existing.dir_path;
                        break;
                    }
                }
                if (duplicate) {
                    ManifestValidationResult dup_diag;
                    dup_diag.add(ManifestDiagnostic::Severity::Error, 0, "widget", "id",
                                 "duplicate widget id '" + pm.id + "' (already loaded from '" +
                                 dir_name_from_path(first_dir) + "')");
                    upsert_issue(loaded_issues, make_issue(sub_dir, manifest_path, dup_diag));
                    continue;
                }
                for (const auto& old : plugins_) {
                    if (old.id == pm.id) {
                        pm.enabled = old.enabled;
                        pm.granted_caps = old.granted_caps & (pm.required_caps | pm.optional_caps) & kKnownPluginCaps;
                        pm.denied_attempts = old.denied_attempts;
                        break;
                    }
                }
                loaded_plugins.push_back(std::move(pm));
            } else {
                upsert_issue(loaded_issues, make_issue(sub_dir, manifest_path, diag));
            }
        }
        std::sort(loaded_plugins.begin(), loaded_plugins.end(), [](const PluginManifest& a, const PluginManifest& b) {
            return a.id < b.id;
        });
        std::sort(loaded_issues.begin(), loaded_issues.end(), [](const PluginIssue& a, const PluginIssue& b) {
            return a.dir_name < b.dir_name;
        });

        std::vector<std::unique_ptr<BehaviorState>> loaded_behavior;
        loaded_behavior.reserve(loaded_plugins.size());
        for (auto& pm : loaded_plugins) {
            loaded_behavior.push_back(build_behavior_state(pm));
        }

        last_scan_dir_ = dir_utf8;
        plugins_.swap(loaded_plugins);
        issues_.swap(loaded_issues);
        behavior_.swap(loaded_behavior);
        err_out.clear();
        return static_cast<int32_t>(plugins_.size());
    } catch (const std::bad_alloc&) {
        err_out = "Plugin scan failed: out of memory";
        return 0;
    } catch (const std::exception& ex) {
        err_out = std::string("Plugin scan failed: ") + ex.what();
        return 0;
    } catch (...) {
        err_out = "Plugin scan failed: unknown error";
        return 0;
    }
}

PluginManager::BehaviorState* PluginManager::behavior_for(int32_t index) {
    if (index < 0 || index >= static_cast<int32_t>(behavior_.size())) return nullptr;
    return behavior_[static_cast<size_t>(index)].get();
}

const PluginManager::BehaviorState* PluginManager::behavior_for(int32_t index) const {
    if (index < 0 || index >= static_cast<int32_t>(behavior_.size())) return nullptr;
    return behavior_[static_cast<size_t>(index)].get();
}

void PluginManager::rebuild_behavior_states() {
    behavior_.clear();
    behavior_.resize(plugins_.size());
    for (size_t i = 0; i < plugins_.size(); ++i) {
        init_behavior_state(i);
    }
}

std::unique_ptr<PluginManager::BehaviorState> PluginManager::build_behavior_state(PluginManifest& pm) {
    auto state = std::make_unique<BehaviorState>();
    if (!pm.script_file.empty()) {
        std::string source;
        const std::string script_path = pm.dir_path + "\\" + pm.script_file;
        std::string compile_err;
        if (!read_script_file(script_path, source)) {
            state->last_error = "failed to read script file '" + pm.script_file + "'";
        } else if (!compile_behavior_script(source, state->program, compile_err)) {
            state->last_error = "script compile error: " + compile_err;
        } else {
            state->active = true;
            reset_behavior_context(state->context, &pm, &pm.denied_attempts);
            if (!run_behavior_handler(state->program, state->context, "on_load", {})) {
                state->last_error = state->context.last_error;
            }
        }
    }
    return state;
}

void PluginManager::init_behavior_state(size_t idx) {
    if (idx >= plugins_.size()) return;
    if (behavior_.size() <= idx) behavior_.resize(idx + 1);
    behavior_[idx] = build_behavior_state(plugins_[idx]);
}

PluginManifest* PluginManager::get(int32_t index) {
    if (index < 0 || index >= static_cast<int32_t>(plugins_.size())) return nullptr;
    return &plugins_[static_cast<size_t>(index)];
}

const PluginManifest* PluginManager::get(int32_t index) const {
    if (index < 0 || index >= static_cast<int32_t>(plugins_.size())) return nullptr;
    return &plugins_[static_cast<size_t>(index)];
}

const PluginIssue* PluginManager::issue(int32_t index) const {
    if (index < 0 || index >= static_cast<int32_t>(issues_.size())) return nullptr;
    return &issues_[static_cast<size_t>(index)];
}

bool PluginManager::set_enabled(int32_t index, bool enabled) {
    auto* p = get(index);
    if (!p) return false;
    p->enabled = enabled;
    if (enabled) p->last_render_ms = 0;
    return true;
}

bool PluginManager::set_capability_grant(int32_t index, uint32_t cap_bit, bool granted) {
    auto* p = get(index);
    if (!p) return false;
    const uint32_t declared = (p->required_caps | p->optional_caps) & kKnownPluginCaps;
    if (cap_bit == 0u || (cap_bit & ~kKnownPluginCaps) != 0u || (cap_bit & ~declared) != 0u) return false;
    if (granted) p->granted_caps |= cap_bit;
    else p->granted_caps &= ~cap_bit;
    p->granted_caps &= declared;
    return true;
}

bool PluginManager::set_capability_mask(int32_t index, uint32_t mask) {
    auto* p = get(index);
    if (!p) return false;
    const uint32_t declared = (p->required_caps | p->optional_caps) & kKnownPluginCaps;
    p->granted_caps = mask & declared;
    return true;
}

std::string PluginManager::resolve_template(PluginManifest& plugin, const std::string& tmpl, const PluginSceneData& data) {
    std::string out;
    out.reserve(kMaxTextLen);
    auto append = [&out](const std::string& s) {
        if (out.size() >= kMaxTextLen) return;
        const size_t room = kMaxTextLen - out.size();
        if (s.size() <= room) {
            out += s;
            return;
        }
        // Never split a multi-byte UTF-8 sequence at the byte quota.
        size_t n = room;
        while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u) --n;
        out.append(s.data(), n);
    };
    size_t i = 0;
    while (i < tmpl.size() && out.size() < kMaxTextLen) {
        size_t open = tmpl.find("{{", i);
        if (open == std::string::npos) {
            append(tmpl.substr(i));
            break;
        }
        append(tmpl.substr(i, open - i));
        size_t close = tmpl.find("}}", open + 2);
        if (close == std::string::npos) {
            append(tmpl.substr(open));
            break;
        }
        std::string tok = trim(tmpl.substr(open + 2, close - (open + 2)));
        if (tok == "time") {
            if (plugin.granted_caps & kCapClock) {
                append(pad2(data.hour) + ":" + pad2(data.minute) + ":" + pad2(data.second));
            } else {
                note_denied(plugin);
                append("[denied:clock]");
            }
        } else if (tok == "date") {
            if (plugin.granted_caps & kCapClock) {
                append(std::to_string(data.year) + "-" + pad2(data.month) + "-" + pad2(data.day));
            } else {
                note_denied(plugin);
                append("[denied:clock]");
            }
        } else if (tok == "cpu") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                append(std::to_string(data.cpu_pct) + "%");
            } else {
                note_denied(plugin);
                append("[denied:system.metrics]");
            }
        } else if (tok == "ram") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                append(std::to_string(data.ram_pct) + "%");
            } else {
                note_denied(plugin);
                append("[denied:system.metrics]");
            }
        } else if (tok == "ram_used") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                append(std::to_string(data.ram_used_mb) + " MB");
            } else {
                note_denied(plugin);
                append("[denied:system.metrics]");
            }
        } else if (tok == "ram_total") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                append(std::to_string(data.ram_total_mb) + " MB");
            } else {
                note_denied(plugin);
                append("[denied:system.metrics]");
            }
        } else if (tok == "battery") {
            if (plugin.granted_caps & kCapBattery) {
                append(data.has_battery ? (std::to_string(data.battery_pct) + "%" + (data.battery_charging ? "+" : "")) : "AC");
            } else {
                note_denied(plugin);
                append("[denied:battery]");
            }
        } else if (tok == "net_down") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                append(std::to_string(data.net_down_kbps) + " KB/s");
            } else {
                note_denied(plugin);
                append("[denied:system.metrics]");
            }
        } else if (tok == "net_up") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                append(std::to_string(data.net_up_kbps) + " KB/s");
            } else {
                note_denied(plugin);
                append("[denied:system.metrics]");
            }
        } else if (tok == "theme") {
            if (plugin.granted_caps & kCapClock) {
                append(data.dark_mode ? "dark" : "light");
            } else {
                note_denied(plugin);
                append("[denied:clock]");
            }
        } else if (tok == "network.ip" || tok == "network.status") {
            // Network capability is never auto-granted and has no direct host proxy yet.
            note_denied(plugin);
            append("[denied:network]");
        } else if (tok == "process.exec") {
            note_denied(plugin);
            append("[denied:process]");
        } else {
            append("{{" + tok + "}}");
        }
        i = close + 2;
    }
    return out;
}

int32_t PluginManager::resolve_metric_percent(PluginManifest& plugin, const std::string& key, const PluginSceneData& data) {
    if (key == "cpu" || key == "ram") {
        if ((plugin.granted_caps & kCapSystemMetrics) == 0u) {
            note_denied(plugin);
            return 0;
        }
        return std::clamp(key == "cpu" ? data.cpu_pct : data.ram_pct, 0, 100);
    }
    if (key == "battery") {
        if ((plugin.granted_caps & kCapBattery) == 0u) {
            note_denied(plugin);
            return 0;
        }
        return std::clamp(data.battery_pct, 0, 100);
    }
    return 0;
}

bool PluginManager::build_scene_bytes(int32_t index, const PluginSceneData& data, std::vector<uint8_t>& out_bytes) {
    auto* p = get(index);
    if (!p || !p->enabled) return false;

    BehaviorState* bs = behavior_for(index);
    if (bs && bs->active) {
        bs->context.manifest = p;
        bs->context.denied_attempts = &p->denied_attempts;
        bs->context.data = to_behavior_data(data);
        bs->context.now_ms = static_cast<uint64_t>(GetTickCount64());
        if (!run_behavior_handler(bs->program, bs->context, "on_tick",
                                  { BehaviorValue::make_number(static_cast<double>(bs->context.now_ms)) })) {
            bs->last_error = bs->context.last_error;
        }
    }

    out_bytes.clear();
    out_bytes.resize(12, 0);
    out_bytes[0] = 'W'; out_bytes[1] = 'D'; out_bytes[2] = 'E'; out_bytes[3] = '2';
    write_u32_at(out_bytes, 4, 2u);
    uint32_t cmd_count = 0;

    // Transparent clear.
    push_u32(out_bytes, WDE_CMD_CLEAR);
    push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
    cmd_count++;

    // Optional declarative custom frame preset (glass | glow | pill | minimal | none).
    // Dynamically tracks the live resized logical window dimensions when available.
    const float fw = static_cast<float>(data.frame_w > 0 ? data.frame_w : p->width);
    const float fh = static_cast<float>(data.frame_h > 0 ? data.frame_h : p->height);
    if (p->frame_style == "glow") {
        push_u32(out_bytes, WDE_CMD_ROUND_RECT);
        push_f32(out_bytes, 1.0f); push_f32(out_bytes, 1.0f); push_f32(out_bytes, fw - 2.0f); push_f32(out_bytes, fh - 2.0f); push_f32(out_bytes, 16.0f);
        push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
        push_f32(out_bytes, 3.0f); push_f32(out_bytes, 0.22f); push_f32(out_bytes, 0.78f); push_f32(out_bytes, 0.94f); push_f32(out_bytes, 0.35f);
        cmd_count++;
    } else if (p->frame_style == "pill") {
        const float rad = fh * 0.45f;
        push_u32(out_bytes, WDE_CMD_ROUND_RECT);
        push_f32(out_bytes, 2.0f); push_f32(out_bytes, 2.0f); push_f32(out_bytes, fw - 4.0f); push_f32(out_bytes, fh - 4.0f); push_f32(out_bytes, rad);
        push_f32(out_bytes, 0.07f); push_f32(out_bytes, 0.11f); push_f32(out_bytes, 0.17f); push_f32(out_bytes, 0.86f);
        push_f32(out_bytes, 1.25f); push_f32(out_bytes, 0.42f); push_f32(out_bytes, 0.72f); push_f32(out_bytes, 0.90f); push_f32(out_bytes, 0.50f);
        cmd_count++;
    } else if (p->frame_style == "minimal") {
        push_u32(out_bytes, WDE_CMD_ROUND_RECT);
        push_f32(out_bytes, 2.0f); push_f32(out_bytes, 2.0f); push_f32(out_bytes, fw - 4.0f); push_f32(out_bytes, fh - 4.0f); push_f32(out_bytes, 8.0f);
        push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
        push_f32(out_bytes, 1.0f); push_f32(out_bytes, 0.80f); push_f32(out_bytes, 0.88f); push_f32(out_bytes, 0.96f); push_f32(out_bytes, 0.40f);
        cmd_count++;
    }

    for (const auto& base_el : p->elements) {
        if (base_el.ignored) continue;
        PluginElement el = base_el;
        bool has_value_override = false;
        float value_override = 0.0f;
        bool has_text_override = false;
        std::string text_override;
        if (bs && bs->active && !el.id.empty()) {
            if (const BehaviorOverride* ov = find_behavior_override(bs->context, el.id)) {
                if (!ov->visible) continue;
                auto prop_num = [&](const char* key, float& dst) -> bool {
                    auto it = ov->props.find(key);
                    if (it == ov->props.end()) return false;
                    dst = static_cast<float>(it->second.as_number());
                    return true;
                };
                prop_num("x", el.x); prop_num("y", el.y);
                prop_num("w", el.w); prop_num("h", el.h);
                prop_num("x1", el.x1); prop_num("y1", el.y1);
                prop_num("thickness", el.thickness);
                prop_num("start_deg", el.start_deg); prop_num("sweep_deg", el.sweep_deg);
                prop_num("radius", el.radius); prop_num("border_w", el.border_w);
                if (prop_num("font_size", el.font_size)) el.font_size = std::clamp(el.font_size, 6.0f, 96.0f);
                if (prop_num("opacity", el.opacity)) el.opacity = std::clamp(el.opacity, 0.0f, 1.0f);
                float ch = 0.0f;
                if (prop_num("r", ch)) el.r = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("g", ch)) el.g = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("b", ch)) el.b = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("a", ch)) el.a = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("r1", ch)) el.r1 = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("g1", ch)) el.g1 = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("b1", ch)) el.b1 = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("a1", ch)) el.a1 = std::clamp(ch, 0.0f, 1.0f);
                if (prop_num("value", value_override)) {
                    has_value_override = true;
                    value_override = std::clamp(value_override, 0.0f, 100.0f);
                }
                auto tit = ov->props.find("text");
                if (tit != ov->props.end()) {
                    has_text_override = true;
                    text_override = truncate_utf8_bytes(tit->second.as_string(), kMaxTextLen);
                }
            }
        }
        if (el.has_clip) {
            push_u32(out_bytes, WDE_CMD_PUSH_CLIP);
            push_f32(out_bytes, el.clip_x); push_f32(out_bytes, el.clip_y);
            push_f32(out_bytes, el.clip_w); push_f32(out_bytes, el.clip_h);
            cmd_count++;
        }
        if (el.opacity < 0.999f) {
            push_u32(out_bytes, WDE_CMD_PUSH_OPACITY);
            push_f32(out_bytes, el.opacity);
            cmd_count++;
        }

        if (el.kind == ElementKind::RoundRect) {
            push_u32(out_bytes, WDE_CMD_ROUND_RECT);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, el.w); push_f32(out_bytes, el.h); push_f32(out_bytes, el.radius);
            push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
            push_f32(out_bytes, el.border_w); push_f32(out_bytes, el.r1); push_f32(out_bytes, el.g1); push_f32(out_bytes, el.b1); push_f32(out_bytes, el.a1);
            cmd_count++;
        } else if (el.kind == ElementKind::GradRect) {
            push_u32(out_bytes, WDE_CMD_GRADIENT_RECT);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, el.w); push_f32(out_bytes, el.h); push_f32(out_bytes, el.radius);
            push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
            push_f32(out_bytes, el.r1); push_f32(out_bytes, el.g1); push_f32(out_bytes, el.b1); push_f32(out_bytes, el.a1);
            cmd_count++;
        } else if (el.kind == ElementKind::Line) {
            push_u32(out_bytes, WDE_CMD_LINE);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, el.x1); push_f32(out_bytes, el.y1); push_f32(out_bytes, el.thickness);
            push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
            cmd_count++;
        } else if (el.kind == ElementKind::Bar) {
            int32_t pct = has_value_override
                ? std::clamp(static_cast<int32_t>(std::lround(value_override)), 0, 100)
                : resolve_metric_percent(*p, el.value_key, data);
            // Track
            push_u32(out_bytes, WDE_CMD_ROUND_RECT);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, el.w); push_f32(out_bytes, el.h); push_f32(out_bytes, el.radius);
            push_f32(out_bytes, 0.14f); push_f32(out_bytes, 0.20f); push_f32(out_bytes, 0.28f); push_f32(out_bytes, 0.85f);
            push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
            cmd_count++;
            float fill_w = (static_cast<float>(pct) / 100.0f) * el.w;
            if (fill_w > 2.0f) {
                push_u32(out_bytes, WDE_CMD_ROUND_RECT);
                push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, fill_w); push_f32(out_bytes, el.h); push_f32(out_bytes, el.radius);
                push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
                push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
                cmd_count++;
            }
        } else if (el.kind == ElementKind::Ring) {
            float sweep = el.sweep_deg;
            if (has_value_override) {
                sweep = (value_override / 100.0f) * 360.0f;
            } else if (!el.value_key.empty()) {
                int32_t pct = resolve_metric_percent(*p, el.value_key, data);
                sweep = (static_cast<float>(pct) / 100.0f) * 360.0f;
            }
            push_u32(out_bytes, WDE_CMD_CIRCLE_RING);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y);
            push_f32(out_bytes, el.radius); push_f32(out_bytes, el.thickness);
            push_f32(out_bytes, el.start_deg); push_f32(out_bytes, sweep);
            push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
            cmd_count++;
        } else if (el.kind == ElementKind::Text) {
            std::string rendered = has_text_override ? text_override : resolve_template(*p, el.text, data);
            uint32_t slen = static_cast<uint32_t>(rendered.size());
            push_u32(out_bytes, WDE_CMD_TEXT_UTF8);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, el.font_size);
            push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
            push_u32(out_bytes, slen);
            uint32_t aligned = static_cast<uint32_t>((static_cast<uint64_t>(slen) + 3ull) & ~3ull);
            size_t off = out_bytes.size();
            out_bytes.resize(off + aligned, 0);
            if (slen > 0u) std::memcpy(out_bytes.data() + off, rendered.data(), slen);
            cmd_count++;
        }

        if (el.opacity < 0.999f) {
            push_u32(out_bytes, WDE_CMD_POP_OPACITY);
            cmd_count++;
        }
        if (el.has_clip) {
            push_u32(out_bytes, WDE_CMD_POP_CLIP);
            cmd_count++;
        }
    }

    write_u32_at(out_bytes, 8, cmd_count);
    return true;
}

bool PluginManager::run_click(int32_t index, const std::string& zone_id, float x, float y, const PluginSceneData& data) {
    auto* p = get(index);
    BehaviorState* bs = behavior_for(index);
    if (!p || !p->enabled || !bs || !bs->active) return false;
    bs->context.manifest = p;
    bs->context.denied_attempts = &p->denied_attempts;
    bs->context.data = to_behavior_data(data);
    bs->context.now_ms = static_cast<uint64_t>(GetTickCount64());
    std::vector<BehaviorValue> args;
    args.push_back(BehaviorValue::make_string(zone_id));
    args.push_back(BehaviorValue::make_number(x));
    args.push_back(BehaviorValue::make_number(y));
    const bool ok = run_behavior_handler(bs->program, bs->context, "on_click", args);
    if (!ok) bs->last_error = bs->context.last_error;
    return ok;
}

int32_t PluginManager::check_hot_reload() {
    constexpr uint64_t kMissingSentinel = UINT64_MAX;
    int32_t reloaded = 0;
    for (size_t i = 0; i < plugins_.size(); ++i) {
        PluginManifest& p = plugins_[i];
        uint64_t ft = 0;
        const bool manifest_exists = get_file_write_time(p.manifest_path, ft);
        if (!manifest_exists) {
            if (p.last_write_time != kMissingSentinel) {
                ManifestValidationResult missing_diag;
                missing_diag.add(ManifestDiagnostic::Severity::Error, 0, "widget", "manifest",
                                 "hot reload: widget.toml not found (keeping last valid manifest)");
                record_issue(p.dir_path, p.manifest_path, missing_diag);
                p.last_write_time = kMissingSentinel;
            }
            continue;
        }
        uint64_t sft = kMissingSentinel;
        if (!p.script_file.empty()) {
            uint64_t actual_sft = 0;
            if (get_file_write_time(p.dir_path + "\\" + p.script_file, actual_sft)) {
                sft = actual_sft;
            }
        }
        const bool manifest_changed = (p.last_write_time == kMissingSentinel) || (ft != p.last_write_time);
        const bool script_changed = (!p.script_file.empty() && sft != p.last_script_write_time);
        if (!manifest_changed && !script_changed) continue;
        ManifestValidationResult diag;
        PluginManifest updated{};
        if (load_manifest_file(p.manifest_path, updated, p.granted_caps, true, &diag)) {
            bool id_conflict = (updated.id != p.id);
            if (!id_conflict) {
                for (size_t j = 0; j < plugins_.size(); ++j) {
                    if (j != i && plugins_[j].id == updated.id) {
                        id_conflict = true;
                        break;
                    }
                }
            }
            if (id_conflict) {
                ManifestValidationResult id_diag;
                id_diag.add(ManifestDiagnostic::Severity::Error, 0, "widget", "id",
                            "hot reload rejected: [widget].id cannot change from '" + p.id +
                            "' to '" + updated.id + "'");
                record_issue(p.dir_path, p.manifest_path, id_diag);
                p.last_write_time = ft;
                p.last_script_write_time = sft;
                continue;
            }
            clear_issue_for_manifest(p.manifest_path);
            updated.enabled = p.enabled;
            updated.denied_attempts = p.denied_attempts;
            p = std::move(updated);
            init_behavior_state(i);
            reloaded++;
        } else {
            record_issue(p.dir_path, p.manifest_path, diag);
            p.last_write_time = ft;
            // Acknowledge both timestamps (including the missing-script sentinel) so an
            // unchanged failure is not revalidated and re-recorded on every poll.
            p.last_script_write_time = sft;
        }
    }
    return reloaded;
}

std::string PluginManager::format_info(int32_t index) const {
    const auto* p = get(index);
    if (!p) return {};
    std::ostringstream oss;
    oss << p->id << " v" << p->version
        << " (" << p->name << ")"
        << " enabled=" << (p->enabled ? 1 : 0)
        << " req=" << p->required_caps
        << " opt=" << p->optional_caps
        << " grant=" << p->granted_caps
        << " denied=" << p->denied_attempts
        << " elements=" << p->elements.size()
        << " zones=" << p->zones.size()
        << " script=" << (p->script_file.empty() ? 0 : 1)
        << " warnings=" << p->warning_count;
    if (const BehaviorState* bs = behavior_for(index)) {
        if (!bs->last_error.empty()) oss << " error=" << bs->last_error;
    }
    return oss.str();
}

}  // namespace wde
