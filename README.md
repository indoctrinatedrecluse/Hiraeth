# Hiraeth

![Sailfin](https://img.shields.io/badge/Sailfin-0.12.0-176B87?style=flat-square)
![Direct3D 12](https://img.shields.io/badge/Direct3D%2012-D3DX12%20v1.613.1-18324B?style=flat-square)
![DirectComposition](https://img.shields.io/badge/DirectComposition-Alpha%20Premultiplied-18324B?style=flat-square)
![DirectWrite](https://img.shields.io/badge/DirectWrite-Grayscale%20Atlas-18324B?style=flat-square)
![HLSL](https://img.shields.io/badge/HLSL-SM%205.1%20SDF-233041?style=flat-square)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)
![Win32](https://img.shields.io/badge/Win32-Per--Monitor%20DPI%20V2-0078D4?style=flat-square)
![CMake](https://img.shields.io/badge/CMake-Ninja%20%2B%20MSVC-064F8C?style=flat-square)
![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D4?style=flat-square)

## Project Brief

Hiraeth is a native Windows x64 desktop widget engine in the spirit of Rainmeter, built deliberately on **Sailfin** and **Direct3D 12** (with Microsoft's **D3DX12** helpers and **DirectComposition**).

The core philosophy is **explicit separation of authority**: Sailfin owns application orchestration, event-driven scheduling, policy, and first-party widgets, while a C++20 native backend behind a narrow, scalar-only **C ABI v8** façade owns COM interfaces, Win32 HWNDs, DirectComposition visual trees with batched commits, right-sized per-target upload buffers, GPU fences, resource lifetimes, DirectWrite glyph rasterization, the shared `widget.toml` v1 validator, and in-process capability-restricted declarative plugin execution. Third-party widgets run through the capability-enforced `widget.toml` v1 contract and an optional `.hscript` behavior script executed by the in-process capability-restricted scripting runtime rather than executing arbitrary native code, and the engine dogfoods its own D3D12 pipeline to render its interactive Widget Manager Panel with searchable sectionized widget-authoring Docs.

**Security boundary note:** The `.hscript` behavior runtime is an **in-process capability-restricted scripting runtime**, not an OS-enforced isolation boundary. Its protections are capability checks, execution budgets, recursion limits, resource limits, and constrained host APIs. Plugin authors must not mistake interpreter restrictions for process isolation.

## Scope

**In scope**
- Direct3D 12 rendering from day one via a swappable `IRenderBackend` interface (no D3D11 fallback renderer), with fence-tracked two-frame command/upload rings, geometric per-target instance upload buffers (`256 → 512 → 1024 → 2048 → 4096`), and present-batch-coalesced DirectComposition commits.
- Hybrid-GPU-friendly adapter selection (`DXGI_GPU_PREFERENCE_MINIMUM_POWER` default, WARP software fallback).
- Per-pixel premultiplied-alpha desktop transparency using `WS_EX_NOREDIRECTIONBITMAP`, `CreateSwapChainForComposition`, and DirectComposition.
- Per-Monitor V2 DPI scaling, mixed-DPI resize handling, display-disconnect clamping, native `HTCAPTION` dragging, interactive resizing with persisted dimensions and dynamic frame border sizing, magnetic snapping to work-area edges and sibling widgets, per-widget custom right-click context menus, custom frame styles (`glass`, `glow`, `pill`, `minimal`, `none`), optional DWM Acrylic/Mica backdrops, cross-process hit-mask click-through, and global recovery hotkeys (`Ctrl+Alt+Shift+M` / `Ctrl+Alt+Shift+R`).
- Unified `'WDE2'` (backward-compatible with `'WDE1'`) flat command stream supporting SDF rounded rects, gradients, capsule lines, circular ring gauges, grayscale DirectWrite text atlas, user RGBA8 textures, scissor clip stacks, opacity stacks, and 2D transforms.
- Unified dynamic widget registry combining built-in Sailfin widgets (`clock`, `sysmon`, `status`, `sparkline`, `pomodoro`, `dock`) and unlimited declarative `plugins/*/widget.toml` skins (`compact-stats`, `focus-glow`, `minimal-clock`, `power-pill`, `script-demo`) under a shared atomically persisted `[widget.<id>]` state store (including per-widget `user_flags`), with one-shot eased lerp animations that settle back to zero idle GPU presents.
- Shared `widget.toml` v1 contract validator (runtime, standalone CLI, packaging/install scripts, and tests) with fixed file conventions (`widget.toml`, `.hscript`, `.hwidget`), optional `.hscript` behavior scripting through the in-process capability-restricted scripting runtime (`on_load` / `on_tick` / `on_click`, element overrides, capability checks, execution budgets, recursion limits, resource limits, and constrained host APIs), runtime capability enforcement (`clock`, `system.metrics`, `battery`, `filesystem.read`, `network`, `media`, `process`) with Manager Panel toggles for safe capabilities, hot reload via file timestamps, `.hwidget` packaging/installation with mandatory SHA-256 verification, single-instance guard, Start-with-Windows toggle, system tray icon, and a self-hosted D3D12 Widget Manager Panel with All/Plugins/Built-in/Issues/Docs filters and dynamic searchable documentation.
- Pull-based structured logging (`LogRing`), explicit D3D12 device-loss detection/recovery (retaining CPU copies of user textures), host render diagnostics (`wde_host_get_render_stats` for presents, DComp commits, coalesced presents, targets, and upload bytes), event-driven host wait (`wde_host_wait_for_work` sleeping on Win32 messages, the scheduler tick (honoring plugin refresh intervals down to 100 ms and per-second widget updates), active animation frames, or Win32 input, with `wde_host_get_wait_stats` wake diagnostics), and automated CTest + `--self-test` verification with D3D12 Debug Layer validation. GPU synchronization failures are distinct from confirmed device removal: recovery aborts before teardown and shutdown/destroy paths intentionally abandon affected GPU references rather than releasing possibly in-flight resources, recording a degraded-shutdown diagnostic via the log ring before host destruction plus `wde_last_error_utf8(nullptr, ...)` and debugger output afterward.

**Out of scope**
- Cross-platform Linux/macOS desktop backends (Windows x64 desktop first).
- Untrusted dynamic native `.dll` plugin loading or executing arbitrary third-party Sailfin code inside the host process.
- Full drag-and-drop visual skin editor or web/Electron/WebView2 management UI.
- DirectWrite via `D3D11On12` / Direct2D interop (deferred unless rich vector paths or color emoji require it).
- Multi-threaded per-widget D3D12 submission queues or shared virtual-surface swap-chain consolidation prior to profiling 30–50+ concurrent widgets.

## Tech Stack

| Layer | Technology | Role |
|---|---|---|
| Host & policy language | Sailfin `0.12.0` (`x86_64-pc-windows-msvc`) | Application core, event-driven scheduler, built-in widgets, and effect-checked FFI caller |
| Native boundary | C ABI v8 (`renderer_api.h`) + `IRenderBackend` | Opaque handles, scalar primitives, UTF-8 byte spans, flat `'WDE2'` command buffers, present batching/render stats, pull-based events and logs |
| Native backend | C++20 (MSVC `14.52`, `/W4 /permissive-`) | Owns COM objects, lifetimes, exceptions, thread affinity, shared manifest validator, behavior-script VM, docs index, plugins, state store, and platform integration |
| Graphics API | Direct3D 12 + DXGI 1.6 | Single shared low-power device, direct queue, fence-tracked 2-frame command/upload rings, batched DirectComposition commits, geometric per-target upload-buffer sizing, descriptors, PSOs, and barriers |
| D3D12 helpers | Microsoft `DirectX-Headers` (`d3dx12*.h` `v1.613.1`) | Vendored header-only helpers matched to inbox Windows 11 SDK `10.0.26100.0` |
| Shaders | HLSL (`vs_5_1` / `ps_5_1` via `D3DCompile`) | Unified instanced SDF uber-shader (rounded rects, gradients, lines, rings, glyph quads, RGBA8 textures) |
| Windowing & composition | Win32 + DWM + DirectComposition | `WS_POPUP` + `WS_EX_NOREDIRECTIONBITMAP`, `CreateSwapChainForComposition`, Per-Monitor V2 DPI, tray icon, hit-zones |
| Text rendering | DirectWrite (`IDWriteGlyphRunAnalysis`) | Subpixel coverage averaged into a shelf-packed `1024x1024` `R8_UNORM` grayscale atlas with partial-row uploads |
| Telemetry & OS services | Win32 / IP Helper / Registry (`GetSystemTimes`, `GlobalMemoryStatusEx`, `GetSystemPowerStatus`, `GetIfTable2`) | Local clock, CPU/RAM, battery, network KB/s, Windows Light/Dark theme, shell open, autostart toggle, single-instance mutex, and atomic state saves |
| Plugin runtime | Shared `widget.toml` v1 validator + in-process capability-restricted `.hscript` scripting runtime | Declarative layout parser, safe template tokens, hard quotas, capability audit, timestamp hot reload, bounded event-driven element overrides, zones, and loader Docs indexing |
| Build & verification | CMake, Ninja, CTest, LLVM/LLD `23.1.7`, PowerShell | Builds `wde_native.dll`, `hiraeth.exe`, `wde_hardening_tests.exe`, `wde_validate_manifest.exe`, and `.hwidget` packages; runs contract/scripting/docs tests and the D3D12 self-test |

## Architecture Diagram

### 1. Layered System & Native Boundary Philosophy

Sailfin never touches COM pointers, vtables, C++ exceptions, or by-value C structs. Every platform detail stays encapsulated behind a narrow scalar/opaque-handle C ABI and an abstract `IRenderBackend`.

```mermaid
flowchart TB
    subgraph Sailfin["Sailfin Application Layer (Policy & Orchestration)"]
        App["main.sfn (Entry & Loop)<br/>host_lifecycle • builtin_widgets • scheduler • event_routing • device_recovery"]
        Builtins["First-Party Widgets (Clock, SysMon, Status, Sparkline, Pomodoro, Dock)"]
        ABIWrap["native_abi.sfn (Unmangled C Wrappers)"]
        App --> Builtins
        App --> ABIWrap
        Builtins --> ABIWrap
    end

    ABI["C ABI v8 Boundary (renderer_api.h)<br/>Opaque handles • Scalars • UTF-8 spans • 'WDE2' command stream • Batch/Stats APIs"]
    ABIWrap --> ABI

    subgraph Native["C++20 Native Backend (wde_native.dll)"]
        Facade["C ABI Facade (Exception & Thread-Affinity Gate)"]
        Log["LogRing (Pull-Based Diagnostics)"]
        WinMgr["Win32 Window Manager & Tray Icon<br/>(DPI V2 • Hit-Zones • Click-Through • Z-Order)"]
        Registry["Unified Widget Registry & StateStore ([widget.id])"]
        Plugins["Shared Manifest Validator + Plugin Runtime<br/>(widget.toml v1 • In-Process Capability-Restricted Scripting Runtime • Caps)"]
        Docs["Sectionized Widget Docs & Search Index"]
        Providers["OS Providers (Clock • CPU/RAM • Battery • Net • Theme • Autostart)"]
        ManagerUI["Dogfooded Widget Manager Panel<br/>(All/Plugins/Built-in/Issues/Docs)"]
        BackendIf["IRenderBackend Interface"]

        ABI --> Facade
        Facade --> Log
        Facade --> WinMgr
        Facade --> Registry
        Facade --> Providers
        Facade --> ManagerUI
        Registry --> Plugins
        ManagerUI --> Registry
        ManagerUI --> Docs
        Facade --> BackendIf
    end

    subgraph GPU["Direct3D 12 Backend (Single Shared Device)"]
        DXGI["DXGI 1.6 (MINIMUM_POWER / WARP Fallback)"]
        D3D["D3D12 Device, Direct Queue, Fence & 2-Frame Rings"]
        Upload["Right-Sized Per-Target Upload Buffers<br/>(256 → 4096 Instances)"]
        DWrite["DirectWrite -> Partial-Row R8_UNORM Glyph Atlas"]
        TexCache["RGBA8 Texture Cache (CPU Copy for Recovery)"]
        Shader["HLSL SDF Uber-Shader & Clip/Opacity Batches"]
        DComp["DirectComposition Visual Tree<br/>(Batched Commit, Premultiplied Alpha)"]

        BackendIf --> DXGI
        BackendIf --> D3D
        D3D --> Upload
        D3D --> DWrite
        D3D --> TexCache
        D3D --> Shader
        D3D --> DComp
    end

    DComp --> DWM["Windows Desktop Window Manager (DWM)"]
```

### 2. Dirty-Driven Presentation, Synchronization & Recovery Loop

Data collection cadence is decoupled from GPU presentation. Static widgets submit zero GPU frames; incremental text updates upload only the modified horizontal atlas rows; device removal triggers a drained rebuild while keeping widget state and user textures intact.

```mermaid
sequenceDiagram
    participant Sched as Sailfin Scheduler
    participant Facade as C ABI v8 Facade
    participant Win as Win32 / DComp
    participant GPU as D3D12 Backend
    participant DWM as Windows DWM

    loop Every host cycle (event-driven wait until Win32 event, scheduler tick, or active animation frame)
        Sched->>Facade: wde_host_pump_messages()
        Win-->>Facade: Normalized events (Resize / DPI / Moved / ZoneClick / Hotkey / DeviceLost)
        Sched->>Facade: wde_host_poll_event()
        Sched->>Facade: wde_host_begin_present_batch()

        alt Data unchanged (scene clean)
            Sched->>GPU: wde_renderer_present()
            GPU-->>Sched: WDE_OK (0 GPU presents, 0 commits)
        else Scene dirty or resized
            Sched->>Facade: wde_scene_* / wde_plugin_render() -> 'WDE2' bytes
            Facade->>GPU: decode_scene() (SDF / Clip Stack / Opacity / DirectWrite)
            GPU->>GPU: Ensure upload capacity (grow 256 → 512 … only on demand)
            GPU->>GPU: Wait frame fence & reset allocator
            opt New glyphs rasterized
                GPU->>GPU: CopyTextureRegion (dirty row strip only)
            end
            GPU->>GPU: Execute DrawBatch list (scissor + texture slot)
            GPU->>DWM: SwapChain::Present()
            GPU->>GPU: Signal monotonically increasing fence
        end

        Sched->>Facade: wde_host_end_present_batch()
        Facade->>GPU: One IDCompositionDevice::Commit() for all dirty targets
        GPU->>DWM: Batched visual-tree updates

        Sched->>Facade: wde_host_wait_for_work(next tick / animation frame)
        Facade->>Win: MsgWaitForMultipleObjectsEx (wakes on message, tick, or frame)

        opt DXGI_ERROR_DEVICE_REMOVED / RESET
            GPU-->>Facade: WDE_ERR_DEVICE_LOST + GetDeviceRemovedReason() -> LogRing
            Sched->>Facade: wde_renderer_recover_device()
            GPU->>GPU: Drain (if alive), unbind DComp, recreate device/atlas/textures/swap chains
            Sched->>Facade: Resubmit all built-in + plugin widget scenes
        end
    end
```

### 3. Unified Widget Registry & In-Process Capability-Restricted Scripting Runtime

Built-in Sailfin widgets and third-party `.hwidget` / `widget.toml` skins converge on the same lifecycle, persistence store, renderer pipeline, and interactive Manager Panel. Declarative manifests cannot invoke arbitrary code; every data token passes through a runtime capability gate before reaching the `'WDE2'` scene builder. The `.hscript` behavior runtime is an **in-process capability-restricted scripting runtime**, not an OS-enforced isolation boundary: it relies on capability checks, execution budgets, recursion limits, resource limits, and constrained host APIs, and plugin authors must not mistake those interpreter restrictions for process isolation.

```mermaid
flowchart LR
    subgraph Sources["Widget Sources"]
        Builtin["First-Party Sailfin Widgets<br/>(clock, sysmon, status, sparkline, pomodoro, dock)"]
        Pkg["Packaged Skins (.hwidget + .sha256)"]
        Folder["plugins/*/widget.toml<br/>+ optional behavior.hscript<br/>(Hot-Reloaded via GetFileTime)"]
        Pkg -->|"install_plugin.ps1 (verify SHA-256)"| Folder
    end

    subgraph Gate["Runtime Policy & Capability Gate"]
        Parser["Shared Validator (widget.toml v1 + .hscript)<br/>(64 elements • 16 zones • 64KiB script)"]
        Caps["Capability Enforcement<br/>Auto-grant: clock, system.metrics, battery<br/>Deny by default: network, process, fs, media"]
        Behavior["In-Process Capability-Restricted .hscript Runtime<br/>(on_load / on_tick / on_click • 20k step budget)"]
        Audit["Denied Attempt Counter & LogRing"]
        Folder --> Parser --> Caps
        Parser --> Behavior
        Caps -->|ungranted token or get()| Audit
        Behavior -->|element overrides & zones| Reg
        Caps -->|granted templates only| Reg
    end

    subgraph Core["Unified Runtime & Persistence"]
        Reg["Dynamic Widget Registry (unlimited slots)"]
        Store["StateStore ([widget.id])<br/>x, y, w, h, monitor_id, enabled, flags, opacity, grants, user_flags"]
        Panel["D3D12 Widget Manager Panel<br/>(All/Plugins/Built-in/Issues/Docs • ON/OFF, CT, TOP, ALPHA, CAP • searchable docs)"]
        Builtin --> Reg
        Store <--> Reg
        Panel <--> Reg
    end

    Reg -->|"'WDE2' command stream"| Renderer["Shared D3D12 + Batched DComp Renderer<br/>(Right-Sized Upload Buffers)"]
```
