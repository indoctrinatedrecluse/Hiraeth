#ifndef WDE_NATIVE_EXPORTS
#define WDE_NATIVE_EXPORTS
#endif

#include "renderer_api.h"
#include "render_backend.h"
#include "../common/log_ring.h"
#include "../d3d12/d3d12_backend.h"
#include "../plugins/plugin_runtime.h"
#include "../providers/sys_metrics.h"
#include "../registry/state_store.h"
#include "../ui/manager_panel.h"
#include "../ui/widget_docs.h"
#include "../win32/tray_icon.h"
#include "../win32/window_manager.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {

thread_local std::string g_last_error;

void set_error(WidgetHost* host, std::string msg);
void clear_error(WidgetHost* host);

bool copy_utf8_out(const std::string& src, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    const uint32_t len = static_cast<uint32_t>(src.size());
    if (out_len != nullptr) *out_len = len;
    if (buf == nullptr || cap == 0u) return true;
    const uint32_t n = std::min(len, cap - 1u);
    if (n > 0u) std::memcpy(buf, src.data(), n);
    buf[n] = 0;
    return true;
}

bool is_safe_widget_id(const std::string& id) {
    if (id.empty() || id.size() > 128u) return false;
    for (unsigned char c : id) {
        if (c <= 0x20u || c == 0x7fu || c == '[' || c == ']' || c == '=') return false;
    }
    return true;
}

constexpr uint32_t kMaxMenuLabelBytes = 1024u;
constexpr size_t kMaxMenuItems = 64u;
constexpr size_t kMaxHitZones = 1024u;
constexpr uint64_t kMaxHitMaskCells = 16ull * 1024ull * 1024ull;

std::string encode_utf8_codepoint(uint32_t cp) {
    if (cp == 0u || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return {};
    if (cp <= 0x7Fu) return std::string(1, static_cast<char>(cp));
    std::string out;
    if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

}  // namespace

struct WidgetHost {
    std::thread::id ui_thread_id;
    uint32_t adapter_flags = WDE_ADAPTER_LOW_POWER;
    uint64_t next_window_id = 1;
    std::string last_error;
    wde::LogRing log;
    std::deque<wde::PendingEvent> events;
    std::unique_ptr<wde::IRenderBackend> backend;
    wde::PluginManager plugins;
    wde::StateStore state_store;
    wde::TrayIcon tray;
    std::vector<wde::ManagedWidgetEntry> registry;
    std::string plugins_dir;
    WidgetWindow* manager_win = nullptr;
    WidgetRenderer* manager_ren = nullptr;
    bool manager_visible = false;
    int32_t manager_filter = wde::kManagerFilterAll;
    std::string manager_docs_query;
    int32_t manager_docs_section = 0;
    int32_t manager_docs_scroll = 0;
    int32_t manager_list_scroll = 0;
    uint16_t manager_pending_high_surrogate = 0;
    int32_t manager_mask_w = 0;
    int32_t manager_mask_h = 0;
    std::vector<uint8_t> manager_mask;
    std::vector<WidgetWindow*> windows;
    std::vector<WidgetRenderer*> renderers;
    std::vector<wde::NativeWindow*> snap_windows;
    bool snap_enabled = true;
    std::vector<wde::SwapChainTarget*> targets;
    bool device_lost_notified = false;
    uint64_t wait_calls = 0;
    uint64_t wait_wakes = 0;
    uint64_t wait_timeouts = 0;
    uint64_t wait_waited_ms = 0;
};

struct WidgetWindow {
    WidgetHost* host = nullptr;
    wde::NativeWindow win;
    WidgetRenderer* attached_renderer = nullptr;
};

struct WidgetRenderer {
    WidgetHost* host = nullptr;
    WidgetWindow* window = nullptr;
    wde::SwapChainTarget target;
};

template <typename T>
void ensure_slot(std::vector<T>& v) {
    if (v.size() == v.capacity()) {
        v.reserve(std::max<size_t>(8u, v.capacity() * 2u));
    }
}

constexpr size_t kMaxAbiSceneBytes = 8u * 1024u * 1024u;
constexpr uint32_t kMaxAbiSceneTextBytes = 65536u;

struct SceneLimitException {};

struct WidgetScene {
    std::vector<uint8_t> bytes;
    uint32_t cmd_count = 0;

    WidgetScene() { reset(); }

    void reset() {
        bytes.clear();
        bytes.resize(12, 0);
        bytes[0] = 'W'; bytes[1] = 'D'; bytes[2] = 'E'; bytes[3] = '2';
        write_u32_at(4, 2u);
        write_u32_at(8, 0u);
        cmd_count = 0;
    }

    void write_u32_at(size_t off, uint32_t v) {
        bytes[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        bytes[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        bytes[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        bytes[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    }

    void ensure_room(size_t n) {
        if (n > kMaxAbiSceneBytes || bytes.size() > kMaxAbiSceneBytes - n) {
            throw SceneLimitException{};
        }
    }

    void push_u32(uint32_t v) {
        ensure_room(4);
        const size_t off = bytes.size();
        bytes.resize(off + 4);
        write_u32_at(off, v);
    }

    void push_f32(float f) {
        uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        push_u32(bits);
    }

    void push_bytes(const uint8_t* data, uint32_t len) {
        const uint64_t aligned64 = (static_cast<uint64_t>(len) + 3ull) & ~3ull;
        if (aligned64 > kMaxAbiSceneBytes) throw SceneLimitException{};
        const size_t aligned = static_cast<size_t>(aligned64);
        ensure_room(aligned);
        const size_t off = bytes.size();
        bytes.resize(off + aligned, 0);
        if (len > 0u) std::memcpy(bytes.data() + off, data, len);
    }

    void commit_cmd() {
        cmd_count++;
        write_u32_at(8, cmd_count);
    }
};

template <typename Fn>
int32_t run_scene_cmd(WidgetScene* scene, Fn&& fn) {
    if (scene == nullptr) return WDE_ERR_INVALID_ARG;
    const size_t start = scene->bytes.size();
    const uint32_t count = scene->cmd_count;
    try {
        fn();
        scene->commit_cmd();
        return WDE_OK;
    } catch (const SceneLimitException&) {
        scene->bytes.resize(start);
        scene->cmd_count = count;
        if (scene->bytes.size() >= 12u) scene->write_u32_at(8, count);
        return WDE_ERR_LIMIT;
    } catch (const std::bad_alloc&) {
        scene->bytes.resize(start);
        scene->cmd_count = count;
        if (scene->bytes.size() >= 12u) scene->write_u32_at(8, count);
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (...) {
        scene->bytes.resize(start);
        scene->cmd_count = count;
        if (scene->bytes.size() >= 12u) scene->write_u32_at(8, count);
        return WDE_ERR_INTERNAL;
    }
}

namespace {

void set_error(WidgetHost* host, std::string msg) {
    g_last_error = msg;
    if (host != nullptr) {
        host->last_error = msg;
        host->log.push(wde::kLogError, std::move(msg));
    }
}

void clear_error(WidgetHost* host) {
    g_last_error.clear();
    if (host != nullptr) host->last_error.clear();
}

void record_gpu_sync_failure(WidgetHost* host, const char* message) {
    set_error(host, message);
    const std::string line = std::string(message) + "\n";
    OutputDebugStringA(line.c_str());
}

bool check_ui_thread(WidgetHost* host) {
    if (host == nullptr) {
        set_error(nullptr, "WidgetHost handle is null");
        return false;
    }
    if (std::this_thread::get_id() != host->ui_thread_id) {
        set_error(host, "Function must be called on the UI/init thread");
        return false;
    }
    return true;
}

std::vector<size_t> manager_visible_registry_indices(const WidgetHost* host) {
    std::vector<size_t> out;
    if (!host || host->manager_filter == wde::kManagerFilterIssues ||
        host->manager_filter == wde::kManagerFilterDocs) {
        return out;
    }
    for (size_t i = 0; i < host->registry.size(); ++i) {
        const auto& e = host->registry[i];
        if (host->manager_filter == wde::kManagerFilterPlugins && !e.is_plugin) continue;
        if (host->manager_filter == wde::kManagerFilterBuiltin && e.is_plugin) continue;
        out.push_back(i);
    }
    return out;
}

wde::PluginSceneData gather_plugin_scene_data(const wde::PluginManifest* pm, WidgetRenderer* ren) {
    wde::PluginSceneData data{};
    if (!pm) return data;
    const uint32_t granted = pm->granted_caps;
    int32_t ms = 0;
    if ((granted & wde::kCapClock) != 0u) {
        wde::sys_get_local_time(data.year, data.month, data.day, data.hour, data.minute, data.second, ms);
        data.dark_mode = wde::sys_is_dark_mode();
    }
    if ((granted & wde::kCapSystemMetrics) != 0u) {
        wde::sys_get_metrics(data.cpu_pct, data.ram_pct, data.ram_used_mb, data.ram_total_mb);
        wde::sys_get_network_kbps(data.net_down_kbps, data.net_up_kbps);
    }
    if ((granted & wde::kCapBattery) != 0u) {
        wde::sys_get_battery(data.battery_pct, data.battery_charging, data.has_battery);
    }
    if (ren && ren->window) {
        data.frame_w = ren->window->win.logical_width;
        data.frame_h = ren->window->win.logical_height;
    }
    return data;
}

void apply_plugin_zones(WidgetWindow* pw, const wde::PluginManifest& pm) {
    if (!pw) return;
    wde_window_clear_hit_zones(pw);
    for (size_t i = 0; i < pm.zones.size() && i < wde::kMaxZonesPerPlugin; ++i) {
        const auto& z = pm.zones[i];
        if (z.id.empty() || z.w <= 0 || z.h <= 0) continue;
        wde_window_add_hit_zone(pw, wde::kPluginZoneIdBase + static_cast<int32_t>(i),
                                z.x, z.y, z.w, z.h, WDE_ZONE_BUTTON);
    }
}

void set_native_window_title(wde::NativeWindow& win, const std::string& title_utf8) {
    win.title_utf8 = title_utf8;
    if (win.hwnd == nullptr || title_utf8.size() > 0x7FFFFFFFu) return;
    const int n = MultiByteToWideChar(CP_UTF8, 0, title_utf8.data(),
                                      static_cast<int>(title_utf8.size()), nullptr, 0);
    if (n <= 0) return;
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, title_utf8.data(), static_cast<int>(title_utf8.size()),
                        wide.data(), n);
    SetWindowTextW(win.hwnd, wide.c_str());
}

}  // namespace

extern "C" {

WDE_API uint32_t WDE_CALL wde_abi_version(void) {
    return WDE_ABI_VERSION;
}

WDE_API int32_t WDE_CALL wde_host_create(uint32_t adapter_flags, WidgetHost** out_host) {
    if (out_host == nullptr) {
        set_error(nullptr, "wde_host_create: out_host is null");
        return WDE_ERR_INVALID_ARG;
    }
    *out_host = nullptr;
    bool hotkey_registered = false;
    try {
        auto host = std::make_unique<WidgetHost>();
        host->ui_thread_id = std::this_thread::get_id();
        host->adapter_flags = (adapter_flags == 0u) ? WDE_ADAPTER_LOW_POWER : adapter_flags;
        host->backend = std::make_unique<wde::D3D12DeviceContext>();

        wde::ensure_dpi_awareness();
        wde::register_reset_hotkey();
        hotkey_registered = true;

        std::string err;
        if (!host->backend->initialize(host->adapter_flags, &host->log, err)) {
            wde::unregister_reset_hotkey();
            hotkey_registered = false;
            set_error(nullptr, err);
            return WDE_ERR_D3D12;
        }

        wde::PendingEvent ready{};
        ready.kind = WDE_EVENT_READY;
        ready.a = static_cast<int32_t>(WDE_ABI_VERSION);
        ready.b = static_cast<int32_t>(host->adapter_flags);
        ready.c = host->backend->is_warp() ? 1 : 0;
        host->events.push_back(ready);

        clear_error(host.get());
        *out_host = host.release();
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        if (hotkey_registered) wde::unregister_reset_hotkey();
        set_error(nullptr, "wde_host_create: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        if (hotkey_registered) wde::unregister_reset_hotkey();
        set_error(nullptr, std::string("wde_host_create: ") + ex.what());
        return WDE_ERR_INTERNAL;
    } catch (...) {
        if (hotkey_registered) wde::unregister_reset_hotkey();
        set_error(nullptr, "wde_host_create: unknown exception");
        return WDE_ERR_INTERNAL;
    }
}

WDE_API uint32_t WDE_CALL wde_host_query_caps(WidgetHost* host) {
    if (host == nullptr || !host->backend) return 0u;
    return host->backend->capabilities();
}

WDE_API int32_t WDE_CALL wde_host_pump_messages(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        wde::pump_win32_messages(&host->events);
        for (auto* w : host->windows) {
            if (w != nullptr) wde::update_click_through_state(&w->win);
        }
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_host_pump_messages: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_host_pump_messages: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_host_wait_for_work(WidgetHost* host, int32_t timeout_ms) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (timeout_ms < 0) {
        set_error(host, "wde_host_wait_for_work: timeout_ms is negative");
        return WDE_ERR_INVALID_ARG;
    }
    ++host->wait_calls;
    if (!host->events.empty()) {
        ++host->wait_wakes;
        return WDE_OK;
    }
    const uint64_t start_ms = wde::sys_monotonic_ms();
    const uint64_t deadline_ms = start_ms + static_cast<uint64_t>(timeout_ms);
    uint64_t now_ms = start_ms;
    for (;;) {
        const uint64_t remaining_ms = (deadline_ms > now_ms) ? (deadline_ms - now_ms) : 0u;
        const DWORD wait_ms = static_cast<DWORD>(std::min<uint64_t>(remaining_ms, 0x7FFFFFFFull));
        const DWORD rc = MsgWaitForMultipleObjectsEx(
            0u, nullptr, wait_ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (rc == WAIT_FAILED) {
            host->wait_waited_ms += wde::sys_monotonic_ms() - start_ms;
            set_error(host, "wde_host_wait_for_work: MsgWaitForMultipleObjectsEx failed");
            return WDE_ERR_WIN32;
        }
        now_ms = wde::sys_monotonic_ms();
        if (rc == WAIT_TIMEOUT) {
            host->wait_waited_ms += now_ms - start_ms;
            ++host->wait_timeouts;
            return WDE_STATUS_TIMEOUT;
        }
        // Dispatch Win32 input here so harmless messages never wake the scheduler loop;
        // only a queued host event or the deadline ends the wait.
        wde_host_pump_messages(host);
        if (!host->events.empty()) {
            host->wait_waited_ms += wde::sys_monotonic_ms() - start_ms;
            ++host->wait_wakes;
            return WDE_OK;
        }
        now_ms = wde::sys_monotonic_ms();
        if (now_ms >= deadline_ms) {
            host->wait_waited_ms += now_ms - start_ms;
            ++host->wait_timeouts;
            return WDE_STATUS_TIMEOUT;
        }
    }
}

WDE_API int32_t WDE_CALL wde_host_get_wait_stats(
    WidgetHost* host,
    uint64_t* out_waits,
    uint64_t* out_wakes,
    uint64_t* out_timeouts,
    uint64_t* out_waited_ms) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (out_waits) *out_waits = host->wait_calls;
    if (out_wakes) *out_wakes = host->wait_wakes;
    if (out_timeouts) *out_timeouts = host->wait_timeouts;
    if (out_waited_ms) *out_waited_ms = host->wait_waited_ms;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_host_begin_present_batch(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->backend) {
        set_error(host, "wde_host_begin_present_batch: backend unavailable");
        return WDE_ERR_INVALID_ARG;
    }
    host->backend->begin_present_batch();
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_host_end_present_batch(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->backend) {
        set_error(host, "wde_host_end_present_batch: backend unavailable");
        return WDE_ERR_INVALID_ARG;
    }
    std::string err;
    const int32_t rc = host->backend->end_present_batch(err);
    if (rc < 0) set_error(host, err);
    else clear_error(host);
    return rc;
}

WDE_API int32_t WDE_CALL wde_host_get_render_stats(
    WidgetHost* host,
    uint32_t* out_presents,
    uint32_t* out_dcomp_commits,
    uint32_t* out_dcomp_coalesced,
    uint32_t* out_targets,
    uint32_t* out_upload_bytes) {
    if (host == nullptr || !host->backend) return WDE_ERR_INVALID_ARG;
    uint32_t presents = 0;
    uint32_t upload_bytes = 0;
    for (const auto* t : host->targets) {
        if (t == nullptr) continue;
        presents += t->present_count;
        upload_bytes += t->upload_bytes;
    }
    if (out_presents) *out_presents = presents;
    if (out_dcomp_commits) *out_dcomp_commits = host->backend->dcomp_commit_count();
    if (out_dcomp_coalesced) *out_dcomp_coalesced = host->backend->dcomp_coalesced_count();
    if (out_targets) *out_targets = static_cast<uint32_t>(host->targets.size());
    if (out_upload_bytes) *out_upload_bytes = upload_bytes;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_host_get_adapter_name_utf8(WidgetHost* host, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr || !host->backend) return WDE_ERR_INVALID_ARG;
    copy_utf8_out(host->backend->adapter_name(), buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_host_is_warp(WidgetHost* host) {
    if (host == nullptr || !host->backend) return 0;
    return host->backend->is_warp() ? 1 : 0;
}

WDE_API int32_t WDE_CALL wde_host_get_debug_error_count(WidgetHost* host) {
    if (host == nullptr || !host->backend) return 0;
    return host->backend->get_debug_error_count();
}

WDE_API int32_t WDE_CALL wde_host_pop_log_utf8(WidgetHost* host, uint32_t* out_level, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    uint32_t level = 0;
    std::string msg;
    if (!host->log.pop(level, msg)) {
        if (out_level) *out_level = 0;
        if (out_len) *out_len = 0;
        return WDE_STATUS_NO_LOG;
    }
    if (out_level) *out_level = level;
    copy_utf8_out(msg, buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_host_reset_all_click_through(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    for (auto* w : host->windows) {
        if (w != nullptr) {
            wde::apply_window_mode(&w->win, w->win.flags & ~WDE_WIN_CLICK_THROUGH);
        }
    }
    host->log.push(wde::kLogInfo, "Reset click-through on all windows");
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_host_request_quit(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    wde::PendingEvent ev{};
    ev.kind = WDE_EVENT_CLOSE;
    host->events.push_back(ev);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_last_error_utf8(WidgetHost* host, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    const std::string& src = (host != nullptr && !host->last_error.empty()) ? host->last_error : g_last_error;
    copy_utf8_out(src, buf, cap, out_len);
    return WDE_OK;
}

WDE_API void WDE_CALL wde_host_destroy(WidgetHost* host) {
    if (host == nullptr) return;
    try {
        host->tray.shutdown();
        wde_manager_destroy(host);
        // Clean up any plugin windows owned by the unified registry.
        for (auto& e : host->registry) {
            if (e.is_plugin) {
                if (e.renderer) wde_renderer_destroy(e.renderer);
                if (e.window) wde_window_destroy(e.window);
                e.renderer = nullptr;
                e.window = nullptr;
            }
        }
        wde::unregister_reset_hotkey();
        // Destroy any renderers/windows the caller left behind before tearing down the backend.
        while (!host->renderers.empty()) {
            wde_renderer_destroy(host->renderers.back());
        }
        while (!host->windows.empty()) {
            wde_window_destroy(host->windows.back());
        }
        if (host->backend) {
            const wde::GpuSyncResult shutdown_result = host->backend->shutdown();
            if (shutdown_result == wde::GpuSyncResult::kSyncFailed) {
                record_gpu_sync_failure(
                    host,
                    "wde_host_destroy: degraded shutdown; GPU synchronization unresolved, resources abandoned without release");
            }
        }
        delete host;
    } catch (...) {
    }
}

WDE_API int32_t WDE_CALL wde_window_create(
    WidgetHost* host,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height,
    uint32_t flags,
    const uint8_t* title_utf8,
    uint32_t title_len,
    WidgetWindow** out_window) {
    if (out_window == nullptr) {
        set_error(host, "wde_window_create: out_window is null");
        return WDE_ERR_INVALID_ARG;
    }
    *out_window = nullptr;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (width <= 0 || height <= 0) {
        set_error(host, "wde_window_create: width and height must be > 0");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        auto w = std::make_unique<WidgetWindow>();
        w->host = host;
        w->win.id = host->next_window_id++;
        w->win.x = x;
        w->win.y = y;
        w->win.logical_width = width;
        w->win.logical_height = height;
        w->win.width = width;
        w->win.height = height;
        w->win.flags = flags;
        w->win.event_queue = &host->events;
        w->win.snap_siblings = &host->snap_windows;
        w->win.snap_enabled_ptr = &host->snap_enabled;
        if (title_utf8 != nullptr && title_len > 0u) {
            w->win.title_utf8.assign(reinterpret_cast<const char*>(title_utf8), title_len);
        }
        // Reserve with amortized doubling before creating the HWND so bad_alloc cannot leak it.
        ensure_slot(host->windows);
        ensure_slot(host->snap_windows);
        if (wde::create_widget_hwnd(&w->win, w->win.title_utf8) == nullptr) {
            set_error(host, "CreateWindowExW failed");
            return WDE_ERR_WIN32;
        }
        host->windows.push_back(w.get());
        host->snap_windows.push_back(&w->win);
        clear_error(host);
        *out_window = w.release();
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_window_create: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_window_create: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API uint64_t WDE_CALL wde_window_get_id(WidgetWindow* win) {
    return (win != nullptr) ? win->win.id : 0u;
}

WDE_API int32_t WDE_CALL wde_window_get_bounds(WidgetWindow* win, int32_t* out_x, int32_t* out_y, int32_t* out_w, int32_t* out_h) {
    if (win == nullptr) return WDE_ERR_INVALID_ARG;
    if (out_x) *out_x = win->win.x;
    if (out_y) *out_y = win->win.y;
    if (out_w) *out_w = win->win.width;
    if (out_h) *out_h = win->win.height;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_get_logical_size(WidgetWindow* win, int32_t* out_w, int32_t* out_h) {
    if (win == nullptr) return WDE_ERR_INVALID_ARG;
    if (out_w) *out_w = win->win.logical_width;
    if (out_h) *out_h = win->win.logical_height;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_get_dpi_percent(WidgetWindow* win) {
    if (win == nullptr) return 100;
    return static_cast<int32_t>(wde::get_window_dpi_percent(win->win.hwnd));
}

WDE_API int32_t WDE_CALL wde_window_get_monitor_id_utf8(WidgetWindow* win, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (win == nullptr) return WDE_ERR_INVALID_ARG;
    copy_utf8_out(wde::get_window_monitor_id(win->win.hwnd), buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_ensure_on_screen(WidgetWindow* win) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    return wde::ensure_window_on_screen(&win->win) ? 1 : 0;
}

WDE_API int32_t WDE_CALL wde_window_set_bounds(WidgetWindow* win, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    if (w <= 0 || h <= 0) {
        set_error(win->host, "wde_window_set_bounds: width and height must be > 0");
        return WDE_ERR_INVALID_ARG;
    }
    wde::apply_window_bounds(&win->win, x, y, w, h);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_set_mode(WidgetWindow* win, uint32_t flags) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    wde::apply_window_mode(&win->win, flags);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_get_mode(WidgetWindow* win) {
    if (win == nullptr) return 0;
    return static_cast<int32_t>(win->win.flags);
}

WDE_API int32_t WDE_CALL wde_window_set_opacity(WidgetWindow* win, double alpha) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    if (!std::isfinite(alpha)) {
        set_error(win->host, "wde_window_set_opacity: alpha must be finite");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        const float clamped = std::clamp(static_cast<float>(alpha), 0.0f, 1.0f);
        if (win->attached_renderer != nullptr && win->host->backend) {
            std::string err;
            if (!win->host->backend->set_target_opacity(&win->attached_renderer->target, clamped, err)) {
                set_error(win->host, err);
                return WDE_ERR_D3D12;
            }
        }
        win->win.opacity = clamped;
        clear_error(win->host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(win->host, "wde_window_set_opacity: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_window_set_backdrop(WidgetWindow* win, int32_t backdrop_mode) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    wde::apply_window_backdrop(&win->win, backdrop_mode);
    clear_error(win->host);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_set_snap_enabled(WidgetHost* host, int32_t enabled) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    host->snap_enabled = (enabled != 0);
    clear_error(host);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_clear_menu_items(WidgetWindow* win) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    win->win.custom_menu_items.clear();
    clear_error(win->host);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_add_menu_item(
    WidgetWindow* win,
    int32_t item_id,
    const uint8_t* label_utf8,
    uint32_t label_len,
    int32_t checked) {
    if (win == nullptr || win->host == nullptr || label_utf8 == nullptr || label_len == 0u) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    if (label_len > kMaxMenuLabelBytes || win->win.custom_menu_items.size() >= kMaxMenuItems) {
        set_error(win->host, "wde_window_add_menu_item: menu item/label limit reached");
        return WDE_ERR_LIMIT;
    }
    try {
        wde::CustomMenuItem ci{};
        ci.item_id = item_id;
        ci.label_utf8.assign(reinterpret_cast<const char*>(label_utf8), label_len);
        ci.checked = (checked != 0);
        win->win.custom_menu_items.push_back(std::move(ci));
        clear_error(win->host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(win->host, "wde_window_add_menu_item: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_window_set_hit_mask(WidgetWindow* win, const uint8_t* mask, uint32_t w, uint32_t h) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    if ((w == 0u) != (h == 0u)) {
        set_error(win->host, "wde_window_set_hit_mask: width and height must both be zero or non-zero");
        return WDE_ERR_INVALID_ARG;
    }
    const uint64_t total64 = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
    if (total64 > kMaxHitMaskCells) {
        set_error(win->host, "wde_window_set_hit_mask: hit mask exceeds maximum area");
        return WDE_ERR_LIMIT;
    }
    const size_t total = static_cast<size_t>(total64);
    if (total > 0u && mask == nullptr) {
        set_error(win->host, "wde_window_set_hit_mask: null mask");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        if (total == 0u) {
            win->win.hit_mask.clear();
        } else {
            std::vector<uint8_t> next(mask, mask + total);
            win->win.hit_mask.swap(next);
        }
        win->win.hit_mask_w = w;
        win->win.hit_mask_h = h;
        wde::update_click_through_state(&win->win);
        clear_error(win->host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(win->host, "wde_window_set_hit_mask: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_window_clear_hit_zones(WidgetWindow* win) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    win->win.hit_zones.clear();
    win->win.pressed_zone_id = -1;
    clear_error(win->host);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_window_add_hit_zone(
    WidgetWindow* win,
    int32_t zone_id,
    int32_t logical_x,
    int32_t logical_y,
    int32_t logical_w,
    int32_t logical_h,
    int32_t kind) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    if (logical_w <= 0 || logical_h <= 0) return WDE_ERR_INVALID_ARG;
    if (win->win.hit_zones.size() >= kMaxHitZones) {
        set_error(win->host, "wde_window_add_hit_zone: hit zone limit reached");
        return WDE_ERR_LIMIT;
    }
    try {
        win->win.hit_zones.push_back(wde::HitZone{ zone_id, logical_x, logical_y, logical_w, logical_h, kind });
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(win->host, "wde_window_add_hit_zone: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_window_update_click_through(WidgetWindow* win) {
    if (win == nullptr || win->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(win->host)) return WDE_ERR_WRONG_THREAD;
    wde::update_click_through_state(&win->win);
    return win->win.ex_transparent_applied ? 1 : 0;
}

WDE_API int32_t WDE_CALL wde_window_is_visible(WidgetWindow* win) {
    if (win == nullptr || win->win.hwnd == nullptr) return 0;
    return IsWindowVisible(win->win.hwnd) ? 1 : 0;
}

WDE_API int32_t WDE_CALL wde_host_poll_event(
    WidgetHost* host,
    uint32_t* out_kind,
    uint64_t* out_window_id,
    int32_t* out_a,
    int32_t* out_b,
    int32_t* out_c,
    int32_t* out_d) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!out_kind || !out_window_id || !out_a || !out_b || !out_c || !out_d) return WDE_ERR_INVALID_ARG;
    if (host->events.empty()) {
        *out_kind = WDE_EVENT_NONE;
        *out_window_id = 0;
        *out_a = *out_b = *out_c = *out_d = 0;
        return WDE_STATUS_NO_EVENT;
    }
    const wde::PendingEvent ev = host->events.front();
    host->events.pop_front();
    *out_kind = ev.kind;
    *out_window_id = ev.window_id;
    *out_a = ev.a;
    *out_b = ev.b;
    *out_c = ev.c;
    *out_d = ev.d;
    return WDE_OK;
}

WDE_API void WDE_CALL wde_window_destroy(WidgetWindow* win) {
    if (win == nullptr) return;
    if (win->host != nullptr && !check_ui_thread(win->host)) return;
    try {
        // Safe teardown even if caller forgot to destroy attached renderer first.
        if (win->attached_renderer != nullptr && win->host != nullptr && win->host->backend) {
            const wde::GpuSyncResult drain = win->host->backend->drain_gpu();
            if (drain == wde::GpuSyncResult::kSyncFailed) {
                record_gpu_sync_failure(
                    win->host,
                    "wde_window_destroy: GPU synchronization unresolved; attached target resources abandoned without release");
            }
            auto& ts = win->host->targets;
            ts.erase(std::remove(ts.begin(), ts.end(), &win->attached_renderer->target), ts.end());
            win->host->backend->destroy_target_resources(&win->attached_renderer->target);
            win->attached_renderer->window = nullptr;
            win->attached_renderer = nullptr;
        }
        if (win->host != nullptr) {
            auto& ws = win->host->windows;
            ws.erase(std::remove(ws.begin(), ws.end(), win), ws.end());
            auto& sw = win->host->snap_windows;
            sw.erase(std::remove(sw.begin(), sw.end(), &win->win), sw.end());
            for (auto& e : win->host->registry) {
                if (e.window == win) e.window = nullptr;
            }
        }
        wde::destroy_widget_hwnd(&win->win);
        delete win;
    } catch (...) {
    }
}

WDE_API int32_t WDE_CALL wde_renderer_attach(WidgetHost* host, WidgetWindow* win, WidgetRenderer** out_ren) {
    if (out_ren == nullptr) return WDE_ERR_INVALID_ARG;
    *out_ren = nullptr;
    if (host == nullptr || !host->backend || win == nullptr || win->host != host) {
        set_error(host, "wde_renderer_attach: invalid host/window handle");
        return WDE_ERR_INVALID_ARG;
    }
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (win->attached_renderer != nullptr) {
        set_error(host, "wde_renderer_attach: window already has an attached renderer");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        auto ren = std::make_unique<WidgetRenderer>();
        ren->host = host;
        ren->window = win;
        ren->target.opacity = win->win.opacity;
        const float dpi_scale = static_cast<float>(wde::get_window_dpi_percent(win->win.hwnd)) / 100.0f;
        ensure_slot(host->targets);
        ensure_slot(host->renderers);
        std::string err;
        if (!host->backend->create_target(&ren->target, win->win.hwnd, static_cast<uint32_t>(win->win.width), static_cast<uint32_t>(win->win.height), dpi_scale, err)) {
            set_error(host, err);
            return WDE_ERR_D3D12;
        }
        host->targets.push_back(&ren->target);
        host->renderers.push_back(ren.get());
        win->attached_renderer = ren.get();
        clear_error(host);
        *out_ren = ren.release();
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_renderer_attach: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_renderer_attach: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_resize(WidgetRenderer* ren, uint32_t phys_w, uint32_t phys_h, double dpi_scale) {
    if (ren == nullptr || ren->host == nullptr || !ren->host->backend) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(ren->host)) return WDE_ERR_WRONG_THREAD;
    if (phys_w == 0u || phys_h == 0u || !std::isfinite(dpi_scale) || dpi_scale <= 0.0) {
        set_error(ren->host, "wde_renderer_resize: invalid physical size or DPI scale");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        std::string err;
        if (!ren->host->backend->resize_target(&ren->target, phys_w, phys_h, static_cast<float>(dpi_scale), err)) {
            set_error(ren->host, err);
            return ren->host->backend->is_device_lost() ? WDE_ERR_DEVICE_LOST : WDE_ERR_D3D12;
        }
        clear_error(ren->host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(ren->host, "wde_renderer_resize: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(ren->host, std::string("wde_renderer_resize: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_upload_texture_rgba8(
    WidgetHost* host,
    uint32_t tex_id,
    uint32_t width,
    uint32_t height,
    const uint8_t* rgba_pixels,
    uint32_t byte_len) {
    if (host == nullptr || !host->backend) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        std::string err;
        if (!host->backend->upload_texture_rgba8(tex_id, width, height, rgba_pixels, byte_len, err)) {
            set_error(host, err);
            if (host->backend->is_device_lost()) return WDE_ERR_DEVICE_LOST;
            if (err.find("limit") != std::string::npos) return WDE_ERR_LIMIT;
            if (err.find("GPU drain") != std::string::npos) return WDE_ERR_D3D12;
            return WDE_ERR_INVALID_ARG;
        }
        // A texture replace changes visible output even when the scene bytes are unchanged.
        for (auto* t : host->targets) {
            if (t != nullptr) t->dirty = true;
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_renderer_upload_texture_rgba8: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_renderer_upload_texture_rgba8: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_destroy_texture(WidgetHost* host, uint32_t tex_id) {
    if (host == nullptr || !host->backend) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        std::string err;
        if (!host->backend->destroy_texture(tex_id, err)) {
            set_error(host, err.empty() ? "wde_renderer_destroy_texture: texture id not found" : err);
            if (host->backend->is_device_lost()) return WDE_ERR_DEVICE_LOST;
            if (err.find("GPU drain") != std::string::npos) return WDE_ERR_D3D12;
            return WDE_ERR_INVALID_ARG;
        }
        // Drop cached scene byte signatures and force a repaint so images referencing
        // the removed texture cannot linger via stale pending instances.
        for (auto* t : host->targets) {
            if (t != nullptr) {
                t->last_scene.clear();
                t->dirty = true;
            }
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_renderer_destroy_texture: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_submit_scene(WidgetRenderer* ren, const uint8_t* cmd_bytes, uint32_t byte_len) {
    if (ren == nullptr || ren->host == nullptr || !ren->host->backend) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(ren->host)) return WDE_ERR_WRONG_THREAD;
    try {
        std::string err;
        if (!ren->host->backend->decode_scene(&ren->target, cmd_bytes, byte_len, err)) {
            set_error(ren->host, err);
            if (ren->host->backend->is_device_lost()) return WDE_ERR_DEVICE_LOST;
            if (byte_len > kMaxAbiSceneBytes) return WDE_ERR_LIMIT;
            return WDE_ERR_INVALID_ARG;
        }
        clear_error(ren->host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(ren->host, "wde_renderer_submit_scene: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(ren->host, std::string("wde_renderer_submit_scene: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_present(WidgetRenderer* ren, uint32_t sync_interval) {
    if (ren == nullptr || ren->host == nullptr || !ren->host->backend) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(ren->host)) return WDE_ERR_WRONG_THREAD;
    try {
        std::string err;
        const int32_t rc = ren->host->backend->present_target(&ren->target, sync_interval, err);
        if (rc < 0) {
            set_error(ren->host, err);
            if (rc == WDE_ERR_DEVICE_LOST && !ren->host->device_lost_notified) {
                ren->host->device_lost_notified = true;
                wde::PendingEvent ev{};
                ev.kind = WDE_EVENT_DEVICE_LOST;
                ev.window_id = ren->window ? ren->window->win.id : 0u;
                ren->host->events.push_back(ev);
            }
        } else {
            clear_error(ren->host);
        }
        return rc;
    } catch (const std::bad_alloc&) {
        set_error(ren->host, "wde_renderer_present: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(ren->host, std::string("wde_renderer_present: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_get_stats(
    WidgetRenderer* ren,
    uint32_t* out_presents,
    uint32_t* out_draws,
    uint32_t* out_glyphs_cached,
    uint32_t* out_atlas_uploads) {
    if (ren == nullptr || ren->host == nullptr || !ren->host->backend) return WDE_ERR_INVALID_ARG;
    if (out_presents)      *out_presents      = ren->target.present_count;
    if (out_draws)         *out_draws         = ren->target.last_draw_count;
    if (out_glyphs_cached) *out_glyphs_cached = ren->host->backend->cached_glyph_count();
    if (out_atlas_uploads) *out_atlas_uploads = ren->target.atlas_upload_count;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_renderer_get_ext_stats(
    WidgetRenderer* ren,
    uint32_t* out_truncated_instances,
    uint32_t* out_clip_batches,
    uint32_t* out_textures_alive,
    uint32_t* out_last_atlas_rows) {
    if (ren == nullptr || ren->host == nullptr || !ren->host->backend) return WDE_ERR_INVALID_ARG;
    if (out_truncated_instances) *out_truncated_instances = ren->target.truncated_instances;
    if (out_clip_batches)        *out_clip_batches        = ren->target.last_clip_batches;
    if (out_textures_alive)      *out_textures_alive      = ren->host->backend->texture_count();
    if (out_last_atlas_rows)     *out_last_atlas_rows     = ren->target.last_atlas_rows;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_renderer_simulate_device_loss(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->backend) {
        set_error(host, "wde_renderer_simulate_device_loss: backend unavailable");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        host->backend->mark_device_lost();
        host->device_lost_notified = true;
        wde::PendingEvent ev{};
        ev.kind = WDE_EVENT_DEVICE_LOST;
        host->events.push_back(ev);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_renderer_simulate_device_loss: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_renderer_recover_device(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->backend) {
        set_error(host, "wde_renderer_recover_device: backend unavailable");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        std::string err;
        if (!host->backend->recover_all_targets(host->adapter_flags, host->targets, err)) {
            set_error(host, err);
            return WDE_ERR_D3D12;
        }
        host->device_lost_notified = false;
        for (int32_t i = 0; i < host->plugins.count(); ++i) {
            if (auto* pm = host->plugins.get(i)) pm->last_render_ms = 0;
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_renderer_recover_device: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_renderer_recover_device: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API void WDE_CALL wde_renderer_destroy(WidgetRenderer* ren) {
    if (ren == nullptr) return;
    if (ren->host != nullptr && !check_ui_thread(ren->host)) return;
    try {
        if (ren->window != nullptr && ren->window->attached_renderer == ren) {
            ren->window->attached_renderer = nullptr;
        }
        if (ren->host != nullptr && ren->host->backend) {
            const wde::GpuSyncResult drain = ren->host->backend->drain_gpu();
            if (drain == wde::GpuSyncResult::kSyncFailed) {
                record_gpu_sync_failure(
                    ren->host,
                    "wde_renderer_destroy: GPU synchronization unresolved; target resources abandoned without release");
            }
            auto& v = ren->host->targets;
            v.erase(std::remove(v.begin(), v.end(), &ren->target), v.end());
            auto& rs = ren->host->renderers;
            rs.erase(std::remove(rs.begin(), rs.end(), ren), rs.end());
            for (auto& e : ren->host->registry) {
                if (e.renderer == ren) e.renderer = nullptr;
            }
            ren->host->backend->destroy_target_resources(&ren->target);
        }
        delete ren;
    } catch (...) {
    }
}

/* Scene builder ('WDE2') */
WDE_API int32_t WDE_CALL wde_scene_create(WidgetScene** out_scene) {
    if (out_scene == nullptr) return WDE_ERR_INVALID_ARG;
    *out_scene = nullptr;
    try { *out_scene = new WidgetScene(); return WDE_OK; }
    catch (const std::bad_alloc&) { return WDE_ERR_OUT_OF_MEMORY; }
    catch (...) { return WDE_ERR_INTERNAL; }
}

WDE_API void WDE_CALL wde_scene_reset(WidgetScene* scene) {
    if (scene == nullptr) return;
    try { scene->reset(); } catch (...) {}
}

WDE_API int32_t WDE_CALL wde_scene_clear(WidgetScene* scene, double r, double g, double b, double a) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_CLEAR);
        scene->push_f32(static_cast<float>(r)); scene->push_f32(static_cast<float>(g));
        scene->push_f32(static_cast<float>(b)); scene->push_f32(static_cast<float>(a));
    });
}

WDE_API int32_t WDE_CALL wde_scene_round_rect(
    WidgetScene* scene, double x, double y, double w, double h, double radius,
    double r, double g, double b, double a,
    double border_w, double br, double bg, double bb, double ba) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_ROUND_RECT);
        scene->push_f32(static_cast<float>(x)); scene->push_f32(static_cast<float>(y));
        scene->push_f32(static_cast<float>(w)); scene->push_f32(static_cast<float>(h)); scene->push_f32(static_cast<float>(radius));
        scene->push_f32(static_cast<float>(r)); scene->push_f32(static_cast<float>(g));
        scene->push_f32(static_cast<float>(b)); scene->push_f32(static_cast<float>(a));
        scene->push_f32(static_cast<float>(border_w));
        scene->push_f32(static_cast<float>(br)); scene->push_f32(static_cast<float>(bg));
        scene->push_f32(static_cast<float>(bb)); scene->push_f32(static_cast<float>(ba));
    });
}

WDE_API int32_t WDE_CALL wde_scene_grad_rect(
    WidgetScene* scene, double x, double y, double w, double h, double radius,
    double r0, double g0, double b0, double a0,
    double r1, double g1, double b1, double a1) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_GRADIENT_RECT);
        scene->push_f32(static_cast<float>(x)); scene->push_f32(static_cast<float>(y));
        scene->push_f32(static_cast<float>(w)); scene->push_f32(static_cast<float>(h)); scene->push_f32(static_cast<float>(radius));
        scene->push_f32(static_cast<float>(r0)); scene->push_f32(static_cast<float>(g0));
        scene->push_f32(static_cast<float>(b0)); scene->push_f32(static_cast<float>(a0));
        scene->push_f32(static_cast<float>(r1)); scene->push_f32(static_cast<float>(g1));
        scene->push_f32(static_cast<float>(b1)); scene->push_f32(static_cast<float>(a1));
    });
}

WDE_API int32_t WDE_CALL wde_scene_line(
    WidgetScene* scene, double x0, double y0, double x1, double y1, double thickness,
    double r, double g, double b, double a) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_LINE);
        scene->push_f32(static_cast<float>(x0)); scene->push_f32(static_cast<float>(y0));
        scene->push_f32(static_cast<float>(x1)); scene->push_f32(static_cast<float>(y1));
        scene->push_f32(static_cast<float>(thickness));
        scene->push_f32(static_cast<float>(r)); scene->push_f32(static_cast<float>(g));
        scene->push_f32(static_cast<float>(b)); scene->push_f32(static_cast<float>(a));
    });
}

WDE_API int32_t WDE_CALL wde_scene_text_utf8(
    WidgetScene* scene, double x, double y, double font_size,
    double r, double g, double b, double a,
    const uint8_t* utf8, uint32_t len) {
    if (scene == nullptr) return WDE_ERR_INVALID_ARG;
    if (len > 0u && utf8 == nullptr) return WDE_ERR_INVALID_ARG;
    if (len > kMaxAbiSceneTextBytes) return WDE_ERR_LIMIT;
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_TEXT_UTF8);
        scene->push_f32(static_cast<float>(x)); scene->push_f32(static_cast<float>(y)); scene->push_f32(static_cast<float>(font_size));
        scene->push_f32(static_cast<float>(r)); scene->push_f32(static_cast<float>(g));
        scene->push_f32(static_cast<float>(b)); scene->push_f32(static_cast<float>(a));
        scene->push_u32(len);
        scene->push_bytes(utf8, len);
    });
}

WDE_API int32_t WDE_CALL wde_scene_push_clip(WidgetScene* scene, double x, double y, double w, double h) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_PUSH_CLIP);
        scene->push_f32(static_cast<float>(x)); scene->push_f32(static_cast<float>(y));
        scene->push_f32(static_cast<float>(w)); scene->push_f32(static_cast<float>(h));
    });
}

WDE_API int32_t WDE_CALL wde_scene_pop_clip(WidgetScene* scene) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_POP_CLIP);
    });
}

WDE_API int32_t WDE_CALL wde_scene_image(
    WidgetScene* scene, uint32_t tex_id,
    double x, double y, double w, double h,
    double u0, double v0, double u1, double v1,
    double r, double g, double b, double a) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_IMAGE);
        scene->push_u32(tex_id);
        scene->push_f32(static_cast<float>(x)); scene->push_f32(static_cast<float>(y));
        scene->push_f32(static_cast<float>(w)); scene->push_f32(static_cast<float>(h));
        scene->push_f32(static_cast<float>(u0)); scene->push_f32(static_cast<float>(v0));
        scene->push_f32(static_cast<float>(u1)); scene->push_f32(static_cast<float>(v1));
        scene->push_f32(static_cast<float>(r)); scene->push_f32(static_cast<float>(g));
        scene->push_f32(static_cast<float>(b)); scene->push_f32(static_cast<float>(a));
    });
}

WDE_API int32_t WDE_CALL wde_scene_circle_ring(
    WidgetScene* scene,
    double cx, double cy, double radius, double thickness,
    double start_deg, double sweep_deg,
    double r, double g, double b, double a) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_CIRCLE_RING);
        scene->push_f32(static_cast<float>(cx)); scene->push_f32(static_cast<float>(cy));
        scene->push_f32(static_cast<float>(radius)); scene->push_f32(static_cast<float>(thickness));
        scene->push_f32(static_cast<float>(start_deg)); scene->push_f32(static_cast<float>(sweep_deg));
        scene->push_f32(static_cast<float>(r)); scene->push_f32(static_cast<float>(g));
        scene->push_f32(static_cast<float>(b)); scene->push_f32(static_cast<float>(a));
    });
}

WDE_API int32_t WDE_CALL wde_scene_push_opacity(WidgetScene* scene, double alpha) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_PUSH_OPACITY);
        scene->push_f32(static_cast<float>(alpha));
    });
}

WDE_API int32_t WDE_CALL wde_scene_pop_opacity(WidgetScene* scene) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_POP_OPACITY);
    });
}

WDE_API int32_t WDE_CALL wde_scene_set_transform(WidgetScene* scene, double tx, double ty, double sx, double sy, double angle_rad) {
    return run_scene_cmd(scene, [&]() {
        scene->push_u32(WDE_CMD_SET_TRANSFORM);
        scene->push_f32(static_cast<float>(tx)); scene->push_f32(static_cast<float>(ty));
        scene->push_f32(static_cast<float>(sx)); scene->push_f32(static_cast<float>(sy));
        scene->push_f32(static_cast<float>(angle_rad));
    });
}

WDE_API int32_t WDE_CALL wde_scene_submit(WidgetScene* scene, WidgetRenderer* ren) {
    if (scene == nullptr || ren == nullptr || ren->host == nullptr) return WDE_ERR_INVALID_ARG;
    if (scene->bytes.size() > 0xFFFFFFFFull) return WDE_ERR_LIMIT;
    return wde_renderer_submit_scene(ren, scene->bytes.data(), static_cast<uint32_t>(scene->bytes.size()));
}

WDE_API void WDE_CALL wde_scene_destroy(WidgetScene* scene) {
    delete scene;
}

/* System providers */
WDE_API int32_t WDE_CALL wde_sys_get_local_time(int32_t* y, int32_t* mo, int32_t* d, int32_t* h, int32_t* mi, int32_t* s, int32_t* ms) {
    int32_t vy=0, vmo=0, vd=0, vh=0, vmi=0, vs=0, vms=0;
    wde::sys_get_local_time(vy, vmo, vd, vh, vmi, vs, vms);
    if (y) *y = vy; if (mo) *mo = vmo; if (d) *d = vd;
    if (h) *h = vh; if (mi) *mi = vmi; if (s) *s = vs; if (ms) *ms = vms;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_get_metrics(int32_t* cpu, int32_t* rp, int32_t* ru, int32_t* rt) {
    int32_t vc=0, vrp=0, vru=0, vrt=0;
    wde::sys_get_metrics(vc, vrp, vru, vrt);
    if (cpu) *cpu = vc; if (rp) *rp = vrp; if (ru) *ru = vru; if (rt) *rt = vrt;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_get_battery(int32_t* pct, int32_t* chg, int32_t* has_bat) {
    int32_t vp=100, vc=1, vh=0;
    wde::sys_get_battery(vp, vc, vh);
    if (pct) *pct = vp; if (chg) *chg = vc; if (has_bat) *has_bat = vh;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_get_network_kbps(int32_t* down_kbps, int32_t* up_kbps) {
    int32_t vd=0, vu=0;
    wde::sys_get_network_kbps(vd, vu);
    if (down_kbps) *down_kbps = vd; if (up_kbps) *up_kbps = vu;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_is_dark_mode(void) { return wde::sys_is_dark_mode() ? 1 : 0; }
WDE_API int32_t WDE_CALL wde_sys_open_shell_utf8(const uint8_t* t, uint32_t len) { return wde::sys_open_shell_utf8(t, len) ? WDE_OK : WDE_ERR_WIN32; }
WDE_API int32_t WDE_CALL wde_sys_get_autostart(void) { return wde::sys_get_autostart() ? 1 : 0; }
WDE_API int32_t WDE_CALL wde_sys_set_autostart(int32_t enabled) { return wde::sys_set_autostart(enabled != 0) ? WDE_OK : WDE_ERR_WIN32; }
WDE_API int32_t WDE_CALL wde_sys_acquire_single_instance(void) { return wde::sys_acquire_single_instance() ? 1 : 0; }

WDE_API uint64_t WDE_CALL wde_sys_monotonic_ms(void) { return wde::sys_monotonic_ms(); }
WDE_API void WDE_CALL wde_sys_sleep_ms(uint32_t ms) { wde::sys_sleep_ms(ms); }
WDE_API int32_t WDE_CALL wde_sys_get_arg_count(void) { return wde::sys_get_arg_count(); }

WDE_API int32_t WDE_CALL wde_sys_get_arg_utf8(int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    uint32_t len = 0;
    if (!wde::sys_get_arg_utf8(index, buf, cap, len)) return WDE_ERR_INVALID_ARG;
    if (out_len) *out_len = len;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_get_exe_dir_utf8(uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    uint32_t len = 0;
    if (!wde::sys_get_exe_dir_utf8(buf, cap, len)) return WDE_ERR_WIN32;
    if (out_len) *out_len = len;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_write_file_utf8(const uint8_t* p, uint32_t pl, const uint8_t* d, uint32_t dl) {
    return wde::sys_write_file_utf8(p, pl, d, dl) ? WDE_OK : WDE_ERR_WIN32;
}

WDE_API int32_t WDE_CALL wde_sys_read_file_utf8(const uint8_t* p, uint32_t pl, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    uint32_t len = 0;
    if (!wde::sys_read_file_utf8(p, pl, buf, cap, len)) return WDE_ERR_WIN32;
    if (out_len) *out_len = len;
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_sys_get_state_path_utf8(uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    uint32_t len = 0;
    wde::sys_get_state_path_utf8(buf, cap, len);
    if (out_len) *out_len = len;
    return WDE_OK;
}

/* Plugins */
WDE_API int32_t WDE_CALL wde_plugins_scan(WidgetHost* host, const uint8_t* dir_utf8, uint32_t dir_len) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (dir_utf8 == nullptr || dir_len == 0u || dir_len > 4096u) return WDE_ERR_INVALID_ARG;
    try {
        std::string dir(reinterpret_cast<const char*>(dir_utf8), dir_len);
        std::string err;
        int32_t n = host->plugins.scan_directory(dir, err);
        if (!err.empty()) set_error(host, err);
        else clear_error(host);
        return n;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_plugins_scan: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_plugins_scan: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_plugins_count(WidgetHost* host) {
    return (host != nullptr) ? host->plugins.count() : 0;
}

WDE_API int32_t WDE_CALL wde_plugins_min_refresh_ms(WidgetHost* host) {
    if (host == nullptr) return 1000;
    uint32_t min_ms = 1000u;
    for (int32_t i = 0; i < host->plugins.count(); ++i) {
        const auto* pm = host->plugins.get(i);
        if (!pm || !pm->enabled) continue;
        if (pm->refresh_ms < min_ms) min_ms = pm->refresh_ms;
    }
    return static_cast<int32_t>(std::clamp<uint32_t>(min_ms, wde::kMinRefreshMs, 1000u));
}

WDE_API int32_t WDE_CALL wde_plugin_get_info_utf8(WidgetHost* host, int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        std::string info = host->plugins.format_info(index);
        if (info.empty()) return WDE_ERR_INVALID_ARG;
        copy_utf8_out(info, buf, cap, out_len);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_plugin_get_info_utf8: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_plugin_get_id_utf8(WidgetHost* host, int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    const auto* p = host->plugins.get(index);
    if (!p) return WDE_ERR_INVALID_ARG;
    copy_utf8_out(p->id, buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_get_layout(WidgetHost* host, int32_t index, int32_t* x, int32_t* y, int32_t* w, int32_t* h, int32_t* flags) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    const auto* p = host->plugins.get(index);
    if (!p) return WDE_ERR_INVALID_ARG;
    if (x) *x = p->x; if (y) *y = p->y; if (w) *w = p->width; if (h) *h = p->height;
    if (flags) {
        uint32_t f = WDE_WIN_DRAGGABLE;
        if (p->resizable) f |= WDE_WIN_RESIZABLE;
        if (p->transparent) f |= WDE_WIN_TRANSPARENT;
        if (p->click_through) f |= WDE_WIN_CLICK_THROUGH;
        if (p->always_on_top) f |= WDE_WIN_ALWAYS_ON_TOP;
        else f |= WDE_WIN_DESKTOP_ZORDER;
        *flags = static_cast<int32_t>(f);
    }
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_get_denied_count(WidgetHost* host, int32_t index) {
    if (host == nullptr) return 0;
    const auto* p = host->plugins.get(index);
    return p ? static_cast<int32_t>(p->denied_attempts) : 0;
}

WDE_API int32_t WDE_CALL wde_plugin_get_version_utf8(WidgetHost* host, int32_t index, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    const auto* p = host->plugins.get(index);
    if (!p) return WDE_ERR_INVALID_ARG;
    copy_utf8_out(p->version, buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_get_element_count(WidgetHost* host, int32_t index) {
    if (host == nullptr) return 0;
    const auto* p = host->plugins.get(index);
    return p ? static_cast<int32_t>(p->elements.size()) : 0;
}

WDE_API int32_t WDE_CALL wde_plugin_get_warning_count(WidgetHost* host, int32_t index) {
    if (host == nullptr) return 0;
    const auto* p = host->plugins.get(index);
    return p ? static_cast<int32_t>(p->warning_count) : 0;
}

WDE_API int32_t WDE_CALL wde_plugins_issue_count(WidgetHost* host) {
    return (host != nullptr) ? host->plugins.issue_count() : 0;
}

WDE_API int32_t WDE_CALL wde_plugin_get_issue_name_utf8(WidgetHost* host, int32_t issue_index, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    const auto* issue = host->plugins.issue(issue_index);
    if (!issue) return WDE_ERR_INVALID_ARG;
    copy_utf8_out(issue->dir_name, buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_get_issue_summary_utf8(WidgetHost* host, int32_t issue_index, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    const auto* issue = host->plugins.issue(issue_index);
    if (!issue) return WDE_ERR_INVALID_ARG;
    copy_utf8_out(issue->summary, buf, cap, out_len);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_set_enabled(WidgetHost* host, int32_t index, int32_t enabled) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->plugins.set_enabled(index, enabled != 0)) {
        set_error(host, "wde_plugin_set_enabled: invalid plugin index");
        return WDE_ERR_INVALID_ARG;
    }
    clear_error(host);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_set_cap_grant(WidgetHost* host, int32_t index, uint32_t cap_bit, int32_t granted) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->plugins.set_capability_grant(index, cap_bit, granted != 0)) {
        set_error(host, "wde_plugin_set_cap_grant: invalid plugin index or undeclared capability");
        return WDE_ERR_INVALID_ARG;
    }
    clear_error(host);
    return WDE_OK;
}

WDE_API int32_t WDE_CALL wde_plugin_render(WidgetHost* host, int32_t index, WidgetRenderer* ren) {
    if (host == nullptr || ren == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (ren->host != host || ren->window == nullptr || ren->window->host != host ||
        std::find(host->renderers.begin(), host->renderers.end(), ren) == host->renderers.end()) {
        set_error(host, "wde_plugin_render: renderer does not belong to host");
        return WDE_ERR_INVALID_ARG;
    }
    if (!host->backend) {
        set_error(host, "wde_plugin_render: backend unavailable");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        const auto* pm = host->plugins.get(index);
        if (pm == nullptr || !pm->enabled) {
            set_error(host, "wde_plugin_render: plugin missing or disabled");
            return WDE_ERR_INVALID_ARG;
        }
        const wde::PluginSceneData data = gather_plugin_scene_data(pm, ren);

        std::vector<uint8_t> bytes;
        if (!host->plugins.build_scene_bytes(index, data, bytes)) {
            set_error(host, "wde_plugin_render: plugin missing or disabled");
            return WDE_ERR_INVALID_ARG;
        }
        if (bytes.size() > 0xFFFFFFFFull) {
            set_error(host, "wde_plugin_render: scene exceeds maximum size");
            return WDE_ERR_LIMIT;
        }
        return wde_renderer_submit_scene(ren, bytes.data(), static_cast<uint32_t>(bytes.size()));
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_plugin_render: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_plugin_render: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_plugin_check_hot_reload(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        const int32_t issues_before = host->plugins.issue_count();
        const int32_t n = host->plugins.check_hot_reload();
        if (n > 0 || host->plugins.issue_count() != issues_before) {
            if (n > 0) {
                host->log.push(wde::kLogInfo, "Hot-reloaded " + std::to_string(n) + " plugin manifest(s)");
            }
            if (n > 0) {
                for (auto& e : host->registry) {
                    if (!e.is_plugin || e.plugin_index < 0) continue;
                    const auto* pm = host->plugins.get(e.plugin_index);
                    if (pm == nullptr) continue;
                    e.name = pm->name;
                    e.default_x = pm->x;
                    e.default_y = pm->y;
                    if (e.window == nullptr) continue;
                    set_native_window_title(e.window->win, pm->name);
                    int32_t nx = pm->x, ny = pm->y, nw = pm->width, nh = pm->height;
                    if (const auto* saved = host->state_store.get(e.id)) {
                        if (saved->has_pos) { nx = saved->x; ny = saved->y; }
                        if (saved->has_size && saved->w >= 120) nw = saved->w;
                        if (saved->has_size && saved->h >= 64) nh = saved->h;
                    }
                    if (e.window->win.x != nx || e.window->win.y != ny ||
                        e.window->win.logical_width != nw || e.window->win.logical_height != nh) {
                        wde::apply_window_bounds(&e.window->win, nx, ny, nw, nh);
                        wde::ensure_window_on_screen(&e.window->win);
                        if (e.renderer) {
                            const double scale = static_cast<double>(
                                e.window->win.dpi_percent > 0u ? e.window->win.dpi_percent : 100u) / 100.0;
                            wde_renderer_resize(e.renderer,
                                                static_cast<uint32_t>(e.window->win.width),
                                                static_cast<uint32_t>(e.window->win.height), scale);
                        }
                    }
                    uint32_t flags = WDE_WIN_DRAGGABLE | (pm->resizable ? WDE_WIN_RESIZABLE : 0u) |
                                     (pm->transparent ? WDE_WIN_TRANSPARENT : 0u) |
                                     (pm->click_through ? WDE_WIN_CLICK_THROUGH : 0u) |
                                     (pm->always_on_top ? WDE_WIN_ALWAYS_ON_TOP : WDE_WIN_DESKTOP_ZORDER);
                    if (!e.enabled) flags |= WDE_WIN_HIDDEN;
                    wde::apply_window_mode(&e.window->win, flags);
                    wde::apply_window_backdrop(&e.window->win, pm->backdrop_mode);
                    apply_plugin_zones(e.window, *pm);
                    if (e.enabled && e.renderer) e.renderer->target.dirty = true;
                }
            }
            if (host->manager_visible) wde_manager_render(host);
        }
        return n;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_plugin_check_hot_reload: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_plugin_check_hot_reload: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

/* =========================================================================
 * System Tray, Per-ID State Store, Unified Widget Registry & Manager Panel
 * ========================================================================= */
namespace {

void save_entry_to_store(WidgetHost* host, const wde::ManagedWidgetEntry& e) {
    if (!host || !e.window) return;
    wde::WidgetSavedState st{};
    st.id = e.id;
    st.x = e.window->win.x;
    st.y = e.window->win.y;
    st.w = e.window->win.logical_width;
    st.h = e.window->win.logical_height;
    st.has_pos = true;
    st.has_size = (st.w > 0 && st.h > 0);
    st.enabled = e.enabled;
    st.flags = e.window->win.flags & ~WDE_WIN_HIDDEN;
    st.has_flags = true;
    st.opacity = e.window->win.opacity;
    st.monitor_id = wde::get_window_monitor_id(e.window->win.hwnd);
    if (const auto* prev = host->state_store.get(e.id)) {
        st.user_flags = prev->user_flags;
        st.has_user_flags = prev->has_user_flags;
    }
    if (e.is_plugin && e.plugin_index >= 0) {
        if (const auto* pm = host->plugins.get(e.plugin_index)) {
            st.granted_caps = pm->granted_caps;
            st.has_grants = true;
        }
    }
    host->state_store.set(st);
}

void save_all_registry_state(WidgetHost* host) {
    if (!host) return;
    for (const auto& e : host->registry) {
        save_entry_to_store(host, e);
    }
    if (!host->state_store.loaded_path().empty()) {
        host->state_store.save(host->state_store.loaded_path());
    }
}

void apply_enabled_to_entry(WidgetHost* host, wde::ManagedWidgetEntry& e, bool enabled) {
    e.enabled = enabled;
    if (e.is_plugin && e.plugin_index >= 0) {
        host->plugins.set_enabled(e.plugin_index, enabled);
    }
    if (e.window) {
        uint32_t f = e.window->win.flags;
        if (enabled) f &= ~WDE_WIN_HIDDEN;
        else f |= WDE_WIN_HIDDEN;
        wde::apply_window_mode(&e.window->win, f);
    }
    if (enabled && e.renderer) {
        e.renderer->target.dirty = true;
    }
}

}  // namespace

WDE_API int32_t WDE_CALL wde_tray_init(WidgetHost* host, const uint8_t* tooltip_utf8, uint32_t tooltip_len) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        if (tooltip_len > 0u && tooltip_utf8 == nullptr) {
            set_error(host, "wde_tray_init: invalid tooltip pointer");
            return WDE_ERR_INVALID_ARG;
        }
        if (tooltip_len > 1024u) {
            set_error(host, "wde_tray_init: tooltip too long");
            return WDE_ERR_INVALID_ARG;
        }
        std::string tip;
        if (tooltip_utf8 && tooltip_len > 0) tip.assign(reinterpret_cast<const char*>(tooltip_utf8), tooltip_len);
        if (!host->tray.init(tip, &host->events)) {
            set_error(host, "wde_tray_init: failed to initialize tray icon");
            return WDE_ERR_WIN32;
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_tray_init: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_tray_init: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API void WDE_CALL wde_tray_shutdown(WidgetHost* host) {
    if (!host) return;
    if (!check_ui_thread(host)) return;
    try {
        host->tray.shutdown();
    } catch (...) {
    }
}

WDE_API int32_t WDE_CALL wde_state_load(WidgetHost* host, const uint8_t* path_utf8, uint32_t path_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (path_utf8 == nullptr || path_len == 0u || path_len > 32767u) {
        set_error(host, "wde_state_load: invalid state path");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        std::string p(reinterpret_cast<const char*>(path_utf8), path_len);
        if (!host->state_store.load(p)) {
            set_error(host, "wde_state_load: failed to read state file");
            return WDE_ERR_WIN32;
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_state_load: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_state_load: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_state_save(WidgetHost* host, const uint8_t* path_utf8, uint32_t path_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        save_all_registry_state(host);
        std::string p;
        if (path_utf8 && path_len > 0) {
            if (path_len > 32767u) {
                set_error(host, "wde_state_save: state path too long");
                return WDE_ERR_INVALID_ARG;
            }
            p.assign(reinterpret_cast<const char*>(path_utf8), path_len);
        } else {
            p = host->state_store.loaded_path();
        }
        if (p.empty()) {
            set_error(host, "wde_state_save: no state path configured");
            return WDE_ERR_INVALID_ARG;
        }
        if (!host->state_store.save(p)) {
            set_error(host, "wde_state_save: failed to write state file");
            return WDE_ERR_WIN32;
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_state_save: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_state_save: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_state_get_widget(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    int32_t* out_x, int32_t* out_y,
    int32_t* out_enabled, int32_t* out_flags,
    double* out_opacity, uint32_t* out_granted_caps) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!id_utf8 || id_len == 0 || id_len > 128u) return WDE_ERR_INVALID_ARG;
    try {
        std::string id(reinterpret_cast<const char*>(id_utf8), id_len);
        if (!is_safe_widget_id(id)) return WDE_ERR_INVALID_ARG;
        const auto* st = host->state_store.get(id);
        if (!st) return WDE_STATUS_NO_EVENT;
        if (out_x) *out_x = st->x;
        if (out_y) *out_y = st->y;
        if (out_enabled) *out_enabled = st->enabled ? 1 : 0;
        if (out_flags) *out_flags = static_cast<int32_t>(st->flags);
        if (out_opacity) *out_opacity = static_cast<double>(st->opacity);
        if (out_granted_caps) *out_granted_caps = st->granted_caps;
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_state_get_widget: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_state_set_widget(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    int32_t x, int32_t y,
    int32_t enabled, int32_t flags,
    double opacity, uint32_t granted_caps,
    const uint8_t* monitor_utf8, uint32_t monitor_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!id_utf8 || id_len == 0 || id_len > 128u) {
        set_error(host, "wde_state_set_widget: invalid widget id");
        return WDE_ERR_INVALID_ARG;
    }
    if (!std::isfinite(opacity)) {
        set_error(host, "wde_state_set_widget: opacity must be finite");
        return WDE_ERR_INVALID_ARG;
    }
    if ((monitor_len > 0u && monitor_utf8 == nullptr) || monitor_len > 256u) {
        set_error(host, "wde_state_set_widget: invalid monitor id");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        const std::string id(reinterpret_cast<const char*>(id_utf8), id_len);
        if (!is_safe_widget_id(id)) {
            set_error(host, "wde_state_set_widget: unsafe widget id");
            return WDE_ERR_INVALID_ARG;
        }
        wde::WidgetSavedState st{};
        if (const auto* prev = host->state_store.get(id)) {
            st = *prev;
        }
        st.id = id;
        st.x = x; st.y = y; st.has_pos = true;
        st.enabled = (enabled != 0);
        st.flags = static_cast<uint32_t>(flags); st.has_flags = true;
        st.opacity = std::clamp(static_cast<float>(opacity), 0.1f, 1.0f);
        st.granted_caps = granted_caps; st.has_grants = true;
        if (monitor_utf8 && monitor_len > 0) st.monitor_id.assign(reinterpret_cast<const char*>(monitor_utf8), monitor_len);
        host->state_store.set(st);
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_state_set_widget: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_state_get_user_flags(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    uint32_t* out_user_flags) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!id_utf8 || id_len == 0 || id_len > 128u || !out_user_flags) return WDE_ERR_INVALID_ARG;
    try {
        std::string id(reinterpret_cast<const char*>(id_utf8), id_len);
        if (!is_safe_widget_id(id)) return WDE_ERR_INVALID_ARG;
        const auto* st = host->state_store.get(id);
        if (!st || !st->has_user_flags) {
            *out_user_flags = 0u;
            return WDE_STATUS_NO_EVENT;
        }
        *out_user_flags = st->user_flags;
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_state_get_user_flags: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_state_set_user_flags(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    uint32_t user_flags) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!id_utf8 || id_len == 0 || id_len > 128u) {
        set_error(host, "wde_state_set_user_flags: invalid widget id");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        std::string id(reinterpret_cast<const char*>(id_utf8), id_len);
        if (!is_safe_widget_id(id)) {
            set_error(host, "wde_state_set_user_flags: unsafe widget id");
            return WDE_ERR_INVALID_ARG;
        }
        wde::WidgetSavedState st{};
        if (const auto* prev = host->state_store.get(id)) {
            st = *prev;
        } else {
            st.id = id;
        }
        st.user_flags = user_flags;
        st.has_user_flags = true;
        host->state_store.set(st);
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_state_set_user_flags: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    }
}

WDE_API int32_t WDE_CALL wde_registry_register_builtin(
    WidgetHost* host,
    const uint8_t* id_utf8, uint32_t id_len,
    const uint8_t* name_utf8, uint32_t name_len,
    WidgetWindow* win, WidgetRenderer* ren,
    int32_t default_x, int32_t default_y) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!id_utf8 || id_len == 0 || id_len > 128u || !win || !ren ||
        (name_len > 0u && name_utf8 == nullptr) || name_len > 512u) {
        set_error(host, "wde_registry_register_builtin: invalid arguments");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        const std::string id(reinterpret_cast<const char*>(id_utf8), id_len);
        if (!is_safe_widget_id(id)) {
            set_error(host, "wde_registry_register_builtin: unsafe widget id");
            return WDE_ERR_INVALID_ARG;
        }
        if (win->host != host || ren->host != host || win->attached_renderer != ren ||
            std::find(host->renderers.begin(), host->renderers.end(), ren) == host->renderers.end()) {
            set_error(host, "wde_registry_register_builtin: window/renderer does not belong to host");
            return WDE_ERR_INVALID_ARG;
        }
        for (const auto& existing : host->registry) {
            if (existing.id == id) {
                set_error(host, "wde_registry_register_builtin: duplicate widget id '" + id + "'");
                return WDE_ERR_INVALID_ARG;
            }
        }

        wde::ManagedWidgetEntry e{};
        e.id = id;
        e.name = (name_utf8 && name_len > 0) ? std::string(reinterpret_cast<const char*>(name_utf8), name_len) : e.id;
        e.is_plugin = false;
        e.window = win;
        e.renderer = ren;
        e.default_x = default_x;
        e.default_y = default_y;
        e.enabled = true;

        if (const auto* saved = host->state_store.get(e.id)) {
            const int32_t lw = (saved->has_size && saved->w >= 120) ? saved->w : win->win.logical_width;
            const int32_t lh = (saved->has_size && saved->h >= 64) ? saved->h : win->win.logical_height;
            if (saved->has_pos || saved->has_size) {
                wde::apply_window_bounds(&win->win, saved->has_pos ? saved->x : win->win.x,
                                         saved->has_pos ? saved->y : win->win.y, lw, lh);
                wde::ensure_window_on_screen(&win->win);
            }
            if (saved->has_flags) {
                wde::apply_window_mode(&win->win, saved->flags);
            }
            const double safe_opacity = std::isfinite(saved->opacity)
                ? static_cast<double>(std::clamp(saved->opacity, 0.1f, 1.0f)) : 1.0;
            const int32_t op_rc = wde_window_set_opacity(win, safe_opacity);
            if (op_rc != WDE_OK) return op_rc;
            apply_enabled_to_entry(host, e, saved->enabled);
        } else {
            wde::apply_window_bounds(&win->win, default_x, default_y,
                                     win->win.logical_width, win->win.logical_height);
        }

        host->registry.push_back(std::move(e));
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_registry_register_builtin: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_registry_register_builtin: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_registry_sync_plugins(WidgetHost* host, const uint8_t* plugins_dir_utf8, uint32_t dir_len) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        if (plugins_dir_utf8 != nullptr && dir_len > 0u) {
            if (dir_len > 4096u) {
                set_error(host, "wde_registry_sync_plugins: plugins directory path too long");
                return WDE_ERR_INVALID_ARG;
            }
            host->plugins_dir.assign(reinterpret_cast<const char*>(plugins_dir_utf8), dir_len);
        } else if (plugins_dir_utf8 != nullptr && dir_len == 0u) {
            set_error(host, "wde_registry_sync_plugins: empty plugins directory path");
            return WDE_ERR_INVALID_ARG;
        }
        if (host->plugins_dir.empty()) {
            set_error(host, "wde_registry_sync_plugins: plugins directory not configured");
            return WDE_ERR_INVALID_ARG;
        }

        // Snapshot current plugin state in memory before a potentially failing scan.
        for (auto& e : host->registry) {
            if (e.is_plugin) save_entry_to_store(host, e);
        }

        std::string err;
        const int32_t count = host->plugins.scan_directory(host->plugins_dir, err);
        if (!err.empty()) {
            set_error(host, "wde_registry_sync_plugins: " + err);
            return 0;
        }
        try {
            host->registry.reserve(host->registry.size() + static_cast<size_t>(std::max<int32_t>(0, count)));
        } catch (const std::bad_alloc&) {
            set_error(host, "wde_registry_sync_plugins: out of memory");
            return WDE_ERR_OUT_OF_MEMORY;
        }

        for (auto& e : host->registry) {
            if (!e.is_plugin) continue;
            if (e.renderer) {
                wde_renderer_destroy(e.renderer);
                e.renderer = nullptr;
            }
            if (e.window) {
                wde_window_destroy(e.window);
                e.window = nullptr;
            }
        }
        host->registry.erase(
            std::remove_if(host->registry.begin(), host->registry.end(),
                           [](const wde::ManagedWidgetEntry& e) { return e.is_plugin; }),
            host->registry.end());

        const size_t created_start = host->registry.size();
        bool had_failure = false;
        auto rollback_created = [&]() {
            for (size_t j = created_start; j < host->registry.size(); ++j) {
                auto& e = host->registry[j];
                if (e.renderer) wde_renderer_destroy(e.renderer);
                if (e.window) wde_window_destroy(e.window);
                e.renderer = nullptr;
                e.window = nullptr;
            }
            host->registry.erase(host->registry.begin() + static_cast<std::ptrdiff_t>(created_start),
                                 host->registry.end());
        };

        try {
            for (int32_t i = 0; i < count; ++i) {
                const auto* pm = host->plugins.get(i);
                if (!pm) continue;

                int32_t x = pm->x, y = pm->y;
                uint32_t flags = WDE_WIN_DRAGGABLE | (pm->resizable ? WDE_WIN_RESIZABLE : 0u) |
                                 (pm->transparent ? WDE_WIN_TRANSPARENT : 0u) |
                                 (pm->click_through ? WDE_WIN_CLICK_THROUGH : 0u) |
                                 (pm->always_on_top ? WDE_WIN_ALWAYS_ON_TOP : WDE_WIN_DESKTOP_ZORDER);
                bool enabled = pm->enabled;
                float opacity = 1.0f;
                int32_t lw = pm->width, lh = pm->height;

                if (const auto* saved = host->state_store.get(pm->id)) {
                    if (saved->has_pos) { x = saved->x; y = saved->y; }
                    if (saved->has_size && saved->w >= 120) lw = saved->w;
                    if (saved->has_size && saved->h >= 64) lh = saved->h;
                    if (saved->has_flags) flags = saved->flags;
                    enabled = saved->enabled;
                    opacity = std::isfinite(saved->opacity) ? std::clamp(saved->opacity, 0.1f, 1.0f) : 1.0f;
                    if (saved->has_grants) {
                        host->plugins.set_capability_mask(i, saved->granted_caps);
                    }
                }
                if (!enabled) flags |= WDE_WIN_HIDDEN;

                WidgetWindow* pw = nullptr;
                if (wde_window_create(host, x, y, lw, lh, flags,
                                      reinterpret_cast<const uint8_t*>(pm->name.data()),
                                      static_cast<uint32_t>(pm->name.size()), &pw) != WDE_OK || !pw) {
                    had_failure = true;
                    continue;
                }
                wde::ensure_window_on_screen(&pw->win);
                apply_plugin_zones(pw, *pm);
                if (wde_window_set_opacity(pw, static_cast<double>(opacity)) != WDE_OK) had_failure = true;
                if (pm->backdrop_mode != WDE_BACKDROP_NONE) {
                    wde::apply_window_backdrop(&pw->win, pm->backdrop_mode);
                }
                // Inject per-widget custom context menu items for plugins.
                pw->win.custom_menu_items.push_back({ 9001, "Edit widget.toml", false });
                pw->win.custom_menu_items.push_back({ 9002, "Open Plugin Folder", false });
                pw->win.custom_menu_items.push_back({ 9003, "Hide This Widget", false });

                WidgetRenderer* pr = nullptr;
                if (wde_renderer_attach(host, pw, &pr) != WDE_OK || !pr) {
                    wde_window_destroy(pw);
                    had_failure = true;
                    continue;
                }

                wde::ManagedWidgetEntry e{};
                e.id = pm->id;
                e.name = pm->name;
                e.is_plugin = true;
                e.plugin_index = i;
                e.enabled = enabled;
                e.default_x = pm->x;
                e.default_y = pm->y;
                e.window = pw;
                e.renderer = pr;
                host->plugins.set_enabled(i, enabled);
                host->registry.push_back(std::move(e));
            }
        } catch (...) {
            rollback_created();
            throw;
        }

        host->log.push(wde::kLogInfo, "Registry synced " + std::to_string(count) + " plugin widget(s), " +
                                      std::to_string(host->plugins.issue_count()) + " issue(s)");
        if (had_failure) set_error(host, "wde_registry_sync_plugins: one or more plugin windows failed to initialize");
        else clear_error(host);
        if (host->manager_visible) wde_manager_render(host);
        return count;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_registry_sync_plugins: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_registry_sync_plugins: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_registry_count(WidgetHost* host) {
    return host ? static_cast<int32_t>(host->registry.size()) : 0;
}

WDE_API int32_t WDE_CALL wde_registry_tick_and_render(WidgetHost* host) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->backend) {
        set_error(host, "wde_registry_tick_and_render: backend unavailable");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        host->backend->begin_present_batch();
        const uint64_t now_ms = static_cast<uint64_t>(wde::sys_monotonic_ms());
        int32_t rendered = 0;
        int32_t first_fail = 0;
        std::string first_fail_err;
        for (auto& e : host->registry) {
            if (!e.enabled || !e.is_plugin || !e.renderer) continue;
            auto* pm = host->plugins.get(e.plugin_index);
            if (pm && pm->last_render_ms != 0 && now_ms >= pm->last_render_ms &&
                (now_ms - pm->last_render_ms) < pm->refresh_ms) {
                continue;
            }
            if (wde_plugin_render(host, e.plugin_index, e.renderer) == WDE_OK) {
                const int32_t prc = wde_renderer_present(e.renderer, 0);
                if (prc == WDE_OK) {
                    if (pm) pm->last_render_ms = now_ms;
                    rendered++;
                } else if (first_fail == 0) {
                    first_fail = prc;
                    first_fail_err = host->last_error;
                }
            } else if (first_fail == 0) {
                first_fail = WDE_ERR_D3D12;
                first_fail_err = host->last_error;
            }
        }
        std::string err;
        const int32_t erc = host->backend->end_present_batch(err);
        if (erc < 0) {
            set_error(host, err);
            if (rendered == 0) return erc;
        }
        if (rendered == 0 && first_fail != 0) {
            if (!first_fail_err.empty()) set_error(host, first_fail_err);
            return first_fail < 0 ? first_fail : WDE_ERR_D3D12;
        }
        return rendered;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_registry_tick_and_render: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_registry_tick_and_render: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_registry_handle_window_event(
    WidgetHost* host, uint32_t kind, uint64_t win_id, int32_t a, int32_t b, int32_t c) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;

    try {
        if (kind == WDE_EVENT_RESET_CLICK_THROUGH) {
            wde_host_reset_all_click_through(host);
            save_all_registry_state(host);
            if (host->manager_visible) wde_manager_render(host);
            return 1;
        }
        if (kind == WDE_EVENT_RESET_POSITIONS) {
            return wde_registry_reset_positions(host);
        }
        if (kind == WDE_EVENT_TRAY_CLICK) {
            wde_manager_toggle(host);
            return 1;
        }
        if (kind == WDE_EVENT_RELOAD_PLUGINS) {
            wde_registry_sync_plugins(host, nullptr, 0);
            return 1;
        }
        if (kind == WDE_EVENT_ZONE_CLICK && host->manager_win && host->manager_win->win.id == win_id) {
            return wde_manager_handle_zone_click(host, a);
        }
        if (kind == WDE_EVENT_TEXT_INPUT && host->manager_win && host->manager_win->win.id == win_id) {
            return wde_manager_handle_text_input(host, a);
        }
        if (kind == WDE_EVENT_WHEEL && host->manager_win && host->manager_win->win.id == win_id) {
            return wde_manager_handle_wheel(host, a);
        }
        if (kind == WDE_EVENT_DISPLAY_CHG) {
            for (auto& e : host->registry) {
                if (e.window) wde::ensure_window_on_screen(&e.window->win);
            }
            return 1;
        }

        // Match specific window in unified registry (or Manager Panel).
        if (host->manager_win && host->manager_win->win.id == win_id && host->manager_ren) {
            if (kind == WDE_EVENT_RESIZE) {
                const int32_t rc = wde_renderer_resize(host->manager_ren, static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<double>(c) / 100.0);
                if (rc != WDE_OK) return 1;
                wde_manager_render(host);
                return 1;
            }
            if (kind == WDE_EVENT_DPI_CHANGED) {
                const int32_t rc = wde_renderer_resize(host->manager_ren, static_cast<uint32_t>(b), static_cast<uint32_t>(c), static_cast<double>(a) / 100.0);
                if (rc != WDE_OK) return 1;
                wde_manager_render(host);
                return 1;
            }
        }

        for (auto& e : host->registry) {
            if (!e.window || e.window->win.id != win_id) continue;
            if (kind == WDE_EVENT_RESIZE && e.renderer) {
                const int32_t rc = wde_renderer_resize(e.renderer, static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<double>(c) / 100.0);
                if (rc == WDE_OK && e.is_plugin && e.enabled &&
                    wde_plugin_render(host, e.plugin_index, e.renderer) == WDE_OK) {
                    wde_renderer_present(e.renderer, 0);
                }
                return 1;
            }
            if (kind == WDE_EVENT_DPI_CHANGED && e.renderer) {
                const int32_t rc = wde_renderer_resize(e.renderer, static_cast<uint32_t>(b), static_cast<uint32_t>(c), static_cast<double>(a) / 100.0);
                if (rc == WDE_OK && e.is_plugin && e.enabled &&
                    wde_plugin_render(host, e.plugin_index, e.renderer) == WDE_OK) {
                    wde_renderer_present(e.renderer, 0);
                }
                return 1;
            }
            if (kind == WDE_EVENT_MOVED) {
                save_entry_to_store(host, e);
                return 1;
            }
            if (kind == WDE_EVENT_ZONE_CLICK && e.is_plugin && e.enabled && e.plugin_index >= 0) {
                const auto* pm = host->plugins.get(e.plugin_index);
                if (pm) {
                    const int32_t zone_idx = a - wde::kPluginZoneIdBase;
                    if (zone_idx >= 0 && static_cast<size_t>(zone_idx) < pm->zones.size()) {
                        const std::string zone_id = pm->zones[static_cast<size_t>(zone_idx)].id;
                        const double scale = (e.window && e.window->win.dpi_percent > 0u)
                            ? (static_cast<double>(e.window->win.dpi_percent) / 100.0) : 1.0;
                        const float lx = static_cast<float>(static_cast<double>(b) / scale);
                        const float ly = static_cast<float>(static_cast<double>(c) / scale);
                        const wde::PluginSceneData data = gather_plugin_scene_data(pm, e.renderer);
                        host->plugins.run_click(e.plugin_index, zone_id, lx, ly, data);
                        if (e.renderer && wde_plugin_render(host, e.plugin_index, e.renderer) == WDE_OK) {
                            if (wde_renderer_present(e.renderer, 0) == WDE_OK) {
                                if (auto* mut = host->plugins.get(e.plugin_index)) {
                                    mut->last_render_ms = static_cast<uint64_t>(wde::sys_monotonic_ms());
                                }
                            }
                        }
                    }
                }
                return 1;
            }
            if (kind == WDE_EVENT_MENU_CMD && e.is_plugin && e.plugin_index >= 0) {
                const auto* pm = host->plugins.get(e.plugin_index);
                if (pm) {
                    if (a == 9001) {
                        wde::sys_open_shell_utf8(reinterpret_cast<const uint8_t*>(pm->manifest_path.data()),
                                                 static_cast<uint32_t>(pm->manifest_path.size()));
                    } else if (a == 9002) {
                        wde::sys_open_shell_utf8(reinterpret_cast<const uint8_t*>(pm->dir_path.data()),
                                                 static_cast<uint32_t>(pm->dir_path.size()));
                    } else if (a == 9003) {
                        apply_enabled_to_entry(host, e, false);
                        save_all_registry_state(host);
                        if (host->manager_visible) wde_manager_render(host);
                    }
                }
                return 1;
            }
        }
        return 0;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_registry_handle_window_event: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_registry_handle_window_event: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_registry_reset_positions(WidgetHost* host) {
    if (host == nullptr) return WDE_ERR_INVALID_ARG;
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        for (auto& e : host->registry) {
            if (e.window) {
                wde::apply_window_bounds(&e.window->win, e.default_x, e.default_y,
                                         e.window->win.logical_width, e.window->win.logical_height);
                wde::ensure_window_on_screen(&e.window->win);
            }
        }
        save_all_registry_state(host);
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_registry_reset_positions: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_registry_reset_positions: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_manager_create(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (host->manager_win) return WDE_OK;

    try {
        const char* title = "Hiraeth Widget Manager";
        const int32_t initial_rows = std::clamp<int32_t>(static_cast<int32_t>(host->registry.size()), 1, wde::kManagerMaxVisibleRows);
        const int32_t init_h = wde::kManagerHeaderHeight + wde::kManagerFilterBarHeight +
                               initial_rows * wde::kManagerRowHeight +
                               wde::kManagerFooterHeight;
        WidgetWindow* mw = nullptr;
        int32_t rc = wde_window_create(host, 180, 120, wde::kManagerPanelWidth, init_h,
                                       WDE_WIN_TRANSPARENT | WDE_WIN_ALWAYS_ON_TOP | WDE_WIN_HIDDEN,
                                       reinterpret_cast<const uint8_t*>(title),
                                       static_cast<uint32_t>(std::strlen(title)), &mw);
        if (rc != WDE_OK || !mw) return rc;

        WidgetRenderer* mr = nullptr;
        rc = wde_renderer_attach(host, mw, &mr);
        if (rc != WDE_OK || !mr) {
            wde_window_destroy(mw);
            return rc;
        }

        host->manager_win = mw;
        host->manager_ren = mr;
        host->manager_visible = false;
        host->manager_pending_high_surrogate = 0;
        host->manager_mask_w = 0;
        host->manager_mask_h = 0;
        host->manager_mask.clear();
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_manager_create: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_manager_create: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_manager_set_visible(WidgetHost* host, int32_t visible) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->manager_win) {
        set_error(host, "wde_manager_set_visible: manager panel not created");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        host->manager_visible = (visible != 0);
        if (!host->manager_visible) host->manager_pending_high_surrogate = 0;
        uint32_t f = host->manager_win->win.flags;
        if (host->manager_visible) f &= ~WDE_WIN_HIDDEN;
        else f |= WDE_WIN_HIDDEN;
        wde::apply_window_mode(&host->manager_win->win, f);
        if (host->manager_visible) {
            const int32_t rc = wde_manager_render(host);
            if (rc != WDE_OK) return rc;
        }
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_manager_set_visible: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_manager_set_visible: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_manager_is_visible(WidgetHost* host) {
    return (host && host->manager_visible) ? 1 : 0;
}

WDE_API int32_t WDE_CALL wde_manager_toggle(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (host->manager_win == nullptr) {
        set_error(host, "wde_manager_toggle: manager panel not created");
        return WDE_ERR_INVALID_ARG;
    }
    return wde_manager_set_visible(host, host->manager_visible ? 0 : 1);
}

WDE_API int32_t WDE_CALL wde_manager_render(WidgetHost* host) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->manager_win || !host->manager_ren) {
        set_error(host, "wde_manager_render: manager panel not created");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        wde::ManagerPanelModel model;
        model.filter = host->manager_filter;
        model.total_widgets = static_cast<int32_t>(host->registry.size());
        for (const auto& e : host->registry) {
            if (e.is_plugin) model.plugin_count++;
        }
        model.builtin_count = model.total_widgets - model.plugin_count;
        model.issue_count = host->plugins.issue_count();
        model.docs_query = host->manager_docs_query;
        model.docs_section = host->manager_docs_section;
        model.docs_scroll = host->manager_docs_scroll;
        model.list_scroll = host->manager_list_scroll;

        const std::vector<size_t> visible = manager_visible_registry_indices(host);
        std::vector<wde::ManagedWidgetEntry> entries;
        entries.reserve(visible.size());
        for (size_t idx : visible) {
            if (idx < host->registry.size()) entries.push_back(host->registry[idx]);
        }

        std::vector<uint8_t> bytes;
        int32_t desired_h = 200;
        if (!wde::build_manager_panel_scene(host, entries, host->manager_win, model, bytes, desired_h)) {
            set_error(host, "wde_manager_render: failed to build manager scene");
            return WDE_ERR_INTERNAL;
        }
        host->manager_docs_section = model.docs_section;
        host->manager_docs_scroll = model.docs_scroll;
        host->manager_list_scroll = model.list_scroll;
        if (desired_h < 1) {
            set_error(host, "wde_manager_render: invalid manager height");
            return WDE_ERR_INTERNAL;
        }
        if (host->manager_win->win.logical_height != desired_h || host->manager_win->win.logical_width != wde::kManagerPanelWidth) {
            wde::apply_window_bounds(&host->manager_win->win, host->manager_win->win.x, host->manager_win->win.y, wde::kManagerPanelWidth, desired_h);
            const double scale = static_cast<double>(host->manager_win->win.dpi_percent) / 100.0;
            const int32_t rrc = wde_renderer_resize(host->manager_ren,
                                                    static_cast<uint32_t>(std::max<int32_t>(1, host->manager_win->win.width)),
                                                    static_cast<uint32_t>(std::max<int32_t>(1, host->manager_win->win.height)), scale);
            if (rrc != WDE_OK) return rrc;
        }
        // Rounded shell hit mask keeps the transparent corners/outside click-through.
        if (desired_h > 8) {
            const int32_t mw = wde::kManagerPanelWidth;
            const int32_t mh = desired_h;
            if (host->manager_mask_w != mw || host->manager_mask_h != mh) {
                host->manager_mask.assign(static_cast<size_t>(mw) * static_cast<size_t>(mh), 0u);
                const float x0 = 4.0f, y0 = 4.0f;
                const float x1 = static_cast<float>(mw - 4), y1 = static_cast<float>(mh - 4);
                const float rad = 16.0f;
                for (int32_t y = 0; y < mh; ++y) {
                    const float py = static_cast<float>(y) + 0.5f;
                    for (int32_t x = 0; x < mw; ++x) {
                        const float px = static_cast<float>(x) + 0.5f;
                        const float qx = std::clamp(px, x0 + rad, x1 - rad) - px;
                        const float qy = std::clamp(py, y0 + rad, y1 - rad) - py;
                        const bool in_inner = (px >= x0 + rad && px <= x1 - rad) || (py >= y0 + rad && py <= y1 - rad);
                        const bool inside = (px >= x0 && px <= x1 && py >= y0 && py <= y1) &&
                                            (in_inner || (qx * qx + qy * qy) <= rad * rad);
                        if (inside) host->manager_mask[static_cast<size_t>(y) * static_cast<size_t>(mw) + static_cast<size_t>(x)] = 1u;
                    }
                }
                const int32_t hrc = wde_window_set_hit_mask(host->manager_win, host->manager_mask.data(),
                                                            static_cast<uint32_t>(mw), static_cast<uint32_t>(mh));
                if (hrc != WDE_OK) {
                    host->manager_mask_w = 0;
                    host->manager_mask_h = 0;
                    return hrc;
                }
                host->manager_mask_w = mw;
                host->manager_mask_h = mh;
            }
        }
        int32_t rc = wde_renderer_submit_scene(host->manager_ren, bytes.data(), static_cast<uint32_t>(bytes.size()));
        if (rc != WDE_OK) return rc;
        rc = wde_renderer_present(host->manager_ren, 0);
        if (rc != WDE_OK) return rc;
        clear_error(host);
        return WDE_OK;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_manager_render: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_manager_render: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_manager_handle_zone_click(WidgetHost* host, int32_t zone_id) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    try {
        if (zone_id == wde::ManagerZone::kClose) {
            return wde_manager_set_visible(host, 0);
        }
        if (zone_id >= wde::ManagerZone::kFilterAll && zone_id <= wde::ManagerZone::kFilterDocs) {
            const int32_t new_filter = zone_id - wde::ManagerZone::kFilterAll;
            if (host->manager_filter != new_filter) {
                host->manager_filter = new_filter;
                host->manager_list_scroll = 0;
                host->manager_docs_scroll = 0;
                host->manager_pending_high_surrogate = 0;
            }
            return wde_manager_render(host);
        }
        if (zone_id == wde::ManagerZone::kOpenPluginsDir) {
            if (!host->plugins_dir.empty()) {
                wde::sys_open_shell_utf8(reinterpret_cast<const uint8_t*>(host->plugins_dir.data()),
                                         static_cast<uint32_t>(host->plugins_dir.size()));
            }
            return WDE_OK;
        }
        if (zone_id == wde::ManagerZone::kReloadPlugins) {
            const int32_t rc = wde_registry_sync_plugins(host, nullptr, 0);
            return rc < 0 ? rc : WDE_OK;
        }
        if (zone_id == wde::ManagerZone::kResetPositions) {
            return wde_registry_reset_positions(host);
        }
        if (zone_id == wde::ManagerZone::kResetCT) {
            wde_host_reset_all_click_through(host);
            save_all_registry_state(host);
            return wde_manager_render(host);
        }
        if (zone_id == wde::ManagerZone::kAutostart) {
            wde::sys_set_autostart(!wde::sys_get_autostart());
            return wde_manager_render(host);
        }
        if (zone_id == wde::ManagerZone::kQuit) {
            wde_host_request_quit(host);
            return WDE_OK;
        }
        if (zone_id == wde::ManagerZone::kDocsSearchField) {
            return WDE_OK;
        }
        if (zone_id == wde::ManagerZone::kDocsSearchClear) {
            host->manager_docs_query.clear();
            host->manager_docs_section = -1;
            host->manager_docs_scroll = 0;
            return wde_manager_render(host);
        }
        if (zone_id == wde::ManagerZone::kDocsPrev) {
            host->manager_docs_scroll = std::max<int32_t>(0, host->manager_docs_scroll - wde::kManagerDocsPageLines);
            return wde_manager_render(host);
        }
        if (zone_id == wde::ManagerZone::kDocsNext) {
            host->manager_docs_scroll += wde::kManagerDocsPageLines;
            return wde_manager_render(host);
        }
        if (zone_id >= wde::ManagerZone::kDocsSectionBase &&
            zone_id < wde::ManagerZone::kDocsSectionBase +
                          wde::kManagerMaxVisibleDocRows * wde::ManagerZone::kDocsSectionStride) {
            const int32_t rel = zone_id - wde::ManagerZone::kDocsSectionBase;
            const int32_t row = rel / wde::ManagerZone::kDocsSectionStride;
            const std::vector<int> matches = wde::widget_docs_search(host->manager_docs_query);
            if (row >= 0 && row < static_cast<int32_t>(matches.size()) &&
                (rel % wde::ManagerZone::kDocsSectionStride) == 0) {
                host->manager_docs_section = matches[static_cast<size_t>(row)];
                host->manager_docs_scroll = 0;
                return wde_manager_render(host);
            }
            set_error(host, "wde_manager_handle_zone_click: invalid docs row");
            return WDE_ERR_INVALID_ARG;
        }

        if (zone_id >= wde::ManagerZone::kIssueRowBase &&
            zone_id < wde::ManagerZone::kIssueRowBase + wde::kManagerMaxVisibleIssues * wde::ManagerZone::kIssueRowStride) {
            const int32_t rel = zone_id - wde::ManagerZone::kIssueRowBase;
            const int32_t issue_index = rel / wde::ManagerZone::kIssueRowStride;
            const int32_t col = rel % wde::ManagerZone::kIssueRowStride;
            const auto* issue = issue_index >= 0 ? host->plugins.issue(issue_index) : nullptr;
            if (!issue || col != wde::ManagerZone::kIssueColOpen) {
                set_error(host, "wde_manager_handle_zone_click: invalid issue row");
                return WDE_ERR_INVALID_ARG;
            }
            if (!issue->dir_path.empty()) {
                wde::sys_open_shell_utf8(reinterpret_cast<const uint8_t*>(issue->dir_path.data()),
                                         static_cast<uint32_t>(issue->dir_path.size()));
            }
            return WDE_OK;
        }

        if (zone_id >= wde::ManagerZone::kRowBase) {
            const int32_t rel = zone_id - wde::ManagerZone::kRowBase;
            const int32_t row = rel / wde::ManagerZone::kRowStride;
            const int32_t col = rel % wde::ManagerZone::kRowStride;
            const std::vector<size_t> visible = manager_visible_registry_indices(host);
            if (row >= 0 && row < static_cast<int32_t>(visible.size())) {
                auto& e = host->registry[visible[static_cast<size_t>(row)]];
                if (col == wde::ManagerZone::kColEnable) {
                    apply_enabled_to_entry(host, e, !e.enabled);
                } else if (col == wde::ManagerZone::kColCT && e.window) {
                    wde::apply_window_mode(&e.window->win, e.window->win.flags ^ WDE_WIN_CLICK_THROUGH);
                } else if (col == wde::ManagerZone::kColTop && e.window) {
                    const bool is_top = (e.window->win.flags & WDE_WIN_ALWAYS_ON_TOP) != 0u;
                    uint32_t nf = is_top
                        ? ((e.window->win.flags & ~WDE_WIN_ALWAYS_ON_TOP) | WDE_WIN_DESKTOP_ZORDER)
                        : ((e.window->win.flags & ~WDE_WIN_DESKTOP_ZORDER) | WDE_WIN_ALWAYS_ON_TOP);
                    wde::apply_window_mode(&e.window->win, nf);
                } else if (col == wde::ManagerZone::kColOpacity && e.window) {
                    const float cur = e.window->win.opacity;
                    const float next = (cur > 0.85f) ? 0.72f : ((cur > 0.60f) ? 0.48f : 1.0f);
                    const int32_t op_rc = wde_window_set_opacity(e.window, next);
                    if (op_rc != WDE_OK) return op_rc;
                } else if (col == wde::ManagerZone::kColCapToggle && e.is_plugin && e.plugin_index >= 0) {
                    if (const auto* pm = host->plugins.get(e.plugin_index)) {
                        // The Manager toggle only ever grants low-risk read-only caps. High-risk
                        // caps (network/filesystem.read/media/process) require explicit per-cap calls.
                        const uint32_t all_req = pm->required_caps | pm->optional_caps;
                        const uint32_t safe_req = all_req & (wde::kCapClock | wde::kCapSystemMetrics | wde::kCapBattery);
                        if (safe_req != 0u) {
                            uint32_t desired = pm->granted_caps;
                            if ((desired & safe_req) != safe_req) desired |= safe_req;
                            else desired &= ~safe_req;
                            if (!host->plugins.set_capability_mask(e.plugin_index, desired)) {
                                set_error(host, "wde_manager_handle_zone_click: invalid capability grant");
                                return WDE_ERR_INVALID_ARG;
                            }
                            if (auto* mut = host->plugins.get(e.plugin_index)) mut->denied_attempts = 0;
                        }
                    }
                } else if (col == wde::ManagerZone::kColOpenFolder && e.is_plugin && e.plugin_index >= 0) {
                    if (const auto* pm = host->plugins.get(e.plugin_index)) {
                        if (!pm->dir_path.empty()) {
                            wde::sys_open_shell_utf8(reinterpret_cast<const uint8_t*>(pm->dir_path.data()),
                                                     static_cast<uint32_t>(pm->dir_path.size()));
                        }
                    }
                    return WDE_OK;
                }
                save_all_registry_state(host);
                return wde_manager_render(host);
            }
        }
        set_error(host, "wde_manager_handle_zone_click: unknown zone id");
        return WDE_ERR_INVALID_ARG;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_manager_handle_zone_click: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_manager_handle_zone_click: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_manager_handle_text_input(WidgetHost* host, int32_t codepoint) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->manager_win) {
        set_error(host, "wde_manager_handle_text_input: manager panel not created");
        return WDE_ERR_INVALID_ARG;
    }
    try {
        if (host->manager_filter != wde::kManagerFilterDocs) {
            host->manager_pending_high_surrogate = 0;
            return 0;
        }

        int32_t cp = codepoint;
        if (host->manager_pending_high_surrogate != 0) {
            const uint32_t hi = host->manager_pending_high_surrogate;
            host->manager_pending_high_surrogate = 0;
            if (cp >= 0xDC00 && cp <= 0xDFFF) {
                cp = static_cast<int32_t>(0x10000u + ((hi - 0xD800u) << 10) + (static_cast<uint32_t>(cp) - 0xDC00u));
            } else if (cp >= 0xD800 && cp <= 0xDBFF) {
                host->manager_pending_high_surrogate = static_cast<uint16_t>(cp);
                return 0;
            }
        } else if (cp >= 0xD800 && cp <= 0xDBFF) {
            host->manager_pending_high_surrogate = static_cast<uint16_t>(cp);
            return 0;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return 0;
        }

        bool changed = false;
        if (cp == 8) {
            if (!host->manager_docs_query.empty()) {
                while (!host->manager_docs_query.empty() &&
                       (static_cast<unsigned char>(host->manager_docs_query.back()) & 0xC0u) == 0x80u) {
                    host->manager_docs_query.pop_back();
                }
                if (!host->manager_docs_query.empty()) host->manager_docs_query.pop_back();
                changed = true;
            }
        } else if (cp == 27) {
            if (!host->manager_docs_query.empty()) {
                host->manager_docs_query.clear();
                host->manager_docs_section = -1;
                host->manager_docs_scroll = 0;
                changed = true;
            }
        } else if (cp >= 32 && cp != 127 && cp < 0x110000) {
            const std::string encoded = encode_utf8_codepoint(static_cast<uint32_t>(cp));
            if (!encoded.empty() &&
                host->manager_docs_query.size() + encoded.size() <=
                    static_cast<size_t>(wde::kManagerDocsQueryMax)) {
                host->manager_docs_query += encoded;
                changed = true;
            }
        }
        if (!changed) return 0;

        host->manager_docs_section = -1;
        host->manager_docs_scroll = 0;
        if (host->manager_visible) {
            const int32_t rc = wde_manager_render(host);
            if (rc != WDE_OK) return rc;
        }
        return 1;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_manager_handle_text_input: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_manager_handle_text_input: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API int32_t WDE_CALL wde_manager_handle_wheel(WidgetHost* host, int32_t delta) {
    if (!check_ui_thread(host)) return WDE_ERR_WRONG_THREAD;
    if (!host->manager_win) {
        set_error(host, "wde_manager_handle_wheel: manager panel not created");
        return WDE_ERR_INVALID_ARG;
    }
    if (delta == 0) return 0;
    try {
        if (host->manager_filter == wde::kManagerFilterDocs) {
            const int32_t before = host->manager_docs_scroll;
            host->manager_docs_scroll = std::max<int32_t>(0, before + (delta > 0 ? -3 : 3));
            if (host->manager_docs_scroll == before) return 0;
            if (host->manager_visible) {
                const int32_t rc = wde_manager_render(host);
                if (rc != WDE_OK) return rc;
            }
            return (host->manager_docs_scroll != before) ? 1 : 0;
        }
        if (host->manager_filter == wde::kManagerFilterIssues) return 0;
        const std::vector<size_t> visible = manager_visible_registry_indices(host);
        const int32_t max_scroll = std::max<int32_t>(0, static_cast<int32_t>(visible.size()) - wde::kManagerMaxVisibleRows);
        const int32_t before = host->manager_list_scroll;
        host->manager_list_scroll = std::clamp<int32_t>(before + (delta > 0 ? -1 : 1), 0, max_scroll);
        if (host->manager_list_scroll == before) return 0;
        if (host->manager_visible) {
            const int32_t rc = wde_manager_render(host);
            if (rc != WDE_OK) return rc;
        }
        return 1;
    } catch (const std::bad_alloc&) {
        set_error(host, "wde_manager_handle_wheel: out of memory");
        return WDE_ERR_OUT_OF_MEMORY;
    } catch (const std::exception& ex) {
        set_error(host, std::string("wde_manager_handle_wheel: ") + ex.what());
        return WDE_ERR_INTERNAL;
    }
}

WDE_API void WDE_CALL wde_manager_destroy(WidgetHost* host) {
    if (!host) return;
    if (!check_ui_thread(host)) return;
    try {
        if (host->manager_ren) {
            wde_renderer_destroy(host->manager_ren);
            host->manager_ren = nullptr;
        }
        if (host->manager_win) {
            wde_window_destroy(host->manager_win);
            host->manager_win = nullptr;
        }
        host->manager_visible = false;
        host->manager_pending_high_surrogate = 0;
        host->manager_list_scroll = 0;
        host->manager_mask_w = 0;
        host->manager_mask_h = 0;
        host->manager_mask.clear();
    } catch (...) {
    }
}
}  // extern "C"
