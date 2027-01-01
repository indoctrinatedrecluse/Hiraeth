# Hiraeth Widget Format Contract (`widget.toml` v1)

Every declarative Hiraeth widget lives in its own directory under `plugins/<id>/widget.toml` and runs inside the native **in-process capability-restricted scripting runtime** — no arbitrary native code is executed. Its protections are capability checks, execution budgets, recursion limits, resource limits, and constrained host APIs. This is an embedded interpreter with a restricted language and host API, **not an OS-enforced isolation boundary**; plugin authors must not mistake interpreter restrictions for process isolation. This document is the contract enforced by the shared validator at [native/plugins/manifest_contract.h](native/plugins/manifest_contract.h) / [manifest_contract.cpp](native/plugins/manifest_contract.cpp), which is used by the runtime, the standalone validator CLI, packaging/install scripts, and tests.

**Fixed file conventions (v1):** the manifest filename must be exactly `widget.toml` inside each `plugins/<id>/` directory, optional behavior scripts use the `.hscript` extension, and distributed bundles use the `.hwidget` extension. The loader only discovers `widget.toml`; directory-mode validator scans and the installer require that exact filename. Other manifest filenames or archive extensions are not part of v1. A `.hscript` file is referenced from `[script]` and must be a plain basename stored next to `widget.toml` (no subdirectories or path traversal).

Loading and safety rules remain strict while visual composition and event-driven behavior stay open for extension: widgets compose arbitrary visuals from the element list and may attach an optional `.hscript` that runs in the in-process capability-restricted scripting runtime and updates element properties in response to ticks and user clicks.

## Minimal Example

```toml
[widget]
id = "minimal-clock"
name = "Minimal Clock"
version = "0.1.0"
schema_version = 1

[window]
x = 560
y = 40
width = 240
height = 88
transparent = true
click_through = false
always_on_top = false
resizable = true
frame = "minimal"
backdrop = "none"

[render]
refresh_ms = 1000

[capabilities]
required = ["clock"]
optional = []

[[element]]
type = "grad_rect"
x = 4
y = 4
w = 232
h = 80
radius = 14
color = [0.08, 0.12, 0.18, 0.85]
color1 = [0.04, 0.07, 0.12, 0.90]

[[element]]
type = "text"
x = 20
y = 30
font_size = 28
color = [0.95, 0.98, 1.0, 0.98]
text = "{{time}}"
```

## Syntax Rules

- Line-oriented TOML subset: `[section]`, `[[element]]`, `key = value`, blank lines, and `#` comments outside quoted strings.
- All strings must be double-quoted `"..."`; escapes `\"`, `\\`, `\n`, `\t` are supported. Unescaped embedded quotes or trailing garbage after the closing quote are **errors**.
- Numbers must be complete, finite decimal/floating-point literals (no trailing garbage, no `nan`/`inf`).
- Booleans must be `true` or `false`.
- Arrays use brackets: `["a", "b"]`, `[1, 2, 3]` / `[r, g, b]` / `[r, g, b, a]`.
- A leading UTF-8 BOM is accepted and stripped.
- Unknown sections, keys, and capability names are ignored with a **warning**; malformed lines, wrong types, and missing required fields are **errors**.
- A manifest file above **1 MiB** is rejected.

## Diagnostic Severity

| Severity | Meaning | Runtime behavior |
|---|---|---|
| Error | Manifest violates the loading contract (identity, schema, missing required fields, malformed syntax, duplicate id, invalid script file or script syntax error, duplicate/missing zone or element id) | Plugin is rejected; loader lists it under **Issues** with the first error summary |
| Warning | Valid manifest with a clamped/ignored value, unknown UI extension, or advisory issue | Plugin loads; warning count is shown in the Manager Panel (`W:N`) |

Clamping/normalization is always a warning: the runtime loads the clamped value (`width`, `height`, `refresh_ms`, `font_size`, `opacity`, RGBA channels to `0..1`, text truncation). Unknown **UI** values (frame/backdrop style, element types, metric bindings) also degrade to safe fallbacks with warnings instead of rejecting the widget.

## Sections

### `[widget]`

| Key | Type | Required | Rules / Default |
|---|---|---|---|
| `id` | string | Yes | Must match `[A-Za-z0-9_.-]{1,64}` and not be `.` or `..`. Keys the per-widget state store (`[widget.<id>]`). Should match the containing folder name (mismatch is a warning). |
| `name` | string | No | Display name; defaults to `id`. |
| `version` | string | No | `[A-Za-z0-9_.+-]{1,32}`; defaults to `0.1.0`. |
| `schema_version` | integer | Yes (recommended) | Must be `1`. Missing emits a warning and assumes `1`; any other value is an error. |

### `[window]`

Width/height are **logical pixels** scaled automatically per monitor DPI.

| Key | Type | Default | Rules |
|---|---|---|---|
| `x`, `y` | integer | `40`, `40` | Initial logical position. |
| `width`, `height` | integer | `260`, `96` | Clamped to `64..1600` and `48..1200` (out-of-range is a warning). |
| `transparent` | bool | `true` | Per-pixel premultiplied alpha window. |
| `click_through` | bool | `false` | Hard click-through (`WS_EX_TRANSPARENT`). Recover with `Ctrl+Alt+Shift+R`, the tray/menu reset, or the Manager Panel. |
| `always_on_top` | bool | `false` | Topmost z-order. |
| `resizable` | bool | `true` | Enables resize handles; minimum logical size is `120x64`. |
| `frame` | string | `"glass"` | One of `"glass"`, `"glow"`, `"pill"`, `"minimal"`, `"none"`; frame geometry tracks live resized dimensions. Unknown values warn and fall back to `"glass"`. |
| `backdrop` | string | `"none"` | One of `"none"`, `"acrylic"`, `"mica"` (DWM; Win11 22H2+). Unknown values warn and fall back to `"none"`. |

### `[render]`

| Key | Type | Default | Rules |
|---|---|---|---|
| `refresh_ms` | integer | `1000` | Clamped to `100..86400000` ms (out-of-range is a warning). Honored per plugin at render time: the host scheduler wakes at the minimum enabled plugin refresh interval (bounded below by `kMinRefreshMs = 100` ms) and each plugin presents only when its own interval has elapsed. |

### `[capabilities]`

```toml
[capabilities]
required = ["clock", "system.metrics"]
optional = ["battery"]
```

Known capability names: `clock`, `system.metrics`, `battery`, `filesystem.read`, `network`, `media`, `process`. Unknown names and duplicate entries are ignored with a warning; declaring the same capability in both lists warns. A template token whose capability is not declared in `required` or `optional` warns.

Default grant policy:

- **Auto-granted when declared:** `clock`, `system.metrics`, `battery` (safe read-only).
- **Explicit grant required:** `filesystem.read`, `network`, `media`, `process`.
- The Manager Panel `CAPS` toggle only grants/revokes the three safe capabilities. High-risk capabilities require explicit per-capability API grants.

### `[script]`

Optional behavior script attached to the widget. The referenced file must exist next to `widget.toml`, be at most **64 KiB**, and compile cleanly; otherwise validation fails with an error (missing/unreadable/oversized script or a script syntax error with line number).

| Key | Type | Required | Rules |
|---|---|---|---|
| `file` | string | Yes (when `[script]` is present) | Plain basename matching `[A-Za-z0-9_.-]{1,64}` ending in `.hscript` (for example `"behavior.hscript"`). Paths, absolute names, and other extensions are errors. |

```toml
[script]
file = "behavior.hscript"
```

### `[[zone]]`

Optional interactive hit region over the widget's logical coordinate space. Zones are registered as ABI button hit zones; clicking inside one invokes the script's `on_click(zone, x, y)` handler with logical widget coordinates. Up to **16** zones per widget. Clicking outside all zones keeps the normal drag, resize, and context-menu behavior.

| Key | Type | Required | Rules |
|---|---|---|---|
| `id` | string | Yes | Unique within the widget; must match `[A-Za-z0-9_.-]{1,32}` and not be `.` or `..`. Duplicate or missing ids are errors. |
| `x`, `y` | integer | No | Logical offset in the widget client area (default `0`). |
| `w`, `h` | integer | No | Logical region size. Non-positive `w`/`h` emits a warning and the runtime ignores that zone. |

```toml
[[zone]]
id = "toggle"
x = 12
y = 12
w = 48
h = 28
```

## Element Types (`[[element]]`)

Maximum **64** elements per widget (an additional `[[element]]` is an error). `type` is required and must be a quoted string; a missing `type` is an error. Every element may declare an optional `id` string (`[A-Za-z0-9_.-]{1,32}`, not `.`/`..`) that makes it addressable from a behavior script; ids must be unique among non-ignored elements (duplicates and invalid formats are errors). Unknown element `type` values are **forward-compatible**: they emit a warning and are ignored/excluded from the renderable element list rather than rejecting the widget. Every element supports optional `opacity = 0.0..1.0` (clamped with warning) and `clip = [x, y, w, h]` (scissor rectangle, 4 numbers). Unknown element keys warn.

| `type` | Fields |
|---|---|
| `round_rect` | `x`, `y`, `w`, `h`, `radius`, `color`, optional `border_w`, `color1` (border RGBA) |
| `grad_rect` | `x`, `y`, `w`, `h`, `radius`, `color` (top), `color1` (bottom) |
| `line` | `x`, `y`, `x1`, `y1`, `thickness`, `color` |
| `bar` | `x`, `y`, `w`, `h`, `radius`, `color`, `value` (`"cpu"`, `"ram"`, or `"battery"`; missing value warns) |
| `ring` | `x` (cx), `y` (cy), `radius`, `thickness`, `start_deg`, `sweep_deg`, optional `value` (`"cpu"`/`"ram"`/`"battery"`, overrides sweep), `color` |
| `text` | `x`, `y`, `font_size` (`6..96`, clamped with warning), `color`, `text` (template string, max `256` bytes; longer text warns and is truncated at runtime without splitting UTF-8) |

Field details:

- Numeric fields default to `0` except `thickness = 1`, `start_deg = 0`, `sweep_deg = 360`, `font_size = 13`, `opacity = 1`.
- `color` / `color1` accept 3 or 4 numbers; missing alpha defaults to `1` for `color` and `0` for `color1`. Channels outside `0..1` are clamped to `0..1` with a warning.
- `value` on `bar`/`ring` accepts `""`, `"cpu"`, `"ram"`, or `"battery"`; unknown metric names warn and are ignored (empty binding).
- `round_rect` / `bar` with non-positive `w` or `h` warn.

## Capabilities & Template Tokens

| Capability | Tokens / Values | Default Grant |
|---|---|---|
| `clock` | `{{time}}`, `{{date}}`, `{{theme}}` (`dark`/`light`) | Auto-granted if declared (`{{theme}}` otherwise renders `[denied:clock]`) |
| `system.metrics` | `{{cpu}}`, `{{ram}}`, `{{ram_used}}`, `{{ram_total}}`, `{{net_down}}`, `{{net_up}}`, `value = "cpu"\|"ram"` | Auto-granted if declared |
| `battery` | `{{battery}}`, `value = "battery"` | Auto-granted if declared |
| `filesystem.read` | Reserved (host-mediated) | Denied by default |
| `network` | `{{network.status}}`, `{{network.ip}}` | Reserved; currently always renders `[denied:network]` (validator warns) |
| `media` | Reserved (SMTC) | Denied by default |
| `process` | `{{process.exec}}` | Reserved; currently always renders `[denied:process]` (validator warns) |

Additional validation of `text` templates:

- Unknown tokens (`{{foo}}`) warn and render literally as `{{foo}}`.
- Unterminated `{{` warns.
- A known token whose capability is not declared in `[capabilities]` warns.
- Denied capability tokens increment the plugin's denied-attempt counter (`D:N` in the Manager Panel) each time they are evaluated.

## Behavior Scripting (`.hscript`)

A widget can attach a small `.hscript` for event-driven behavior comparable to a Rainmeter skin script, executed by the in-process capability-restricted scripting runtime without executing native code or exposing the operating system. The script is declarative-adjacent: it cannot draw directly, but it can override properties of elements declared in `widget.toml` and read capability-gated host data.

```toml
[widget]
id = "cpu-toggle"
name = "CPU Toggle"
version = "0.1.0"
schema_version = 1

[capabilities]
required = ["clock", "system.metrics"]

[script]
file = "behavior.hscript"

[[element]]
id = "card"
type = "round_rect"
x = 0
y = 0
w = 220
h = 72
radius = 14
color = [0.08, 0.12, 0.18, 0.90]

[[element]]
id = "bar"
type = "bar"
x = 16
y = 48
w = 188
h = 8
radius = 4
color = [0.40, 0.80, 0.95, 1.0]

[[element]]
id = "label"
type = "text"
x = 16
y = 14
font_size = 16
color = [0.95, 0.98, 1.0, 1.0]
text = "CPU"

[[zone]]
id = "toggle"
x = 0
y = 0
w = 220
h = 72
```

```text
# behavior.hscript
let clicks = 0

fn on_load() {
  set_text("label", "CPU ready")
}

fn on_tick(now) {
  set_value("bar", get("cpu"))
}

fn on_click(zone, x, y) {
  if zone == "toggle" {
    clicks = clicks + 1
    set_text("label", "clicks: " + str(clicks))
    set_opacity("card", 1.0 - 0.25 * (clicks % 2))
  }
}
```

### Language

- Comments: `# ...` and `// ...` to end of line. Optional UTF-8 BOM. Statements are separated by newlines or `;`.
- Literals: numbers, `true` / `false`, and single- or double-quoted strings (escapes `\n`, `\t`, `\r`, `\\`, `\"`, `\'`).
- Declarations: `let name = expr` (top-level declarations persist across events; declarations inside functions are local). Assignment `name = expr` updates an existing variable or creates one in the current scope.
- Control flow: `if cond { ... } else if cond { ... } else { ... }` and `while cond { ... }`.
- Functions: `fn name(a, b) { ... }` with `return expr`. Recursion and calls are bounded.
- Operators: `+ - * / %`, `== != < <= > >=`, `&& || !`, unary `-`, parentheses. `+` concatenates when either operand is a string; division/modulo by zero yields `0`.
- Handlers (all optional; missing handlers are no-ops):
  - `on_load()` — runs once when the plugin is scanned/reloaded, before the first tick.
  - `on_tick(now_ms)` — runs before each scene build; `now_ms` is the host monotonic tick in milliseconds (`now()` also returns it).
  - `on_click(zone, x, y)` — runs when the user clicks a `[[zone]]`; `zone` is the zone id and `x`/`y` are logical widget coordinates.

### Element Overrides

Setters target elements by their manifest `id`. Unknown ids are ignored safely and return `false`. Setters are allowed only in handlers or top-level code, and unknown property names are stored but ignored at build time so newer scripts stay forward-compatible with older runtimes.

| Builtin | Effect |
|---|---|
| `set_text(id, string)` | Overrides a `text` element's rendered text (UTF-8 truncated to 256 bytes, bypassing `{{token}}` resolution). |
| `set_visible(id, bool)` | Hides/shows the element; hidden elements are skipped before drawing. |
| `set_opacity(id, n)` | Sets `opacity`, clamped to `0..1`. |
| `set_value(id, n)` | Sets `bar`/`ring` fill percentage, clamped to `0..100`; overrides the manifest metric binding (`ring` maps 100 -> 360 degrees of sweep). |
| `set_pos(id, x, y)` / `set_size(id, w, h)` | Updates element position/size in logical pixels. |
| `set_color(id, r, g, b [, a])` / `set_color1(id, r, g, b [, a])` | Sets RGBA channels (`0..1`, alpha defaults to `1`); `set_color1` targets the secondary/border color used by `round_rect`/`grad_rect`. |
| `set_prop(id, name, value)` | Generic property override; supported numeric keys are `x`, `y`, `w`, `h`, `x1`, `y1`, `thickness`, `start_deg`, `sweep_deg`, `radius`, `border_w`, `font_size` (`6..96`), `opacity` (`0..1`), `r`/`g`/`b`/`a`, `r1`/`g1`/`b1`/`a1`, and `value` (`0..100`); `text` accepts a string. |
| `set_var(name, value)` / `get_var(name [, default])` | Explicit persistent script-variable access (default `0`). Top-level `let` variables are also persistent. |

### Capability-Gated Data

`get(name)` reads host data only when the corresponding capability is granted. Numeric keys return `0` and string keys return `""` when denied; every denied call increments the plugin's `D:N` counter. `network.ip`, `network.status`, and `process.exec` are always denied until host-mediated providers exist.

| `get(name)` key | Returns | Required capability |
|---|---|---|
| `time`, `date`, `theme` | `"HH:MM:SS"`, `"YYYY-MM-DD"`, `"dark"`/`"light"` | `clock` |
| `hour`, `minute`, `second`, `year`, `month`, `day`, `dark` | numbers (`dark` is `1` or `0`) | `clock` |
| `cpu`, `ram`, `ram_used`, `ram_total`, `net_down`, `net_up` | numbers (percent / MB / KB/s) | `system.metrics` |
| `battery`, `battery_charging`, `has_battery` | numbers (`battery` percent, `1`/`0` flags) | `battery` |
| `network.ip`, `network.status`, `process.exec` | always denied (`""`) | reserved |

Other builtins: `now()`, `min(a, ...)`, `max(a, ...)`, `clamp(x, lo, hi)`, `abs(x)`, `floor(x)`, `round(x)`, `ceil(x)`, `sqrt(x)`, `sin(x)`, `cos(x)`, `pow(a, b)`, `lerp(a, b, t)`, `str(v)`, `num(v)`, `len(s)`. There are no filesystem, network, process, or native-call builtins.

### In-Process Capability-Restricted Scripting Runtime, Limits & Lifecycle

This runtime is an embedded interpreter inside the host process, **not an OS-enforced isolation boundary**. Its protections are capability checks, execution budgets, recursion limits, resource limits, and constrained host APIs; plugin authors must not mistake these interpreter restrictions for process isolation.

- Script source is capped at **64 KiB**; compilation is bounded by 16384 tokens, 4096 AST nodes, 64 nesting depth, 32 call depth, 16 parameters/arguments, 128 variables, 32-character identifiers/property names, and 1024-byte string literals.
- Execution is step-budgeted (`20000` evaluation steps per event) so infinite loops terminate with a runtime error instead of hanging the host. Runtime errors set the behavior context's `last_error` and do not crash the host; the last successful overrides remain active.
- Syntax errors are reported by the shared validator with line numbers (`[script.file] script error in 'file.hscript': line N: message`) and reject the manifest.
- On a valid manifest reload (including via `Reload All` or hot reload), the script is recompiled, its variable/override state is reset, and `on_load()` runs again. Script edits take effect when the manifest is rescanned/reloaded.

## Validation CLI (Shared Single Source of Truth)

The validator CLI is built alongside the native library as `build/native/wde_validate_manifest.exe`:

```powershell
# Validate one manifest
.\build\native\wde_validate_manifest.exe .\plugins\minimal-clock\widget.toml

# Validate one plugin directory (looks for widget.toml inside)
.\build\native\wde_validate_manifest.exe .\plugins\minimal-clock

# Validate every plugin directory under a plugins root
.\build\native\wde_validate_manifest.exe .\plugins

# Only report errors/failures (suppress OK and warning lines)
.\build\native\wde_validate_manifest.exe --quiet .\plugins
```

- Exit code `0`: all manifests valid (warnings allowed).
- Exit code `1`: at least one manifest failed validation (or path/target missing).
- Exit code `2`: usage error.
- Diagnostic format: `path:line: error|warning: [section.key] message`.
- `wde_hardening_tests` and CTest also run the validator against the shipped `plugins/` root.

## Loader Behavior & Manager Panel

The Widget Manager Panel (`Ctrl+Alt+Shift+M`) is the loader UI and uses the same diagnostics:

- **Filter tabs:** `All`, `Plugins`, `Built-in`, `Issues`. The Issues tab lists rejected manifests (folder name + first error summary). `Reload All` rescans the plugins directory.
- **Widget rows:** status dot, name, and metadata (`BUILT-IN` or `id v<version> • <N>el`, plus `D:N` denied-attempt and `W:N` warning counters when non-zero). Columns: `ON/OFF`, `CT`, `TOP`, `ALPHA`, `CAPS`, and `DIR` (opens that plugin's folder in Explorer).
- **Footer:** `Open Folder` opens the plugins root; `Reload All`; `Reset Pos`; `Reset CT`; `Quit`; and the `Autostart: ON/OFF` toggle with a loaded/issue status summary (`N plugins loaded • no manifest issues` or `• N invalid manifest(s) - see Issues`).
- **Deterministic scanning & duplicate IDs:** plugin folders are scanned in sorted order. If two valid manifests declare the same `[widget].id`, the first folder wins deterministically and the duplicate folder is listed under **Issues** instead of replacing or colliding with the loaded widget.
- **Invalid manifests** are skipped at scan time and recorded as issues instead of disappearing silently. Fixing the file and clicking `Reload All` reloads it.
- **Hot reload:** editing a loaded manifest reloads it automatically when its timestamp changes. If the edited manifest becomes invalid (including a missing/malformed script) **or changes `[widget].id`**, the last valid version stays active and an issue is recorded in the Issues tab until the file validates again with the same id. On a valid reload, the plugin's warning/issue state refreshes, behavior script state is reset with `on_load()` re-run, zones re-register, and the next render tick is immediate. Editing only a `.hscript` file also hot-reloads when its timestamp changes: behavior state is reset with `on_load()` re-run and the next render tick is immediate (last valid state is kept if the script fails to compile).
- **Per-widget custom right-click menus** for plugins provide `Edit widget.toml`, `Open Plugin Folder`, and `Hide This Widget`.
- Resizable widgets expose right/bottom/corner drag handles and persist `w`/`h`; dragged widgets snap magnetically to work-area edges and siblings.
- Global hotkeys: **`Ctrl+Alt+Shift+M`** toggles the Manager Panel; **`Ctrl+Alt+Shift+R`** resets click-through on all widgets (recovery for hard click-through widgets).

## Packaging & Distribution (`.hwidget`)

Both scripts invoke the shared validator and refuse manifests that fail with errors.

```powershell
# Validate + package + generate SHA-256 sidecar
.\tools\package_plugin.ps1 -PluginDir .\plugins\my-widget

# Verify SHA-256 + validate extracted manifest + install (the .sha256 sidecar is required)
.\tools\install_plugin.ps1 -PackagePath .\build\packages\my-widget-0.1.0.hwidget

# Uninstall
.\tools\install_plugin.ps1 -PackagePath my-widget -Uninstall
```

Package layout requirements:

- The archive contains `widget.toml` at its root, plus any `.hscript` file referenced by `[script].file` at the same root (packaging includes all files in the plugin directory automatically); extracted into `plugins/<id>/`.
- The package filename `<id>-<version>.hwidget` must use the same `<id>` as `[widget].id`; the manifest folder name should also equal `<id>`.
- Validation requires `build/native/wde_validate_manifest.exe` to exist (`tools/build.ps1` builds it). Both scripts accept `-Validator <path>` to override the auto-detected location. The validator checks script existence, size, and syntax in addition to manifest diagnostics.
- A `.sha256` sidecar (`<hash>  <filename>`) is mandatory for installation; missing or malformed sidecars and hash mismatches are rejected. **SHA-256 verifies integrity against the supplied digest — it does not authenticate the publisher.**
- Installation extracts entries explicitly into a hidden staging folder with strict path-traversal rejection, entry-count/size caps, and reparse-point checks, validates the manifest, and only then replaces `plugins/<id>/`; an invalid package leaves any existing plugin untouched and cleans up the staging folder.
- Packaging warns when a plugin declares sensitive capabilities (`process`, `network`, `filesystem.read`, `media`).

## Loading Contract vs. UI Implementation Freedom

The v1 contract deliberately separates **loading/safety rules** from **visual composition**:

- **Strict loading contract (errors reject the manifest):** fixed `widget.toml` location and `plugins/<id>/` identity, valid unique `[widget].id`, `schema_version = 1`, valid version, quoted-string/number syntax, required `[[element]].type`, element/zone quotas, unique valid element/zone ids, manifest-size limit, script filename/existence/size/syntax validation, capability enforcement, and duplicate-id / identity-change protection. These keep discovery, state keys, capability policy, and hot reload deterministic.
- **Free UI implementation (warnings degrade gracefully):** widgets compose their own visuals freely from `round_rect`, `grad_rect`, `line`, `bar`, `ring`, and `text`, any coordinates, colors, radii, opacity, clipping, and frame/backdrop choices. The runtime does not enforce a specific layout or template. Unknown keys, unknown capability/metric names, unknown frame/backdrop styles, and unknown element types never reject a valid widget; they produce diagnostics and safe fallbacks/omissions so older runtimes can still load newer designs and newer runtimes can accept older manifests.
- **Free behavior scripting (in-process capability-restricted):** an optional `.hscript` drives event handlers (`on_load`, `on_tick`, `on_click`) that override element properties while the in-process capability-restricted scripting runtime enforces capability checks, execution budgets, recursion limits, resource limits, constrained host APIs, and strict script file rules. Scripts cannot access files, network, processes, or native code, and unknown override properties are ignored instead of failing. This is an embedded interpreter rather than an OS-enforced isolation boundary; plugin authors must not mistake interpreter restrictions for process isolation.
- **Dynamic behavior:** `frame` geometry tracks live resized dimensions, `refresh_ms` throttles plugin presentation without blocking the host tick, hot reload updates visuals atomically while guarding identity, capability-gated templates re-evaluate live data on each render, and scripted element overrides, zones, and clicks update on each tick and interaction.

## Versioning & Compatibility

- `schema_version = 1` covers every key and element type in this document, the fixed `widget.toml` manifest filename, and `.hwidget` bundle extension.
- Future incompatible changes will increment `schema_version` (the runtime rejects other versions with an error).
- New optional keys should be added such that older validators emit an unknown-key warning instead of failing; new capability names, UI style values, metric bindings, and element types should likewise downgrade to warnings/safe fallbacks when unknown.
- The shared contract header is the authoritative limit table: `kMaxElementsPerPlugin = 64`, `kMaxTextLen = 256`, `kMinRefreshMs = 100`, `kMaxRefreshMs = 86400000`, window bounds `64..1600 x 48..1200`, manifest size `1 MiB`, `kMaxScriptBytes = 64 KiB`, `kMaxZonesPerPlugin = 16`, `kPluginZoneIdBase = 5000`, `kWidgetManifestFileName = "widget.toml"`, `kWidgetScriptExtension = ".hscript"`, `kWidgetPackageExtension = ".hwidget"`.

## Unified State Store (`%LOCALAPPDATA%\Hiraeth\widgets_state.cfg`)

All built-in and plugin widgets share one per-ID state file, including plugin enablement, opacity, window flags, geometry, monitor id, capability grants, and `user_flags`:

```ini
[widget.clock]
x=40
y=40
w=320
h=148
enabled=1
flags=83
opacity=1
user_flags=3
monitor_id=\\.\DISPLAY1
```

`user_flags` stores per-widget preference bitmasks (e.g., Clock's `24-Hour Format` = bit `0` and `Show Seconds` = bit `1`). State saves are written atomically via `.tmp` + `FlushFileBuffers` + `MoveFileExW`.
