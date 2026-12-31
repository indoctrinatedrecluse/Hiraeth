#include "state_store.h"
#include "../providers/sys_metrics.h"

#include <algorithm>
#include <cstdlib>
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

int32_t parse_i32(const std::string& s, int32_t fb) {
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    return (end != s.c_str()) ? static_cast<int32_t>(v) : fb;
}

uint32_t parse_u32(const std::string& s, uint32_t fb) {
    char* end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 10);
    return (end != s.c_str()) ? static_cast<uint32_t>(v) : fb;
}

float parse_f32(const std::string& s, float fb) {
    char* end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    return (end != s.c_str()) ? v : fb;
}

bool is_safe_section_id(const std::string& id) {
    if (id.empty() || id.size() > 128) return false;
    for (unsigned char c : id) {
        if (c < 0x20 || c == 0x7f || c == '[' || c == ']') return false;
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
    path_ = path_utf8;
    entries_.clear();

    uint32_t len = 0;
    std::vector<uint8_t> buf(65536, 0);
    if (!sys_read_file_utf8(reinterpret_cast<const uint8_t*>(path_utf8.data()),
                            static_cast<uint32_t>(path_utf8.size()),
                            buf.data(), static_cast<uint32_t>(buf.size()), len)) {
        return false;
    }

    std::string text(reinterpret_cast<const char*>(buf.data()), len);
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
                auto& entry = entries_[id];
                entry.id = id;
                cur = &entry;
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

        if (key == "x") { cur->x = parse_i32(val, cur->x); cur->has_pos = true; }
        else if (key == "y") { cur->y = parse_i32(val, cur->y); cur->has_pos = true; }
        else if (key == "w") { cur->w = parse_i32(val, 0); cur->has_size = (cur->w > 0); }
        else if (key == "h") { cur->h = parse_i32(val, 0); cur->has_size = (cur->h > 0); }
        else if (key == "enabled") { cur->enabled = (val == "1" || val == "true"); }
        else if (key == "flags") { cur->flags = parse_u32(val, cur->flags); cur->has_flags = true; }
        else if (key == "opacity") { cur->opacity = std::clamp(parse_f32(val, 1.0f), 0.1f, 1.0f); }
        else if (key == "granted_caps") { cur->granted_caps = parse_u32(val, 0u); cur->has_grants = true; }
        else if (key == "user_flags") { cur->user_flags = parse_u32(val, 0u); cur->has_user_flags = true; }
        else if (key == "monitor_id") { cur->monitor_id = val; }
    }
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
        oss << "opacity=" << e.opacity << "\n";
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
    if (state.id.empty()) return;
    entries_[state.id] = state;
}

}  // namespace wde
