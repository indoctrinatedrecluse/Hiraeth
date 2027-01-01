#include "state_store.h"
#include "../providers/sys_metrics.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <vector>

namespace wde {
namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool parse_i32(const std::string& s, int32_t& out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (errno == ERANGE || end == s.c_str() || *end != '\0') return false;
    if (v < std::numeric_limits<int32_t>::min() || v > std::numeric_limits<int32_t>::max()) return false;
    out = static_cast<int32_t>(v);
    return true;
}

bool parse_u32(const std::string& s, uint32_t& out) {
    if (s.empty() || s[0] == '-') return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
    if (errno == ERANGE || end == s.c_str() || *end != '\0') return false;
    if (v > std::numeric_limits<uint32_t>::max()) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool parse_f32(const std::string& s, float& out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (errno == ERANGE || end == s.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool is_safe_section_id(const std::string& id) {
    if (id.empty() || id.size() > 128) return false;
    for (unsigned char c : id) {
        if (c <= 0x20 || c == 0x7f || c == '[' || c == ']' || c == '=') return false;
    }
    return true;
}

std::string sanitize_value(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back((c == '\r' || c == '\n' || c == 0x7f) ? ' ' : static_cast<char>(c));
    }
    return out;
}

}  // namespace

bool StateStore::load(const std::string& path_utf8) {
    if (path_utf8.empty()) return false;
    std::string text;
    const bool read_ok = sys_read_file_all_utf8(path_utf8, text);
    if (!read_ok) {
        if (sys_file_exists_utf8(path_utf8)) {
            // Existing but unreadable/oversized/corrupt file: keep prior in-memory state and path.
            return false;
        }
        // Fresh install: missing file is an empty store and can be saved on exit.
        path_ = path_utf8;
        entries_.clear();
        return true;
    }

    std::unordered_map<std::string, WidgetSavedState> parsed;
    std::istringstream iss(text);
    std::string line;
    WidgetSavedState* cur = nullptr;

    while (std::getline(iss, line)) {
        std::string c = trim(line);
        if (c.empty() || c[0] == '#') continue;
        if (c.front() == '[' && c.back() == ']') {
            std::string sec = trim(c.substr(1, c.size() - 2));
            const std::string prefix = "widget.";
            if (sec.rfind(prefix, 0) == 0 && sec.size() > prefix.size()) {
                std::string id = sec.substr(prefix.size());
                if (is_safe_section_id(id)) {
                    auto& entry = parsed[id];
                    entry.id = id;
                    cur = &entry;
                } else {
                    cur = nullptr;
                }
            } else {
                cur = nullptr;
            }
            continue;
        }
        if (cur == nullptr) continue;
        const size_t eq = c.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(c.substr(0, eq));
        const std::string val = trim(c.substr(eq + 1));

        if (key == "x") { int32_t v = 0; if (parse_i32(val, v)) { cur->x = v; cur->has_pos = true; } }
        else if (key == "y") { int32_t v = 0; if (parse_i32(val, v)) { cur->y = v; cur->has_pos = true; } }
        else if (key == "w") { int32_t v = 0; if (parse_i32(val, v) && v > 0) cur->w = v; cur->has_size = (cur->w > 0 && cur->h > 0); }
        else if (key == "h") { int32_t v = 0; if (parse_i32(val, v) && v > 0) cur->h = v; cur->has_size = (cur->w > 0 && cur->h > 0); }
        else if (key == "enabled") { cur->enabled = (val == "1" || val == "true"); }
        else if (key == "flags") { uint32_t v = 0; if (parse_u32(val, v)) { cur->flags = v; cur->has_flags = true; } }
        else if (key == "opacity") { float v = 1.0f; if (parse_f32(val, v)) cur->opacity = std::clamp(v, 0.1f, 1.0f); }
        else if (key == "granted_caps") { uint32_t v = 0; if (parse_u32(val, v)) { cur->granted_caps = v; cur->has_grants = true; } }
        else if (key == "user_flags") { uint32_t v = 0; if (parse_u32(val, v)) { cur->user_flags = v; cur->has_user_flags = true; } }
        else if (key == "monitor_id") { cur->monitor_id = val; }
    }
    path_ = path_utf8;
    entries_ = std::move(parsed);
    return true;
}

bool StateStore::save(const std::string& path_utf8) const {
    const std::string& target = path_utf8.empty() ? path_ : path_utf8;
    if (target.empty()) return false;

    std::vector<std::string> keys;
    keys.reserve(entries_.size());
    for (const auto& kv : entries_) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());

    std::ostringstream oss;
    oss << "# Hiraeth unified per-widget state store (v1)\n";
    for (const auto& k : keys) {
        const auto& e = entries_.at(k);
        if (!is_safe_section_id(e.id)) continue;
        oss << "\n[widget." << e.id << "]\n";
        oss << "x=" << e.x << "\n";
        oss << "y=" << e.y << "\n";
        if (e.has_size && e.w > 0 && e.h > 0) {
            oss << "w=" << e.w << "\n";
            oss << "h=" << e.h << "\n";
        }
        oss << "enabled=" << (e.enabled ? 1 : 0) << "\n";
        oss << "flags=" << e.flags << "\n";
        const float safe_opacity = std::isfinite(e.opacity) ? std::clamp(e.opacity, 0.1f, 1.0f) : 1.0f;
        oss << "opacity=" << safe_opacity << "\n";
        if (e.has_grants) oss << "granted_caps=" << e.granted_caps << "\n";
        if (e.has_user_flags) oss << "user_flags=" << e.user_flags << "\n";
        if (!e.monitor_id.empty()) oss << "monitor_id=" << sanitize_value(e.monitor_id) << "\n";
    }
    const std::string out = oss.str();
    return sys_write_file_utf8(
        reinterpret_cast<const uint8_t*>(target.data()), static_cast<uint32_t>(target.size()),
        reinterpret_cast<const uint8_t*>(out.data()), static_cast<uint32_t>(out.size()));
}

const WidgetSavedState* StateStore::get(const std::string& id) const {
    auto it = entries_.find(id);
    return (it != entries_.end()) ? &it->second : nullptr;
}

void StateStore::set(const WidgetSavedState& state) {
    if (!is_safe_section_id(state.id)) return;
    entries_[state.id] = state;
}

}  // namespace wde
