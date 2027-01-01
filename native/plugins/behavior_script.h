#pragma once

#include "manifest_contract.h"

#include <memory>
#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace wde {

enum class BehaviorType {
    Number = 0,
    String = 1,
    Bool = 2
};

struct BehaviorValue {
    BehaviorType type = BehaviorType::Number;
    double number = 0.0;
    std::string str;
    bool boolean = false;

    static BehaviorValue make_number(double v);
    static BehaviorValue make_string(std::string v);
    static BehaviorValue make_bool(bool v);

    double as_number() const;
    bool as_bool() const;
    std::string as_string() const;
};

// Per-element runtime overrides written by a behavior script. Only elements
// with a non-empty id can be targeted. Unknown property names are stored but
// ignored while building the scene, so scripts remain forward-compatible.
struct BehaviorOverride {
    bool visible = true;
    std::unordered_map<std::string, BehaviorValue> props;
};

struct BehaviorData {
    int32_t year = 2026, month = 1, day = 1;
    int32_t hour = 0, minute = 0, second = 0;
    int32_t cpu_pct = 0, ram_pct = 0, ram_used_mb = 0, ram_total_mb = 0;
    int32_t battery_pct = 100, battery_charging = 1, has_battery = 0;
    int32_t net_down_kbps = 0, net_up_kbps = 0;
    bool dark_mode = true;
    int32_t frame_w = 0, frame_h = 0;
};

struct BehaviorProgramImpl;

struct BehaviorProgram {
    std::shared_ptr<BehaviorProgramImpl> impl;
    bool valid() const { return impl != nullptr; }
};

struct BehaviorContext {
    const PluginManifest* manifest = nullptr;
    BehaviorData data;
    uint64_t now_ms = 0;
    bool initialized = false;
    std::unordered_map<std::string, BehaviorOverride> overrides;
    std::unordered_map<std::string, BehaviorValue> vars;
    std::string last_error;
    uint32_t* denied_attempts = nullptr;
};

// Compiles an in-process capability-restricted .hscript source document. On failure error_out contains
// a human-readable message with a line number.
bool compile_behavior_script(const std::string& source, BehaviorProgram& out_program, std::string& error_out);

// Executes top-level initialization once, then invokes handler_name if defined.
// Missing handlers are treated as successful no-ops. Runtime errors (type
// errors, undefined variables, step-budget exhaustion) return false and set
// ctx.last_error without throwing or touching the host process.
bool run_behavior_handler(const BehaviorProgram& program, BehaviorContext& ctx,
                          const std::string& handler_name, const std::vector<BehaviorValue>& args);

const BehaviorOverride* find_behavior_override(const BehaviorContext& ctx, const std::string& element_id);
void reset_behavior_context(BehaviorContext& ctx, const PluginManifest* manifest, uint32_t* denied_attempts);
std::string truncate_utf8_bytes(const std::string& s, size_t max_bytes);

}  // namespace wde
