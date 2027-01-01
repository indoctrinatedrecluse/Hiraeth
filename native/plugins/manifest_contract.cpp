#include "manifest_contract.h"
#include "behavior_script.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace wde {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string strip_comment(const std::string& line) {
    bool quoted = false;
    bool escaped = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (escaped) {
            escaped = false;
            continue;
        }
        if (c == '\\' && quoted) {
            escaped = true;
            continue;
        }
        if (c == '"') {
            quoted = !quoted;
            continue;
        }
        if (c == '#' && !quoted) {
            return line.substr(0, i);
        }
    }
    return line;
}

bool parse_quoted(const std::string& raw, std::string& out) {
    std::string t = trim(raw);
    if (t.size() < 2 || t.front() != '"') return false;
    out.clear();
    size_t i = 1;
    bool closed = false;
    while (i < t.size()) {
        char c = t[i];
        if (c == '"') {
            closed = true;
            ++i;
            break;
        }
        if (c == '\\') {
            if (i + 1 >= t.size()) return false;
            char n = t[i + 1];
            if (n == 'n') out.push_back('\n');
            else if (n == 't') out.push_back('\t');
            else if (n == '"' || n == '\\') out.push_back(n);
            else {
                out.push_back('\\');
                out.push_back(n);
            }
            i += 2;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    if (!closed) return false;
    while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
    return i == t.size();
}

bool parse_bool_value(const std::string& raw, bool& out) {
    std::string t = trim(raw);
    if (t == "true") { out = true; return true; }
    if (t == "false") { out = false; return true; }
    return false;
}

bool parse_int_value(const std::string& raw, int32_t& out) {
    std::string t = trim(raw);
    if (t.empty()) return false;
    errno = 0;
    char* end = nullptr;
    long long n = std::strtoll(t.c_str(), &end, 10);
    if (end == t.c_str() || errno == ERANGE) return false;
    while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    if (*end != '\0') return false;
    if (n < std::numeric_limits<int32_t>::min() || n > std::numeric_limits<int32_t>::max()) return false;
    out = static_cast<int32_t>(n);
    return true;
}

bool parse_float_value(const std::string& raw, float& out) {
    std::string t = trim(raw);
    if (t.empty()) return false;
    errno = 0;
    char* end = nullptr;
    float f = std::strtof(t.c_str(), &end);
    if (end == t.c_str() || errno == ERANGE) return false;
    while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
    if (*end != '\0') return false;
    if (!std::isfinite(f)) return false;
    out = f;
    return true;
}

bool parse_string_array_value(const std::string& raw, std::vector<std::string>& out) {
    std::string t = trim(raw);
    if (t.size() < 2 || t.front() != '[' || t.back() != ']') return false;
    const size_t end = t.size() - 1;
    size_t i = 1;
    while (i < end) {
        while (i < end && (std::isspace(static_cast<unsigned char>(t[i])) || t[i] == ',')) ++i;
        if (i >= end) break;
        if (t[i] != '"') return false;
        ++i;
        std::string item;
        bool closed = false;
        while (i < end) {
            char c = t[i];
            if (c == '\\' && i + 1 < end) {
                char n = t[i + 1];
                if (n == 'n') { item.push_back('\n'); i += 2; continue; }
                if (n == 't') { item.push_back('\t'); i += 2; continue; }
                if (n == '"' || n == '\\') { item.push_back(n); i += 2; continue; }
            }
            if (c == '"') { closed = true; ++i; break; }
            item.push_back(c);
            ++i;
        }
        if (!closed) return false;
        out.push_back(std::move(item));
        while (i < end && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
        if (i < end && t[i] != ',') return false;
        if (i < end && t[i] == ',') ++i;
    }
    return true;
}

bool parse_float_list(const std::string& raw, std::vector<float>& out, size_t min_count, size_t max_count) {
    std::string t = trim(raw);
    if (t.size() < 2 || t.front() != '[' || t.back() != ']') return false;
    std::string inner = t.substr(1, t.size() - 2);
    out.clear();
    size_t start = 0;
    while (start <= inner.size()) {
        size_t comma = inner.find(',', start);
        std::string item = trim(inner.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        if (item.empty()) {
            if (!inner.empty()) return false;
        } else {
            float f = 0.0f;
            if (!parse_float_value(item, f)) return false;
            out.push_back(f);
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out.size() >= min_count && out.size() <= max_count;
}

bool parse_rgba_value(const std::string& raw, float out[4], float default_alpha) {
    std::vector<float> vals;
    if (!parse_float_list(raw, vals, 3, 4)) return false;
    out[0] = vals[0];
    out[1] = vals[1];
    out[2] = vals[2];
    out[3] = vals.size() >= 4 ? vals[3] : default_alpha;
    return true;
}

std::string section_key_label(const ManifestDiagnostic& d) {
    if (!d.section.empty() && !d.key.empty()) return "[" + d.section + "." + d.key + "] ";
    if (!d.section.empty()) return "[" + d.section + "] ";
    return std::string();
}

bool is_known_key(const std::string& section, const std::string& key) {
    if (section == "widget") {
        return key == "id" || key == "name" || key == "version" || key == "schema_version";
    }
    if (section == "window") {
        return key == "x" || key == "y" || key == "width" || key == "height" ||
               key == "transparent" || key == "click_through" || key == "always_on_top" ||
               key == "resizable" || key == "frame" || key == "backdrop";
    }
    if (section == "render") {
        return key == "refresh_ms";
    }
    if (section == "capabilities") {
        return key == "required" || key == "optional";
    }
    if (section == "script") {
        return key == "file";
    }
    if (section == "element") {
        return key == "id" || key == "type" || key == "x" || key == "y" || key == "w" || key == "h" ||
               key == "x1" || key == "y1" || key == "thickness" || key == "start_deg" ||
               key == "sweep_deg" || key == "radius" || key == "border_w" || key == "font_size" ||
               key == "opacity" || key == "clip" || key == "color" || key == "color1" ||
               key == "text" || key == "value";
    }
    if (section == "zone") {
        return key == "id" || key == "x" || key == "y" || key == "w" || key == "h";
    }
    return true;
}

uint32_t capability_for_token(const std::string& token) {
    if (token == "time" || token == "date" || token == "theme") return kCapClock;
    if (token == "cpu" || token == "ram" || token == "ram_used" || token == "ram_total" ||
        token == "net_down" || token == "net_up") return kCapSystemMetrics;
    if (token == "battery") return kCapBattery;
    if (token == "network.ip" || token == "network.status") return kCapNetwork;
    if (token == "process.exec") return kCapProcess;
    return 0;
}

bool is_reserved_denied_token(const std::string& token) {
    return token == "network.ip" || token == "network.status" || token == "process.exec";
}

bool known_element_type(const std::string& type, ElementKind& out) {
    if (type == "round_rect") { out = ElementKind::RoundRect; return true; }
    if (type == "grad_rect") { out = ElementKind::GradRect; return true; }
    if (type == "text") { out = ElementKind::Text; return true; }
    if (type == "bar") { out = ElementKind::Bar; return true; }
    if (type == "line") { out = ElementKind::Line; return true; }
    if (type == "ring") { out = ElementKind::Ring; return true; }
    return false;
}

std::filesystem::path path_from_utf8(const std::string& s) {
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return std::filesystem::path(u8);
}

std::string utf8_from_path(const std::filesystem::path& p) {
    std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

}  // namespace

void ManifestValidationResult::add(ManifestDiagnostic::Severity severity, int line, std::string section, std::string key, std::string message) {
    if (severity == ManifestDiagnostic::Severity::Error) ok = false;
    ManifestDiagnostic d;
    d.severity = severity;
    d.line = line;
    d.section = std::move(section);
    d.key = std::move(key);
    d.message = std::move(message);
    if (diagnostics.size() >= kMaxDiagnostics) {
        if (severity == ManifestDiagnostic::Severity::Error) {
            // Never hide an error behind an earlier warning quota.
            for (size_t i = diagnostics.size(); i > 0; --i) {
                if (diagnostics[i - 1].severity == ManifestDiagnostic::Severity::Warning) {
                    diagnostics[i - 1] = std::move(d);
                    return;
                }
            }
            dropped_errors++;
        } else {
            dropped_warnings++;
        }
        return;
    }
    diagnostics.push_back(std::move(d));
}

bool ManifestValidationResult::has_errors() const {
    for (const auto& d : diagnostics) {
        if (d.severity == ManifestDiagnostic::Severity::Error) return true;
    }
    return !ok;
}

uint32_t ManifestValidationResult::error_count() const {
    uint32_t n = dropped_errors;
    for (const auto& d : diagnostics) {
        if (d.severity == ManifestDiagnostic::Severity::Error) ++n;
    }
    return n;
}

uint32_t ManifestValidationResult::warning_count() const {
    uint32_t n = dropped_warnings;
    for (const auto& d : diagnostics) {
        if (d.severity == ManifestDiagnostic::Severity::Warning) ++n;
    }
    return n;
}

bool is_valid_plugin_id(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    if (id == "." || id == ".." || id.back() == '.') return false;
    for (char c : id) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool is_valid_plugin_version(const std::string& version) {
    if (version.empty() || version.size() > 32) return false;
    for (char c : version) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '+' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool is_valid_ui_id(const std::string& id) {
    if (id.empty() || id.size() > 32) return false;
    if (id == "." || id == ".." || id.back() == '.') return false;
    for (char c : id) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool is_valid_script_filename(const std::string& filename) {
    const std::string ext = kWidgetScriptExtension;
    if (filename.size() <= ext.size() || filename.size() > 64) return false;
    if (filename.compare(filename.size() - ext.size(), ext.size(), ext) != 0) return false;
    for (char c : filename) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

uint32_t parse_capability_name(const std::string& name) {
    if (name == "clock") return kCapClock;
    if (name == "system.metrics") return kCapSystemMetrics;
    if (name == "filesystem.read") return kCapFilesystemRead;
    if (name == "network") return kCapNetwork;
    if (name == "media") return kCapMedia;
    if (name == "process") return kCapProcess;
    if (name == "battery") return kCapBattery;
    return kCapNone;
}

const char* capability_bit_name(uint32_t bit) {
    switch (bit) {
        case kCapClock: return "clock";
        case kCapSystemMetrics: return "system.metrics";
        case kCapFilesystemRead: return "filesystem.read";
        case kCapNetwork: return "network";
        case kCapMedia: return "media";
        case kCapProcess: return "process";
        case kCapBattery: return "battery";
        default: return "unknown";
    }
}

bool validate_manifest_text(const std::string& text, PluginManifest& out_manifest, ManifestValidationResult& diag) {
    out_manifest = PluginManifest{};
    diag = ManifestValidationResult{};

    enum class Section { None, Widget, Window, Render, Capabilities, Script, Element, Zone, Unknown };
    Section section = Section::None;
    std::string section_name;
    int widget_line = 0;
    bool schema_seen = false;
    PluginElement* cur_elem = nullptr;
    PluginZone* cur_zone = nullptr;
    std::vector<int> element_lines;
    std::vector<bool> element_has_type;
    std::vector<int> zone_lines;
    std::vector<bool> zone_has_id;

    std::string src = text;
    if (src.size() >= 3 && static_cast<unsigned char>(src[0]) == 0xEF &&
        static_cast<unsigned char>(src[1]) == 0xBB && static_cast<unsigned char>(src[2]) == 0xBF) {
        src.erase(0, 3);
    }
    std::istringstream in(src);
    std::string raw_line;
    int line_no = 0;
    while (std::getline(in, raw_line)) {
        ++line_no;
        if (!raw_line.empty() && raw_line.back() == '\r') raw_line.pop_back();
        std::string line = trim(strip_comment(raw_line));
        if (line.empty()) continue;

        if (line.size() >= 4 && line.compare(0, 2, "[[") == 0 && line.compare(line.size() - 2, 2, "]]") == 0) {
            std::string name = trim(line.substr(2, line.size() - 4));
            if (name == "element") {
                section = Section::Element;
                section_name = "element";
                cur_zone = nullptr;
                if (out_manifest.elements.size() >= kMaxElementsPerPlugin) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", "",
                             "too many [[element]] entries (maximum is " + std::to_string(kMaxElementsPerPlugin) + ")");
                    cur_elem = nullptr;
                } else {
                    out_manifest.elements.emplace_back();
                    cur_elem = &out_manifest.elements.back();
                    element_lines.push_back(line_no);
                    element_has_type.push_back(false);
                }
            } else if (name == "zone") {
                section = Section::Zone;
                section_name = "zone";
                cur_elem = nullptr;
                if (out_manifest.zones.size() >= kMaxZonesPerPlugin) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "zone", "",
                             "too many [[zone]] entries (maximum is " + std::to_string(kMaxZonesPerPlugin) + ")");
                    cur_zone = nullptr;
                } else {
                    out_manifest.zones.emplace_back();
                    cur_zone = &out_manifest.zones.back();
                    zone_lines.push_back(line_no);
                    zone_has_id.push_back(false);
                }
            } else {
                diag.add(ManifestDiagnostic::Severity::Warning, line_no, name, "",
                         "unknown array-of-table section '[[" + name + "]]' ignored");
                section = Section::Unknown;
                section_name = name;
                cur_elem = nullptr;
                cur_zone = nullptr;
            }
            continue;
        }

        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            std::string name = trim(line.substr(1, line.size() - 2));
            cur_elem = nullptr;
            cur_zone = nullptr;
            section_name = name;
            if (name == "widget") {
                section = Section::Widget;
                if (widget_line == 0) widget_line = line_no;
            } else if (name == "window") {
                section = Section::Window;
            } else if (name == "render") {
                section = Section::Render;
            } else if (name == "capabilities") {
                section = Section::Capabilities;
            } else if (name == "script") {
                section = Section::Script;
            } else {
                if (name.empty()) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "", "",
                             "empty section header '[]'");
                } else {
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, name, "",
                             "unknown section '[" + name + "]' ignored");
                }
                section = Section::Unknown;
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            diag.add(ManifestDiagnostic::Severity::Error, line_no, section_name, "",
                     "expected 'key = value'");
            continue;
        }
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        if (key.empty()) {
            diag.add(ManifestDiagnostic::Severity::Error, line_no, section_name, "",
                     "empty key before '='");
            continue;
        }
        if (val.empty()) {
            diag.add(ManifestDiagnostic::Severity::Error, line_no, section_name, key,
                     "missing value for key '" + key + "'");
            continue;
        }
        if (section == Section::Unknown) continue;

        if (section == Section::None) {
            diag.add(ManifestDiagnostic::Severity::Warning, line_no, section_name, key,
                     "key '" + key + "' appears before any section header and is ignored");
            continue;
        }
        if (!is_known_key(section_name, key)) {
            diag.add(ManifestDiagnostic::Severity::Warning, line_no, section_name, key,
                     "unknown key '" + key + "' ignored");
            continue;
        }

        if (section == Section::Widget) {
            if (key == "id") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "id must be a double-quoted string");
                } else if (!is_valid_plugin_id(s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "invalid widget id '" + s + "' (expected [A-Za-z0-9_.-]{1,64})");
                    out_manifest.id = s;
                } else {
                    out_manifest.id = s;
                }
            } else if (key == "name") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "name must be a double-quoted string");
                } else {
                    out_manifest.name = s;
                }
            } else if (key == "version") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "version must be a double-quoted string");
                } else if (!is_valid_plugin_version(s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "invalid version '" + s + "' (expected [A-Za-z0-9_.+-]{1,32})");
                } else {
                    out_manifest.version = s;
                }
            } else if (key == "schema_version") {
                schema_seen = true;
                int32_t n = 0;
                if (!parse_int_value(val, n)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "schema_version must be an integer");
                } else if (n != static_cast<int32_t>(kManifestSchemaVersion)) {
                    out_manifest.schema_version = static_cast<uint32_t>(n);
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "widget", key,
                             "unsupported schema_version " + std::to_string(n) + " (expected 1)");
                } else {
                    out_manifest.schema_version = kManifestSchemaVersion;
                }
            }
        } else if (section == Section::Window) {
            auto parse_bool_field = [&](bool& target) {
                bool b = false;
                if (!parse_bool_value(val, b)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "window", key,
                             key + " must be true or false");
                } else {
                    target = b;
                }
            };
            if (key == "x" || key == "y") {
                int32_t n = 0;
                if (!parse_int_value(val, n)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "window", key,
                             key + " must be an integer");
                } else if (key == "x") {
                    out_manifest.x = n;
                } else {
                    out_manifest.y = n;
                }
            } else if (key == "width" || key == "height") {
                int32_t n = 0;
                if (!parse_int_value(val, n)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "window", key,
                             key + " must be an integer");
                } else {
                    int32_t lo = key == "width" ? kMinWindowWidth : kMinWindowHeight;
                    int32_t hi = key == "width" ? kMaxWindowWidth : kMaxWindowHeight;
                    if (n < lo || n > hi) {
                        int32_t clamped = std::clamp(n, lo, hi);
                        diag.add(ManifestDiagnostic::Severity::Warning, line_no, "window", key,
                                 key + "=" + std::to_string(n) + " clamped to " + std::to_string(clamped) +
                                 " (allowed " + std::to_string(lo) + ".." + std::to_string(hi) + ")");
                        n = clamped;
                    }
                    if (key == "width") out_manifest.width = n;
                    else out_manifest.height = n;
                }
            } else if (key == "transparent") {
                parse_bool_field(out_manifest.transparent);
            } else if (key == "click_through") {
                parse_bool_field(out_manifest.click_through);
            } else if (key == "always_on_top") {
                parse_bool_field(out_manifest.always_on_top);
            } else if (key == "resizable") {
                parse_bool_field(out_manifest.resizable);
            } else if (key == "frame") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "window", key,
                             "frame must be a double-quoted string");
                } else if (s != "glass" && s != "glow" && s != "pill" && s != "minimal" && s != "none") {
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "window", key,
                             "unknown frame style '" + s + "' ignored (using glass)");
                    out_manifest.frame_style = "glass";
                } else {
                    out_manifest.frame_style = s;
                }
            } else if (key == "backdrop") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "window", key,
                             "backdrop must be a double-quoted string");
                } else if (s == "none") {
                    out_manifest.backdrop_mode = 0;
                } else if (s == "acrylic") {
                    out_manifest.backdrop_mode = 1;
                } else if (s == "mica") {
                    out_manifest.backdrop_mode = 2;
                } else {
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "window", key,
                             "unknown backdrop '" + s + "' ignored (using none)");
                    out_manifest.backdrop_mode = 0;
                }
            }
        } else if (section == Section::Render) {
            if (key == "refresh_ms") {
                int32_t n = 0;
                if (!parse_int_value(val, n)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "render", key,
                             "refresh_ms must be an integer");
                } else if (n < static_cast<int32_t>(kMinRefreshMs) || n > static_cast<int32_t>(kMaxRefreshMs)) {
                    int32_t clamped = std::clamp(n, static_cast<int32_t>(kMinRefreshMs), static_cast<int32_t>(kMaxRefreshMs));
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "render", key,
                             "refresh_ms=" + std::to_string(n) + " clamped to " + std::to_string(clamped) +
                             " (allowed 100..86400000)");
                    out_manifest.refresh_ms = static_cast<uint32_t>(clamped);
                } else {
                    out_manifest.refresh_ms = static_cast<uint32_t>(n);
                }
            }
        } else if (section == Section::Capabilities) {
            std::vector<std::string> items;
            if (!parse_string_array_value(val, items)) {
                diag.add(ManifestDiagnostic::Severity::Error, line_no, "capabilities", key,
                         key + " must be an array of quoted capability names");
                continue;
            }
            uint32_t mask = 0;
            for (const auto& item : items) {
                uint32_t bit = parse_capability_name(item);
                if (bit == kCapNone) {
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "capabilities", key,
                             "unknown capability '" + item + "' ignored");
                } else {
                    if (mask & bit) {
                        diag.add(ManifestDiagnostic::Severity::Warning, line_no, "capabilities", key,
                                 "duplicate capability '" + item + "' ignored");
                    }
                    mask |= bit;
                }
            }
            if (key == "required") out_manifest.required_caps = mask;
            else out_manifest.optional_caps = mask;
        } else if (section == Section::Script) {
            if (key == "file") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "script", key,
                             "file must be a double-quoted filename ending in .hscript");
                } else if (!is_valid_script_filename(s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "script", key,
                             "invalid script filename '" + s + "' (expected a plain basename matching [A-Za-z0-9_.-]{1,64}.hscript)");
                } else {
                    out_manifest.script_file = s;
                }
            }
        } else if (section == Section::Zone) {
            if (!cur_zone) continue;
            size_t zone_index = out_manifest.zones.size() - 1;
            if (key == "id") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "zone", key,
                             "zone id must be a double-quoted string");
                } else if (!is_valid_ui_id(s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "zone", key,
                             "invalid zone id '" + s + "' (expected [A-Za-z0-9_.-]{1,32})");
                } else {
                    cur_zone->id = s;
                }
                if (zone_index < zone_has_id.size()) zone_has_id[zone_index] = true;
                continue;
            }
            int32_t n = 0;
            if (!parse_int_value(val, n)) {
                diag.add(ManifestDiagnostic::Severity::Error, line_no, "zone", key,
                         key + " must be an integer");
            } else if (key == "x") cur_zone->x = n;
            else if (key == "y") cur_zone->y = n;
            else if (key == "w") cur_zone->w = n;
            else if (key == "h") cur_zone->h = n;
        } else if (section == Section::Element) {
            if (!cur_elem) continue;
            size_t elem_index = out_manifest.elements.size() - 1;
            if (key == "id") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "element id must be a double-quoted string");
                } else if (!is_valid_ui_id(s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "invalid element id '" + s + "' (expected [A-Za-z0-9_.-]{1,32})");
                } else {
                    cur_elem->id = s;
                }
                continue;
            }
            if (key == "type") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "type must be a double-quoted string");
                } else {
                    ElementKind kind = ElementKind::RoundRect;
                    if (!known_element_type(s, kind)) {
                        cur_elem->ignored = true;
                        diag.add(ManifestDiagnostic::Severity::Warning, line_no, "element", key,
                                 "unknown element type '" + s + "' ignored");
                    } else {
                        cur_elem->ignored = false;
                        cur_elem->kind = kind;
                    }
                }
                if (elem_index < element_has_type.size()) element_has_type[elem_index] = true;
                continue;
            }

            auto parse_float_field = [&](float& target) {
                float f = 0.0f;
                if (!parse_float_value(val, f)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             key + " must be a number");
                } else {
                    target = f;
                }
            };
            if (key == "x") parse_float_field(cur_elem->x);
            else if (key == "y") parse_float_field(cur_elem->y);
            else if (key == "w") parse_float_field(cur_elem->w);
            else if (key == "h") parse_float_field(cur_elem->h);
            else if (key == "x1") parse_float_field(cur_elem->x1);
            else if (key == "y1") parse_float_field(cur_elem->y1);
            else if (key == "thickness") parse_float_field(cur_elem->thickness);
            else if (key == "start_deg") parse_float_field(cur_elem->start_deg);
            else if (key == "sweep_deg") parse_float_field(cur_elem->sweep_deg);
            else if (key == "radius") parse_float_field(cur_elem->radius);
            else if (key == "border_w") parse_float_field(cur_elem->border_w);
            else if (key == "font_size") {
                float f = 0.0f;
                if (!parse_float_value(val, f)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "font_size must be a number");
                } else if (f < 6.0f || f > 96.0f) {
                    float clamped = std::clamp(f, 6.0f, 96.0f);
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "element", key,
                             "font_size=" + std::to_string(f) + " clamped to " + std::to_string(clamped) + " (allowed 6..96)");
                    cur_elem->font_size = clamped;
                } else {
                    cur_elem->font_size = f;
                }
            } else if (key == "opacity") {
                float f = 0.0f;
                if (!parse_float_value(val, f)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "opacity must be a number");
                } else if (f < 0.0f || f > 1.0f) {
                    float clamped = std::clamp(f, 0.0f, 1.0f);
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "element", key,
                             "opacity=" + std::to_string(f) + " clamped to " + std::to_string(clamped) + " (allowed 0..1)");
                    cur_elem->opacity = clamped;
                } else {
                    cur_elem->opacity = f;
                }
            } else if (key == "clip") {
                std::vector<float> vals;
                if (!parse_float_list(val, vals, 4, 4)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "clip must be an array of 4 numbers [x, y, w, h]");
                } else {
                    cur_elem->has_clip = true;
                    cur_elem->clip_x = vals[0];
                    cur_elem->clip_y = vals[1];
                    cur_elem->clip_w = vals[2];
                    cur_elem->clip_h = vals[3];
                }
            } else if (key == "color" || key == "color1") {
                float rgba[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                if (!parse_rgba_value(val, rgba, key == "color" ? 1.0f : 0.0f)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             key + " must be an array of 3 or 4 numbers [r, g, b] or [r, g, b, a]");
                } else {
                    bool clamped = false;
                    for (int c = 0; c < 4; ++c) {
                        if (rgba[c] < 0.0f) { rgba[c] = 0.0f; clamped = true; }
                        else if (rgba[c] > 1.0f) { rgba[c] = 1.0f; clamped = true; }
                    }
                    if (clamped) {
                        diag.add(ManifestDiagnostic::Severity::Warning, line_no, "element", key,
                                 key + " channel values clamped to 0..1");
                    }
                    if (key == "color") {
                        cur_elem->r = rgba[0];
                        cur_elem->g = rgba[1];
                        cur_elem->b = rgba[2];
                        cur_elem->a = rgba[3];
                    } else {
                        cur_elem->r1 = rgba[0];
                        cur_elem->g1 = rgba[1];
                        cur_elem->b1 = rgba[2];
                        cur_elem->a1 = rgba[3];
                    }
                }
            } else if (key == "text") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "text must be a double-quoted string");
                } else {
                    if (s.size() > kMaxTextLen) {
                        diag.add(ManifestDiagnostic::Severity::Warning, line_no, "element", key,
                                 "text length " + std::to_string(s.size()) + " exceeds " +
                                 std::to_string(kMaxTextLen) + " bytes and will be truncated");
                    }
                    cur_elem->text = s;
                }
            } else if (key == "value") {
                std::string s;
                if (!parse_quoted(val, s)) {
                    diag.add(ManifestDiagnostic::Severity::Error, line_no, "element", key,
                             "value must be a double-quoted string");
                } else if (!s.empty() && s != "cpu" && s != "ram" && s != "battery") {
                    diag.add(ManifestDiagnostic::Severity::Warning, line_no, "element", key,
                             "unknown metric value '" + s + "' ignored (expected cpu, ram, or battery)");
                } else {
                    cur_elem->value_key = s;
                }
            }
        }
    }

    if (!schema_seen) {
        diag.add(ManifestDiagnostic::Severity::Warning, widget_line > 0 ? widget_line : 1, "widget", "schema_version",
                 "schema_version missing; assuming " + std::to_string(kManifestSchemaVersion));
        out_manifest.schema_version = kManifestSchemaVersion;
    }
    if (out_manifest.id.empty()) {
        diag.add(ManifestDiagnostic::Severity::Error, widget_line > 0 ? widget_line : 1, "widget", "id",
                 "missing required [widget].id");
    } else if (out_manifest.name.empty()) {
        out_manifest.name = out_manifest.id;
    }

    if (out_manifest.required_caps & out_manifest.optional_caps) {
        uint32_t overlap = out_manifest.required_caps & out_manifest.optional_caps;
        for (uint32_t bit = 1; bit != 0 && bit <= kCapBattery; bit <<= 1) {
            if (overlap & bit) {
                diag.add(ManifestDiagnostic::Severity::Warning, widget_line > 0 ? widget_line : 1, "capabilities", "",
                         std::string("capability '") + capability_bit_name(bit) +
                         "' is declared in both required and optional");
            }
        }
    }

    std::vector<std::pair<std::string, size_t>> seen_zone_ids;
    for (size_t i = 0; i < out_manifest.zones.size(); ++i) {
        const PluginZone& z = out_manifest.zones[i];
        int zline = i < zone_lines.size() ? zone_lines[i] : 1;
        if (i < zone_has_id.size() && !zone_has_id[i]) {
            diag.add(ManifestDiagnostic::Severity::Error, zline, "zone", "id",
                     "zone is missing required key 'id'");
        } else if (!z.id.empty()) {
            bool duplicate = false;
            for (const auto& prev : seen_zone_ids) {
                if (prev.first == z.id) { duplicate = true; break; }
            }
            if (duplicate) {
                diag.add(ManifestDiagnostic::Severity::Error, zline, "zone", "id",
                         "duplicate zone id '" + z.id + "'");
            } else {
                seen_zone_ids.emplace_back(z.id, i);
            }
        }
        if (z.w <= 0 || z.h <= 0) {
            diag.add(ManifestDiagnostic::Severity::Warning, zline, "zone", "w",
                     "zone '" + z.id + "' has non-positive width/height and will be ignored");
        }
    }

    std::vector<std::pair<std::string, int>> seen_element_ids;
    for (size_t i = 0; i < out_manifest.elements.size(); ++i) {
        const PluginElement& e = out_manifest.elements[i];
        if (e.ignored || e.id.empty()) continue;
        bool duplicate = false;
        for (const auto& prev : seen_element_ids) {
            if (prev.first == e.id) { duplicate = true; break; }
        }
        int eline = i < element_lines.size() ? element_lines[i] : 1;
        if (duplicate) {
            diag.add(ManifestDiagnostic::Severity::Error, eline, "element", "id",
                     "duplicate element id '" + e.id + "'");
        } else {
            seen_element_ids.emplace_back(e.id, eline);
        }
    }

    for (size_t i = 0; i < out_manifest.elements.size(); ++i) {
        const PluginElement& e = out_manifest.elements[i];
        int eline = i < element_lines.size() ? element_lines[i] : 1;
        if (e.ignored) continue;
        if (i < element_has_type.size() && !element_has_type[i]) {
            diag.add(ManifestDiagnostic::Severity::Error, eline, "element", "type",
                     "element is missing required key 'type'");
        }
        if (e.kind == ElementKind::Bar && e.value_key.empty()) {
            diag.add(ManifestDiagnostic::Severity::Warning, eline, "element", "value",
                     "bar element has no 'value' metric and will render an empty track");
        }
        if (e.kind == ElementKind::Bar || e.kind == ElementKind::Ring || e.kind == ElementKind::RoundRect) {
            if ((e.kind == ElementKind::Bar || e.kind == ElementKind::RoundRect) && (e.w <= 0.0f || e.h <= 0.0f)) {
                diag.add(ManifestDiagnostic::Severity::Warning, eline, "element", "w",
                         "element has non-positive width/height");
            }
        }
        if (e.kind == ElementKind::Text) {
            const std::string& s = e.text;
            size_t pos = 0;
            while ((pos = s.find("{{", pos)) != std::string::npos) {
                size_t end = s.find("}}", pos + 2);
                if (end == std::string::npos) {
                    diag.add(ManifestDiagnostic::Severity::Warning, eline, "element", "text",
                             "unterminated template token '{{'");
                    break;
                }
                std::string token = trim(s.substr(pos + 2, end - pos - 2));
                uint32_t cap = capability_for_token(token);
                if (cap == 0) {
                    diag.add(ManifestDiagnostic::Severity::Warning, eline, "element", "text",
                             "unknown template token '{{" + token + "}}' renders literally");
                } else {
                    uint32_t declared = out_manifest.required_caps | out_manifest.optional_caps;
                    if ((declared & cap) == 0) {
                        diag.add(ManifestDiagnostic::Severity::Warning, eline, "element", "text",
                                 "template token '{{" + token + "}}' requires capability '" +
                                 capability_bit_name(cap) + "' (not declared in [capabilities])");
                    }
                    if (is_reserved_denied_token(token)) {
                        diag.add(ManifestDiagnostic::Severity::Warning, eline, "element", "text",
                                 "template token '{{" + token + "}}' is reserved and currently always renders [denied:" +
                                 capability_bit_name(cap) + "]");
                    }
                }
                pos = end + 2;
            }
        }
    }

    out_manifest.elements.erase(
        std::remove_if(out_manifest.elements.begin(), out_manifest.elements.end(),
                       [](const PluginElement& e) { return e.ignored; }),
        out_manifest.elements.end());

    if (out_manifest.elements.empty()) {
        diag.add(ManifestDiagnostic::Severity::Warning, widget_line > 0 ? widget_line : 1, "element", "",
                 "manifest has no renderable [[element]] entries");
    }

    out_manifest.warning_count = diag.warning_count();
    out_manifest.diagnostics = diag.diagnostics;
    return diag.ok;
}

bool validate_manifest_file_utf8(const std::string& path, PluginManifest& out_manifest, ManifestValidationResult& diag) {
    out_manifest = PluginManifest{};
    diag = ManifestValidationResult{};

    std::filesystem::path p = path_from_utf8(path);
    std::error_code ec;
    auto sz = std::filesystem::file_size(p, ec);
    if (!ec && sz > kMaxManifestBytes) {
        diag.add(ManifestDiagnostic::Severity::Error, 0, "", "",
                 "manifest exceeds maximum size of " + std::to_string(kMaxManifestBytes) + " bytes");
        return false;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        diag.add(ManifestDiagnostic::Severity::Error, 0, "", "",
                 "failed to open manifest file");
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string content = ss.str();
    if (content.size() > kMaxManifestBytes) {
        diag.add(ManifestDiagnostic::Severity::Error, 0, "", "",
                 "manifest exceeds maximum size of " + std::to_string(kMaxManifestBytes) + " bytes");
        return false;
    }

    bool ok = validate_manifest_text(content, out_manifest, diag);
    out_manifest.manifest_path = path;
    out_manifest.dir_path = utf8_from_path(p.parent_path());
    if (ok && !out_manifest.script_file.empty()) {
        const std::filesystem::path script_path = p.parent_path() / path_from_utf8(out_manifest.script_file);
        std::error_code sec;
        const auto ssz = std::filesystem::file_size(script_path, sec);
        if (sec) {
            diag.add(ManifestDiagnostic::Severity::Error, 0, "script", "file",
                     "script file '" + out_manifest.script_file + "' not found or unreadable");
            ok = false;
        } else if (ssz > kMaxScriptBytes) {
            diag.add(ManifestDiagnostic::Severity::Error, 0, "script", "file",
                     "script file '" + out_manifest.script_file + "' exceeds maximum size of " +
                     std::to_string(kMaxScriptBytes) + " bytes");
            ok = false;
        } else {
            std::ifstream sf(script_path, std::ios::binary);
            if (!sf) {
                diag.add(ManifestDiagnostic::Severity::Error, 0, "script", "file",
                         "failed to open script file '" + out_manifest.script_file + "'");
                ok = false;
            } else {
                std::ostringstream sss;
                sss << sf.rdbuf();
                std::string script_src = sss.str();
                if (script_src.size() > kMaxScriptBytes) {
                    diag.add(ManifestDiagnostic::Severity::Error, 0, "script", "file",
                             "script file '" + out_manifest.script_file + "' exceeds maximum size of " +
                             std::to_string(kMaxScriptBytes) + " bytes");
                    ok = false;
                } else {
                    BehaviorProgram program;
                    std::string script_err;
                    if (!compile_behavior_script(script_src, program, script_err)) {
                        diag.add(ManifestDiagnostic::Severity::Error, 0, "script", "file",
                                 "script error in '" + out_manifest.script_file + "': " + script_err);
                        ok = false;
                    }
                }
            }
        }
    }
    if (ok) {
        std::string dir_name = utf8_from_path(p.parent_path().filename());
        if (!dir_name.empty() && !out_manifest.id.empty() && dir_name != out_manifest.id) {
            diag.add(ManifestDiagnostic::Severity::Warning, 0, "widget", "id",
                     "manifest directory '" + dir_name + "' does not match [widget].id '" + out_manifest.id + "'");
        }
    }
    out_manifest.warning_count = diag.warning_count();
    out_manifest.diagnostics = diag.diagnostics;
    return ok && !diag.has_errors();
}

std::string format_manifest_diagnostics(const ManifestValidationResult& diagnostics, const std::string& path_prefix) {
    std::ostringstream out;
    for (const auto& d : diagnostics.diagnostics) {
        if (!path_prefix.empty()) {
            out << path_prefix;
            if (d.line > 0) out << ":" << d.line;
            out << ": ";
        } else if (d.line > 0) {
            out << "line " << d.line << ": ";
        }
        out << (d.severity == ManifestDiagnostic::Severity::Error ? "error: " : "warning: ")
            << section_key_label(d) << d.message << "\n";
    }
    return out.str();
}

std::string first_manifest_error(const ManifestValidationResult& diagnostics) {
    for (const auto& d : diagnostics.diagnostics) {
        if (d.severity == ManifestDiagnostic::Severity::Error) {
            return (d.line > 0 ? "line " + std::to_string(d.line) + ": " : std::string()) + d.message;
        }
    }
    for (const auto& d : diagnostics.diagnostics) {
        if (d.severity == ManifestDiagnostic::Severity::Warning) {
            return (d.line > 0 ? "line " + std::to_string(d.line) + ": " : std::string()) + d.message;
        }
    }
    return "manifest validation failed";
}

}  // namespace wde
