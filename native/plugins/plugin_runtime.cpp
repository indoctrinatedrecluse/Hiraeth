#include "plugin_runtime.h"
#include "../abi/renderer_api.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

std::string strip_comment(const std::string& line) {
    bool in_quote = false;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"') in_quote = !in_quote;
        else if (line[i] == '#' && !in_quote) return line.substr(0, i);
    }
    return line;
}

std::string unquote(const std::string& s) {
    std::string t = trim(s);
    if (t.size() >= 2 && t.front() == '"' && t.back() == '"') {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

bool parse_bool(const std::string& s, bool fallback) {
    std::string t = trim(s);
    if (t == "true") return true;
    if (t == "false") return false;
    return fallback;
}

float parse_float(const std::string& s, float fallback) {
    char* end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    return (end != s.c_str()) ? v : fallback;
}

int32_t parse_int(const std::string& s, int32_t fallback) {
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    return (end != s.c_str()) ? static_cast<int32_t>(v) : fallback;
}

std::vector<std::string> parse_string_array(const std::string& s) {
    std::vector<std::string> out;
    std::string t = trim(s);
    if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
        t = t.substr(1, t.size() - 2);
    }
    std::string cur;
    bool in_q = false;
    for (char c : t) {
        if (c == '"') {
            in_q = !in_q;
            if (!in_q && !cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        } else if (in_q) {
            cur.push_back(c);
        }
    }
    return out;
}

bool parse_rgba(const std::string& s, float& r, float& g, float& b, float& a) {
    std::string t = trim(s);
    if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
        t = t.substr(1, t.size() - 2);
    }
    std::stringstream ss(t);
    std::string part;
    float vals[4]{ r, g, b, a };
    int idx = 0;
    while (std::getline(ss, part, ',') && idx < 4) {
        vals[idx] = parse_float(trim(part), vals[idx]);
        ++idx;
    }
    if (idx < 3) return false;
    r = vals[0]; g = vals[1]; b = vals[2]; a = vals[3];
    return true;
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

bool get_file_write_time(const std::string& path_utf8, FILETIME& out_ft) {
    std::wstring wp = utf8_to_wide(path_utf8);
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(wp.c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    out_ft = data.ftLastWriteTime;
    return true;
}

std::string pad2(int32_t v) {
    char b[16]{};
    std::snprintf(b, sizeof(b), "%02d", v);
    return b;
}

}  // namespace

uint32_t PluginManager::parse_cap_name(const std::string& name) {
    if (name == "clock")           return kCapClock;
    if (name == "system.metrics")  return kCapSystemMetrics;
    if (name == "filesystem.read") return kCapFilesystemRead;
    if (name == "network")         return kCapNetwork;
    if (name == "media")           return kCapMedia;
    if (name == "process")         return kCapProcess;
    if (name == "battery")         return kCapBattery;
    return kCapNone;
}

bool PluginManager::load_manifest_file(const std::string& path, PluginManifest& out, uint32_t preserve_grants, bool has_preserve) {
    std::ifstream in(utf8_to_wide(path).c_str());
    if (!in.is_open()) return false;

    PluginManifest m{};
    m.manifest_path = path;
    const size_t slash = path.find_last_of("\\/");
    m.dir_path = (slash != std::string::npos) ? path.substr(0, slash) : ".";
    get_file_write_time(path, m.last_write_time);

    std::string section;
    PluginElement* cur_elem = nullptr;
    std::string line;

    while (std::getline(in, line)) {
        std::string clean = trim(strip_comment(line));
        if (clean.empty()) continue;

        if (clean.front() == '[' && clean.back() == ']') {
            if (clean == "[[element]]") {
                if (m.elements.size() < kMaxElementsPerPlugin) {
                    m.elements.emplace_back();
                    cur_elem = &m.elements.back();
                } else {
                    cur_elem = nullptr;
                }
                section = "element";
            } else {
                section = trim(clean.substr(1, clean.size() - 2));
                cur_elem = nullptr;
            }
            continue;
        }

        const size_t eq = clean.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(clean.substr(0, eq));
        const std::string val = trim(clean.substr(eq + 1));

        if (section == "widget") {
            if (key == "id") m.id = unquote(val);
            else if (key == "name") m.name = unquote(val);
            else if (key == "version") m.version = unquote(val);
            else if (key == "schema_version") m.schema_version = static_cast<uint32_t>(std::max(1, parse_int(val, 1)));
        } else if (section == "window") {
            if (key == "x") m.x = parse_int(val, m.x);
            else if (key == "y") m.y = parse_int(val, m.y);
            else if (key == "width") m.width = std::clamp(parse_int(val, m.width), 64, 1600);
            else if (key == "height") m.height = std::clamp(parse_int(val, m.height), 48, 1200);
            else if (key == "transparent") m.transparent = parse_bool(val, m.transparent);
            else if (key == "click_through") m.click_through = parse_bool(val, m.click_through);
            else if (key == "always_on_top") m.always_on_top = parse_bool(val, m.always_on_top);
            else if (key == "resizable") m.resizable = parse_bool(val, m.resizable);
            else if (key == "frame") m.frame_style = unquote(val);
            else if (key == "backdrop") {
                std::string bm = unquote(val);
                if (bm == "acrylic") m.backdrop_mode = 1;
                else if (bm == "mica") m.backdrop_mode = 2;
                else m.backdrop_mode = 0;
            }
        } else if (section == "render") {
            if (key == "refresh_ms") m.refresh_ms = std::max<uint32_t>(kMinRefreshMs, static_cast<uint32_t>(parse_int(val, 1000)));
        } else if (section == "capabilities") {
            if (key == "required") {
                for (const auto& c : parse_string_array(val)) m.required_caps |= parse_cap_name(c);
            } else if (key == "optional") {
                for (const auto& c : parse_string_array(val)) m.optional_caps |= parse_cap_name(c);
            }
        } else if (section == "element" && cur_elem != nullptr) {
            if (key == "type") {
                std::string t = unquote(val);
                if (t == "round_rect") cur_elem->kind = ElementKind::RoundRect;
                else if (t == "grad_rect") cur_elem->kind = ElementKind::GradRect;
                else if (t == "text") cur_elem->kind = ElementKind::Text;
                else if (t == "bar") cur_elem->kind = ElementKind::Bar;
                else if (t == "line") cur_elem->kind = ElementKind::Line;
                else if (t == "ring") cur_elem->kind = ElementKind::Ring;
            } else if (key == "x") cur_elem->x = parse_float(val, cur_elem->x);
            else if (key == "y") cur_elem->y = parse_float(val, cur_elem->y);
            else if (key == "w") cur_elem->w = parse_float(val, cur_elem->w);
            else if (key == "h") cur_elem->h = parse_float(val, cur_elem->h);
            else if (key == "x1") cur_elem->x1 = parse_float(val, cur_elem->x1);
            else if (key == "y1") cur_elem->y1 = parse_float(val, cur_elem->y1);
            else if (key == "thickness") cur_elem->thickness = parse_float(val, cur_elem->thickness);
            else if (key == "start_deg") cur_elem->start_deg = parse_float(val, cur_elem->start_deg);
            else if (key == "sweep_deg") cur_elem->sweep_deg = parse_float(val, cur_elem->sweep_deg);
            else if (key == "radius") cur_elem->radius = parse_float(val, cur_elem->radius);
            else if (key == "border_w") cur_elem->border_w = parse_float(val, cur_elem->border_w);
            else if (key == "font_size") cur_elem->font_size = std::clamp(parse_float(val, 13.0f), 6.0f, 96.0f);
            else if (key == "opacity") cur_elem->opacity = std::clamp(parse_float(val, 1.0f), 0.0f, 1.0f);
            else if (key == "clip") {
                float cx = 0, cy = 0, cw = 0, ch = 0;
                if (parse_rgba(val, cx, cy, cw, ch)) {
                    cur_elem->has_clip = true;
                    cur_elem->clip_x = cx; cur_elem->clip_y = cy; cur_elem->clip_w = cw; cur_elem->clip_h = ch;
                }
            }
            else if (key == "color") parse_rgba(val, cur_elem->r, cur_elem->g, cur_elem->b, cur_elem->a);
            else if (key == "color1") parse_rgba(val, cur_elem->r1, cur_elem->g1, cur_elem->b1, cur_elem->a1);
            else if (key == "text") cur_elem->text = unquote(val);
            else if (key == "value") cur_elem->value_key = unquote(val);
        }
    }

    if (m.id.empty()) return false;
    if (m.name.empty()) m.name = m.id;

    if (has_preserve) {
        m.granted_caps = preserve_grants;
    } else {
        // Default safe grant policy: only explicitly requested safe read-only caps are auto-granted.
        m.granted_caps = (m.required_caps | m.optional_caps) & kSafeDefaultCaps;
    }

    out = std::move(m);
    return true;
}

int32_t PluginManager::scan_directory(const std::string& dir_utf8, std::string& err_out) {
    last_scan_dir_ = dir_utf8;
    plugins_.clear();

    std::wstring pattern = utf8_to_wide(dir_utf8) + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        err_out = "Plugin directory not found: " + dir_utf8;
        return 0;
    }

    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        std::wstring dname(fd.cFileName);
        if (dname == L"." || dname == L"..") continue;

        std::string sub_dir = dir_utf8 + "\\" + wide_to_utf8(dname);
        std::string manifest_path = sub_dir + "\\widget.toml";
        PluginManifest pm{};
        if (load_manifest_file(manifest_path, pm, 0, false)) {
            plugins_.push_back(std::move(pm));
        }
    } while (FindNextFileW(h, &fd));

    FindClose(h);
    std::sort(plugins_.begin(), plugins_.end(), [](const PluginManifest& a, const PluginManifest& b) {
        return a.id < b.id;
    });
    return static_cast<int32_t>(plugins_.size());
}

PluginManifest* PluginManager::get(int32_t index) {
    if (index < 0 || index >= static_cast<int32_t>(plugins_.size())) return nullptr;
    return &plugins_[static_cast<size_t>(index)];
}

const PluginManifest* PluginManager::get(int32_t index) const {
    if (index < 0 || index >= static_cast<int32_t>(plugins_.size())) return nullptr;
    return &plugins_[static_cast<size_t>(index)];
}

bool PluginManager::set_enabled(int32_t index, bool enabled) {
    auto* p = get(index);
    if (!p) return false;
    p->enabled = enabled;
    return true;
}

bool PluginManager::set_capability_grant(int32_t index, uint32_t cap_bit, bool granted) {
    auto* p = get(index);
    if (!p) return false;
    if (granted) p->granted_caps |= cap_bit;
    else p->granted_caps &= ~cap_bit;
    return true;
}

std::string PluginManager::resolve_template(PluginManifest& plugin, const std::string& tmpl, const PluginSceneData& data) {
    std::string out;
    size_t i = 0;
    while (i < tmpl.size() && out.size() < kMaxTextLen) {
        size_t open = tmpl.find("{{", i);
        if (open == std::string::npos) {
            out += tmpl.substr(i);
            break;
        }
        out += tmpl.substr(i, open - i);
        size_t close = tmpl.find("}}", open + 2);
        if (close == std::string::npos) {
            out += tmpl.substr(open);
            break;
        }
        std::string tok = trim(tmpl.substr(open + 2, close - (open + 2)));
        if (tok == "time") {
            if (plugin.granted_caps & kCapClock) {
                out += pad2(data.hour) + ":" + pad2(data.minute) + ":" + pad2(data.second);
            } else {
                plugin.denied_attempts++;
                out += "[denied:clock]";
            }
        } else if (tok == "date") {
            if (plugin.granted_caps & kCapClock) {
                out += std::to_string(data.year) + "-" + pad2(data.month) + "-" + pad2(data.day);
            } else {
                plugin.denied_attempts++;
                out += "[denied:clock]";
            }
        } else if (tok == "cpu") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                out += std::to_string(data.cpu_pct) + "%";
            } else {
                plugin.denied_attempts++;
                out += "[denied:system.metrics]";
            }
        } else if (tok == "ram") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                out += std::to_string(data.ram_pct) + "%";
            } else {
                plugin.denied_attempts++;
                out += "[denied:system.metrics]";
            }
        } else if (tok == "ram_used") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                out += std::to_string(data.ram_used_mb) + " MB";
            } else {
                plugin.denied_attempts++;
                out += "[denied:system.metrics]";
            }
        } else if (tok == "ram_total") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                out += std::to_string(data.ram_total_mb) + " MB";
            } else {
                plugin.denied_attempts++;
                out += "[denied:system.metrics]";
            }
        } else if (tok == "battery") {
            if (plugin.granted_caps & kCapBattery) {
                out += data.has_battery ? (std::to_string(data.battery_pct) + "%" + (data.battery_charging ? "+" : "")) : "AC";
            } else {
                plugin.denied_attempts++;
                out += "[denied:battery]";
            }
        } else if (tok == "net_down") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                out += std::to_string(data.net_down_kbps) + " KB/s";
            } else {
                plugin.denied_attempts++;
                out += "[denied:system.metrics]";
            }
        } else if (tok == "net_up") {
            if (plugin.granted_caps & kCapSystemMetrics) {
                out += std::to_string(data.net_up_kbps) + " KB/s";
            } else {
                plugin.denied_attempts++;
                out += "[denied:system.metrics]";
            }
        } else if (tok == "theme") {
            out += data.dark_mode ? "dark" : "light";
        } else if (tok == "network.ip" || tok == "network.status") {
            // Network capability is never auto-granted and has no direct host proxy yet.
            plugin.denied_attempts++;
            out += "[denied:network]";
        } else if (tok == "process.exec") {
            plugin.denied_attempts++;
            out += "[denied:process]";
        } else {
            out += "{" + tok + "}";
        }
        i = close + 2;
    }
    if (out.size() > kMaxTextLen) out.resize(kMaxTextLen);
    return out;
}

int32_t PluginManager::resolve_metric_percent(PluginManifest& plugin, const std::string& key, const PluginSceneData& data) {
    if (key == "cpu" || key == "ram") {
        if ((plugin.granted_caps & kCapSystemMetrics) == 0u) {
            plugin.denied_attempts++;
            return 0;
        }
        return std::clamp(key == "cpu" ? data.cpu_pct : data.ram_pct, 0, 100);
    }
    if (key == "battery") {
        if ((plugin.granted_caps & kCapBattery) == 0u) {
            plugin.denied_attempts++;
            return 0;
        }
        return std::clamp(data.battery_pct, 0, 100);
    }
    return 0;
}

bool PluginManager::build_scene_bytes(int32_t index, const PluginSceneData& data, std::vector<uint8_t>& out_bytes) {
    auto* p = get(index);
    if (!p || !p->enabled) return false;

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
    if (p->frame_style == "glow") {
        const float fw = static_cast<float>(p->width);
        const float fh = static_cast<float>(p->height);
        push_u32(out_bytes, WDE_CMD_ROUND_RECT);
        push_f32(out_bytes, 1.0f); push_f32(out_bytes, 1.0f); push_f32(out_bytes, fw - 2.0f); push_f32(out_bytes, fh - 2.0f); push_f32(out_bytes, 16.0f);
        push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
        push_f32(out_bytes, 3.0f); push_f32(out_bytes, 0.22f); push_f32(out_bytes, 0.78f); push_f32(out_bytes, 0.94f); push_f32(out_bytes, 0.35f);
        cmd_count++;
    } else if (p->frame_style == "pill") {
        const float fw = static_cast<float>(p->width);
        const float fh = static_cast<float>(p->height);
        const float rad = fh * 0.45f;
        push_u32(out_bytes, WDE_CMD_ROUND_RECT);
        push_f32(out_bytes, 2.0f); push_f32(out_bytes, 2.0f); push_f32(out_bytes, fw - 4.0f); push_f32(out_bytes, fh - 4.0f); push_f32(out_bytes, rad);
        push_f32(out_bytes, 0.07f); push_f32(out_bytes, 0.11f); push_f32(out_bytes, 0.17f); push_f32(out_bytes, 0.86f);
        push_f32(out_bytes, 1.25f); push_f32(out_bytes, 0.42f); push_f32(out_bytes, 0.72f); push_f32(out_bytes, 0.90f); push_f32(out_bytes, 0.50f);
        cmd_count++;
    } else if (p->frame_style == "minimal") {
        const float fw = static_cast<float>(p->width);
        const float fh = static_cast<float>(p->height);
        push_u32(out_bytes, WDE_CMD_ROUND_RECT);
        push_f32(out_bytes, 2.0f); push_f32(out_bytes, 2.0f); push_f32(out_bytes, fw - 4.0f); push_f32(out_bytes, fh - 4.0f); push_f32(out_bytes, 8.0f);
        push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f); push_f32(out_bytes, 0.0f);
        push_f32(out_bytes, 1.0f); push_f32(out_bytes, 0.80f); push_f32(out_bytes, 0.88f); push_f32(out_bytes, 0.96f); push_f32(out_bytes, 0.40f);
        cmd_count++;
    }

    for (const auto& el : p->elements) {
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
            int32_t pct = resolve_metric_percent(*p, el.value_key, data);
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
            if (!el.value_key.empty()) {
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
            std::string rendered = resolve_template(*p, el.text, data);
            uint32_t slen = static_cast<uint32_t>(rendered.size());
            push_u32(out_bytes, WDE_CMD_TEXT_UTF8);
            push_f32(out_bytes, el.x); push_f32(out_bytes, el.y); push_f32(out_bytes, el.font_size);
            push_f32(out_bytes, el.r); push_f32(out_bytes, el.g); push_f32(out_bytes, el.b); push_f32(out_bytes, el.a);
            push_u32(out_bytes, slen);
            uint32_t aligned = (slen + 3u) & ~3u;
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

int32_t PluginManager::check_hot_reload() {
    int32_t reloaded = 0;
    for (auto& p : plugins_) {
        FILETIME ft{};
        if (!get_file_write_time(p.manifest_path, ft)) continue;
        if (CompareFileTime(&ft, &p.last_write_time) != 0) {
            PluginManifest updated{};
            if (load_manifest_file(p.manifest_path, updated, p.granted_caps, true)) {
                updated.enabled = p.enabled;
                updated.denied_attempts = p.denied_attempts;
                p = std::move(updated);
                reloaded++;
            }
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
        << " elements=" << p->elements.size();
    return oss.str();
}

}  // namespace wde
