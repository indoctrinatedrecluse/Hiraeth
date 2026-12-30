# Hiraeth Widget Format Specification (`widget.toml` v1)

Every declarative Hiraeth widget lives in its own subdirectory under `plugins/<id>/widget.toml` and is executed safely inside the native sandboxed runtime—no arbitrary native code execution.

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

## Sections

| Section | Fields | Notes |
|---|---|---|
| `[widget]` | `id` (required), `name`, `version`, `schema_version` (`1`) | `id` keys the unified per-widget state store (`[widget.<id>]`). |
| `[window]` | `x`, `y`, `width`, `height`, `transparent`, `click_through`, `always_on_top` | Width/height are **logical pixels** scaled automatically per monitor DPI. |
| `[render]` | `refresh_ms` (min `100`) | Clamped to protect battery/CPU. |
| `[capabilities]` | `required = [...]`, `optional = [...]` | Only `clock` and `system.metrics` are auto-granted; all others require explicit user grant. |
| `[[element]]` | See element types below | Max `64` elements per widget. |

## Element Types (`[[element]]`)

Every element also supports optional `opacity = 0.0..1.0` and `clip = [x, y, w, h]`.

| `type` | Fields |
|---|---|
| `round_rect` | `x`, `y`, `w`, `h`, `radius`, `color`, optional `border_w`, `color1` (border RGBA) |
| `grad_rect` | `x`, `y`, `w`, `h`, `radius`, `color` (top), `color1` (bottom) |
| `line` | `x`, `y`, `x1`, `y1`, `thickness`, `color` |
| `bar` | `x`, `y`, `w`, `h`, `radius`, `color`, `value` (`"cpu"` or `"ram"`) |
| `ring` | `x` (cx), `y` (cy), `radius`, `thickness`, `start_deg`, `sweep_deg` (or `value = "cpu"\|"ram"`), `color` |
| `text` | `x`, `y`, `font_size` (`6..96`), `color`, `text` (template, max `256` bytes) |

## Capabilities & Template Tokens

| Capability | Tokens / Values | Default Grant |
|---|---|---|
| `clock` | `{{time}}`, `{{date}}` | Auto-granted if declared |
| `system.metrics` | `{{cpu}}`, `{{ram}}`, `{{ram_used}}`, `{{ram_total}}`, `value = "cpu"\|"ram"` | Auto-granted if declared |
| `filesystem.read` | Reserved (host-mediated) | Denied by default |
| `network` | `{{network.status}}`, `{{network.ip}}` | Denied by default (`[denied:network]`) |
| `media` | Reserved (SMTC) | Denied by default |
| `process` | `{{process.exec}}` | Denied by default (`[denied:process]`) |

## Packaging & Distribution (`.hwidget`)

```powershell
# Package + generate SHA-256 sidecar
.\tools\package_plugin.ps1 -PluginDir .\plugins\my-widget

# Verify SHA-256 + install
.\tools\install_plugin.ps1 -PackagePath .\build\packages\my-widget-0.1.0.hwidget

# Uninstall
.\tools\install_plugin.ps1 -PackagePath my-widget -Uninstall
```

## Unified State Store (`%LOCALAPPDATA%\Hiraeth\widgets_state.cfg`)

All built-in and plugin widgets share one per-ID state file:

```ini
[widget.clock]
x=40
y=40
enabled=1
flags=19
opacity=1
monitor_id=\\.\DISPLAY1
```

## Hot Reload & Controls

- Editing any `plugins/<id>/widget.toml` reloads automatically on the next tick.
- Adding or removing plugin folders takes effect via **Tray → Reload Plugins**, **Right-Click → Reload Plugins**, or **Manager Panel → Reload Plugins**.
- Global hotkeys: **`Ctrl+Alt+Shift+M`** toggles the Widget Manager Panel; **`Ctrl+Alt+Shift+R`** resets click-through on all widgets.
