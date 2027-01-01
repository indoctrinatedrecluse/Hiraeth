#include "widget_docs.h"

#include <algorithm>
#include <cctype>

namespace wde {

namespace {

DocLine P(const char* text) { return DocLine{ DocLineKind::Paragraph, text }; }
DocLine B(const char* text) { return DocLine{ DocLineKind::Bullet, text }; }
DocLine C(const char* text) { return DocLine{ DocLineKind::Code, text }; }

std::vector<std::string> split_tokens(const std::string& query) {
    std::vector<std::string> tokens;
    std::string cur;
    for (unsigned char ch : query) {
        if (std::isspace(ch)) {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    if (!cur.empty()) tokens.push_back(cur);
    return tokens;
}

int count_occurrences(const std::string& haystack, const std::string& needle) {
    int count = 0;
    size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

}  // namespace

std::string widget_docs_lower_ascii(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char ch : text) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

const std::vector<DocSection>& widget_docs_sections() {
    static const std::vector<DocSection> docs = {
        {
            "start", "Quick Start",
            "Files, folders, and the fastest path from a folder to a running widget.",
            {
                P("A widget is a folder containing widget.toml and, optionally, one .hscript behavior file. The native runtime renders it; no DLLs, executables, or native code are loaded."),
                B("Create a folder plugins/<id>/ with widget.toml at its root."),
                B("Set [widget].id to the same value as the folder name (for example plugins/hello/ with id = \"hello\")."),
                B("Declare exactly one schema_version = 1 and a valid version such as 0.1.0."),
                B("Add visuals with [[element]] entries; assign unique id values to elements you want a script to control."),
                B("Add optional [[zone]] regions for clickable buttons or cards."),
                B("Attach behavior with [script] file = \"behavior.hscript\" and place that file beside widget.toml."),
                B("Watch the Issues tab in this Manager after Reload All; fix errors and the widget loads immediately."),
                C("# plugins/hello/widget.toml"),
                C("[widget]"),
                C("id = \"hello\""),
                C("name = \"Hello\""),
                C("version = \"0.1.0\""),
                C("schema_version = 1"),
                C("[[element]]"),
                C("id = \"title\""),
                C("type = \"text\""),
                C("x = 16"),
                C("y = 16"),
                C("font_size = 18"),
                C("text = \"Hello\""),
                P("Positions, sizes, and zone rectangles use logical pixels. The runtime scales each window for the monitor DPI automatically."),
            }
        },
        {
            "manifest", "Manifest Format",
            "The strict widget.toml v1 loading contract: syntax, sections, and diagnostics.",
            {
                P("widget.toml uses a small, strict line-oriented TOML subset. Blank lines and # comments are allowed. Strings must use double quotes with escapes \\\" \\\\ \\n \\t; numbers must be finite; booleans are true or false; arrays use brackets."),
                B("[widget]: id (required, [A-Za-z0-9_.-]{1,64}, not . or ..), name, version ([A-Za-z0-9_.+-]{1,32}), schema_version (must be 1)."),
                B("[window]: initial position, logical size, transparency, click-through, always-on-top, resizable, frame preset, and backdrop."),
                B("[render]: refresh_ms controls how often the widget presents, clamped to 100..86400000 ms (default 1000)."),
                B("[capabilities]: required and optional arrays of capability names. Unknown names and duplicates warn."),
                B("[script]: optional file = \"name.hscript\" selecting a sibling behavior script."),
                B("[[element]] and [[zone]] are repeatable sections; at most 64 elements and 16 zones per widget."),
                B("A manifest larger than 1 MiB is rejected. A leading UTF-8 BOM is accepted."),
                P("Errors reject the plugin and show it in the Issues tab with the first error. Warnings keep the plugin loaded and show W:N in the widget row. Unknown keys, styles, metrics, and element types warn and fall back safely so newer designs still load on older runtimes."),
            }
        },
        {
            "window", "Window & Frames",
            "Window sizing, frame presets, backdrops, and how resized windows behave.",
            {
                P("[window] controls the host window around your elements. Defaults: x=40, y=40, width=260, height=96, transparent=true, click_through=false, always_on_top=false, resizable=true, frame=\"glass\", backdrop=\"none\"."),
                B("width is clamped to 64..1600 and height to 48..1200. Out-of-range values warn."),
                B("resizable = true exposes right, bottom, and corner drag handles; minimum logical size is 120x64."),
                B("frame accepts \"glass\", \"glow\", \"pill\", \"minimal\", or \"none\". Unknown values warn and fall back to \"glass\"."),
                B("backdrop accepts \"none\", \"acrylic\", or \"mica\". Unknown values warn and fall back to \"none\"."),
                B("frame geometry follows live resized dimensions; element coordinates stay in logical pixels."),
                B("click_through = true makes the window ignore mouse input. Recover with Ctrl+Alt+Shift+R or Reset CT in this Manager."),
                C("[window]"),
                C("x = 560"),
                C("y = 40"),
                C("width = 248"),
                C("height = 112"),
                C("transparent = true"),
                C("resizable = true"),
                C("frame = \"glass\""),
                C("backdrop = \"none\""),
                P("Always-on-top is toggled per widget in the Manager row; the manager can persist window flags, opacity, position, size, and monitor in the unified state store."),
            }
        },
        {
            "elements", "Elements & UI Design",
            "Declarative drawing primitives, their fields, and forward-compatible UI freedom.",
            {
                P("Each [[element]] draws one primitive in logical pixels. type is required and double-quoted. Elements accept optional opacity (0..1) and clip = [x, y, w, h] (a scissor rectangle). Assign a unique id ([A-Za-z0-9_.-]{1,32}) to any element a script will target."),
                B("round_rect: x, y, w, h, radius, color fill, optional border_w and color1 border RGBA."),
                B("grad_rect: x, y, w, h, radius, color top RGBA, color1 bottom RGBA."),
                B("line: x, y, x1, y1, thickness, color."),
                B("bar: x, y, w, h, radius, color, optional value = \"cpu\", \"ram\", or \"battery\". A script can override its 0..100 value."),
                B("ring: x and y are the center, radius, thickness, start_deg, sweep_deg, color, optional value metric binding; script value 0..100 maps to a 0..360 degree sweep."),
                B("text: x, y, font_size (6..96, default 13), color, text template up to 256 UTF-8 bytes."),
                P("Colors accept 3 or 4 numbers (alpha defaults to 1 for color and 0 for color1); channels are clamped to 0..1. Unknown element types are warned and skipped, unknown keys warn, and malformed duplicate element ids are errors. This keeps layouts free: combine gradients, rounded cards, rings, bars, lines, clipped groups, and text in any arrangement."),
                C("[[element]]"),
                C("id = \"card\""),
                C("type = \"grad_rect\""),
                C("x = 4"),
                C("y = 4"),
                C("w = 240"),
                C("h = 104"),
                C("radius = 14"),
                C("color = [0.08, 0.12, 0.18, 0.85]"),
                C("color1 = [0.04, 0.07, 0.12, 0.90]"),
            }
        },
        {
            "capabilities", "Capabilities & Templates",
            "Which data a widget may read, how tokens resolve, and how denials are counted.",
            {
                P("Widgets declare required and optional capabilities. Both lists are requested by the plugin; unknown names warn. Safe capabilities are auto-granted when declared; sensitive capabilities require an explicit grant."),
                B("clock (auto-granted): {{time}}, {{date}}, {{theme}} (dark/light)."),
                B("system.metrics (auto-granted): {{cpu}}, {{ram}}, {{ram_used}}, {{ram_total}}, {{net_down}}, {{net_up}}, and value bindings cpu/ram."),
                B("battery (auto-granted): {{battery}} and value binding battery."),
                B("Sensitive, denied by default: filesystem.read, network, media, process. The Manager CAPS toggle only grants safe read-only capabilities."),
                B("{{network.status}}, {{network.ip}}, and {{process.exec}} are reserved and render [denied:...] until host providers exist."),
                P("Text templates resolve {{token}} on each render. Validation warns for unknown tokens (which render literally) and for tokens whose capability is not declared. A denied token renders [denied:capability] and increments the D:N counter shown on the widget row in this Manager."),
                P("Scripts use get(name) for the same data with identical capability gating; see the Scripting section for the key list."),
            }
        },
        {
            "zones", "Zones & Interaction",
            "Clickable hit regions, logical coordinates, and interaction alongside drag and menus.",
            {
                P("[[zone]] defines an interactive button rectangle inside the widget's logical coordinate space. Up to 16 zones are allowed per widget. On click, the runtime invokes the attached script's on_click(zone, x, y) handler with the zone id and logical coordinates relative to the widget."),
                B("id (required): unique within the widget, [A-Za-z0-9_.-]{1,32}, not . or ... Duplicate or missing ids are errors."),
                B("x, y, w, h: logical offsets/sizes. Non-positive width or height warns and the zone is ignored at runtime."),
                B("Zones register as button hit regions; clicking outside zones keeps normal drag, resize, and right-click menu behavior."),
                B("Right-click plugin menus include Edit widget.toml, Open Plugin Folder, and Hide This Widget."),
                B("Global hotkeys: Ctrl+Alt+Shift+M toggles this Manager; Ctrl+Alt+Shift+R resets hard click-through on every widget."),
                C("[[zone]]"),
                C("id = \"toggle\""),
                C("x = 0"),
                C("y = 0"),
                C("w = 240"),
                C("h = 104"),
                P("Zones do not draw anything; combine them with named elements that your script updates so hover/click state is visible."),
            }
        },
        {
            "script", "Behavior Scripting",
            "Event handlers, syntax, persistent state, and in-process capability-restricted runtime limits for .hscript files.",
            {
                P("Attach a sibling script with [script] file = \"behavior.hscript\". Scripts are compiled when the plugin is scanned or reloaded, and rejected with a line-numbered error if syntax or the file itself is invalid."),
                B("on_load(): runs once after scan/reload, before the first tick."),
                B("on_tick(now_ms): runs before every scene build; now_ms is the monotonic millisecond tick."),
                B("on_click(zone, x, y): runs for a clicked [[zone]] with logical coordinates."),
                B("Missing handlers are no-ops. Top-level statements run once per context and top-level let variables persist across events."),
                P("Language: # and // comments; numbers, true/false, single- or double-quoted strings; let name = expr; assignment name = expr; if / else if / else; while; fn name(a, b) { ... } and return; operators + - * / % == != < <= > >= && || ! and parentheses. + concatenates when either side is a string; division or modulo by zero yields 0."),
                C("let active = true"),
                C("fn on_load() {"),
                C("  set_text(\"title\", \"Ready\")"),
                C("}"),
                C("fn on_tick(now) {"),
                C("  set_value(\"bar\", get(\"cpu\"))"),
                C("}"),
                C("fn on_click(zone, x, y) {"),
                C("  if zone == \"toggle\" {"),
                C("    active = !active"),
                C("  }"),
                C("}"),
                P("In-process capability-restricted scripting runtime limits: script source <= 64 KiB; 16384 tokens; 4096 AST nodes; nesting <= 64; call depth <= 32; 16 arguments/parameters; 128 variables; 32-character identifiers; 1024-byte string literals; 20000 evaluation steps per event. Infinite loops stop with a runtime error instead of hanging the host. Errors set last_error and never crash the host. This is an embedded interpreter inside the host process, not an OS-enforced isolation boundary; plugin authors must not mistake interpreter restrictions for process isolation."),
                P("There are no filesystem, network, process, or native-call APIs. Only capability-gated get() reads and element setters are available. A valid reload resets variables and overrides and runs on_load() again."),
            }
        },
        {
            "setters", "Script Setters & Data",
            "Override element properties, read host data, and call built-in math/string helpers.",
            {
                P("Setters target elements by id. Unknown ids and unknown properties are ignored safely and return false, so scripts stay forward-compatible. Only elements with an id can be targeted."),
                B("set_text(id, string): override text; UTF-8 truncated to 256 bytes and bypasses template tokens."),
                B("set_visible(id, bool), set_opacity(id, 0..1), set_value(id, 0..100) for bar/ring fill."),
                B("set_pos(id, x, y), set_size(id, w, h), set_color(id, r, g, b [, a]), set_color1(id, r, g, b [, a])."),
                B("set_prop(id, name, value): numeric keys x, y, w, h, x1, y1, thickness, start_deg, sweep_deg, radius, border_w, font_size (6..96), opacity (0..1), r/g/b/a, r1/g1/b1/a1, value (0..100); text accepts a string."),
                B("set_var(name, value) and get_var(name [, default]) access persistent variables; top-level let variables also persist."),
                B("Math/string helpers: now(), min, max, clamp, abs, floor, round, ceil, sqrt, sin, cos, pow, lerp, str, num, len."),
                P("get(name) data keys, gated by granted capabilities:"),
                B("clock: time (HH:MM:SS), date (YYYY-MM-DD), theme (dark/light), hour, minute, second, year, month, day, dark (1/0)."),
                B("system.metrics: cpu, ram, ram_used, ram_total, net_down, net_up."),
                B("battery: battery, battery_charging, has_battery."),
                B("Always denied reserved keys: network.ip, network.status, process.exec. Denied calls return 0 or \"\" and increment D:N."),
                P("Property values are clamped when applied: font_size 6..96, opacity 0..1, color channels 0..1, value 0..100. Hidden elements (set_visible false) are skipped before drawing."),
            }
        },
        {
            "validation", "Validation & Reload",
            "Diagnostics, Issues, deterministic loading, hot reload, and the validator CLI.",
            {
                P("The same manifest contract validator is used by the runtime, the standalone CLI, packaging/install scripts, and tests. It parses widget.toml, checks identity/schema/elements/zones, then resolves and compiles the referenced .hscript."),
                B("Exit codes: 0 valid (warnings allowed), 1 validation failure or missing target, 2 usage error."),
                B("Diagnostic format: path:line: error|warning: [section.key] message."),
                B("Run: wde_validate_manifest.exe <widget.toml | plugin_dir | plugins_root>. Add --quiet to suppress OK/warning lines."),
                B("Errors cover bad syntax, missing/invalid identity fields, schema mismatch, duplicate/invalid ids, invalid scripts, missing/oversized scripts, and script syntax errors with line numbers."),
                B("Warnings cover clamped values, unknown keys/types/styles/metrics/capabilities, non-positive sizes/zones, and advisory issues."),
                P("Loader behavior: folders are scanned in sorted order; duplicate widget ids keep the first sorted folder and report the rest as Issues. Invalid plugins are skipped and listed in the Issues tab instead of disappearing."),
                P("Hot reload: editing a loaded widget.toml reloads automatically when its timestamp changes. If the edit is invalid or changes [widget].id, the last valid version stays active and an Issue is recorded until it validates with the same id. On a valid reload, script state resets, on_load runs, zones re-register, and the next render is immediate. Editing only a .hscript file takes effect after Reload All or touching the manifest."),
            }
        },
        {
            "package", "Packaging & Safety",
            "Distributing .hwidget bundles and the capability-restricted/forward-compatibility guarantees.",
            {
                P("Distribute widgets as .hwidget archives produced by tools/package_plugin.ps1 and installed by tools/install_plugin.ps1. Both scripts call the shared validator and refuse manifests with errors."),
                B("Archive root must contain widget.toml plus any referenced .hscript file (packaging includes all files in the plugin folder)."),
                B("Package filename is <id>-<version>.hwidget using the same id as [widget].id; a .sha256 sidecar is mandatory for installation."),
                B("Installation verifies the hash, extracts to a temporary .staging folder, validates it, then replaces plugins/<id>/."),
                B("Uninstall: tools/install_plugin.ps1 -PackagePath <id> -Uninstall."),
                P("Safety model: no native code execution; scripts run in the in-process capability-restricted scripting runtime with capability checks, execution budgets, recursion limits, resource limits, and constrained host APIs (not OS-enforced process isolation); manifests and scripts have strict size and filename limits; duplicate ids and identity changes are protected on reload."),
                P("Freedom model: strict rules protect discovery, identity, state keys, files, and capability policy. Visual design and behavior remain free through arbitrary element composition, forward-compatible unknown keys/types (warn and degrade), event-driven element overrides, zones, and hot reload."),
                C("package_plugin.ps1 -PluginDir .\\plugins\\my-widget"),
                C("install_plugin.ps1 -PackagePath .\\build\\packages\\my-widget-0.1.0.hwidget"),
            }
        }
    };
    return docs;
}

std::vector<int> widget_docs_search(const std::string& query) {
    const auto& docs = widget_docs_sections();
    const std::vector<std::string> tokens = split_tokens(query);
    std::vector<int> matches;
    if (tokens.empty()) {
        matches.reserve(docs.size());
        for (size_t i = 0; i < docs.size(); ++i) matches.push_back(static_cast<int>(i));
        return matches;
    }

    struct Ranked { int index; int score; };
    std::vector<Ranked> ranked;
    for (size_t i = 0; i < docs.size(); ++i) {
        const DocSection& sec = docs[i];
        const std::string title = widget_docs_lower_ascii(sec.title);
        const std::string summary = widget_docs_lower_ascii(sec.summary);
        std::string body;
        for (const DocLine& line : sec.lines) {
            body += widget_docs_lower_ascii(line.text);
            body.push_back('\n');
        }
        bool all = true;
        int score = 0;
        for (const std::string& tok : tokens) {
            const int t = count_occurrences(title, tok);
            const int s = count_occurrences(summary, tok);
            const int b = count_occurrences(body, tok);
            if (t + s + b == 0) {
                all = false;
                break;
            }
            score += t * 4 + s * 2 + b;
        }
        if (all) ranked.push_back(Ranked{ static_cast<int>(i), score });
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.index < b.index;
    });
    matches.reserve(ranked.size());
    for (const Ranked& r : ranked) matches.push_back(r.index);
    return matches;
}

}  // namespace wde
