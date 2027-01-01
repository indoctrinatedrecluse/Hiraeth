/* renderer_api.h — ABI v8 (hardened, extensible scalar + opaque-handle + flat-buffer contract) */
#pragma once

#include <stdint.h>

#if defined(_WIN32)
  #if defined(WDE_NATIVE_EXPORTS)
    #define WDE_API __declspec(dllexport)
  #else
    #define WDE_API __declspec(dllimport)
  #endif
  #define WDE_CALL __cdecl
#else
  #define WDE_API
  #define WDE_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define WDE_ABI_VERSION 8u

/* Opaque handles — C++ owns all native lifetimes, Win32 HWNDs, and COM interfaces.
 *
 * Ownership & lifetime contract:
 *  - WidgetHost owns windows, renderers, and swap-chain targets independently and tracks all of them.
 *  - Calling wde_window_destroy(win) detaches and destroys GPU resources for any attached renderer,
 *    leaving the WidgetRenderer* handle safe to pass to wde_renderer_destroy(ren) afterwards.
 *  - Calling wde_host_destroy(host) destroys all remaining plugin windows, renderers, windows,
 *    and backend resources; caller handles created from that host become invalid immediately.
 *  - Device-loss recovery (wde_renderer_recover_device) rebuilds GPU resources in place; all
 *    WidgetHost*, WidgetWindow*, WidgetRenderer*, and WidgetScene* handles remain stable.
 *  - Destroyed handles are void-returning; unresolved GPU synchronization during destroy/shutdown
 *    is treated as a degraded failure path where affected GPU references are intentionally
 *    abandoned. The diagnostic is recorded via wde_last_error_utf8(nullptr, ...) and debugger
 *    output. After wde_host_destroy(host), the host's log ring is no longer queryable; drain
 *    wde_host_pop_log_utf8 before destruction if host-scoped history is required.
 *  - All mutating/rendering APIs must be called on the UI thread that created WidgetHost. */
typedef struct WidgetHost     WidgetHost;
typedef struct WidgetWindow   WidgetWindow;
typedef struct WidgetRenderer WidgetRenderer;
typedef struct WidgetScene    WidgetScene;

/* Status codes (0 = OK, negative = error, positive = informational). */
enum {
    WDE_OK                =  0,
    WDE_STATUS_OCCLUDED   =  1,
    WDE_STATUS_NO_EVENT   =  2,
    WDE_STATUS_NO_LOG     =  3,
    WDE_STATUS_TIMEOUT    =  4,
    WDE_ERR_INVALID_ARG   = -1,
    WDE_ERR_WRONG_THREAD  = -2,
    WDE_ERR_WIN32         = -3,
    WDE_ERR_D3D12         = -4,
    WDE_ERR_DEVICE_LOST   = -5,
    WDE_ERR_OUT_OF_MEMORY = -6,
    WDE_ERR_INTERNAL      = -7,
    WDE_ERR_LIMIT         = -8
};

/* Adapter selection flags. */
#define WDE_ADAPTER_LOW_POWER  (1u << 0)  /* default on hybrid laptops */
#define WDE_ADAPTER_HIGH_PERF  (1u << 1)
#define WDE_ADAPTER_FORCE_WARP (1u << 2)  /* software rasterizer fallback / test */

/* Feature capability bits returned by wde_host_query_caps(). */
#define WDE_CAP_D3D12              (1u << 0)
#define WDE_CAP_DCOMP              (1u << 1)
#define WDE_CAP_DWRITE_ATLAS       (1u << 2)
#define WDE_CAP_PER_MONITOR_DPI_V2 (1u << 3)
#define WDE_CAP_LOW_POWER_ADAPTER  (1u << 4)
#define WDE_CAP_DEBUG_LAYER        (1u << 5)
#define WDE_CAP_PLUGIN_RUNTIME     (1u << 6)
#define WDE_CAP_CLIP_RECT          (1u << 7)
#define WDE_CAP_TEXTURES           (1u << 8)
#define WDE_CAP_TRANSFORMS         (1u << 9)
#define WDE_CAP_OPACITY            (1u << 10)
#define WDE_CAP_CIRCLE_RING        (1u << 11)

/* Window mode flags. */
#define WDE_WIN_TRANSPARENT    (1u << 0)
#define WDE_WIN_DESKTOP_ZORDER (1u << 1)
#define WDE_WIN_ALWAYS_ON_TOP  (1u << 2)
#define WDE_WIN_CLICK_THROUGH  (1u << 3)
#define WDE_WIN_DRAGGABLE      (1u << 4)
#define WDE_WIN_HIDDEN         (1u << 5)
#define WDE_WIN_RESIZABLE      (1u << 6)

/* Optional DWM backdrop modes (Win11 22H2+). */
enum {
    WDE_BACKDROP_NONE    = 0,
    WDE_BACKDROP_ACRYLIC = 1,
    WDE_BACKDROP_MICA    = 2
};

/* Track B capability/provider constants.
 * NOTE: this is the plugin capability bitmask namespace (wde_plugin_get_layout /
 * wde_plugin_set_cap_grant); it is independent of the WDE_CAP_* host feature bits above. */
#define WDE_CAP_BATTERY        (1u << 6)  /* plugin cap bitmask */

/* Log levels for wde_host_pop_log_utf8(). */
enum {
    WDE_LOG_INFO  = 0,
    WDE_LOG_WARN  = 1,
    WDE_LOG_ERROR = 2
};

/* Interactive hit-zone kinds for borderless widgets & Manager Panel UI. */
enum {
    WDE_ZONE_BUTTON = 0,  /* clickable client region; emits WDE_EVENT_ZONE_CLICK */
    WDE_ZONE_DRAG   = 1   /* draggable caption region (HTCAPTION) */
};

/* Event kinds returned by wde_host_poll_event(). */
enum {
    WDE_EVENT_NONE                = 0,
    WDE_EVENT_READY               = 1,
    WDE_EVENT_CLOSE               = 2,
    WDE_EVENT_RESIZE              = 3,  /* a=phys_w, b=phys_h, c=dpi_percent */
    WDE_EVENT_DPI_CHANGED         = 4,  /* a=dpi_percent, b=phys_w, c=phys_h */
    WDE_EVENT_MOVED               = 5,  /* a=x, b=y */
    WDE_EVENT_POINTER_DOWN        = 6,  /* a=x, b=y, c=button */
    WDE_EVENT_POINTER_UP          = 7,  /* a=x, b=y, c=button */
    WDE_EVENT_DISPLAY_CHG         = 8,  /* monitor topology changed */
    WDE_EVENT_POWER_CHG           = 9,  /* a=0 suspend/off, 1 resume/on */
    WDE_EVENT_DEVICE_LOST         = 10, /* GPU device reset/removed; call wde_renderer_recover_device */
    WDE_EVENT_RELOAD_PLUGINS      = 11, /* user triggered Reload Plugins */
    WDE_EVENT_RESET_CLICK_THROUGH = 12, /* global hotkey Ctrl+Alt+Shift+R reset click-through */
    WDE_EVENT_ZONE_CLICK          = 13, /* a=zone_id, b=client_x, c=client_y */
    WDE_EVENT_TRAY_CLICK          = 14, /* left-click tray icon or Ctrl+Alt+Shift+M */
    WDE_EVENT_RESET_POSITIONS     = 15, /* user triggered Reset Positions */
    WDE_EVENT_MENU_CMD            = 16, /* a=custom menu item_id */
    WDE_EVENT_TEXT_INPUT          = 17, /* a=Unicode codepoint (WM_CHAR) */
    WDE_EVENT_WHEEL               = 18  /* a=wheel delta */
};

/* Flat little-endian scene stream commands ('WDE1' v1 & 'WDE2' v2):
 *   Header: [4B magic 'WDE1' or 'WDE2'] [u32 version (1 or 2)] [u32 cmd_count]
 *
 *   CMD_CLEAR (1):         [u32 1] [f32 r, g, b, a]
 *   CMD_ROUND_RECT (2):    [u32 2] [f32 x, y, w, h, radius] [f32 r,g,b,a] [f32 border_w, br,bg,bb,ba]
 *   CMD_GRADIENT_RECT (3): [u32 3] [f32 x, y, w, h, radius] [f32 r0,g0,b0,a0] [f32 r1,g1,b1,a1]
 *   CMD_TEXT_UTF8 (4):     [u32 4] [f32 x, y, font_size] [f32 r,g,b,a] [u32 utf8_len] [aligned bytes]
 *   CMD_LINE (5):          [u32 5] [f32 x0, y0, x1, y1, thickness] [f32 r,g,b,a]
 *   -- v2 extensible ops --
 *   CMD_PUSH_CLIP (6):     [u32 6] [f32 x, y, w, h]
 *   CMD_POP_CLIP (7):      [u32 7]
 *   CMD_IMAGE (8):         [u32 8] [u32 tex_id] [f32 x, y, w, h] [f32 u0, v0, u1, v1] [f32 r,g,b,a]
 *   CMD_CIRCLE_RING (9):   [u32 9] [f32 cx, cy, radius, thickness, start_deg, sweep_deg] [f32 r,g,b,a]
 *   CMD_PUSH_OPACITY (10): [u32 10] [f32 alpha]
 *   CMD_POP_OPACITY (11):  [u32 11]
 *   CMD_SET_TRANSFORM (12):[u32 12] [f32 tx, ty, sx, sy, angle_rad]
 */
enum {
    WDE_CMD_CLEAR         = 1,
    WDE_CMD_ROUND_RECT    = 2,
    WDE_CMD_GRADIENT_RECT = 3,
    WDE_CMD_TEXT_UTF8     = 4,
    WDE_CMD_LINE          = 5,
    WDE_CMD_PUSH_CLIP     = 6,
    WDE_CMD_POP_CLIP      = 7,
    WDE_CMD_IMAGE         = 8,
    WDE_CMD_CIRCLE_RING   = 9,
    WDE_CMD_PUSH_OPACITY  = 10,
    WDE_CMD_POP_OPACITY   = 11,
    WDE_CMD_SET_TRANSFORM = 12
};

/* Lifecycle, capabilities & diagnostics (UI / init thread). */
WDE_API uint32_t WDE_CALL wde_abi_version(void);
WDE_API int32_t  WDE_CALL wde_host_create(uint32_t adapter_flags, WidgetHost** out_host);
WDE_API uint32_t WDE_CALL wde_host_query_caps(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_host_pump_messages(WidgetHost* host);
/* Optional event-driven scheduling: blocks on the Win32 input queue until a host
 * event is queued, a harmless Win32 message is pumped internally, or timeout_ms
 * elapses. Returns WDE_OK when host->events is non-empty, WDE_STATUS_TIMEOUT on
 * deadline expiry. Any pumped window messages are also visible via poll_event. */
WDE_API int32_t  WDE_CALL wde_host_wait_for_work(WidgetHost* host, int32_t timeout_ms);
/* Cumulative host wait diagnostics: calls, early/ready wakes, timeouts, waited ms. */
WDE_API int32_t  WDE_CALL wde_host_get_wait_stats(
    WidgetHost* host,
    uint64_t* out_waits,
    uint64_t* out_wakes,
    uint64_t* out_timeouts,
    uint64_t* out_waited_ms);
/* Optional composition batching: all presents between begin/end share one
 * IDCompositionDevice::Commit. Outside a batch each present commits immediately. */
WDE_API int32_t  WDE_CALL wde_host_begin_present_batch(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_host_end_present_batch(WidgetHost* host);
/* Host-wide render resource/composition diagnostics. */
WDE_API int32_t  WDE_CALL wde_host_get_render_stats(
    WidgetHost* host,
    uint32_t* out_presents,
    uint32_t* out_dcomp_commits,
    uint32_t* out_dcomp_coalesced,
    uint32_t* out_targets,
    uint32_t* out_upload_bytes);
WDE_API int32_t  WDE_CALL wde_host_get_adapter_name_utf8(WidgetHost* host, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_host_is_warp(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_host_get_debug_error_count(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_host_pop_log_utf8(WidgetHost* host, uint32_t* out_level, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_host_reset_all_click_through(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_host_request_quit(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_last_error_utf8(WidgetHost* host, uint8_t* buf, uint32_t cap, uint32_t* out_len);
/* Destroys the host and all remaining child resources. Degraded shutdown is observable only via
 * wde_last_error_utf8(nullptr, ...) and debugger output after return; host log ring is gone. */
WDE_API void     WDE_CALL wde_host_destroy(WidgetHost* host);

/* Window management (UI thread). */
WDE_API int32_t  WDE_CALL wde_window_create(
    WidgetHost* host,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height,
    uint32_t flags,
    const uint8_t* title_utf8,
    uint32_t title_len,
    WidgetWindow** out_window);
WDE_API uint64_t WDE_CALL wde_window_get_id(WidgetWindow* win);
/* Window coordinates: wde_window_get_bounds() returns physical pixels (x, y, w, h),
 * wde_window_get_logical_size() returns DPI-scaled logical w/h, and
 * wde_window_set_bounds() takes physical x/y with logical w/h.
 * wde_window_ensure_on_screen() returns 1 if the window was moved, 0 otherwise. */
WDE_API int32_t  WDE_CALL wde_window_get_bounds(WidgetWindow* win, int32_t* out_x, int32_t* out_y, int32_t* out_w, int32_t* out_h);
WDE_API int32_t  WDE_CALL wde_window_get_logical_size(WidgetWindow* win, int32_t* out_w, int32_t* out_h);
WDE_API int32_t  WDE_CALL wde_window_get_dpi_percent(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_window_get_monitor_id_utf8(WidgetWindow* win, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_window_ensure_on_screen(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_window_set_bounds(WidgetWindow* win, int32_t x, int32_t y, int32_t logical_w, int32_t logical_h);
WDE_API int32_t  WDE_CALL wde_window_set_mode(WidgetWindow* win, uint32_t flags);
WDE_API int32_t  WDE_CALL wde_window_get_mode(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_window_set_opacity(WidgetWindow* win, double alpha);
WDE_API int32_t  WDE_CALL wde_window_set_backdrop(WidgetWindow* win, int32_t backdrop_mode);
WDE_API int32_t  WDE_CALL wde_window_set_snap_enabled(WidgetHost* host, int32_t enabled);
WDE_API int32_t  WDE_CALL wde_window_clear_menu_items(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_window_add_menu_item(
    WidgetWindow* win,
    int32_t item_id,
    const uint8_t* label_utf8,
    uint32_t label_len,
    int32_t checked);
WDE_API int32_t  WDE_CALL wde_window_set_hit_mask(WidgetWindow* win, const uint8_t* mask, uint32_t w, uint32_t h);
WDE_API int32_t  WDE_CALL wde_window_clear_hit_zones(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_window_add_hit_zone(
    WidgetWindow* win,
    int32_t zone_id,
    int32_t logical_x,
    int32_t logical_y,
    int32_t logical_w,
    int32_t logical_h,
    int32_t kind);
WDE_API int32_t  WDE_CALL wde_window_update_click_through(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_window_is_visible(WidgetWindow* win);
WDE_API int32_t  WDE_CALL wde_host_poll_event(
    WidgetHost* host,
    uint32_t* out_kind,
    uint64_t* out_window_id,
    int32_t* out_a,
    int32_t* out_b,
    int32_t* out_c,
    int32_t* out_d);
WDE_API void     WDE_CALL wde_window_destroy(WidgetWindow* win);

/* Renderer, textures & recovery. */
WDE_API int32_t  WDE_CALL wde_renderer_attach(WidgetHost* host, WidgetWindow* win, WidgetRenderer** out_ren);
WDE_API int32_t  WDE_CALL wde_renderer_resize(WidgetRenderer* ren, uint32_t phys_w, uint32_t phys_h, double dpi_scale);
WDE_API int32_t  WDE_CALL wde_renderer_upload_texture_rgba8(
    WidgetHost* host,
    uint32_t tex_id,
    uint32_t width,
    uint32_t height,
    const uint8_t* rgba_pixels,
    uint32_t byte_len);
WDE_API int32_t  WDE_CALL wde_renderer_destroy_texture(WidgetHost* host, uint32_t tex_id);
WDE_API int32_t  WDE_CALL wde_renderer_submit_scene(WidgetRenderer* ren, const uint8_t* cmd_bytes, uint32_t byte_len);
WDE_API int32_t  WDE_CALL wde_renderer_present(WidgetRenderer* ren, uint32_t sync_interval);
WDE_API int32_t  WDE_CALL wde_renderer_get_stats(
    WidgetRenderer* ren,
    uint32_t* out_presents,
    uint32_t* out_draws,
    uint32_t* out_glyphs_cached,
    uint32_t* out_atlas_uploads);
WDE_API int32_t  WDE_CALL wde_renderer_get_ext_stats(
    WidgetRenderer* ren,
    uint32_t* out_truncated_instances,
    uint32_t* out_clip_batches,
    uint32_t* out_textures_alive,
    uint32_t* out_last_atlas_rows);
WDE_API int32_t  WDE_CALL wde_renderer_simulate_device_loss(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_renderer_recover_device(WidgetHost* host);
WDE_API void     WDE_CALL wde_renderer_destroy(WidgetRenderer* ren);

/* Opaque 'WDE2' scene command builder (avoids float bit-packing in FFI callers). */
WDE_API int32_t  WDE_CALL wde_scene_create(WidgetScene** out_scene);
WDE_API void     WDE_CALL wde_scene_reset(WidgetScene* scene);
WDE_API int32_t  WDE_CALL wde_scene_clear(WidgetScene* scene, double r, double g, double b, double a);
WDE_API int32_t  WDE_CALL wde_scene_round_rect(
    WidgetScene* scene,
    double x, double y, double w, double h, double radius,
    double r, double g, double b, double a,
    double border_w, double br, double bg, double bb, double ba);
WDE_API int32_t  WDE_CALL wde_scene_grad_rect(
    WidgetScene* scene,
    double x, double y, double w, double h, double radius,
    double r0, double g0, double b0, double a0,
    double r1, double g1, double b1, double a1);
WDE_API int32_t  WDE_CALL wde_scene_line(
    WidgetScene* scene,
    double x0, double y0, double x1, double y1, double thickness,
    double r, double g, double b, double a);
WDE_API int32_t  WDE_CALL wde_scene_text_utf8(
    WidgetScene* scene,
    double x, double y, double font_size,
    double r, double g, double b, double a,
    const uint8_t* utf8, uint32_t len);
WDE_API int32_t  WDE_CALL wde_scene_push_clip(WidgetScene* scene, double x, double y, double w, double h);
WDE_API int32_t  WDE_CALL wde_scene_pop_clip(WidgetScene* scene);
WDE_API int32_t  WDE_CALL wde_scene_image(
    WidgetScene* scene,
    uint32_t tex_id,
    double x, double y, double w, double h,
    double u0, double v0, double u1, double v1,
    double r, double g, double b, double a);
WDE_API int32_t  WDE_CALL wde_scene_circle_ring(
    WidgetScene* scene,
    double cx, double cy, double radius, double thickness,
    double start_deg, double sweep_deg,
    double r, double g, double b, double a);
WDE_API int32_t  WDE_CALL wde_scene_push_opacity(WidgetScene* scene, double alpha);
WDE_API int32_t  WDE_CALL wde_scene_pop_opacity(WidgetScene* scene);
WDE_API int32_t  WDE_CALL wde_scene_set_transform(WidgetScene* scene, double tx, double ty, double sx, double sy, double angle_rad);
WDE_API int32_t  WDE_CALL wde_scene_submit(WidgetScene* scene, WidgetRenderer* ren);
WDE_API void     WDE_CALL wde_scene_destroy(WidgetScene* scene);

/* Native system providers (clock, telemetry, persistence I/O, paths, sleep). */
WDE_API int32_t  WDE_CALL wde_sys_get_local_time(
    int32_t* out_year,
    int32_t* out_month,
    int32_t* out_day,
    int32_t* out_hour,
    int32_t* out_min,
    int32_t* out_sec,
    int32_t* out_ms);
WDE_API int32_t  WDE_CALL wde_sys_get_metrics(
    int32_t* out_cpu_pct,
    int32_t* out_ram_pct,
    int32_t* out_ram_used_mb,
    int32_t* out_ram_total_mb);
WDE_API int32_t  WDE_CALL wde_sys_get_battery(
    int32_t* out_percent,
    int32_t* out_charging,
    int32_t* out_has_battery);
WDE_API int32_t  WDE_CALL wde_sys_get_network_kbps(
    int32_t* out_down_kbps,
    int32_t* out_up_kbps);
WDE_API int32_t  WDE_CALL wde_sys_is_dark_mode(void);
WDE_API int32_t  WDE_CALL wde_sys_open_shell_utf8(const uint8_t* target_utf8, uint32_t len);
WDE_API int32_t  WDE_CALL wde_sys_get_autostart(void);
WDE_API int32_t  WDE_CALL wde_sys_set_autostart(int32_t enabled);
WDE_API int32_t  WDE_CALL wde_sys_acquire_single_instance(void);
WDE_API uint64_t WDE_CALL wde_sys_monotonic_ms(void);
WDE_API void     WDE_CALL wde_sys_sleep_ms(uint32_t ms);
WDE_API int32_t  WDE_CALL wde_sys_get_arg_count(void);
WDE_API int32_t  WDE_CALL wde_sys_get_arg_utf8(int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_sys_get_exe_dir_utf8(uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_sys_write_file_utf8(const uint8_t* path_utf8, uint32_t path_len, const uint8_t* data, uint32_t data_len);
WDE_API int32_t  WDE_CALL wde_sys_read_file_utf8(const uint8_t* path_utf8, uint32_t path_len, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_sys_get_state_path_utf8(uint8_t* buf, uint32_t cap, uint32_t* out_len);

/* M6–M7 Declarative plugin platform, capability enforcement & hot reload. */
WDE_API int32_t  WDE_CALL wde_plugins_scan(WidgetHost* host, const uint8_t* dir_utf8, uint32_t dir_len);
WDE_API int32_t  WDE_CALL wde_plugins_count(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_plugins_min_refresh_ms(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_plugin_get_info_utf8(WidgetHost* host, int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_plugin_get_id_utf8(WidgetHost* host, int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_plugin_get_layout(WidgetHost* host, int32_t index, int32_t* out_x, int32_t* out_y, int32_t* out_w, int32_t* out_h, int32_t* out_flags);
WDE_API int32_t  WDE_CALL wde_plugin_get_denied_count(WidgetHost* host, int32_t index);
WDE_API int32_t  WDE_CALL wde_plugin_get_version_utf8(WidgetHost* host, int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_plugin_get_element_count(WidgetHost* host, int32_t index);
WDE_API int32_t  WDE_CALL wde_plugin_get_warning_count(WidgetHost* host, int32_t index);
WDE_API int32_t  WDE_CALL wde_plugins_issue_count(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_plugin_get_issue_name_utf8(WidgetHost* host, int32_t issue_index, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_plugin_get_issue_summary_utf8(WidgetHost* host, int32_t issue_index, uint8_t* buf, uint32_t cap, uint32_t* out_len);
WDE_API int32_t  WDE_CALL wde_plugin_set_enabled(WidgetHost* host, int32_t index, int32_t enabled);
WDE_API int32_t  WDE_CALL wde_plugin_set_cap_grant(WidgetHost* host, int32_t index, uint32_t cap_bit, int32_t granted);
WDE_API int32_t  WDE_CALL wde_plugin_render(WidgetHost* host, int32_t index, WidgetRenderer* ren);
WDE_API int32_t  WDE_CALL wde_plugin_check_hot_reload(WidgetHost* host);

/* M8 / Unified Registry, Tray Icon, Per-ID State Store & Dogfooded Manager Panel. */
WDE_API int32_t  WDE_CALL wde_tray_init(WidgetHost* host, const uint8_t* tooltip_utf8, uint32_t tooltip_len);
WDE_API void     WDE_CALL wde_tray_shutdown(WidgetHost* host);

WDE_API int32_t  WDE_CALL wde_state_load(WidgetHost* host, const uint8_t* path_utf8, uint32_t path_len);
WDE_API int32_t  WDE_CALL wde_state_save(WidgetHost* host, const uint8_t* path_utf8, uint32_t path_len);
WDE_API int32_t  WDE_CALL wde_state_get_widget(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    int32_t* out_x, int32_t* out_y,
    int32_t* out_enabled, int32_t* out_flags,
    double* out_opacity, uint32_t* out_granted_caps);
WDE_API int32_t  WDE_CALL wde_state_set_widget(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    int32_t x, int32_t y,
    int32_t enabled, int32_t flags,
    double opacity, uint32_t granted_caps,
    const uint8_t* monitor_utf8, uint32_t monitor_len);
WDE_API int32_t  WDE_CALL wde_state_get_user_flags(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    uint32_t* out_user_flags);
WDE_API int32_t  WDE_CALL wde_state_set_user_flags(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    uint32_t user_flags);

WDE_API int32_t  WDE_CALL wde_registry_register_builtin(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    const uint8_t* name_utf8, uint32_t name_len,
    WidgetWindow* win, WidgetRenderer* ren,
    int32_t default_x, int32_t default_y);
WDE_API int32_t  WDE_CALL wde_registry_sync_plugins(WidgetHost* host, const uint8_t* plugins_dir_utf8, uint32_t dir_len);
WDE_API int32_t  WDE_CALL wde_registry_count(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_registry_tick_and_render(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_registry_handle_window_event(
    WidgetHost* host, uint32_t kind, uint64_t win_id, int32_t a, int32_t b, int32_t c);
WDE_API int32_t  WDE_CALL wde_registry_reset_positions(WidgetHost* host);

WDE_API int32_t  WDE_CALL wde_manager_create(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_manager_set_visible(WidgetHost* host, int32_t visible);
WDE_API int32_t  WDE_CALL wde_manager_is_visible(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_manager_toggle(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_manager_render(WidgetHost* host);
WDE_API int32_t  WDE_CALL wde_manager_handle_zone_click(WidgetHost* host, int32_t zone_id);
/* Docs tab text/wheel input. Return 1 if state changed, 0 if ignored/unchanged, negative on error. */
WDE_API int32_t  WDE_CALL wde_manager_handle_text_input(WidgetHost* host, int32_t codepoint);
WDE_API int32_t  WDE_CALL wde_manager_handle_wheel(WidgetHost* host, int32_t delta);
WDE_API void     WDE_CALL wde_manager_destroy(WidgetHost* host);

#ifdef __cplusplus
}
#endif
