#pragma once

#include <stdint.h>
#include <string>
#include <unordered_map>

namespace wde {

struct WidgetSavedState {
    std::string id;
    int32_t x = 40;
    int32_t y = 40;
    int32_t w = 0;
    int32_t h = 0;
    bool has_pos = false;
    bool has_size = false;
    bool enabled = true;
    uint32_t flags = 0;
    bool has_flags = false;
    float opacity = 1.0f;
    uint32_t granted_caps = 0;
    bool has_grants = false;
    uint32_t user_flags = 0;
    bool has_user_flags = false;
    std::string monitor_id;
};

// Generalized per-ID INI state store: [widget.<id>] sections.
class StateStore {
public:
    bool load(const std::string& path_utf8);
    bool save(const std::string& path_utf8) const;

    const WidgetSavedState* get(const std::string& id) const;
    void set(const WidgetSavedState& state);
    size_t count() const { return entries_.size(); }

    const std::string& loaded_path() const { return path_; }

private:
    std::string path_;
    std::unordered_map<std::string, WidgetSavedState> entries_;
};

}  // namespace wde
