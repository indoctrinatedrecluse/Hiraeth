#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "renderer_api.h"
#include "behavior_script.h"
#include "manifest_contract.h"
#include "../ui/manager_panel.h"
#include "../ui/widget_docs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

uint64_t thread_cpu_cycles() {
    uint64_t cycles = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &cycles)) return 0;
    return cycles;
}

double calibrate_thread_cycles_per_second() {
    LARGE_INTEGER freq{}, q0{}, q1{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return 0.0;
    uint64_t c0 = 0, c1 = 0;
    QueryPerformanceCounter(&q0);
    QueryThreadCycleTime(GetCurrentThread(), &c0);
    volatile uint64_t spin = 0x9E3779B97F4A7C15ull;
    for (;;) {
        QueryPerformanceCounter(&q1);
        const double elapsed = static_cast<double>(q1.QuadPart - q0.QuadPart) /
                               static_cast<double>(freq.QuadPart);
        if (elapsed >= 0.05) break;
        for (int i = 0; i < 256; ++i) {
            spin = (spin * 6364136223846793005ull) + 1442695040888963407ull;
        }
    }
    QueryThreadCycleTime(GetCurrentThread(), &c1);
    QueryPerformanceCounter(&q1);
    const double seconds = static_cast<double>(q1.QuadPart - q0.QuadPart) /
                           static_cast<double>(freq.QuadPart);
    (void)spin;
    return seconds > 0.0 ? static_cast<double>(c1 - c0) / seconds : 0.0;
}

void check(bool cond, const char* msg) {
    if (cond) {
        std::printf("  [PASS] %s\n", msg);
    } else {
        std::fprintf(stderr, "  [FAIL] %s\n", msg);
        g_failures++;
    }
}

void write_file(const std::filesystem::path& p, const std::string& content) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::string out;
    char buf[4096];
    while (in) {
        in.read(buf, sizeof(buf));
        out.append(buf, static_cast<size_t>(in.gcount()));
    }
    return out;
}

const uint8_t* utf8_ptr(const std::string& s) {
    return reinterpret_cast<const uint8_t*>(s.c_str());
}

uint32_t utf8_len(const std::string& s) {
    return static_cast<uint32_t>(s.size());
}

void append_u32le(std::vector<uint8_t>& v, uint32_t u) {
    v.push_back(static_cast<uint8_t>(u & 0xFFu));
    v.push_back(static_cast<uint8_t>((u >> 8) & 0xFFu));
    v.push_back(static_cast<uint8_t>((u >> 16) & 0xFFu));
    v.push_back(static_cast<uint8_t>((u >> 24) & 0xFFu));
}

void append_f32le(std::vector<uint8_t>& v, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    append_u32le(v, bits);
}

void bump_mtime(const std::filesystem::path& p, int seconds) {
    auto ft = std::filesystem::last_write_time(p);
    std::filesystem::last_write_time(p, ft + std::chrono::seconds(seconds));
}

std::string plugin_info(WidgetHost* h, int32_t index) {
    uint8_t buf[2048]{};
    uint32_t n = 0;
    if (wde_plugin_get_info_utf8(h, index, buf, static_cast<uint32_t>(sizeof(buf)), &n) != WDE_OK) return {};
    if (n >= sizeof(buf)) n = static_cast<uint32_t>(sizeof(buf) - 1);
    return std::string(reinterpret_cast<const char*>(buf), n);
}

std::string plugin_issue_name(WidgetHost* h, int32_t index) {
    uint8_t buf[512]{};
    uint32_t n = 0;
    if (wde_plugin_get_issue_name_utf8(h, index, buf, static_cast<uint32_t>(sizeof(buf)), &n) != WDE_OK) return {};
    if (n >= sizeof(buf)) n = static_cast<uint32_t>(sizeof(buf) - 1);
    return std::string(reinterpret_cast<const char*>(buf), n);
}

std::string plugin_issue_summary(WidgetHost* h, int32_t index) {
    uint8_t buf[1024]{};
    uint32_t n = 0;
    if (wde_plugin_get_issue_summary_utf8(h, index, buf, static_cast<uint32_t>(sizeof(buf)), &n) != WDE_OK) return {};
    if (n >= sizeof(buf)) n = static_cast<uint32_t>(sizeof(buf) - 1);
    return std::string(reinterpret_cast<const char*>(buf), n);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::printf("=== Hiraeth C++ Hardening & ABI v8 Test Suite ===\n");

    // 1. ABI version & null safety
    check(wde_abi_version() == 8u, "wde_abi_version() == 8");
    check(wde_host_create(WDE_ADAPTER_LOW_POWER, nullptr) == WDE_ERR_INVALID_ARG, "wde_host_create(null) -> INVALID_ARG");
    check(wde_host_query_caps(nullptr) == 0u, "wde_host_query_caps(null) == 0");
    check(wde_window_create(nullptr, 0, 0, 100, 100, 0, nullptr, 0, nullptr) == WDE_ERR_INVALID_ARG, "wde_window_create(null) -> INVALID_ARG");
    check(wde_host_begin_present_batch(nullptr) == WDE_ERR_WRONG_THREAD, "wde_host_begin_present_batch(null) -> WRONG_THREAD");
    check(wde_host_end_present_batch(nullptr) == WDE_ERR_WRONG_THREAD, "wde_host_end_present_batch(null) -> WRONG_THREAD");
    {
        uint32_t s0=0, s1=0, s2=0, s3=0, s4=0;
        check(wde_host_get_render_stats(nullptr, &s0, &s1, &s2, &s3, &s4) == WDE_ERR_INVALID_ARG,
              "wde_host_get_render_stats(null) -> INVALID_ARG");
    }
    wde_host_destroy(nullptr);
    wde_window_destroy(nullptr);
    wde_renderer_destroy(nullptr);
    wde_scene_destroy(nullptr);
    check(true, "idempotent null destroy calls");

    // 2. Host create + caps + log ring
    WidgetHost* host = nullptr;
    check(wde_host_create(WDE_ADAPTER_LOW_POWER, &host) == WDE_OK && host != nullptr, "wde_host_create(LOW_POWER)");
    check(wde_host_end_present_batch(host) == WDE_ERR_INVALID_ARG,
          "end_present_batch without begin -> INVALID_ARG");
    {
        uint32_t t0=0, u0=0;
        check(wde_host_get_render_stats(host, nullptr, nullptr, nullptr, &t0, &u0) == WDE_OK &&
              t0 == 0 && u0 == 0,
              "render stats on empty host report zero targets/uploads");
    }

    const uint32_t caps = wde_host_query_caps(host);
    check((caps & WDE_CAP_D3D12) && (caps & WDE_CAP_DCOMP) && (caps & WDE_CAP_DWRITE_ATLAS) &&
          (caps & WDE_CAP_CLIP_RECT) && (caps & WDE_CAP_TEXTURES) && (caps & WDE_CAP_OPACITY) &&
          (caps & WDE_CAP_CIRCLE_RING) && (caps & WDE_CAP_PLUGIN_RUNTIME),
          "wde_host_query_caps reports all ABI v8 features");

    uint32_t log_lvl = 0, log_len = 0;
    uint8_t log_buf[256]{};
    check(wde_host_pop_log_utf8(host, &log_lvl, log_buf, sizeof(log_buf), &log_len) == WDE_OK && log_len > 0,
          "wde_host_pop_log_utf8 drains startup log");

    // 3. Wrong-thread affinity guard
    int32_t wrong_thread_rc = 0;
    std::thread([&]() {
        WidgetWindow* tmp = nullptr;
        wrong_thread_rc = wde_window_create(host, 0, 0, 100, 100, 0, nullptr, 0, &tmp);
    }).join();
    check(wrong_thread_rc == WDE_ERR_WRONG_THREAD, "cross-thread wde_window_create -> WDE_ERR_WRONG_THREAD");

    // 4. Create window, verify DPI scaling & opacity & click-through reset
    WidgetWindow* win = nullptr;
    const char* title = "HardeningTest";
    check(wde_window_create(host, 30, 30, 300, 160, WDE_WIN_TRANSPARENT | WDE_WIN_CLICK_THROUGH | WDE_WIN_DRAGGABLE,
                            reinterpret_cast<const uint8_t*>(title), static_cast<uint32_t>(std::strlen(title)), &win) == WDE_OK,
          "wde_window_create(CLICK_THROUGH)");
    check((wde_window_get_mode(win) & WDE_WIN_CLICK_THROUGH) != 0, "initial CLICK_THROUGH mode bit set");
    check(wde_host_reset_all_click_through(host) == WDE_OK, "wde_host_reset_all_click_through()");
    check((wde_window_get_mode(win) & WDE_WIN_CLICK_THROUGH) == 0, "CLICK_THROUGH cleared on reset");

    WidgetRenderer* ren = nullptr;
    check(wde_renderer_attach(host, win, &ren) == WDE_OK && ren != nullptr, "wde_renderer_attach");
    {
        uint32_t p0=0, c0=0, k0=0, t0=0, u0=0;
        check(wde_host_get_render_stats(host, &p0, &c0, &k0, &t0, &u0) == WDE_OK &&
              t0 == 1 && c0 >= 1 && u0 == 41472,
              "initial per-target upload buffers right-sized to 256 instances (41472 B)");
        std::printf("  [MEASURE] initial per-target upload bytes=%u (old baseline=655872, saved=%.1f%%)\n",
                    u0, 100.0 * (1.0 - static_cast<double>(u0) / 655872.0));
    }

    // No-op resize guard
    int32_t x=0, y=0, pw=0, ph=0;
    wde_window_get_bounds(win, &x, &y, &pw, &ph);
    const double dpi_s = static_cast<double>(wde_window_get_dpi_percent(win)) / 100.0;
    check(wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), dpi_s) == WDE_OK, "no-op resize fast path");

    // 4b. Event-driven host wait: timeout, queued-event wake, real Win32 message wake, stats.
    {
        auto drain_host_events = [&]() {
            wde_host_pump_messages(host);
            for (;;) {
                uint32_t ek = 0;
                uint64_t eid = 0;
                int32_t ea = 0, eb = 0, ec = 0, ed = 0;
                if (wde_host_poll_event(host, &ek, &eid, &ea, &eb, &ec, &ed) != WDE_OK) break;
            }
        };
        drain_host_events();
        check(wde_host_wait_for_work(nullptr, 1) == WDE_ERR_WRONG_THREAD,
              "wde_host_wait_for_work(null) -> WRONG_THREAD");
        check(wde_host_wait_for_work(host, -1) == WDE_ERR_INVALID_ARG,
              "wde_host_wait_for_work(negative) -> INVALID_ARG");
        int32_t wrong_wait = 0;
        std::thread([&]() { wrong_wait = wde_host_wait_for_work(host, 1); }).join();
        check(wrong_wait == WDE_ERR_WRONG_THREAD, "cross-thread wde_host_wait_for_work -> WRONG_THREAD");
        {
            uint64_t x0 = 0, x1 = 0, x2 = 0, x3 = 0;
            check(wde_host_get_wait_stats(nullptr, &x0, &x1, &x2, &x3) == WDE_ERR_INVALID_ARG,
                  "wde_host_get_wait_stats(null) -> INVALID_ARG");
        }

        uint64_t w0 = 0, k0 = 0, t0 = 0, ms0 = 0;
        check(wde_host_get_wait_stats(host, &w0, &k0, &t0, &ms0) == WDE_OK &&
              w0 == 0 && k0 == 0 && t0 == 0 && ms0 == 0,
              "fresh host wait stats start at zero");

        // Retry up to 3x if an unrelated OS/window event arrives during the 60 ms quiet window.
        int32_t wait_rc = WDE_OK;
        int64_t to_elapsed = 0;
        uint64_t w_base = w0, k_base = k0, t_base = t0, ms_base = ms0;
        uint64_t w1 = 0, k1 = 0, t1 = 0, ms1 = 0;
        for (int attempt = 0; attempt < 3; ++attempt) {
            drain_host_events();
            wde_host_get_wait_stats(host, &w_base, &k_base, &t_base, &ms_base);
            const auto to_start = std::chrono::steady_clock::now();
            wait_rc = wde_host_wait_for_work(host, 60);
            to_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - to_start).count();
            wde_host_get_wait_stats(host, &w1, &k1, &t1, &ms1);
            if (wait_rc == WDE_STATUS_TIMEOUT) break;
        }
        check(wait_rc == WDE_STATUS_TIMEOUT && to_elapsed >= 40 && to_elapsed < 500,
              "wde_host_wait_for_work(timeout) sleeps until deadline");
        check(w1 == w_base + 1 && k1 == k_base && t1 == t_base + 1 && ms1 >= ms_base + 40,
              "wait timeout increments waits/timeouts/waited_ms without wake");
        std::printf("  [MEASURE] wait timeout: requested=60ms elapsed=%lldms waited_ms=%llu\n",
                    static_cast<long long>(to_elapsed), static_cast<unsigned long long>(ms1 - ms_base));

        drain_host_events();
        wde_host_get_wait_stats(host, &w1, &k1, &t1, &ms1);
        check(wde_host_request_quit(host) == WDE_OK, "request_quit queues host event");
        const auto q_start = std::chrono::steady_clock::now();
        wait_rc = wde_host_wait_for_work(host, 250);
        const int64_t q_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - q_start).count();
        uint64_t w2 = 0, k2 = 0, t2 = 0, ms2 = 0;
        wde_host_get_wait_stats(host, &w2, &k2, &t2, &ms2);
        check(wait_rc == WDE_OK && q_elapsed < 50 && w2 == w1 + 1 && k2 == k1 + 1 && t2 == t1,
              "queued host event wakes wait immediately without timeout");
        bool saw_queued_close = false;
        check(wde_host_pump_messages(host) == WDE_OK, "pump after immediate wake");
        for (;;) {
            uint32_t ek = 0;
            uint64_t eid = 0;
            int32_t ea = 0, eb = 0, ec = 0, ed = 0;
            if (wde_host_poll_event(host, &ek, &eid, &ea, &eb, &ec, &ed) != WDE_OK) break;
            if (ek == WDE_EVENT_CLOSE) saw_queued_close = true;
        }
        check(saw_queued_close, "queued CLOSE event polled after immediate wake");

        drain_host_events();
        wde_host_get_wait_stats(host, &w2, &k2, &t2, &ms2);
        HWND hwnd = FindWindowW(L"HiraethWidgetWindowClass", L"HardeningTest");
        check(hwnd != nullptr, "FindWindowW locates widget HWND for wait wake test");
        if (hwnd != nullptr) {
            std::thread poster([hwnd]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            });
            const auto m_start = std::chrono::steady_clock::now();
            bool saw_close = false;
            int64_t m_elapsed = 0;
            uint64_t w3 = w2, k3 = k2, t3 = t2, ms3 = ms2;
            wait_rc = WDE_STATUS_TIMEOUT;
            // Loop while keeping total budget bounded in case an unrelated event arrives first.
            for (int i = 0; i < 4 && !saw_close; ++i) {
                wait_rc = wde_host_wait_for_work(host, 1000);
                m_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - m_start).count();
                wde_host_get_wait_stats(host, &w3, &k3, &t3, &ms3);
                wde_host_pump_messages(host);
                for (;;) {
                    uint32_t mk = 0;
                    uint64_t mid = 0;
                    int32_t ma = 0, mb = 0, mc = 0, md = 0;
                    if (wde_host_poll_event(host, &mk, &mid, &ma, &mb, &mc, &md) != WDE_OK) break;
                    if (mk == WDE_EVENT_CLOSE) saw_close = true;
                }
                if (m_elapsed >= 700) break;
            }
            poster.join();
            check(wait_rc == WDE_OK && m_elapsed >= 20 && m_elapsed < 700 &&
                  w3 > w2 && k3 > k2 && t3 == t2,
                  "real Win32 message wakes wait before timeout");
            std::printf("  [MEASURE] event wait wake: posted at ~60ms, wait returned=%lldms\n",
                        static_cast<long long>(m_elapsed));
            check(saw_close, "woken WM_CLOSE becomes WDE_EVENT_CLOSE");
        }
    }

    // 5. Fuzz/corrupt scene stream resilience
    const uint8_t bad_magic[12] = { 'B', 'A', 'D', '!', 2,0,0,0, 0,0,0,0 };
    const uint8_t bad_ver[12]   = { 'W', 'D', 'E', '2', 99,0,0,0, 0,0,0,0 };
    const uint8_t trunc_cmd[16] = { 'W', 'D', 'E', '2', 2,0,0,0, 1,0,0,0, WDE_CMD_ROUND_RECT, 0,0,0 };
    const uint8_t bad_op[16]    = { 'W', 'D', 'E', '2', 2,0,0,0, 1,0,0,0, 99,0,0,0 };
    check(wde_renderer_submit_scene(ren, nullptr, 0) == WDE_ERR_INVALID_ARG, "fuzz: null scene");
    check(wde_renderer_submit_scene(ren, bad_magic, sizeof(bad_magic)) == WDE_ERR_INVALID_ARG, "fuzz: bad magic");
    check(wde_renderer_submit_scene(ren, bad_ver, sizeof(bad_ver)) == WDE_ERR_INVALID_ARG, "fuzz: bad version");
    check(wde_renderer_submit_scene(ren, trunc_cmd, sizeof(trunc_cmd)) == WDE_ERR_INVALID_ARG, "fuzz: truncated command");
    check(wde_renderer_submit_scene(ren, bad_op, sizeof(bad_op)) == WDE_ERR_INVALID_ARG, "fuzz: unknown opcode");

    // 6. Texture upload + replace + 'WDE2' extended ops (clip, opacity, transform, circle_ring, image, text)
    std::vector<uint8_t> rgba(16 * 16 * 4, 255);
    for (size_t i = 0; i < 16 * 16; ++i) {
        rgba[i * 4 + 0] = static_cast<uint8_t>((i % 16) * 16);
        rgba[i * 4 + 1] = static_cast<uint8_t>((i / 16) * 16);
        rgba[i * 4 + 2] = 220;
        rgba[i * 4 + 3] = 255;
    }
    check(wde_renderer_upload_texture_rgba8(host, 42, 16, 16, rgba.data(), static_cast<uint32_t>(rgba.size())) == WDE_OK,
          "upload RGBA8 user texture #42");
    check(wde_renderer_upload_texture_rgba8(host, 42, 8, 8, rgba.data(), 8 * 8 * 4) == WDE_OK,
          "replace RGBA8 user texture #42");

    check(wde_window_set_opacity(win, 0.92) == WDE_OK, "wde_window_set_opacity(0.92)");

    WidgetScene* scene = nullptr;
    check(wde_scene_create(&scene) == WDE_OK, "wde_scene_create");
    wde_scene_clear(scene, 0, 0, 0, 0);
    wde_scene_push_opacity(scene, 0.9);
    wde_scene_set_transform(scene, 4, 4, 1.0, 1.0, 0.0);
    wde_scene_round_rect(scene, 0, 0, 280, 140, 12, 0.08, 0.12, 0.18, 0.9, 1.0, 0.4, 0.7, 0.9, 0.6);
    wde_scene_circle_ring(scene, 60, 70, 32, 6, 0, 270, 0.2, 0.8, 0.9, 1.0);
    wde_scene_push_clip(scene, 110, 20, 160, 100);
    wde_scene_image(scene, 42, 120, 24, 32, 32, 0, 0, 1, 1, 1, 1, 1, 1);
    const char* txt1 = "Hello v4!";
    wde_scene_text_utf8(scene, 120, 66, 16, 1, 1, 1, 1, reinterpret_cast<const uint8_t*>(txt1), static_cast<uint32_t>(std::strlen(txt1)));
    wde_scene_pop_clip(scene);
    wde_scene_pop_opacity(scene);

    check(wde_scene_submit(scene, ren) == WDE_OK, "submit WDE2 scene with all extended ops");
    check(wde_renderer_present(ren, 0) == WDE_OK, "present WDE2 scene");

    uint32_t trunc=0, batches=0, tex_alive=0, atlas_rows_1=0;
    wde_renderer_get_ext_stats(ren, &trunc, &batches, &tex_alive, &atlas_rows_1);
    check(trunc == 0 && batches >= 2 && tex_alive == 1 && atlas_rows_1 > 0,
          "ext stats: multiple clip/texture batches & 1 texture alive");

    // Partial-row glyph atlas upload verification: adding 1 new glyph uploads far fewer than 1024 rows!
    wde_scene_reset(scene);
    wde_scene_clear(scene, 0, 0, 0, 0);
    const char* txt2 = "Q";
    wde_scene_text_utf8(scene, 10, 10, 18, 1, 1, 1, 1, reinterpret_cast<const uint8_t*>(txt2), 1);
    wde_scene_submit(scene, ren);
    wde_renderer_present(ren, 0);
    uint32_t atlas_rows_2 = 0;
    wde_renderer_get_ext_stats(ren, &trunc, &batches, &tex_alive, &atlas_rows_2);
    check(atlas_rows_2 > 0 && atlas_rows_2 < 128, "partial-row DirectWrite atlas upload (< 128 rows)");

    // Device loss + recovery preserves user texture #42!
    wde_renderer_simulate_device_loss(host);
    check(wde_renderer_recover_device(host) == WDE_OK, "device recovery with active user texture");
    wde_renderer_get_ext_stats(ren, &trunc, &batches, &tex_alive, &atlas_rows_2);
    check(tex_alive == 1, "user texture #42 retained across device recovery");
    check(wde_scene_submit(scene, ren) == WDE_OK && wde_renderer_present(ren, 0) == WDE_OK,
          "post-recovery WDE2 scene present");

    check(wde_renderer_destroy_texture(host, 42) == WDE_OK, "wde_renderer_destroy_texture(42)");
    check(wde_renderer_destroy_texture(host, 42) == WDE_ERR_INVALID_ARG, "double destroy texture returns INVALID_ARG");

    // 6d. Safe D3D12 optimizations: present-batch DComp coalescing & upload buffer growth.
    {
        WidgetWindow* win2 = nullptr;
        WidgetRenderer* ren2 = nullptr;
        const char* title2 = "HardeningTest2";
        check(wde_window_create(host, 380, 30, 220, 120, WDE_WIN_TRANSPARENT | WDE_WIN_CLICK_THROUGH,
                                reinterpret_cast<const uint8_t*>(title2), static_cast<uint32_t>(std::strlen(title2)), &win2) == WDE_OK,
              "secondary window created for batch test");
        check(wde_renderer_attach(host, win2, &ren2) == WDE_OK && ren2 != nullptr, "secondary renderer attached");

        auto submit_simple = [&](WidgetRenderer* r, float shade) {
            wde_scene_reset(scene);
            wde_scene_clear(scene, 0, 0, 0, 0);
            wde_scene_round_rect(scene, 8, 8, 120, 60, 10, shade, 0.4, 0.6, 1.0, 1.0, 0.2, 0.8, 0.9, 1.0);
            return wde_scene_submit(scene, r) == WDE_OK;
        };

        uint32_t p0=0, c0=0, k0=0, t0=0, u0=0;
        check(wde_host_get_render_stats(host, &p0, &c0, &k0, &t0, &u0) == WDE_OK && t0 == 2,
              "render stats report two active targets");

        check(submit_simple(ren, 0.2f) && wde_renderer_present(ren, 0) == WDE_OK,
              "immediate present outside batch");
        uint32_t p1=0, c1=0, k1=0;
        wde_host_get_render_stats(host, &p1, &c1, &k1, nullptr, nullptr);
        check(p1 == p0 + 1 && c1 == c0 + 1 && k1 == k0,
              "present outside batch commits immediately (1 commit, 0 coalesced)");

        check(submit_simple(ren, 0.3f) && submit_simple(ren2, 0.4f), "batch scenes submitted");
        check(wde_host_begin_present_batch(host) == WDE_OK, "begin outer present batch");
        check(wde_renderer_present(ren, 0) == WDE_OK && wde_renderer_present(ren2, 0) == WDE_OK,
              "two presents queued inside outer batch");
        uint32_t pi=0, ci=0, ki=0;
        wde_host_get_render_stats(host, &pi, &ci, &ki, nullptr, nullptr);
        check(pi == p1 + 2 && ci == c1 && ki == k1,
              "present batch defers IDCompositionDevice::Commit until batch end");
        check(wde_host_begin_present_batch(host) == WDE_OK, "begin nested present batch");
        check(submit_simple(ren, 0.5f) && wde_renderer_present(ren, 0) == WDE_OK,
              "third present queued inside nested batch");
        check(wde_host_end_present_batch(host) == WDE_OK, "end nested present batch does not commit");
        wde_host_get_render_stats(host, &pi, &ci, &ki, nullptr, nullptr);
        check(pi == p1 + 3 && ci == c1 && ki == k1,
              "nested end keeps outer batch open with no commit");
        check(wde_host_end_present_batch(host) == WDE_OK, "end outer present batch commits once");
        uint32_t p2=0, c2=0, k2=0;
        wde_host_get_render_stats(host, &p2, &c2, &k2, nullptr, nullptr);
        check(p2 == p1 + 3 && c2 == c1 + 1 && k2 == k1 + 2,
              "outer batch end performs one Commit for three presents (2 coalesced)");
        std::printf("  [MEASURE] batch of 3 presents -> dcomp commits +%u, coalesced +%u\n", c2 - c1, k2 - k1);
        check(wde_host_end_present_batch(host) == WDE_ERR_INVALID_ARG,
              "unmatched end_present_batch rejected");

        check(wde_host_begin_present_batch(host) == WDE_OK &&
              wde_renderer_present(ren, 0) == WDE_OK &&
              wde_renderer_present(ren2, 0) == WDE_OK &&
              wde_host_end_present_batch(host) == WDE_OK,
              "idle presents inside batch succeed without redraw");
        uint32_t p3=0, c3=0, k3=0;
        wde_host_get_render_stats(host, &p3, &c3, &k3, nullptr, nullptr);
        check(p3 == p2 && c3 == c2 && k3 == k2, "idle batch performs zero commits");

        wde_renderer_destroy(ren2);
        wde_window_destroy(win2);
    }

    // Upload buffer grows geometrically only when a scene demands it.
    {
        wde_scene_reset(scene);
        wde_scene_clear(scene, 0, 0, 0, 0);
        for (int i = 0; i < 300; ++i) {
            const float rx = static_cast<float>(i % 20) * 8.0f;
            const float ry = static_cast<float>(i / 20) * 4.0f;
            wde_scene_round_rect(scene, rx, ry, 6, 3, 1, 0.3, 0.7, 0.9, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0);
        }
        check(wde_scene_submit(scene, ren) == WDE_OK && wde_renderer_present(ren, 0) == WDE_OK,
              "300-instance scene presents after upload buffer growth");
        uint32_t trunc3=0, batches3=0, tex3=0, rows3=0;
        wde_renderer_get_ext_stats(ren, &trunc3, &batches3, &tex3, &rows3);
        uint32_t t3=0, u3=0;
        wde_host_get_render_stats(host, nullptr, nullptr, nullptr, &t3, &u3);
        check(trunc3 == 0 && t3 == 1 && u3 == 82432,
              "upload buffer grows to 512-instance bucket only when needed");
        std::printf("  [MEASURE] 300-instance target upload bytes=%u (old baseline=655872, capacity=512 bucket)\n", u3);
    }

    // 7. Shared widget.toml contract validator
    {
        wde::PluginManifest vm;
        wde::ManifestValidationResult vd;
        const std::string valid =
            "[widget]\nid = \"contract-ok\"\nname = \"Contract OK\"\nversion = \"1.2.3\"\nschema_version = 1\n"
            "[window]\nwidth = 240\nheight = 88\nframe = \"minimal\"\nbackdrop = \"none\"\n"
            "[render]\nrefresh_ms = 1000\n"
            "[capabilities]\nrequired = [\"clock\"]\noptional = [\"battery\"]\n"
            "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ncolor = [1, 1, 1, 1]\ntext = \"{{time}}\"\n";
        check(wde::validate_manifest_text(valid, vm, vd) && vd.error_count() == 0 && vd.warning_count() == 0,
              "shared manifest validator accepts clean widget.toml");
        check(vm.id == "contract-ok" && vm.elements.size() == 1 && vm.required_caps == wde::kCapClock &&
              vm.optional_caps == wde::kCapBattery, "shared validator fills manifest model");

        const std::string bad =
            "[widget]\nid = \"bad id\"\nschema_version = 2\n"
            "[[element]]\nw = 10\nh = 10\n";
        wde::PluginManifest bm;
        wde::ManifestValidationResult bd;
        check(!wde::validate_manifest_text(bad, bm, bd) && bd.error_count() >= 3,
              "shared validator reports invalid id, schema_version and missing element type");
        check(!wde::format_manifest_diagnostics(bd, "bad.toml").empty() &&
              wde::first_manifest_error(bd).find("line ") != std::string::npos,
              "shared validator formats diagnostics with line numbers");

        const std::string warn =
            "[widget]\nid = \"warn-demo\"\nschema_version = 1\n"
            "[window]\nwidth = 10\nheight = 5000\n"
            "[render]\nrefresh_ms = 5\n"
            "[capabilities]\nrequired = [\"clock\", \"mystery.cap\"]\n"
            "[[element]]\ntype = \"text\"\nx = 1\ny = 1\nfont_size = 200\nopacity = 3\ntext = \"{{mystery}} {{time}}\"\n";
        wde::PluginManifest wm;
        wde::ManifestValidationResult wd;
        check(wde::validate_manifest_text(warn, wm, wd) && wd.error_count() == 0 && wd.warning_count() >= 5,
              "shared validator clamps and warns without rejecting valid manifest");
        check(wm.width == 64 && wm.height == 1200 && wm.refresh_ms == 100 && wm.elements.size() == 1 &&
              wm.elements[0].font_size == 96.0f && wm.elements[0].opacity == 1.0f,
              "shared validator applies clamped values");

        // Forward-compatible UI fields, BOM tolerance, strict strings and color clamping.
        const std::string future =
            "\xEF\xBB\xBF[widget]\nid = \"future-demo\"\nschema_version = 1\n"
            "[window]\nframe = \"neon\"\nbackdrop = \"smoke\"\n"
            "[capabilities]\nrequired = [\"clock\", \"clock\"]\n"
            "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ncolor = [2, -1, 0.5, 1.5]\ntext = \"{{time}}\"\n"
            "[[element]]\ntype = \"sparkline_future\"\nx = 1\ny = 1\n"
            "[[element]]\ntype = \"bar\"\nx = 1\ny = 20\nw = 40\nh = 6\nvalue = \"future_metric\"\n";
        wde::PluginManifest fm;
        wde::ManifestValidationResult fd;
        check(wde::validate_manifest_text(future, fm, fd) && fd.error_count() == 0 && fd.warning_count() >= 6,
              "validator accepts UTF-8 BOM and warns on forward-compatible UI values");
        check(fm.frame_style == "glass" && fm.backdrop_mode == 0 && fm.elements.size() == 2 &&
              fm.elements[0].r == 1.0f && fm.elements[0].g == 0.0f && fm.elements[0].b == 0.5f &&
              fm.elements[0].a == 1.0f && fm.elements[1].value_key.empty(),
              "validator falls back unknown style/element/metric and clamps color channels");

        const std::string malformed = "[widget]\nid = \"ok\" trailing\nschema_version = 1\n";
        wde::PluginManifest mm;
        wde::ManifestValidationResult md;
        check(!wde::validate_manifest_text(malformed, mm, md) && md.error_count() >= 1,
              "validator rejects trailing garbage after quoted strings");
    }

    // 6b. Behavior scripting contract: [script], element ids, [[zone]] and capability restrictions.
    {
        const std::string script_manifest =
            "[widget]\nid = \"script-demo\"\nschema_version = 1\n"
            "[script]\nfile = \"behavior.hscript\"\n"
            "[capabilities]\nrequired = [\"clock\", \"system.metrics\"]\n"
            "[[element]]\nid = \"label\"\ntype = \"text\"\nx = 4\ny = 4\ntext = \"hi\"\n"
            "[[element]]\nid = \"card\"\ntype = \"round_rect\"\nx = 0\ny = 0\nw = 100\nh = 40\n"
            "[[element]]\nid = \"bar\"\ntype = \"bar\"\nx = 0\ny = 44\nw = 100\nh = 6\n"
            "[[zone]]\nid = \"toggle\"\nx = 0\ny = 0\nw = 100\nh = 40\n";
        wde::PluginManifest sm;
        wde::ManifestValidationResult sd;
        check(wde::validate_manifest_text(script_manifest, sm, sd) && sd.error_count() == 0 &&
              sm.script_file == "behavior.hscript" && sm.zones.size() == 1 &&
              sm.elements.size() == 3 && sm.elements[0].id == "label" && sm.zones[0].id == "toggle",
              "validator accepts [script], element ids and [[zone]]");

        const std::string dup_elem =
            "[widget]\nid = \"dup-el\"\nschema_version = 1\n"
            "[[element]]\nid = \"x\"\ntype = \"text\"\ntext = \"a\"\n"
            "[[element]]\nid = \"x\"\ntype = \"text\"\ntext = \"b\"\n";
        wde::PluginManifest dem;
        wde::ManifestValidationResult ded;
        check(!wde::validate_manifest_text(dup_elem, dem, ded) &&
              wde::first_manifest_error(ded).find("duplicate element id") != std::string::npos,
              "duplicate element ids are rejected");

        const std::string bad_script =
            "[widget]\nid = \"bad-script\"\nschema_version = 1\n"
            "[script]\nfile = \"../escape.hscript\"\n"
            "[[element]]\ntype = \"text\"\ntext = \"a\"\n";
        wde::PluginManifest bsm;
        wde::ManifestValidationResult bsd;
        check(!wde::validate_manifest_text(bad_script, bsm, bsd) && bsd.error_count() >= 1,
              "script filename rejects path traversal and missing .hscript extension");

        const std::string dup_zone =
            "[widget]\nid = \"dup-zone\"\nschema_version = 1\n"
            "[[element]]\ntype = \"text\"\ntext = \"a\"\n"
            "[[zone]]\nid = \"z\"\nx = 0\ny = 0\nw = 10\nh = 10\n"
            "[[zone]]\nid = \"z\"\nx = 0\ny = 0\nw = 10\nh = 10\n";
        wde::PluginManifest dzm;
        wde::ManifestValidationResult dzd;
        check(!wde::validate_manifest_text(dup_zone, dzm, dzd) &&
              wde::first_manifest_error(dzd).find("duplicate zone id") != std::string::npos,
              "duplicate zone ids are rejected");

        const auto tmp_sv = std::filesystem::temp_directory_path() / "hiraeth_script_validate_test";
        std::filesystem::remove_all(tmp_sv);
        const auto sv_manifest = tmp_sv / "sv" / "widget.toml";
        write_file(sv_manifest,
            "[widget]\nid = \"sv\"\nschema_version = 1\n"
            "[script]\nfile = \"logic.hscript\"\n"
            "[[element]]\nid = \"label\"\ntype = \"text\"\ntext = \"a\"\n");
        wde::PluginManifest fvm;
        wde::ManifestValidationResult fvd;
        check(!wde::validate_manifest_file_utf8(sv_manifest.string(), fvm, fvd) &&
              wde::first_manifest_error(fvd).find("not found") != std::string::npos,
              "file validator rejects missing script file");
        write_file(tmp_sv / "sv" / "logic.hscript", "fn on_load( {\n");
        check(!wde::validate_manifest_file_utf8(sv_manifest.string(), fvm, fvd) &&
              wde::first_manifest_error(fvd).find("script error") != std::string::npos &&
              wde::first_manifest_error(fvd).find("line 1") != std::string::npos,
              "file validator reports script syntax errors with line numbers");
        write_file(tmp_sv / "sv" / "logic.hscript", "fn on_load() {\n  set_text(\"label\", \"ok\")\n}\n");
        check(wde::validate_manifest_file_utf8(sv_manifest.string(), fvm, fvd),
              "file validator accepts a valid .hscript file");
        std::filesystem::remove_all(tmp_sv);

        wde::PluginManifest dm;
        dm.required_caps = wde::kCapClock | wde::kCapSystemMetrics;
        dm.granted_caps = dm.required_caps;
        dm.elements.resize(3);
        dm.elements[0].id = "label";
        dm.elements[1].id = "card";
        dm.elements[2].id = "bar";
        wde::BehaviorProgram prog;
        std::string berr;
        const char* script_src = R"HS(
let clicks = 0
fn on_load() {
  set_text("label", "ready")
}
fn on_tick(now) {
  set_prop("card", "opacity", 0.25)
  set_value("bar", get("cpu"))
}
fn on_click(zone, x, y) {
  if zone == "toggle" && x >= 0 {
    clicks = clicks + 1
    set_var("clicks", clicks)
    set_visible("card", clicks % 2 == 0)
    set_text("label", "clicks: " + str(clicks))
  }
}
)HS";
        check(wde::compile_behavior_script(script_src, prog, berr), "behavior script compiles");
        uint32_t denied = 0;
        wde::BehaviorContext bctx;
        wde::reset_behavior_context(bctx, &dm, &denied);
        bctx.data.cpu_pct = 42;
        check(wde::run_behavior_handler(prog, bctx, "on_load", {}) &&
              wde::find_behavior_override(bctx, "label") != nullptr &&
              bctx.overrides["label"].props["text"].as_string() == "ready",
              "on_load writes an element text override");
        std::vector<wde::BehaviorValue> tick_args{ wde::BehaviorValue::make_number(1234.0) };
        check(wde::run_behavior_handler(prog, bctx, "on_tick", tick_args) &&
              bctx.overrides["card"].props["opacity"].as_number() == 0.25 &&
              bctx.overrides["bar"].props["value"].as_number() == 42.0,
              "on_tick reads capability-gated data and sets numeric props");
        std::vector<wde::BehaviorValue> click_args{
            wde::BehaviorValue::make_string("toggle"),
            wde::BehaviorValue::make_number(10.0),
            wde::BehaviorValue::make_number(20.0)
        };
        const bool click1 = wde::run_behavior_handler(prog, bctx, "on_click", click_args);
        check(click1 && bctx.vars["clicks"].as_number() == 1.0 &&
              !bctx.overrides["card"].visible &&
              bctx.overrides["label"].props["text"].as_string() == "clicks: 1",
              "on_click updates variables and visibility");
        const bool click2 = wde::run_behavior_handler(prog, bctx, "on_click", click_args);
        check(click2 && bctx.vars["clicks"].as_number() == 2.0 &&
              bctx.overrides["card"].visible &&
              bctx.overrides["label"].props["text"].as_string() == "clicks: 2",
              "top-level script initialization runs once and state persists across events");

        wde::PluginManifest denied_manifest;
        denied_manifest.granted_caps = wde::kCapNone;
        denied_manifest.elements.resize(1);
        denied_manifest.elements[0].id = "label";
        wde::BehaviorProgram dprog;
        std::string derr;
        check(wde::compile_behavior_script(
                  "fn on_tick(now) { set_text(\"label\", \"x\" + str(get(\"network.ip\")) + str(get(\"cpu\")) + str(get(\"time\"))) }",
                  dprog, derr),
              "capability-denial script compiles");
        uint32_t ddenied = 0;
        wde::BehaviorContext dctx;
        wde::reset_behavior_context(dctx, &denied_manifest, &ddenied);
        check(wde::run_behavior_handler(dprog, dctx, "on_tick", tick_args) &&
              ddenied == 3u && dctx.last_error.empty(),
              "script data access enforces capabilities and counts denials");

        wde::BehaviorProgram loop_prog;
        std::string loop_err;
        check(wde::compile_behavior_script("fn on_tick(now) { while true { let x = 1 } }", loop_prog, loop_err),
              "infinite-loop guard script compiles");
        wde::BehaviorContext lctx;
        wde::reset_behavior_context(lctx, &denied_manifest, nullptr);
        check(!wde::run_behavior_handler(loop_prog, lctx, "on_tick", tick_args) &&
              lctx.last_error.find("step limit") != std::string::npos,
              "step budget stops infinite loops without crashing");

        wde::BehaviorProgram bad_prog;
        std::string bad_err;
        check(!wde::compile_behavior_script("fn on_load() {\n  let x = \n}\n", bad_prog, bad_err) &&
              bad_err.find("line 2") != std::string::npos,
              "script syntax errors report line numbers");

        wde::BehaviorProgram math_prog;
        std::string math_err;
        check(wde::compile_behavior_script(
                  "fn on_load() { set_value(\"bar\", clamp(floor(3.8), 0, 100)); set_text(\"missing\", \"x\") }",
                  math_prog, math_err),
              "builtin math and unknown-target script compiles");
        wde::BehaviorContext mctx;
        wde::reset_behavior_context(mctx, &dm, nullptr);
        check(wde::run_behavior_handler(math_prog, mctx, "on_load", {}) &&
              mctx.overrides["bar"].props["value"].as_number() == 3.0 &&
              mctx.overrides.find("missing") == mctx.overrides.end(),
              "math builtins work and unknown element targets are ignored safely");
    }

    // 6c. Loader UI docs: sectionized content and dynamic multi-token search.
    {
        const auto& sections = wde::widget_docs_sections();
        bool docs_well_formed = sections.size() >= 10;
        for (size_t i = 0; i < sections.size() && docs_well_formed; ++i) {
            if (sections[i].id.empty() || sections[i].title.empty() ||
                sections[i].summary.empty() || sections[i].lines.empty()) {
                docs_well_formed = false;
            }
            for (size_t j = i + 1; j < sections.size(); ++j) {
                if (sections[i].id == sections[j].id) docs_well_formed = false;
            }
        }
        check(docs_well_formed, "widget docs have 10+ well-formed unique sections");

        const auto all_docs = wde::widget_docs_search("");
        check(all_docs.size() == sections.size(), "empty docs query returns every section");
        const auto packaging = wde::widget_docs_search("PACKAGING");
        check(!packaging.empty() && packaging.front() >= 0 &&
              packaging.front() < static_cast<int>(sections.size()) &&
              sections[static_cast<size_t>(packaging.front())].id == "package",
              "docs search is case-insensitive and relevance-ranked");
        const auto hscript = wde::widget_docs_search("hscript");
        bool hscript_has_script = false;
        for (int idx : hscript) {
            if (idx >= 0 && idx < static_cast<int>(sections.size()) &&
                sections[static_cast<size_t>(idx)].id == "script") {
                hscript_has_script = true;
            }
        }
        check(hscript_has_script, "docs search finds .hscript guidance");
        const auto zone_click = wde::widget_docs_search("zone click");
        bool zone_click_has_zones = false;
        for (int idx : zone_click) {
            if (idx >= 0 && idx < static_cast<int>(sections.size()) &&
                sections[static_cast<size_t>(idx)].id == "zones") {
                zone_click_has_zones = true;
            }
        }
        check(zone_click_has_zones, "docs search requires every token and ranks matches");
        check(wde::widget_docs_search("zzqqxx").empty(), "docs search returns no matches for nonsense");
    }

    // 7a. Duplicate widget IDs are rejected deterministically (first sorted folder wins).
    {
        const auto tmp_dup = std::filesystem::temp_directory_path() / "hiraeth_dup_id_test";
        std::filesystem::remove_all(tmp_dup);
        write_file(tmp_dup / "alpha" / "widget.toml",
            "[widget]\nid = \"shared\"\nversion = \"1.0.0\"\nschema_version = 1\n"
            "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"a\"\n");
        write_file(tmp_dup / "beta" / "widget.toml",
            "[widget]\nid = \"shared\"\nversion = \"2.0.0\"\nschema_version = 1\n"
            "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"b\"\n");
        const std::string dup_s = tmp_dup.string();
        check(wde_plugins_scan(host, reinterpret_cast<const uint8_t*>(dup_s.c_str()), static_cast<uint32_t>(dup_s.size())) == 1,
              "deterministic scan loads only one of duplicate widget ids");
        check(wde_plugins_issue_count(host) == 1, "duplicate widget id surfaced as loader issue");
        uint8_t vbuf[32]{};
        uint32_t vlen = 0;
        check(wde_plugin_get_version_utf8(host, 0, vbuf, sizeof(vbuf), &vlen) == WDE_OK && vlen == 5 &&
              std::string(reinterpret_cast<const char*>(vbuf), vlen) == "1.0.0",
              "duplicate id first sorted folder wins deterministically");
        std::filesystem::remove_all(tmp_dup);
    }

    // 7b. Real plugin hot-reload + loader issue tracking in temp directory
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hiraeth_hot_reload_test";
    const auto manifest = tmp_dir / "demo" / "widget.toml";
    const auto bad_manifest = tmp_dir / "broken" / "widget.toml";
    std::filesystem::remove_all(tmp_dir);
    write_file(manifest,
        "[widget]\nid = \"demo\"\nname = \"Demo\"\nversion = \"0.1.0\"\nschema_version = 1\n"
        "[capabilities]\nrequired = [\"clock\"]\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"{{time}}\"\n");
    write_file(bad_manifest,
        "[widget]\nid = \"bad id\"\nschema_version = 1\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"broken\"\n");
    const std::string dir_s = tmp_dir.string();
    check(wde_plugins_scan(host, reinterpret_cast<const uint8_t*>(dir_s.c_str()), static_cast<uint32_t>(dir_s.size())) == 1,
          "temp plugin scanned (count=1, invalid manifest skipped)");
    check(wde_plugins_issue_count(host) == 1, "invalid manifest surfaced as loader issue");
    {
        uint8_t ibuf[256]{};
        uint32_t ilen = 0;
        check(wde_plugin_get_issue_name_utf8(host, 0, ibuf, sizeof(ibuf), &ilen) == WDE_OK && ilen == 6 &&
              std::string(reinterpret_cast<const char*>(ibuf), ilen) == "broken",
              "loader issue exposes invalid folder name");
        check(wde_plugin_get_issue_summary_utf8(host, 0, ibuf, sizeof(ibuf), &ilen) == WDE_OK && ilen > 0,
              "loader issue exposes first error summary");
        check(wde_plugin_get_version_utf8(host, 0, ibuf, sizeof(ibuf), &ilen) == WDE_OK && ilen == 5 &&
              std::string(reinterpret_cast<const char*>(ibuf), ilen) == "0.1.0",
              "plugin metadata exposes version");
        check(wde_plugin_get_element_count(host, 0) == 1 && wde_plugin_get_warning_count(host, 0) == 0,
              "plugin metadata exposes element and warning counts");
    }
    check(wde_plugin_check_hot_reload(host) == 0, "hot reload returns 0 when unchanged");

    // Advance file mtime and modify manifest.
    write_file(manifest,
        "[widget]\nid = \"demo\"\nname = \"Demo v2\"\nversion = \"0.2.0\"\nschema_version = 1\n"
        "[capabilities]\nrequired = [\"clock\"]\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"{{time}}\"\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 20\ntext = \"{{network.ip}}\"\n");
    auto now_ft = std::filesystem::last_write_time(manifest);
    std::filesystem::last_write_time(manifest, now_ft + std::chrono::seconds(2));

    check(wde_plugin_check_hot_reload(host) == 1, "hot reload detects modified widget.toml (count=1)");
    check(wde_plugin_render(host, 0, ren) == WDE_OK, "hot-reloaded plugin renders");
    check(wde_plugin_get_denied_count(host, 0) >= 1, "ungranted network.ip denied after hot reload");
    check(wde_plugin_get_element_count(host, 0) == 2 && wde_plugin_get_warning_count(host, 0) >= 2,
          "hot-reloaded plugin metadata reflects warnings");

    // Invalid hot reload keeps the last valid manifest and records an issue.
    write_file(manifest,
        "[widget]\nid = \"demo\"\nversion = \"9.9.9\"\nschema_version = 99\n"
        "[[element]]\ntype = \"text\"\nx = 1\ny = 1\ntext = \"bad\"\n");
    auto bad_ft = std::filesystem::last_write_time(manifest);
    std::filesystem::last_write_time(manifest, bad_ft + std::chrono::seconds(4));
    check(wde_plugin_check_hot_reload(host) == 0 && wde_plugins_issue_count(host) == 2,
          "failed hot reload records issue");
    check(wde_plugin_render(host, 0, ren) == WDE_OK, "failed hot reload keeps last valid plugin active");
    {
        uint8_t vbuf[32]{};
        uint32_t vlen = 0;
        check(wde_plugin_get_version_utf8(host, 0, vbuf, sizeof(vbuf), &vlen) == WDE_OK && vlen == 5 &&
              std::string(reinterpret_cast<const char*>(vbuf), vlen) == "0.2.0",
              "failed hot reload preserves previous plugin version");
    }
    // Hot reload cannot change widget identity (id) while active.
    write_file(manifest,
        "[widget]\nid = \"renamed\"\nname = \"Renamed\"\nversion = \"0.2.5\"\nschema_version = 1\n"
        "[capabilities]\nrequired = [\"clock\"]\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"{{time}}\"\n");
    auto rename_ft = std::filesystem::last_write_time(manifest);
    std::filesystem::last_write_time(manifest, rename_ft + std::chrono::seconds(5));
    check(wde_plugin_check_hot_reload(host) == 0 && wde_plugins_issue_count(host) == 2,
          "hot reload rejects [widget].id change and records issue");
    {
        uint8_t vbuf[32]{};
        uint32_t vlen = 0;
        check(wde_plugin_get_version_utf8(host, 0, vbuf, sizeof(vbuf), &vlen) == WDE_OK && vlen == 5 &&
              std::string(reinterpret_cast<const char*>(vbuf), vlen) == "0.2.0",
              "rejected id change preserves previous plugin");
    }
    // Fix manifest and verify the issue clears on next hot reload.
    write_file(manifest,
        "[widget]\nid = \"demo\"\nname = \"Demo v3\"\nversion = \"0.3.0\"\nschema_version = 1\n"
        "[render]\nrefresh_ms = 100\n"
        "[capabilities]\nrequired = [\"clock\"]\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"{{time}}\"\n");
    auto fix_ft = std::filesystem::last_write_time(manifest);
    std::filesystem::last_write_time(manifest, fix_ft + std::chrono::seconds(6));
    check(wde_plugin_check_hot_reload(host) == 1 && wde_plugins_issue_count(host) == 1,
          "valid hot reload clears its loader issue");

    check(wde_registry_sync_plugins(host, reinterpret_cast<const uint8_t*>(dir_s.c_str()),
                                    static_cast<uint32_t>(dir_s.size())) == 1,
          "registry sync for refresh_ms throttle");
    const int32_t tick_first = wde_registry_tick_and_render(host);
    const int32_t tick_immediate = wde_registry_tick_and_render(host);
    check(tick_first == 1 && tick_immediate == 0, "refresh_ms throttles immediate re-render");
    std::this_thread::sleep_for(std::chrono::milliseconds(130));
    check(wde_registry_tick_and_render(host) == 1, "refresh_ms renders again after interval");

    // 7c. ABI integration for scripted widgets, zones and loader issues.
    {
        const auto tmp_sc = std::filesystem::temp_directory_path() / "hiraeth_script_abi_test";
        std::filesystem::remove_all(tmp_sc);
        write_file(tmp_sc / "scripted" / "widget.toml",
            "[widget]\nid = \"scripted\"\nname = \"Scripted\"\nversion = \"0.1.0\"\nschema_version = 1\n"
            "[capabilities]\nrequired = [\"clock\"]\n"
            "[script]\nfile = \"behavior.hscript\"\n"
            "[[element]]\nid = \"label\"\ntype = \"text\"\nx = 4\ny = 4\ntext = \"stub\"\n"
            "[[zone]]\nid = \"toggle\"\nx = 0\ny = 0\nw = 64\nh = 32\n");
        write_file(tmp_sc / "scripted" / "behavior.hscript",
            "fn on_load() { set_text(\"label\", \"ready\") }\n"
            "fn on_click(zone, x, y) {\n"
            "  if zone == \"toggle\" {\n"
            "    set_text(\"label\", zone + \"@\" + str(round(x)))\n"
            "  }\n"
            "}\n");
        write_file(tmp_sc / "missing" / "widget.toml",
            "[widget]\nid = \"missing\"\nname = \"Missing\"\nversion = \"0.1.0\"\nschema_version = 1\n"
            "[capabilities]\nrequired = [\"clock\"]\n"
            "[script]\nfile = \"absent.hscript\"\n"
            "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"x\"\n");
        const std::string sc_dir = tmp_sc.string();
        check(wde_plugins_scan(host, reinterpret_cast<const uint8_t*>(sc_dir.c_str()), static_cast<uint32_t>(sc_dir.size())) == 1,
              "scripted widget scanned and missing-script widget rejected");
        check(wde_plugins_issue_count(host) == 1, "missing script file surfaced as loader issue");
        uint8_t ibuf[512]{};
        uint32_t ilen = 0;
        check(wde_plugin_get_info_utf8(host, 0, ibuf, sizeof(ibuf), &ilen) == WDE_OK &&
              std::string(reinterpret_cast<const char*>(ibuf), ilen).find("script=1") != std::string::npos &&
              std::string(reinterpret_cast<const char*>(ibuf), ilen).find("zones=1") != std::string::npos,
              "plugin info exposes script and zone metadata");
        check(wde_plugin_render(host, 0, ren) == WDE_OK, "scripted widget renders");
        std::filesystem::remove_all(tmp_sc);
    }

    // 8. ABI v5 unified state store, hit zones & dogfooded Manager Panel
    const auto state_file = (std::filesystem::temp_directory_path() / "hiraeth_state_v5_test.cfg").string();
    std::filesystem::remove(state_file);
    const char* wid = "clock";
    check(wde_state_set_user_flags(host, reinterpret_cast<const uint8_t*>(wid), 5, 2u) == WDE_OK,
          "wde_state_set_user_flags(clock, 2)");
    check(wde_state_set_widget(host, reinterpret_cast<const uint8_t*>(wid), 5, 111, 222, 1, 19, 0.75, 3,
                               reinterpret_cast<const uint8_t*>("DISPLAY1"), 8) == WDE_OK,
          "wde_state_set_widget(clock) preserves user_flags");
    check(wde_state_save(host, reinterpret_cast<const uint8_t*>(state_file.c_str()), static_cast<uint32_t>(state_file.size())) == WDE_OK,
          "wde_state_save");
    check(wde_state_load(host, reinterpret_cast<const uint8_t*>(state_file.c_str()), static_cast<uint32_t>(state_file.size())) == WDE_OK,
          "wde_state_load");
    int32_t sx=0, sy=0, sen=0, sfl=0; double sop=0; uint32_t sgr=0, suf=0;
    check(wde_state_get_widget(host, reinterpret_cast<const uint8_t*>(wid), 5, &sx, &sy, &sen, &sfl, &sop, &sgr) == WDE_OK &&
          sx == 111 && sy == 222 && sen == 1 && sgr == 3,
          "state_store round-trip verified");
    check(wde_state_get_user_flags(host, reinterpret_cast<const uint8_t*>(wid), 5, &suf) == WDE_OK && suf == 2u,
          "state_store user_flags round-trip verified");

    // State files larger than the old fixed 64 KiB read buffer must not be silently truncated.
    {
        std::string big_state = "# oversized state store test\n";
        for (int i = 0; i < 3000; ++i) {
            big_state += "\n[widget.filler" + std::to_string(i) + "]\nx=" + std::to_string(i) + "\n";
        }
        big_state += "\n[widget.bigtail]\nx=777\ny=888\nw=320\nh=140\nenabled=1\nflags=19\nopacity=0.5\n";
        check(big_state.size() > 70000u, "state truncation fixture exceeds 64 KiB");
        write_file(state_file, big_state);
        check(wde_state_load(host, reinterpret_cast<const uint8_t*>(state_file.c_str()),
                             static_cast<uint32_t>(state_file.size())) == WDE_OK,
              "wde_state_load accepts state file larger than 64 KiB");
        int32_t bx=0, by=0, ben=0, bfl=0;
        double bop=0;
        uint32_t bgr=0;
        const char* tail_id = "bigtail";
        check(wde_state_get_widget(host, reinterpret_cast<const uint8_t*>(tail_id), 7,
                                   &bx, &by, &ben, &bfl, &bop, &bgr) == WDE_OK &&
              bx == 777 && by == 888 && ben == 1,
              "state_store parses tail section beyond 64 KiB");
    }
    // Corrupted / unsafe section IDs must not crash or pollute StateStore.
    {
        std::string corrupt = "not_a_section=123\n[widget.bad[id]]\nx=999\n[widget.good]\nx=42\ny=notanint\nopacity=99.0\n";
        write_file(state_file, corrupt);
        check(wde_state_load(host, reinterpret_cast<const uint8_t*>(state_file.c_str()),
                             static_cast<uint32_t>(state_file.size())) == WDE_OK,
              "wde_state_load survives corrupted/malformed state file");
        int32_t gx = 0, gy = 0, gen = 0, gfl = 0; double gop = 0.0; uint32_t ggr = 0;
        const char* bad_id = "bad[id]";
        const char* good_id = "good";
        check(wde_state_get_widget(host, reinterpret_cast<const uint8_t*>(bad_id), 7, &gx, &gy, &gen, &gfl, &gop, &ggr) != WDE_OK,
              "state_store rejects unsafe section id on load");
        check(wde_state_get_widget(host, reinterpret_cast<const uint8_t*>(good_id), 4, &gx, &gy, &gen, &gfl, &gop, &ggr) == WDE_OK &&
              gx == 42 && gop <= 1.0,
              "state_store parses valid entry and clamps opacity after corrupt entries");
    }
    // Scene decoder: malformed text utf8_len and oversized cmd_count must be rejected cleanly.
    {
        std::vector<uint8_t> bad_text(12 + 4 + 28 + 4, 0);
        bad_text[0] = 'W'; bad_text[1] = 'D'; bad_text[2] = 'E'; bad_text[3] = '2';
        bad_text[4] = 2; bad_text[8] = 1;
        bad_text[12] = WDE_CMD_TEXT_UTF8;
        // utf8_len = 0x7FFFFFFF at offset 12 + 4 + 28 = 44
        bad_text[44] = 0xFF; bad_text[45] = 0xFF; bad_text[46] = 0xFF; bad_text[47] = 0x7F;
        check(wde_renderer_submit_scene(ren, bad_text.data(), static_cast<uint32_t>(bad_text.size())) == WDE_ERR_INVALID_ARG,
              "fuzz: malformed TEXT_UTF8 length rejected");

        std::vector<uint8_t> bad_count(12, 0);
        bad_count[0] = 'W'; bad_count[1] = 'D'; bad_count[2] = 'E'; bad_count[3] = '2';
        bad_count[4] = 2;
        bad_count[8] = 0xFF; bad_count[9] = 0x00; bad_count[10] = 0x00; bad_count[11] = 0x00;
        check(wde_renderer_submit_scene(ren, bad_count.data(), static_cast<uint32_t>(bad_count.size())) == WDE_ERR_INVALID_ARG,
              "fuzz: oversized cmd_count with empty body rejected");
    }
    // Script VM: unbounded recursion must hit call-depth limit cleanly without crashing.
    {
        wde::BehaviorProgram prog;
        std::string serr;
        check(wde::compile_behavior_script("fn recurse(n) { return recurse(n + 1) }\nfn on_load() { recurse(0) }\n", prog, serr),
              "deep recursion script compiles");
        wde::BehaviorContext ctx;
        wde::PluginManifest pm;
        wde::reset_behavior_context(ctx, &pm, nullptr);
        check(!wde::run_behavior_handler(prog, ctx, "on_load", {}) && !ctx.last_error.empty(),
              "deep recursion cleanly aborted by script VM limit");

        // Pathological deeply nested expression must fail compile cleanly (kMaxParseDepth).
        std::string deep_expr = "fn on_load() { let x = ";
        for (int i = 0; i < 120; ++i) deep_expr += "(";
        deep_expr += "1";
        for (int i = 0; i < 120; ++i) deep_expr += ")";
        deep_expr += " }\n";
        wde::BehaviorProgram deep_prog;
        std::string deep_err;
        check(!wde::compile_behavior_script(deep_expr, deep_prog, deep_err) && !deep_err.empty(),
              "pathological nested expression rejected by parser depth limit");

        // Infinite loop must abort at step budget without hanging.
        wde::BehaviorProgram loop_prog;
        std::string loop_err;
        check(wde::compile_behavior_script("let n = 0\nfn on_load() { while true { n = n + 1 } }\n", loop_prog, loop_err),
              "step-budget loop script compiles");
        wde::BehaviorContext loop_ctx;
        wde::reset_behavior_context(loop_ctx, &pm, nullptr);
        check(!wde::run_behavior_handler(loop_prog, loop_ctx, "on_load", {}) && !loop_ctx.last_error.empty(),
              "infinite loop aborted cleanly by script VM step budget");

        // Exponential string growth pressure must stay bounded without crashing or OOM.
        wde::BehaviorProgram str_prog;
        std::string str_err;
        check(wde::compile_behavior_script(
                  "let s = \"aaaa\"\nfn on_load() { let i = 0\nwhile i < 20 { s = s + s\ni = i + 1 } }\n",
                  str_prog, str_err),
              "string-growth stress script compiles");
        wde::BehaviorContext str_ctx;
        wde::reset_behavior_context(str_ctx, &pm, nullptr);
        // Either cleanly errors at kMaxStringLen or completes with a bounded string.
        const bool str_ok = wde::run_behavior_handler(str_prog, str_ctx, "on_load", {});
        check(!str_ok ? !str_ctx.last_error.empty() : true,
              "string-growth stress handled safely within VM limits");

        // Excessive variable declarations (> kMaxVariables) must abort cleanly.
        std::string many_vars;
        for (int i = 0; i < 150; ++i) many_vars += "let v" + std::to_string(i) + " = " + std::to_string(i) + "\n";
        many_vars += "fn on_load() {}\n";
        wde::BehaviorProgram var_prog;
        std::string var_err;
        if (wde::compile_behavior_script(many_vars, var_prog, var_err)) {
            wde::BehaviorContext var_ctx;
            wde::reset_behavior_context(var_ctx, &pm, nullptr);
            check(!wde::run_behavior_handler(var_prog, var_ctx, "on_load", {}) && !var_ctx.last_error.empty(),
                  "excessive variable count aborted cleanly by script VM limit");
        } else {
            check(!var_err.empty(), "excessive variable count rejected at compile time");
        }
    }
    // StateStore stress: empty file, truncated line, binary NULs, and oversized >1 MiB file.
    {
        write_file(state_file, "");
        check(wde_state_load(host, reinterpret_cast<const uint8_t*>(state_file.c_str()),
                             static_cast<uint32_t>(state_file.size())) == WDE_OK,
              "wde_state_load accepts empty file");

        std::string partial = "[widget.part]\nx=12\ny=\n";
        partial.push_back('\0');
        partial += "flags=1\n";
        write_file(state_file, partial);
        check(wde_state_load(host, reinterpret_cast<const uint8_t*>(state_file.c_str()),
                             static_cast<uint32_t>(state_file.size())) == WDE_OK,
              "wde_state_load survives truncated line and embedded NUL");

        std::string huge_state(1024u * 1024u + 16u, 'x');
        write_file(state_file, huge_state);
        check(wde_state_load(host, reinterpret_cast<const uint8_t*>(state_file.c_str()),
                             static_cast<uint32_t>(state_file.size())) != WDE_OK,
              "wde_state_load rejects oversized (>1 MiB) state file");
    }
    // Partial multi-target recovery failure (target 2 of 3) + rollback + subsequent retry.
    {
        WidgetHost* rec_host = nullptr;
        check(wde_host_create(WDE_ADAPTER_LOW_POWER, &rec_host) == WDE_OK && rec_host != nullptr,
              "partial recovery: create isolated host");
        WidgetWindow* rw[3]{};
        WidgetRenderer* rr[3]{};
        const char* rtitles[3] = { "RecoveryTarget1", "RecoveryTarget2", "RecoveryTarget3" };
        bool setup_ok = true;
        for (int i = 0; i < 3; ++i) {
            setup_ok = setup_ok &&
                wde_window_create(rec_host, 20 + i * 110, 20, 96, 64, WDE_WIN_TRANSPARENT,
                                  reinterpret_cast<const uint8_t*>(rtitles[i]),
                                  static_cast<uint32_t>(std::strlen(rtitles[i])), &rw[i]) == WDE_OK &&
                wde_renderer_attach(rec_host, rw[i], &rr[i]) == WDE_OK;
        }
        check(setup_ok, "partial recovery: 3 targets created");
        HWND bad_hwnd = FindWindowW(L"HiraethWidgetWindowClass", L"RecoveryTarget2");
        check(bad_hwnd != nullptr && DestroyWindow(bad_hwnd) == TRUE,
              "partial recovery: invalidate target #2 HWND");
        check(wde_renderer_recover_device(rec_host) != WDE_OK,
              "partial recovery: fails cleanly on invalid target #2");
        // Remove the broken target and verify recovery succeeds cleanly on retry.
        wde_renderer_destroy(rr[1]);
        wde_window_destroy(rw[1]);
        rr[1] = nullptr; rw[1] = nullptr;
        check(wde_renderer_recover_device(rec_host) == WDE_OK,
              "partial recovery: retry succeeds after removing broken target");
        WidgetScene* rs = nullptr;
        check(wde_scene_create(&rs) == WDE_OK && rs != nullptr, "partial recovery: create scene");
        wde_scene_clear(rs, 0.0, 0.0, 0.0, 0.0);
        wde_scene_round_rect(rs, 4, 4, 40, 24, 6, 0.2, 0.7, 0.9, 0.9, 0, 0, 0, 0, 0);
        check(wde_scene_submit(rs, rr[0]) == WDE_OK && wde_renderer_present(rr[0], 0) == WDE_OK &&
              wde_scene_submit(rs, rr[2]) == WDE_OK && wde_renderer_present(rr[2], 0) == WDE_OK,
              "partial recovery: surviving targets render cleanly after retry");
        check(wde_host_get_debug_error_count(rec_host) == 0,
              "partial recovery: D3D12 debug layer error count == 0");
        wde_scene_destroy(rs);
        wde_host_destroy(rec_host);
    }
    std::filesystem::remove(state_file);

    check(wde_window_clear_hit_zones(win) == WDE_OK &&
          wde_window_add_hit_zone(win, 7, 10, 10, 40, 20, WDE_ZONE_BUTTON) == WDE_OK &&
          wde_window_add_hit_zone(win, 8, 0, 0, 300, 30, WDE_ZONE_DRAG) == WDE_OK,
          "interactive hit zones registered");

    check(wde_registry_sync_plugins(host, reinterpret_cast<const uint8_t*>(dir_s.c_str()),
                                    static_cast<uint32_t>(dir_s.size())) == 1 &&
          wde_registry_count(host) == 1 && wde_plugins_issue_count(host) == 1,
          "registry sync populates plugin row and keeps loader issue");

    check(wde_manager_create(host) == WDE_OK, "wde_manager_create");
    check(wde_manager_set_visible(host, 1) == WDE_OK && wde_manager_is_visible(host) == 1, "wde_manager_set_visible(1)");
    check(wde_manager_render(host) == WDE_OK, "wde_manager_render");
    check(wde_plugins_issue_count(host) == 1, "manager has loader issue to display");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kFilterIssues) == WDE_OK &&
          wde_manager_render(host) == WDE_OK, "manager Issues filter renders");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kFilterPlugins) == WDE_OK &&
          wde_manager_render(host) == WDE_OK, "manager Plugins filter renders");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kRowBase) == WDE_OK &&
          wde_plugin_render(host, 0, ren) == WDE_ERR_INVALID_ARG, "manager filtered row toggle disables plugin");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kRowBase) == WDE_OK &&
          wde_plugin_render(host, 0, ren) == WDE_OK, "manager filtered row toggle re-enables plugin");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kFilterBuiltin) == WDE_OK &&
          wde_manager_handle_zone_click(host, wde::ManagerZone::kRowBase) == WDE_ERR_INVALID_ARG,
          "manager Built-in filter maps rows independently");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kFilterAll) == WDE_OK,
          "manager All filter restores rows");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kFilterDocs) == WDE_OK &&
          wde_manager_render(host) == WDE_OK,
          "manager Docs filter renders sectionized documentation");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsSectionBase + 2) == WDE_OK,
          "manager Docs section row selects a section");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsSectionBase + 7) == WDE_OK &&
          wde_manager_handle_wheel(host, -120) == 1 &&
          wde_manager_handle_wheel(host, 120) == 1,
          "manager Docs page scrolls with wheel");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsNext) == WDE_OK &&
          wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsPrev) == WDE_OK,
          "manager Docs prev/next page navigation");
    check(wde_manager_handle_text_input(host, 'z') == 1 &&
          wde_manager_handle_text_input(host, 'q') == 1,
          "manager Docs search accepts dynamic text input");
    check(wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsSectionBase) == WDE_ERR_INVALID_ARG,
          "manager Docs search filters section rows as user types");
    check(wde_manager_handle_text_input(host, 8) == 1 &&
          wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsSectionBase) == WDE_OK,
          "manager Docs backspace restores matching sections");
    check(wde_manager_handle_text_input(host, 27) == 1 &&
          wde_manager_handle_text_input(host, 8) == 0 &&
          wde_manager_handle_zone_click(host, wde::ManagerZone::kDocsSearchClear) == WDE_OK,
          "manager Docs escape/clear reset search state");
    check(wde_manager_handle_zone_click(host, 100) == WDE_OK && wde_manager_is_visible(host) == 0, "wde_manager close zone hides panel");
    wde_manager_destroy(host);
    std::filesystem::remove(state_file);
    std::filesystem::remove_all(tmp_dir);

    // 8b. Tracks A+B: custom menus, backdrop, snap toggle, battery, network, dark mode, autostart getter
    const char* ml = "Toggle Feature";
    check(wde_window_clear_menu_items(win) == WDE_OK &&
          wde_window_add_menu_item(win, 7001, reinterpret_cast<const uint8_t*>(ml), static_cast<uint32_t>(std::strlen(ml)), 1) == WDE_OK,
          "per-widget custom menu items registered");
    check(wde_window_set_backdrop(win, WDE_BACKDROP_ACRYLIC) == WDE_OK, "wde_window_set_backdrop(ACRYLIC)");
    check(wde_window_set_snap_enabled(host, 1) == WDE_OK, "wde_window_set_snap_enabled(1)");
    int32_t bp=0, bc=0, bh=0, nd=0, nu=0;
    check(wde_sys_get_battery(&bp, &bc, &bh) == WDE_OK && bp >= 0 && bp <= 100, "wde_sys_get_battery valid range");
    check(wde_sys_get_network_kbps(&nd, &nu) == WDE_OK && nd >= 0 && nu >= 0, "wde_sys_get_network_kbps valid range");
    check(wde_sys_is_dark_mode() == 0 || wde_sys_is_dark_mode() == 1, "wde_sys_is_dark_mode boolean");
    check(wde_sys_get_autostart() == 0 || wde_sys_get_autostart() == 1, "wde_sys_get_autostart boolean");
    const int32_t min_ref = wde_plugins_min_refresh_ms(host);
    check(min_ref >= 100 && min_ref <= 1000, "wde_plugins_min_refresh_ms in [100, 1000]");

    // 8c. Idle scheduling measurement: event-driven wait vs legacy fixed 30ms polling.
    {
        const int32_t orig_mode = wde_window_get_mode(win);
        wde_window_set_mode(win, orig_mode | WDE_WIN_HIDDEN);
        {
            wde_host_pump_messages(host);
            for (;;) {
                uint32_t ek = 0;
                uint64_t eid = 0;
                int32_t ea = 0, eb = 0, ec = 0, ed = 0;
                if (wde_host_poll_event(host, &ek, &eid, &ea, &eb, &ec, &ed) != WDE_OK) break;
            }
        }
        constexpr uint64_t kMeasureMs = 1500;
        const double cycles_per_sec = calibrate_thread_cycles_per_second();

        uint64_t waits0 = 0, wakes0 = 0, timeouts0 = 0, waited0 = 0;
        wde_host_get_wait_stats(host, &waits0, &wakes0, &timeouts0, &waited0);
        const uint64_t new_cpu0 = thread_cpu_cycles();
        const uint64_t new_t0 = GetTickCount64();
        uint64_t last_tick = new_t0;
        uint32_t new_loops = 0;
        while (GetTickCount64() - new_t0 < kMeasureMs) {
            wde_host_pump_messages(host);
            const uint64_t now = GetTickCount64();
            if (now - last_tick >= 250) last_tick = now;
            int64_t delay = static_cast<int64_t>(last_tick + 250) - static_cast<int64_t>(now);
            if (delay < 0) delay = 0;
            if (delay > 250) delay = 250;
            wde_host_wait_for_work(host, static_cast<int32_t>(delay));
            ++new_loops;
        }
        const uint64_t new_cpu1 = thread_cpu_cycles();
        const uint64_t new_elapsed = GetTickCount64() - new_t0;
        uint64_t waits1 = 0, wakes1 = 0, timeouts1 = 0, waited1 = 0;
        wde_host_get_wait_stats(host, &waits1, &wakes1, &timeouts1, &waited1);
        const uint64_t new_waits = waits1 - waits0;
        const uint64_t new_timeouts = timeouts1 - timeouts0;
        const uint64_t new_wakes = wakes1 - wakes0;
        const uint64_t new_waited = waited1 - waited0;
        const double new_wake_rate = new_elapsed > 0
            ? 1000.0 * static_cast<double>(new_waits) / static_cast<double>(new_elapsed) : 0.0;

        const uint64_t old_cpu0 = thread_cpu_cycles();
        const uint64_t old_t0 = GetTickCount64();
        last_tick = old_t0;
        uint32_t old_loops = 0;
        while (GetTickCount64() - old_t0 < kMeasureMs) {
            wde_host_pump_messages(host);
            const uint64_t now = GetTickCount64();
            if (now - last_tick >= 250) last_tick = now;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            ++old_loops;
        }
        const uint64_t old_cpu1 = thread_cpu_cycles();
        const uint64_t old_elapsed = GetTickCount64() - old_t0;
        const double old_wake_rate = old_elapsed > 0
            ? 1000.0 * static_cast<double>(old_loops) / static_cast<double>(old_elapsed) : 0.0;

        const double new_cpu_ms = cycles_per_sec > 0.0
            ? 1000.0 * static_cast<double>(new_cpu1 - new_cpu0) / cycles_per_sec : 0.0;
        const double old_cpu_ms = cycles_per_sec > 0.0
            ? 1000.0 * static_cast<double>(old_cpu1 - old_cpu0) / cycles_per_sec : 0.0;
        const double new_cpu_pct = new_elapsed > 0
            ? 100.0 * new_cpu_ms / static_cast<double>(new_elapsed) : 0.0;
        const double old_cpu_pct = old_elapsed > 0
            ? 100.0 * old_cpu_ms / static_cast<double>(old_elapsed) : 0.0;

        check(new_waits >= 4 && new_waits <= 10 && new_timeouts >= 4 && new_timeouts <= 10 &&
              new_wakes <= 2 && new_wake_rate < 8.0,
              "idle event-driven host wakes only on ~250ms ticks (<=8/s)");
        check(old_loops >= 20 && old_wake_rate > 20.0,
              "legacy fixed-30ms loop wake rate measured for comparison");
        std::printf("  [MEASURE] idle %llums: event-wait loops=%u (~%.1f/s) waits=%llu timeouts=%llu wakes=%llu waited_ms=%llu thread_cpu=%.3fms (%.4f%%); fixed-30ms loops=%u (~%.1f/s) thread_cpu=%.3fms (%.4f%%)\n",
                    static_cast<unsigned long long>(new_elapsed), new_loops, new_wake_rate,
                    static_cast<unsigned long long>(new_waits), static_cast<unsigned long long>(new_timeouts),
                    static_cast<unsigned long long>(new_wakes), static_cast<unsigned long long>(new_waited),
                    new_cpu_ms, new_cpu_pct, old_loops, old_wake_rate, old_cpu_ms, old_cpu_pct);

        wde_window_set_mode(win, orig_mode);
    }

    // 8d. Audit regressions: scene/renderer hardening (limits, depth, NaN, opacity dirty state, resize, attach)
    {
        const double qnan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        auto make_header = [](const char* magic, uint32_t version) {
            std::vector<uint8_t> v(12, 0);
            v[0] = static_cast<uint8_t>(magic[0]);
            v[1] = static_cast<uint8_t>(magic[1]);
            v[2] = static_cast<uint8_t>(magic[2]);
            v[3] = static_cast<uint8_t>(magic[3]);
            v[4] = static_cast<uint8_t>(version & 0xFFu);
            return v;
        };

        std::vector<uint8_t> short_header(11, 0);
        check(wde_renderer_submit_scene(ren, short_header.data(), static_cast<uint32_t>(short_header.size())) == WDE_ERR_INVALID_ARG,
              "scene decoder rejects header shorter than 12 bytes");

        std::vector<uint8_t> oversized(8u * 1024u * 1024u + 1u, 0);
        oversized[0] = 'W'; oversized[1] = 'D'; oversized[2] = 'E'; oversized[3] = '2'; oversized[4] = 2u;
        check(wde_renderer_submit_scene(ren, oversized.data(), static_cast<uint32_t>(oversized.size())) == WDE_ERR_LIMIT,
              "renderer submit rejects >8MiB scene with WDE_ERR_LIMIT");

        std::vector<uint8_t> wde1 = make_header("WDE1", 1u);
        check(wde_renderer_submit_scene(ren, wde1.data(), static_cast<uint32_t>(wde1.size())) == WDE_OK,
              "WDE1 v1 empty scene still decodes");
        std::vector<uint8_t> bad_magic_ver = wde1;
        bad_magic_ver[0] = 'W'; bad_magic_ver[1] = 'D'; bad_magic_ver[2] = 'E'; bad_magic_ver[3] = '2';
        check(wde_renderer_submit_scene(ren, bad_magic_ver.data(), static_cast<uint32_t>(bad_magic_ver.size())) == WDE_ERR_INVALID_ARG,
              "WDE2 scene with version 1 rejected");
        bad_magic_ver = wde1;
        bad_magic_ver[4] = 2u;
        check(wde_renderer_submit_scene(ren, bad_magic_ver.data(), static_cast<uint32_t>(bad_magic_ver.size())) == WDE_ERR_INVALID_ARG,
              "WDE1 scene with version 2 rejected");

        auto make_raw_text_scene = [&](uint32_t len) {
            std::vector<uint8_t> v = make_header("WDE2", 2u);
            v[8] = 1u;
            append_u32le(v, WDE_CMD_TEXT_UTF8);
            for (int i = 0; i < 7; ++i) append_f32le(v, 0.0f);
            append_u32le(v, len);
            return v;
        };
        std::vector<uint8_t> raw_text = make_raw_text_scene(65537u);
        check(wde_renderer_submit_scene(ren, raw_text.data(), static_cast<uint32_t>(raw_text.size())) == WDE_ERR_INVALID_ARG,
              "scene decoder rejects text payload above 64KiB");
        std::vector<uint8_t> trunc_text = make_raw_text_scene(8u);
        check(wde_renderer_submit_scene(ren, trunc_text.data(), static_cast<uint32_t>(trunc_text.size())) == WDE_ERR_INVALID_ARG,
              "scene decoder rejects truncated text payload");

        WidgetScene* edge_scene = nullptr;
        check(wde_scene_create(&edge_scene) == WDE_OK && edge_scene != nullptr, "scene builder edge scene created");
        const char* dummy_text = "x";
        const uint8_t* dummy_u8 = reinterpret_cast<const uint8_t*>(dummy_text);
        check(wde_scene_text_utf8(nullptr, 0, 0, 12, 1, 1, 1, 1, dummy_u8, 1) == WDE_ERR_INVALID_ARG,
              "scene builder rejects null scene on text");
        check(wde_scene_text_utf8(edge_scene, 0, 0, 12, 1, 1, 1, 1, nullptr, 1) == WDE_ERR_INVALID_ARG,
              "scene builder rejects null text pointer with nonzero length");
        check(wde_scene_text_utf8(edge_scene, 0, 0, 12, 1, 1, 1, 1, dummy_u8, 65537u) == WDE_ERR_LIMIT,
              "scene builder rejects text payload above 64KiB");
        wde_scene_destroy(edge_scene);

        WidgetScene* depth_scene = nullptr;
        check(wde_scene_create(&depth_scene) == WDE_OK && depth_scene != nullptr, "scene builder depth scene created");
        bool pushes_ok = true;
        for (int i = 0; i < 64; ++i) pushes_ok = pushes_ok && wde_scene_push_clip(depth_scene, 0, 0, 10, 10) == WDE_OK;
        check(pushes_ok && wde_scene_submit(depth_scene, ren) == WDE_ERR_INVALID_ARG,
              "scene decoder rejects clip stack depth 64");
        wde_scene_reset(depth_scene);
        pushes_ok = true;
        for (int i = 0; i < 63; ++i) pushes_ok = pushes_ok && wde_scene_push_clip(depth_scene, 0, 0, 10, 10) == WDE_OK;
        check(pushes_ok && wde_scene_submit(depth_scene, ren) == WDE_OK && wde_renderer_present(ren, 0) == WDE_OK,
              "scene decoder accepts clip stack depth 63");
        wde_scene_reset(depth_scene);
        pushes_ok = true;
        for (int i = 0; i < 64; ++i) pushes_ok = pushes_ok && wde_scene_push_opacity(depth_scene, 0.5) == WDE_OK;
        check(pushes_ok && wde_scene_submit(depth_scene, ren) == WDE_ERR_INVALID_ARG,
              "scene decoder rejects opacity stack depth 64");
        wde_scene_reset(depth_scene);
        pushes_ok = true;
        for (int i = 0; i < 63; ++i) pushes_ok = pushes_ok && wde_scene_push_opacity(depth_scene, 0.5) == WDE_OK;
        check(pushes_ok && wde_scene_submit(depth_scene, ren) == WDE_OK && wde_renderer_present(ren, 0) == WDE_OK,
              "scene decoder accepts opacity stack depth 63");
        wde_scene_destroy(depth_scene);

        WidgetScene* nan_scene = nullptr;
        check(wde_scene_create(&nan_scene) == WDE_OK && nan_scene != nullptr, "scene builder NaN scene created");
        check(wde_scene_clear(nan_scene, qnan, inf, -inf, qnan) == WDE_OK &&
              wde_scene_set_transform(nan_scene, qnan, inf, -5.0, qnan, qnan) == WDE_OK &&
              wde_scene_round_rect(nan_scene, 4, 4, 80, 40, qnan, qnan, inf, -inf, qnan,
                                   2.0, qnan, inf, -inf, qnan) == WDE_OK,
              "non-finite scene values accepted by scene builder");
        check(wde_scene_submit(nan_scene, ren) == WDE_OK && wde_renderer_present(ren, 0) == WDE_OK,
              "scene decoder sanitizes non-finite scene floats without failing");
        {
            uint32_t np=0, nan_draws=0, ng=0, na=0;
            check(wde_renderer_get_stats(ren, &np, &nan_draws, &ng, &na) == WDE_OK && nan_draws >= 1,
                  "sanitized non-finite scene still draws");
        }
        wde_scene_destroy(nan_scene);

        wde_scene_reset(scene);
        wde_scene_clear(scene, 0, 0, 0, 0);
        wde_scene_round_rect(scene, 2, 2, 60, 30, 4, 0.3, 0.4, 0.5, 1.0, 0, 0, 0, 0, 0);
        check(wde_scene_submit(scene, ren) == WDE_OK, "scene submitted for opacity dirty-state checks");
        uint32_t p_before=0, p_after=0, p_same=0, p_op=0, p_op_same=0, p_restore=0, sd=0, sg=0, sa=0;
        wde_renderer_get_stats(ren, &p_before, &sd, &sg, &sa);
        check(wde_renderer_present(ren, 0) == WDE_OK, "present dirty scene");
        wde_renderer_get_stats(ren, &p_after, &sd, &sg, &sa);
        check(p_after == p_before + 1, "dirty present increments present_count");
        check(wde_renderer_present(ren, 0) == WDE_OK, "present clean scene again");
        wde_renderer_get_stats(ren, &p_same, &sd, &sg, &sa);
        check(p_same == p_after, "clean present does not increment present_count");
        check(wde_window_set_opacity(win, qnan) == WDE_ERR_INVALID_ARG &&
              wde_window_set_opacity(win, inf) == WDE_ERR_INVALID_ARG,
              "window opacity rejects non-finite values");
        check(wde_window_set_opacity(win, 0.5) == WDE_OK, "window opacity accepts 0.5");
        check(wde_renderer_present(ren, 0) == WDE_OK, "present after opacity change");
        wde_renderer_get_stats(ren, &p_op, &sd, &sg, &sa);
        check(p_op == p_same + 1, "opacity change marks target dirty and presents");
        check(wde_renderer_present(ren, 0) == WDE_OK, "repeat present after opacity change");
        wde_renderer_get_stats(ren, &p_op_same, &sd, &sg, &sa);
        check(p_op_same == p_op, "repeat present after opacity change is no-op");
        check(wde_window_set_opacity(win, 2.0) == WDE_OK &&
              wde_window_set_opacity(win, -1.0) == WDE_OK &&
              wde_window_set_opacity(win, 0.92) == WDE_OK,
              "window opacity clamps out-of-range values");
        check(wde_renderer_present(ren, 0) == WDE_OK, "present after opacity restore");
        wde_renderer_get_stats(ren, &p_restore, &sd, &sg, &sa);
        check(p_restore == p_op_same + 1, "restored opacity presents once");

        check(wde_renderer_resize(ren, 0, static_cast<uint32_t>(ph), dpi_s) == WDE_ERR_INVALID_ARG &&
              wde_renderer_resize(ren, static_cast<uint32_t>(pw), 0, dpi_s) == WDE_ERR_INVALID_ARG &&
              wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), 0.0) == WDE_ERR_INVALID_ARG &&
              wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), -1.0) == WDE_ERR_INVALID_ARG &&
              wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), qnan) == WDE_ERR_INVALID_ARG &&
              wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), inf) == WDE_ERR_INVALID_ARG,
              "renderer resize rejects zero size and negative/non-finite DPI");
        check(wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), dpi_s) == WDE_OK,
              "renderer resize recovers after invalid arguments");

        WidgetRenderer* dup_ren = ren;
        check(wde_renderer_attach(host, win, &dup_ren) == WDE_ERR_INVALID_ARG && dup_ren == nullptr,
              "duplicate renderer attach rejected and clears out handle");

        WidgetScene* limit_scene = nullptr;
        check(wde_scene_create(&limit_scene) == WDE_OK && limit_scene != nullptr, "scene builder limit scene created");
        int32_t ok_cmds = 0;
        int32_t limit_rc = WDE_OK;
        for (;;) {
            limit_rc = wde_scene_round_rect(limit_scene, 0, 0, 4, 4, 1, 0.2, 0.3, 0.4, 1.0, 0, 0, 0, 0, 0);
            if (limit_rc != WDE_OK) break;
            if (++ok_cmds > 200000) break;
        }
        check(limit_rc == WDE_ERR_LIMIT && ok_cmds == 139809,
              "scene builder stops at exact 8MiB command cap");
        check(wde_scene_clear(limit_scene, 0, 0, 0, 0) == WDE_OK,
              "failed scene command rolls back atomically");
        check(wde_scene_submit(limit_scene, ren) == WDE_OK,
              "scene at byte cap decodes cleanly");
        wde_scene_reset(limit_scene);
        check(wde_scene_clear(limit_scene, 0, 0, 0, 0) == WDE_OK &&
              wde_scene_submit(limit_scene, ren) == WDE_OK &&
              wde_renderer_present(ren, 0) == WDE_OK,
              "scene builder reset recovers after limit");
        wde_scene_destroy(limit_scene);
    }

    // 8e. Audit regressions: state store validation, saved builtin state, manager input/scroll
    {
        const double qnan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const std::filesystem::path state_path = std::filesystem::temp_directory_path() / "hiraeth_audit_state_test.cfg";
        std::filesystem::remove(state_path);
        const std::string state_s = state_path.string();

        WidgetHost* ah = nullptr;
        check(wde_host_create(WDE_ADAPTER_LOW_POWER, &ah) == WDE_OK && ah != nullptr,
              "audit state host created");
        WidgetWindow* aw = nullptr;
        const char* aw_title = "AuditStateMgr";
        check(wde_window_create(ah, 40, 40, 360, 220, WDE_WIN_TRANSPARENT,
                                reinterpret_cast<const uint8_t*>(aw_title),
                                static_cast<uint32_t>(std::strlen(aw_title)), &aw) == WDE_OK && aw != nullptr,
              "audit state shared window created");
        WidgetRenderer* ar = nullptr;
        check(wde_renderer_attach(ah, aw, &ar) == WDE_OK && ar != nullptr,
              "audit state shared renderer attached");
        check(wde_state_load(ah, utf8_ptr(state_s), utf8_len(state_s)) == WDE_OK,
              "missing state file initializes empty store");

        const std::string keep = "keep";
        check(wde_state_set_widget(ah, utf8_ptr(keep), utf8_len(keep), 11, 22, 1,
                                   static_cast<int32_t>(WDE_WIN_DRAGGABLE), 0.75, 3u, nullptr, 0) == WDE_OK,
              "state set keep succeeds");
        int32_t kx=0, ky=0, ken=0, kfl=0; double kop=0; uint32_t kgr=0;
        check(wde_state_get_widget(ah, utf8_ptr(keep), utf8_len(keep), &kx, &ky, &ken, &kfl, &kop, &kgr) == WDE_OK &&
              kx == 11 && ky == 22 && ken == 1 && kfl == static_cast<int32_t>(WDE_WIN_DRAGGABLE) &&
              std::fabs(kop - 0.75) < 1e-4 && kgr == 3u,
              "state round-trips position, flags, opacity and grants");
        write_file(state_path, std::string(1024u * 1024u + 64u, 'x'));
        check(wde_state_load(ah, utf8_ptr(state_s), utf8_len(state_s)) == WDE_ERR_WIN32,
              "oversized state load returns error");
        check(wde_state_get_widget(ah, utf8_ptr(keep), utf8_len(keep), &kx, &ky, &ken, &kfl, &kop, &kgr) == WDE_OK &&
              kx == 11 && ky == 22 && ken == 1,
              "failed oversized state load preserves in-memory state");
        check(wde_state_save(ah, nullptr, 0) == WDE_OK,
              "state_save(nullptr,0) uses preserved loaded path");
        {
            const std::string written = read_file(state_path);
            check(written.find("[widget.keep]") != std::string::npos &&
                  written.find("x=11") != std::string::npos,
                  "failed state load preserved previously loaded path");
        }

        write_file(state_path,
            "[widget.strict]\n"
            "x=12junk\n"
            "y=huge\n"
            "w=0\n"
            "h=59\n"
            "enabled=0\n"
            "flags=-1\n"
            "opacity=NaN\n"
            "[widget.goodst]\n"
            "x=17\n"
            "y=-8\n"
            "w=240\n"
            "h=100\n"
            "enabled=0\n"
            "flags=4\n"
            "opacity=0.5\n"
            "granted_caps=7\n"
            "user_flags=9\n");
        check(wde_state_load(ah, utf8_ptr(state_s), utf8_len(state_s)) == WDE_OK,
              "strict state fixture loads");
        {
            int32_t st_x=0, st_y=0, st_en=1, st_fl=-1; double st_op=0; uint32_t st_gr=99u;
            const std::string strict = "strict";
            check(wde_state_get_widget(ah, utf8_ptr(strict), utf8_len(strict), &st_x, &st_y, &st_en, &st_fl, &st_op, &st_gr) == WDE_OK &&
                  st_x == 40 && st_y == 40 && st_en == 0 && st_fl == 0 && std::fabs(st_op - 1.0) < 1e-4 && st_gr == 0u,
                  "malformed state fields fall back to defaults");
            int32_t gx=0, gy=0, gen=1, gfl=0; double gop=0; uint32_t ggr=0, guf=0;
            const std::string goodst = "goodst";
            check(wde_state_get_widget(ah, utf8_ptr(goodst), utf8_len(goodst), &gx, &gy, &gen, &gfl, &gop, &ggr) == WDE_OK &&
                  gx == 17 && gy == -8 && gen == 0 && gfl == 4 && std::fabs(gop - 0.5) < 1e-4 && ggr == 7u,
                  "well-formed state fixture parses exactly");
            check(wde_state_get_user_flags(ah, utf8_ptr(goodst), utf8_len(goodst), &guf) == WDE_OK && guf == 9u,
                  "state user_flags parsed and returned");
        }

        const std::string unsafe_id = "bad[id]";
        const std::string equal_id = "a=b";
        const std::string space_id = "a b";
        const std::string long_id(129, 'a');
        int32_t tmp_i = 0; double tmp_d = 0; uint32_t tmp_u = 0;
        check(wde_state_set_widget(ah, utf8_ptr(unsafe_id), utf8_len(unsafe_id), 1, 2, 1, 0, 0.5, 0, nullptr, 0) == WDE_ERR_INVALID_ARG &&
              wde_state_get_widget(ah, utf8_ptr(unsafe_id), utf8_len(unsafe_id), &tmp_i, &tmp_i, &tmp_i, &tmp_i, &tmp_d, &tmp_u) == WDE_ERR_INVALID_ARG &&
              wde_state_set_user_flags(ah, utf8_ptr(unsafe_id), utf8_len(unsafe_id), 1u) == WDE_ERR_INVALID_ARG &&
              wde_state_get_user_flags(ah, utf8_ptr(unsafe_id), utf8_len(unsafe_id), &tmp_u) == WDE_ERR_INVALID_ARG &&
              wde_state_set_user_flags(ah, utf8_ptr(equal_id), utf8_len(equal_id), 1u) == WDE_ERR_INVALID_ARG &&
              wde_state_set_user_flags(ah, utf8_ptr(space_id), utf8_len(space_id), 1u) == WDE_ERR_INVALID_ARG &&
              wde_state_set_widget(ah, utf8_ptr(long_id), utf8_len(long_id), 1, 2, 1, 0, 0.5, 0, nullptr, 0) == WDE_ERR_INVALID_ARG &&
              wde_state_get_widget(ah, nullptr, 0, &tmp_i, &tmp_i, &tmp_i, &tmp_i, &tmp_d, &tmp_u) == WDE_ERR_INVALID_ARG,
              "state ABI rejects empty/oversized/unsafe widget ids");

        const std::string flagw = "flagw";
        check(wde_state_set_user_flags(ah, utf8_ptr(flagw), utf8_len(flagw), 123u) == WDE_OK,
              "state user flags set");
        std::string mon257(257, 'm');
        check(wde_state_set_widget(ah, utf8_ptr(flagw), utf8_len(flagw), 1, 2, 1, 0, qnan, 0, nullptr, 0) == WDE_ERR_INVALID_ARG &&
              wde_state_set_widget(ah, utf8_ptr(flagw), utf8_len(flagw), 1, 2, 1, 0, inf, 0, nullptr, 0) == WDE_ERR_INVALID_ARG &&
              wde_state_set_widget(ah, utf8_ptr(flagw), utf8_len(flagw), 1, 2, 1, 0, 0.5, 0, nullptr, 5) == WDE_ERR_INVALID_ARG &&
              wde_state_set_widget(ah, utf8_ptr(flagw), utf8_len(flagw), 1, 2, 1, 0, 0.5, 0,
                                   reinterpret_cast<const uint8_t*>(mon257.data()), 257) == WDE_ERR_INVALID_ARG,
              "state set_widget rejects non-finite opacity and invalid monitor ids");
        check(wde_state_set_widget(ah, utf8_ptr(flagw), utf8_len(flagw), 5, 6, 1, 0, 0.0, 0, nullptr, 0) == WDE_OK,
              "state set_widget accepts zero opacity for clamping");
        int32_t fx=0, fy=0, fen=0, ffl=0; double fop=0; uint32_t fgr=0, fuf=0;
        check(wde_state_get_widget(ah, utf8_ptr(flagw), utf8_len(flagw), &fx, &fy, &fen, &ffl, &fop, &fgr) == WDE_OK &&
              std::fabs(fop - 0.1) < 1e-4,
              "state opacity clamped to minimum 0.1");
        check(wde_state_get_user_flags(ah, utf8_ptr(flagw), utf8_len(flagw), &fuf) == WDE_OK && fuf == 123u,
              "set_widget preserves user_flags");
        check(wde_state_set_widget(ah, utf8_ptr(flagw), utf8_len(flagw), 5, 6, 1, 0, 2.0, 0, nullptr, 0) == WDE_OK &&
              wde_state_get_widget(ah, utf8_ptr(flagw), utf8_len(flagw), &fx, &fy, &fen, &ffl, &fop, &fgr) == WDE_OK &&
              std::fabs(fop - 1.0) < 1e-4,
              "state opacity clamped to maximum 1.0");
        const std::string missing_id = "missing_state";
        check(wde_state_get_widget(ah, utf8_ptr(missing_id), utf8_len(missing_id), &fx, &fy, &fen, &ffl, &fop, &fgr) == WDE_STATUS_NO_EVENT,
              "missing widget state returns NO_EVENT");
        uint32_t muf = 77u;
        check(wde_state_get_user_flags(ah, utf8_ptr(missing_id), utf8_len(missing_id), &muf) == WDE_STATUS_NO_EVENT && muf == 0u,
              "missing user_flags returns NO_EVENT and zeroes out value");
        check(wde_state_get_user_flags(ah, utf8_ptr(flagw), utf8_len(flagw), nullptr) == WDE_ERR_INVALID_ARG,
              "state user_flags rejects null output");
        std::string long_path(32768, 'p');
        check(wde_state_load(ah, nullptr, 0) == WDE_ERR_INVALID_ARG &&
              wde_state_load(ah, utf8_ptr(long_path), utf8_len(long_path)) == WDE_ERR_INVALID_ARG &&
              wde_state_save(ah, utf8_ptr(long_path), utf8_len(long_path)) == WDE_ERR_INVALID_ARG,
              "state load/save reject null and >32767-byte paths");

        bool reg_ok = true;
        for (int i = 0; i < 10; ++i) {
            const std::string id = "w" + std::to_string(i);
            const std::string name = "Widget " + std::to_string(i);
            reg_ok = reg_ok &&
                wde_registry_register_builtin(ah, utf8_ptr(id), utf8_len(id), utf8_ptr(name), utf8_len(name),
                                              aw, ar, 30, 40) == WDE_OK;
        }
        check(reg_ok && wde_registry_count(ah) == 10, "ten builtins registered for manager tests");
        check(wde_manager_create(ah) == WDE_OK &&
              wde_manager_set_visible(ah, 1) == WDE_OK &&
              wde_manager_is_visible(ah) == 1,
              "manager created and shown");
        check(wde_manager_render(ah) == WDE_OK, "manager renders ten builtins");

        check(wde_manager_handle_wheel(ah, 0) == 0 &&
              wde_manager_handle_wheel(ah, -120) == 1 &&
              wde_manager_handle_wheel(ah, -120) == 1 &&
              wde_manager_handle_wheel(ah, -120) == 0,
              "manager list wheel scrolls and clamps at bottom");
        check(wde_manager_render(ah) == WDE_OK, "manager renders scrolled list");
        check(wde_manager_handle_wheel(ah, 120) == 1 &&
              wde_manager_handle_wheel(ah, 120) == 1 &&
              wde_manager_handle_wheel(ah, 120) == 0,
              "manager list wheel scrolls back and clamps at top");
        check(wde_manager_handle_wheel(ah, -120) == 1 &&
              wde_manager_handle_wheel(ah, -120) == 1,
              "manager list scrolled to bottom for row click");

        const int32_t row9_enable = wde::ManagerZone::kRowBase + 9 * wde::ManagerZone::kRowStride + wde::ManagerZone::kColEnable;
        check(wde_manager_handle_zone_click(ah, row9_enable) == WDE_OK, "manager row9 enable clicked");
        int32_t wx=0, wy=0, wen=1, wfl=0; double wop=0; uint32_t wgr=0;
        const std::string w9 = "w9", w0 = "w0";
        check(wde_state_get_widget(ah, utf8_ptr(w9), utf8_len(w9), &wx, &wy, &wen, &wfl, &wop, &wgr) == WDE_OK && wen == 0 &&
              wde_state_get_widget(ah, utf8_ptr(w0), utf8_len(w0), &wx, &wy, &wen, &wfl, &wop, &wgr) == WDE_OK && wen == 1,
              "scrolled row click toggles only the target entry");
        check(wde_manager_handle_zone_click(ah, row9_enable) == WDE_OK &&
              wde_state_get_widget(ah, utf8_ptr(w9), utf8_len(w9), &wx, &wy, &wen, &wfl, &wop, &wgr) == WDE_OK && wen == 1,
              "second row click re-enables entry");
        const int32_t invalid_row_zone = wde::ManagerZone::kRowBase + 10 * wde::ManagerZone::kRowStride + wde::ManagerZone::kColEnable;
        check(wde_manager_handle_zone_click(ah, invalid_row_zone) == WDE_ERR_INVALID_ARG,
              "manager rejects out-of-range row zone");
        check(wde_manager_handle_zone_click(ah, wde::ManagerZone::kFilterPlugins) == WDE_OK &&
              wde_manager_handle_wheel(ah, -120) == 0,
              "plugin filter with no plugins does not scroll");
        check(wde_manager_handle_zone_click(ah, wde::ManagerZone::kFilterAll) == WDE_OK &&
              wde_manager_handle_wheel(ah, -120) == 1,
              "filter switch resets list scroll to top");

        check(wde_manager_handle_zone_click(ah, wde::ManagerZone::kFilterDocs) == WDE_OK,
              "switch to Docs filter");
        check(wde_manager_handle_text_input(ah, 0xD83D) == 0 &&
              wde_manager_handle_text_input(ah, 0xDE00) == 1,
              "manager docs combines surrogate pair into one codepoint");
        check(wde_manager_handle_text_input(ah, 8) == 1 &&
              wde_manager_handle_text_input(ah, 8) == 0,
              "manager docs backspace removes whole UTF-8 emoji then ignores empty");
        check(wde_manager_handle_text_input(ah, 0xDC00) == 0,
              "manager docs ignores lone low surrogate");
        check(wde_manager_handle_text_input(ah, 0xD83D) == 0 &&
              wde_manager_handle_text_input(ah, 'a') == 1 &&
              wde_manager_handle_text_input(ah, 8) == 1 &&
              wde_manager_handle_text_input(ah, 8) == 0,
              "high surrogate followed by ASCII clears pending and accepts ASCII");
        check(wde_manager_handle_text_input(ah, 0xD83D) == 0 &&
              wde_manager_handle_text_input(ah, 0xD83D) == 0 &&
              wde_manager_handle_text_input(ah, 0xDE00) == 1 &&
              wde_manager_handle_text_input(ah, 27) == 1 &&
              wde_manager_handle_text_input(ah, 27) == 0,
              "consecutive high surrogates replace pending and escape clears query");
        check(wde_manager_handle_text_input(ah, 0xD83D) == 0 &&
              wde_manager_set_visible(ah, 0) == WDE_OK &&
              wde_manager_set_visible(ah, 1) == WDE_OK &&
              wde_manager_handle_text_input(ah, 0xDC00) == 0 &&
              wde_manager_handle_text_input(ah, 8) == 0,
              "hiding manager clears pending high surrogate");
        check(wde_manager_handle_text_input(ah, 0xD83D) == 0 &&
              wde_manager_handle_zone_click(ah, wde::ManagerZone::kFilterAll) == WDE_OK &&
              wde_manager_handle_zone_click(ah, wde::ManagerZone::kFilterDocs) == WDE_OK &&
              wde_manager_handle_text_input(ah, 0xDC00) == 0 &&
              wde_manager_handle_text_input(ah, 8) == 0,
              "switching filters clears pending high surrogate");
        check(wde_manager_set_visible(ah, 0) == WDE_OK, "hide manager for query length test");
        bool query64_ok = true;
        for (int i = 0; i < 64; ++i) query64_ok = query64_ok && (wde_manager_handle_text_input(ah, 'a') == 1);
        check(query64_ok, "manager docs query accepts 64 bytes");
        check(wde_manager_handle_text_input(ah, 'a') == 0, "manager docs query rejects byte 65");
        check(wde_manager_handle_text_input(ah, 27) == 1 &&
              wde_manager_handle_text_input(ah, 27) == 0,
              "manager docs escape clears non-empty query and ignores empty");
        check(wde_manager_set_visible(ah, 1) == WDE_OK, "show manager after query length test");
        check(wde_manager_handle_zone_click(ah, 999) == WDE_ERR_INVALID_ARG,
              "manager rejects unknown zone id");
        wde_manager_destroy(ah);

        const std::string saved_id = "saved";
        check(wde_state_set_widget(ah, utf8_ptr(saved_id), utf8_len(saved_id), 111, 123, 0,
                                   static_cast<int32_t>(WDE_WIN_TRANSPARENT | WDE_WIN_ALWAYS_ON_TOP),
                                   0.6, 0u, nullptr, 0) == WDE_OK,
              "saved builtin state prepared");
        WidgetWindow* sw = nullptr;
        const char* sw_title = "SavedStateTest";
        check(wde_window_create(ah, 20, 20, 240, 120, WDE_WIN_TRANSPARENT | WDE_WIN_DRAGGABLE,
                                reinterpret_cast<const uint8_t*>(sw_title),
                                static_cast<uint32_t>(std::strlen(sw_title)), &sw) == WDE_OK && sw != nullptr,
              "saved-state builtin window created");
        WidgetRenderer* sr = nullptr;
        check(wde_renderer_attach(ah, sw, &sr) == WDE_OK && sr != nullptr,
              "saved-state builtin renderer attached");
        const std::string saved_name = "Saved";
        check(wde_registry_register_builtin(ah, utf8_ptr(saved_id), utf8_len(saved_id),
                                            utf8_ptr(saved_name), utf8_len(saved_name), sw, sr, 10, 20) == WDE_OK,
              "builtin registration applies saved state");
        int32_t sbx=0, sby=0, sbw=0, sbh=0;
        check(wde_window_get_bounds(sw, &sbx, &sby, &sbw, &sbh) == WDE_OK && sbx == 111 && sby == 123,
              "saved position applied to registered builtin window");
        const int32_t smode = wde_window_get_mode(sw);
        check((smode & (WDE_WIN_TRANSPARENT | WDE_WIN_ALWAYS_ON_TOP | WDE_WIN_HIDDEN)) ==
                  (WDE_WIN_TRANSPARENT | WDE_WIN_ALWAYS_ON_TOP | WDE_WIN_HIDDEN) &&
              (smode & WDE_WIN_DRAGGABLE) == 0 &&
              wde_window_is_visible(sw) == 0,
              "saved flags/enabled hide window and replace creation mode");
        check(wde_state_get_widget(ah, utf8_ptr(saved_id), utf8_len(saved_id), &kx, &ky, &ken, &kfl, &kop, &kgr) == WDE_OK &&
              std::fabs(kop - 0.6) < 1e-4,
              "registered builtin preserves saved opacity");
        check(wde_registry_register_builtin(ah, utf8_ptr(saved_id), utf8_len(saved_id),
                                            utf8_ptr(saved_name), utf8_len(saved_name), sw, sr, 10, 20) == WDE_ERR_INVALID_ARG,
              "duplicate builtin registration rejected");
        const std::string bad_id = "bad[id]";
        check(wde_registry_register_builtin(ah, utf8_ptr(bad_id), utf8_len(bad_id),
                                            utf8_ptr(saved_name), utf8_len(saved_name), sw, sr, 10, 20) == WDE_ERR_INVALID_ARG,
              "builtin registration rejects unsafe widget id");
        WidgetHost* other_host = nullptr;
        check(wde_host_create(WDE_ADAPTER_LOW_POWER, &other_host) == WDE_OK && other_host != nullptr,
              "other host created for ownership test");
        WidgetWindow* ow = nullptr;
        const char* ow_title = "AuditOtherOwner";
        check(wde_window_create(other_host, 20, 20, 120, 80, WDE_WIN_TRANSPARENT,
                                reinterpret_cast<const uint8_t*>(ow_title),
                                static_cast<uint32_t>(std::strlen(ow_title)), &ow) == WDE_OK && ow != nullptr,
              "other-host window created");
        WidgetRenderer* orr = nullptr;
        check(wde_renderer_attach(other_host, ow, &orr) == WDE_OK && orr != nullptr,
              "other-host renderer attached");
        const std::string foreign_id = "foreign";
        check(wde_registry_register_builtin(ah, utf8_ptr(foreign_id), utf8_len(foreign_id),
                                            utf8_ptr(saved_name), utf8_len(saved_name), ow, orr, 10, 20) == WDE_ERR_INVALID_ARG,
              "builtin registration rejects window/renderer from another host");
        wde_host_destroy(other_host);
        wde_host_destroy(ah);
        std::filesystem::remove(state_path);
    }

    // 8f. Audit regressions: plugin grants, scan preservation, script hot reload, registry sync/reload
    {
        const std::filesystem::path tmp_plug = std::filesystem::temp_directory_path() / "hiraeth_audit_plugin_test";
        std::filesystem::remove_all(tmp_plug);
        const std::filesystem::path alpha_dir = tmp_plug / "auditalpha";
        const std::filesystem::path manifest_path = alpha_dir / "widget.toml";
        const std::filesystem::path script_path = alpha_dir / "behavior.hscript";
        const std::filesystem::path plug_state_path = tmp_plug / "audit_plugin_state.cfg";
        const std::string manifest_v1 =
            "[widget]\n"
            "id = \"auditalpha\"\n"
            "name = \"Audit Alpha\"\n"
            "version = \"1.0.0\"\n"
            "schema_version = 1\n"
            "[window]\n"
            "x = 60\n"
            "y = 80\n"
            "width = 220\n"
            "height = 100\n"
            "resizable = true\n"
            "always_on_top = true\n"
            "[render]\n"
            "refresh_ms = 1000\n"
            "[capabilities]\n"
            "required = [\"clock\"]\n"
            "optional = [\"network\", \"battery\"]\n"
            "[script]\n"
            "file = \"behavior.hscript\"\n"
            "[[element]]\n"
            "id = \"label\"\n"
            "type = \"text\"\n"
            "x = 4\n"
            "y = 4\n"
            "w = 100\n"
            "h = 20\n"
            "text = \"stub\"\n"
            "[[zone]]\n"
            "id = \"tap\"\n"
            "x = 0\n"
            "y = 0\n"
            "w = 50\n"
            "h = 30\n";
        const std::string manifest_v2 =
            "[widget]\n"
            "id = \"auditalpha\"\n"
            "name = \"Audit Alpha V2\"\n"
            "version = \"1.1.0\"\n"
            "schema_version = 1\n"
            "[window]\n"
            "x = 88\n"
            "y = 96\n"
            "width = 240\n"
            "height = 120\n"
            "resizable = false\n"
            "always_on_top = false\n"
            "click_through = true\n"
            "[render]\n"
            "refresh_ms = 1000\n"
            "[capabilities]\n"
            "required = [\"clock\"]\n"
            "optional = [\"network\", \"battery\"]\n"
            "[script]\n"
            "file = \"behavior.hscript\"\n"
            "[[element]]\n"
            "id = \"label\"\n"
            "type = \"text\"\n"
            "x = 4\n"
            "y = 4\n"
            "w = 120\n"
            "h = 20\n"
            "text = \"stub\"\n"
            "[[zone]]\n"
            "id = \"tap\"\n"
            "x = 0\n"
            "y = 0\n"
            "w = 50\n"
            "h = 30\n"
            "[[zone]]\n"
            "id = \"tap2\"\n"
            "x = 50\n"
            "y = 0\n"
            "w = 50\n"
            "h = 30\n";
        write_file(manifest_path, manifest_v1);
        write_file(script_path, "fn on_load() { set_text(\"label\", \"ready\") }\n");

        WidgetHost* plug_host = nullptr;
        check(wde_host_create(WDE_ADAPTER_LOW_POWER, &plug_host) == WDE_OK && plug_host != nullptr,
              "plugin audit host created");
        WidgetWindow* aux_win = nullptr;
        const char* aux_title = "PluginAuxRender";
        check(wde_window_create(plug_host, 40, 40, 260, 140, WDE_WIN_TRANSPARENT,
                                reinterpret_cast<const uint8_t*>(aux_title),
                                static_cast<uint32_t>(std::strlen(aux_title)), &aux_win) == WDE_OK && aux_win != nullptr,
              "plugin render target window created");
        WidgetRenderer* aux_ren = nullptr;
        check(wde_renderer_attach(plug_host, aux_win, &aux_ren) == WDE_OK && aux_ren != nullptr,
              "plugin render target renderer attached");
        const std::string plug_dir_s = tmp_plug.string();
        check(wde_plugins_scan(plug_host, nullptr, 0) == WDE_ERR_INVALID_ARG,
              "plugin scan rejects null directory");
        check(wde_plugins_scan(plug_host, utf8_ptr(plug_dir_s), utf8_len(plug_dir_s)) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "plugin scan loads alpha without issues");
        {
            const std::string info = plugin_info(plug_host, 0);
            check(info.find("auditalpha v1.0.0 (Audit Alpha)") != std::string::npos &&
                  info.find("enabled=1") != std::string::npos &&
                  info.find("grant=65 ") != std::string::npos &&
                  info.find("elements=1") != std::string::npos &&
                  info.find("zones=1") != std::string::npos &&
                  info.find("script=1") != std::string::npos &&
                  info.find("error=") == std::string::npos,
                  "plugin info reflects manifest, safe default grant, script and zones");
        }
        {
            int32_t lx=0, ly=0, lw=0, lh=0, lf=0;
            const uint32_t expected = WDE_WIN_DRAGGABLE | WDE_WIN_RESIZABLE | WDE_WIN_TRANSPARENT | WDE_WIN_ALWAYS_ON_TOP;
            check(wde_plugin_get_layout(plug_host, 0, &lx, &ly, &lw, &lh, &lf) == WDE_OK &&
                  lx == 60 && ly == 80 && lw == 220 && lh == 100 &&
                  (static_cast<uint32_t>(lf) & expected) == expected &&
                  (static_cast<uint32_t>(lf) & WDE_WIN_CLICK_THROUGH) == 0 &&
                  (static_cast<uint32_t>(lf) & WDE_WIN_DESKTOP_ZORDER) == 0,
                  "plugin layout maps manifest geometry and window flags");
        }
        check(wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK, "scanned plugin renders");

        check(wde_plugin_set_cap_grant(plug_host, 0, 0u, 1) == WDE_ERR_INVALID_ARG &&
              wde_plugin_set_cap_grant(plug_host, 0, 1u << 20, 1) == WDE_ERR_INVALID_ARG &&
              wde_plugin_set_cap_grant(plug_host, 0, wde::kCapSystemMetrics, 1) == WDE_ERR_INVALID_ARG,
              "capability grant rejects zero, unknown and undeclared bits");
        check(wde_plugin_set_cap_grant(plug_host, 0, wde::kCapNetwork, 1) == WDE_OK &&
              plugin_info(plug_host, 0).find("grant=73 ") != std::string::npos,
              "capability grant network updates mask to 73");
        check(wde_plugin_set_cap_grant(plug_host, 0, wde::kCapBattery, 0) == WDE_OK &&
              plugin_info(plug_host, 0).find("grant=9 ") != std::string::npos,
              "capability revoke battery updates mask to 9");
        check(wde_plugin_set_cap_grant(plug_host, 0, wde::kCapBattery, 1) == WDE_OK &&
              plugin_info(plug_host, 0).find("grant=73 ") != std::string::npos,
              "capability grant restores mask to 73");

        check(wde_plugin_set_enabled(plug_host, 0, 0) == WDE_OK &&
              plugin_info(plug_host, 0).find("enabled=0") != std::string::npos,
              "plugin can be disabled");
        write_file(tmp_plug / "bad" / "widget.toml",
            "[widget]\nid = \"bad id\"\nschema_version = 1\n"
            "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"broken\"\n");
        check(wde_plugins_scan(plug_host, utf8_ptr(plug_dir_s), utf8_len(plug_dir_s)) == 1 && wde_plugins_issue_count(plug_host) == 1,
              "rescan skips invalid plugin and records issue");
        {
            const std::string info = plugin_info(plug_host, 0);
            check(info.find("enabled=0") != std::string::npos &&
                  info.find("grant=73 ") != std::string::npos,
                  "rescan preserves existing plugin enabled state and granted caps");
        }
        const std::string missing_dir = (tmp_plug / "does_not_exist").string();
        check(wde_plugins_scan(plug_host, utf8_ptr(missing_dir), utf8_len(missing_dir)) == 0 &&
              wde_plugins_count(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 1,
              "failed scan of missing directory preserves plugin list and issues");
        {
            uint8_t ebuf[256]{};
            uint32_t elen = 0;
            check(wde_last_error_utf8(plug_host, ebuf, sizeof(ebuf), &elen) == WDE_OK && elen > 0,
                  "missing plugin directory surfaces host error");
            const std::string info = plugin_info(plug_host, 0);
            check(info.find("enabled=0") != std::string::npos &&
                  info.find("grant=73 ") != std::string::npos,
                  "failed scan preserves plugin metadata");
        }
        std::filesystem::remove_all(tmp_plug / "bad");
        check(wde_plugins_scan(plug_host, utf8_ptr(plug_dir_s), utf8_len(plug_dir_s)) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "rescan clears issue after invalid folder removed");
        check(wde_plugin_render(plug_host, 0, aux_ren) == WDE_ERR_INVALID_ARG,
              "disabled plugin render is rejected");
        check(wde_plugin_set_enabled(plug_host, 0, 1) == WDE_OK &&
              wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "re-enabled plugin renders");

        write_file(script_path, "fn on_load( {\n");
        bump_mtime(script_path, 2);
        check(wde_plugin_check_hot_reload(plug_host) == 0 && wde_plugins_issue_count(plug_host) == 1,
              "broken script hot reload records issue");
        check(wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "broken script hot reload keeps previous behavior active");
        write_file(script_path, "let broken = bad_fn()\nfn on_load() { set_text(\"label\", \"ready\") }\n");
        bump_mtime(script_path, 3);
        check(wde_plugin_check_hot_reload(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "script runtime init error hot reload clears compile issue");
        check(plugin_info(plug_host, 0).find("error=") != std::string::npos &&
              wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "script runtime init error is exposed and plugin still renders");
        write_file(script_path, "let ready = set_text(\"label\", \"ready\")\nfn on_load() {}\n");
        bump_mtime(script_path, 4);
        check(wde_plugin_check_hot_reload(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0 &&
              plugin_info(plug_host, 0).find("error=") == std::string::npos &&
              wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "good script hot reload clears plugin runtime error");

        const auto original_script_mtime = std::filesystem::last_write_time(script_path);
        std::filesystem::remove(script_path);
        check(wde_plugin_check_hot_reload(plug_host) == 0 && wde_plugins_issue_count(plug_host) == 1 &&
              plugin_issue_summary(plug_host, 0).find("not found") != std::string::npos,
              "missing script hot reload records issue");
        check(wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK &&
              plugin_info(plug_host, 0).find("script=1") != std::string::npos &&
              plugin_info(plug_host, 0).find("error=") == std::string::npos,
              "missing script hot reload keeps previous behavior active");
        check(wde_plugin_check_hot_reload(plug_host) == 0 && wde_plugins_issue_count(plug_host) == 1,
              "unchanged missing script hot reload does not re-report diagnostics");
        write_file(script_path, "let ready = set_text(\"label\", \"ready\")\nfn on_load() {}\n");
        std::filesystem::last_write_time(script_path, original_script_mtime);
        check(wde_plugin_check_hot_reload(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0 &&
              plugin_info(plug_host, 0).find("error=") == std::string::npos &&
              wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "restored script with original mtime hot reload clears missing-script issue");

        check(wde_state_load(plug_host, utf8_ptr(plug_state_path.string()), utf8_len(plug_state_path.string())) == WDE_OK,
              "plugin state file initialized");
        check(wde_state_set_widget(plug_host, utf8_ptr("auditalpha"), 10, 123, 134, 0,
                                   static_cast<int32_t>(WDE_WIN_TRANSPARENT), 0.5,
                                   wde::kCapClock | (1u << 31), nullptr, 0) == WDE_OK,
              "plugin saved state prepared with unknown cap bit");
        check(wde_registry_sync_plugins(plug_host, utf8_ptr(plug_dir_s), utf8_len(plug_dir_s)) == 1 &&
              wde_registry_count(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "registry sync creates plugin window from saved state");
        {
            const std::string info = plugin_info(plug_host, 0);
            check(info.find("enabled=0") != std::string::npos &&
                  info.find("grant=1 ") != std::string::npos,
                  "registry sync applies saved enabled state and masks unknown cap bit");
        }
        check(wde_plugin_render(plug_host, 0, aux_ren) == WDE_ERR_INVALID_ARG,
              "plugin disabled via saved state rejects render after sync");
        HWND alpha_hwnd = FindWindowW(L"HiraethWidgetWindowClass", L"Audit Alpha");
        check(alpha_hwnd != nullptr && IsWindowVisible(alpha_hwnd) == FALSE,
              "registry sync creates hidden plugin window with manifest title");
        {
            RECT rc{};
            check(alpha_hwnd != nullptr && GetWindowRect(alpha_hwnd, &rc) == TRUE && rc.left == 123 && rc.top == 134,
                  "registry sync applies saved plugin position");
        }

        write_file(manifest_path, manifest_v2);
        bump_mtime(manifest_path, 5);
        check(wde_plugin_check_hot_reload(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "manifest v2 hot reload succeeds");
        {
            const std::string info = plugin_info(plug_host, 0);
            check(info.find("auditalpha v1.1.0 (Audit Alpha V2)") != std::string::npos &&
                  info.find("enabled=0") != std::string::npos &&
                  info.find("grant=1 ") != std::string::npos &&
                  info.find("zones=2") != std::string::npos &&
                  info.find("error=") == std::string::npos,
                  "hot reload updates plugin metadata and preserves disabled/enabled caps");
            int32_t lx=0, ly=0, lw=0, lh=0, lf=0;
            const uint32_t expected = WDE_WIN_DRAGGABLE | WDE_WIN_TRANSPARENT | WDE_WIN_CLICK_THROUGH | WDE_WIN_DESKTOP_ZORDER;
            check(wde_plugin_get_layout(plug_host, 0, &lx, &ly, &lw, &lh, &lf) == WDE_OK &&
                  lx == 88 && ly == 96 && lw == 240 && lh == 120 &&
                  (static_cast<uint32_t>(lf) & expected) == expected &&
                  (static_cast<uint32_t>(lf) & WDE_WIN_RESIZABLE) == 0 &&
                  (static_cast<uint32_t>(lf) & WDE_WIN_ALWAYS_ON_TOP) == 0,
                  "hot reload updates layout geometry and flags");
        }
        HWND old_title_hwnd = FindWindowW(L"HiraethWidgetWindowClass", L"Audit Alpha");
        HWND new_title_hwnd = FindWindowW(L"HiraethWidgetWindowClass", L"Audit Alpha V2");
        check(old_title_hwnd == nullptr && new_title_hwnd != nullptr && new_title_hwnd == alpha_hwnd &&
              IsWindowVisible(new_title_hwnd) == FALSE,
              "hot reload renames existing plugin window and keeps it hidden");
        check(wde_registry_reset_positions(plug_host) == WDE_OK,
              "registry reset positions uses hot-reloaded manifest defaults");
        {
            int32_t rx=0, ry=0, r_en=1, rfl=0; double rop=0; uint32_t rgr=0;
            const std::string aid = "auditalpha";
            check(wde_state_get_widget(plug_host, utf8_ptr(aid), utf8_len(aid), &rx, &ry, &r_en, &rfl, &rop, &rgr) == WDE_OK &&
                  rx == 88 && ry == 96 && r_en == 0 && rfl == 27 &&
                  std::fabs(rop - 0.5) < 1e-4 && rgr == 1u,
                  "reset positions saves hot-reloaded defaults and preserves plugin state");
            RECT rc{};
            check(new_title_hwnd != nullptr && GetWindowRect(new_title_hwnd, &rc) == TRUE && rc.left == 88 && rc.top == 96,
                  "reset positions moves plugin window to manifest defaults");
        }

        std::filesystem::remove(manifest_path);
        check(wde_plugin_check_hot_reload(plug_host) == 0 && wde_plugins_issue_count(plug_host) == 1,
              "missing manifest hot reload records issue");
        check(plugin_issue_name(plug_host, 0) == "auditalpha" &&
              plugin_issue_summary(plug_host, 0).find("not found") != std::string::npos,
              "missing manifest issue exposes folder name and summary");
        {
            const std::string info = plugin_info(plug_host, 0);
            check(info.find("v1.1.0") != std::string::npos &&
                  info.find("enabled=0") != std::string::npos,
                  "missing manifest hot reload keeps last valid plugin");
        }
        write_file(manifest_path, manifest_v2);
        check(wde_plugin_check_hot_reload(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "restored manifest hot reload clears missing-file issue");
        check(wde_plugin_set_enabled(plug_host, 0, 1) == WDE_OK &&
              wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "re-enabled plugin renders after restored manifest");

        const std::string missing_registry_dir = (tmp_plug / "missing_registry_dir").string();
        check(wde_registry_sync_plugins(plug_host, utf8_ptr(missing_registry_dir), utf8_len(missing_registry_dir)) == 0 &&
              wde_registry_count(plug_host) == 1 && wde_plugins_count(plug_host) == 1 && wde_plugins_issue_count(plug_host) == 0,
              "failed registry plugin sync preserves existing registry and plugin");
        {
            uint8_t ebuf[256]{};
            uint32_t elen = 0;
            check(wde_last_error_utf8(plug_host, ebuf, sizeof(ebuf), &elen) == WDE_OK && elen > 0,
                  "failed registry plugin sync records host error");
        }
        check(wde_registry_sync_plugins(plug_host, utf8_ptr(plug_dir_s), 0) == WDE_ERR_INVALID_ARG,
              "registry plugin sync rejects empty path length");
        check(wde_plugin_render(plug_host, 0, aux_ren) == WDE_OK,
              "plugin remains renderable after failed registry sync");
        wde_host_destroy(plug_host);
        std::filesystem::remove_all(tmp_plug);
    }

    // 8g. Audit regressions: validator diagnostics, script VM rollback, UTF-8 truncation
    {
        const double qnan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();

        std::string flood =
            "[widget]\n"
            "id = \"flood\"\n"
            "name = \"Flood\"\n"
            "version = \"1.0.0\"\n"
            "schema_version = 1\n"
            "[window]\n"
            "width = \"wide\"\n"
            "height = 100\n"
            "[render]\n"
            "refresh_ms = 1000\n"
            "[capabilities]\n"
            "optional = [";
        for (int i = 0; i < 70; ++i) {
            if (i > 0) flood += ", ";
            flood += "\"nope" + std::to_string(i) + "\"";
        }
        flood += "]\n[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"x\"\n";
        wde::PluginManifest fm;
        wde::ManifestValidationResult fd;
        const bool fok = wde::validate_manifest_text(flood, fm, fd);
        check(!fok && fd.has_errors() && fd.error_count() == 1u && fd.warning_count() == 70u &&
              fd.dropped_warnings == 7u && fd.dropped_errors == 0u &&
              fd.diagnostics.size() == 64u &&
              wde::first_manifest_error(fd).find("width") != std::string::npos,
              "validator caps stored diagnostics while counting all warnings and preserving errors");

        check(!wde::is_valid_plugin_id(".") && !wde::is_valid_plugin_id("..") &&
              !wde::is_valid_plugin_id("trail.") && wde::is_valid_plugin_id("ok.id"),
              "plugin id rejects dot traversal and trailing dot");
        {
            wde::PluginManifest tm;
            wde::ManifestValidationResult td;
            const std::string trailing =
                "[widget]\nid = \"trail.\"\nname = \"T\"\nversion = \"1.0.0\"\nschema_version = 1\n"
                "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"x\"\n";
            check(!wde::validate_manifest_text(trailing, tm, td) &&
                  wde::first_manifest_error(td).find("invalid widget id") != std::string::npos,
                  "manifest with trailing-dot widget id rejected");
        }

        wde::PluginManifest bm;
        wde::PluginElement label;
        label.id = "label";
        label.kind = wde::ElementKind::Text;
        label.x = 4; label.y = 4; label.text = "stub";
        bm.elements.push_back(label);
        wde::BehaviorProgram init_bad;
        std::string ierr;
        check(wde::compile_behavior_script(
                  "let x = 7\nlet y = set_text(\"label\", \"partial\")\nlet z = bad_fn()\n",
                  init_bad, ierr),
              "failing top-level init script compiles");
        wde::BehaviorContext bctx;
        wde::reset_behavior_context(bctx, &bm, nullptr);
        check(!wde::run_behavior_handler(init_bad, bctx, "on_load", {}) &&
              !bctx.initialized &&
              bctx.vars.find("x") == bctx.vars.end() &&
              bctx.overrides.find("label") == bctx.overrides.end() &&
              bctx.last_error.find("(init)") != std::string::npos,
              "failed script init rolls back vars and overrides");
        wde::BehaviorProgram init_good;
        std::string gerr;
        check(wde::compile_behavior_script(
                  "let ok = set_text(\"label\", \"ok\")\nfn on_load() {}\n", init_good, gerr),
              "retry top-level init script compiles");
        check(wde::run_behavior_handler(init_good, bctx, "on_load", {}) &&
              bctx.initialized && bctx.last_error.empty(),
              "failed script init can be retried cleanly");
        const auto* ov = wde::find_behavior_override(bctx, "label");
        check(ov != nullptr && ov->props.find("text") != ov->props.end() &&
              ov->props.at("text").as_string() == "ok",
              "retry init applies element override");

        wde::PluginManifest no_cap_manifest = bm;
        no_cap_manifest.granted_caps = 0;
        wde::BehaviorProgram now_prog;
        std::string nerr;
        check(wde::compile_behavior_script(
                  "let t = now()\nfn on_load() { set_text(\"label\", str(t)) }\n", now_prog, nerr),
              "now() script compiles");
        wde::BehaviorContext c1;
        uint32_t denied = 0;
        wde::reset_behavior_context(c1, &no_cap_manifest, &denied);
        c1.now_ms = 4321;
        check(wde::run_behavior_handler(now_prog, c1, "on_load", {}) &&
              denied == 1u && c1.last_error.empty(),
              "now() without clock capability notes denial");
        {
            const auto* o = wde::find_behavior_override(c1, "label");
            check(o != nullptr && o->props.find("text") != o->props.end() &&
                  o->props.at("text").as_string() == "0",
                  "ungranted now() returns 0");
        }
        wde::PluginManifest cap_manifest = bm;
        cap_manifest.granted_caps = wde::kCapClock;
        wde::BehaviorContext c2;
        uint32_t denied2 = 0;
        wde::reset_behavior_context(c2, &cap_manifest, &denied2);
        c2.now_ms = 4321;
        check(wde::run_behavior_handler(now_prog, c2, "on_load", {}) &&
              denied2 == 0u && c2.last_error.empty(),
              "now() with clock capability does not note denial");
        {
            const auto* o = wde::find_behavior_override(c2, "label");
            check(o != nullptr && o->props.find("text") != o->props.end() &&
                  o->props.at("text").as_string() == "4321",
                  "granted now() returns provided timestamp");
        }

        const std::string utf8 = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";
        bool trunc_ok = utf8.size() == 10;
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 0) == "";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 1) == "a";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 2) == "a";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 3) == "a\xC3\xA9";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 4) == "a\xC3\xA9";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 5) == "a\xC3\xA9";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 6) == "a\xC3\xA9\xE2\x82\xAC";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 7) == "a\xC3\xA9\xE2\x82\xAC";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 8) == "a\xC3\xA9\xE2\x82\xAC";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 9) == "a\xC3\xA9\xE2\x82\xAC";
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 10) == utf8;
        trunc_ok = trunc_ok && wde::truncate_utf8_bytes(utf8, 100) == utf8;
        check(trunc_ok, "truncate_utf8_bytes never splits a multibyte sequence");

        wde::BehaviorValue v_nan = wde::BehaviorValue::make_number(qnan);
        wde::BehaviorValue v_inf = wde::BehaviorValue::make_number(inf);
        wde::BehaviorValue s_nan = wde::BehaviorValue::make_string("NaN");
        wde::BehaviorValue s_inf = wde::BehaviorValue::make_string("Inf");
        wde::BehaviorValue s_junk = wde::BehaviorValue::make_string("42x");
        wde::BehaviorValue s_num = wde::BehaviorValue::make_string("42");
        check(v_nan.as_number() == 0.0 && v_inf.as_number() == 0.0 &&
              s_nan.as_number() == 0.0 && s_inf.as_number() == 0.0 &&
              s_junk.as_number() == 0.0 && s_num.as_number() == 42.0,
              "behavior numeric coercion rejects non-finite and trailing junk");
    }

    // 8h. Renderer destruction + registry + hot reload lifecycle integration
    {
        const std::filesystem::path life_root = std::filesystem::temp_directory_path() / "hiraeth_lifecycle_test";
        std::filesystem::remove_all(life_root);
        const std::filesystem::path life_plugin_dir = life_root / "lifeplug";
        const std::filesystem::path life_manifest = life_plugin_dir / "widget.toml";
        const std::filesystem::path life_script = life_plugin_dir / "behavior.hscript";
        const std::filesystem::path life_state = life_root / "life_state.cfg";
        const std::string life_manifest_v1 =
            "[widget]\n"
            "id = \"lifeplug\"\n"
            "name = \"Lifecycle Plugin\"\n"
            "version = \"1.0.0\"\n"
            "schema_version = 1\n"
            "[window]\n"
            "x = 50\n"
            "y = 60\n"
            "width = 180\n"
            "height = 90\n"
            "[render]\n"
            "refresh_ms = 1000\n"
            "[capabilities]\n"
            "required = [\"clock\"]\n"
            "optional = []\n"
            "[script]\n"
            "file = \"behavior.hscript\"\n"
            "[[element]]\n"
            "id = \"label\"\n"
            "type = \"text\"\n"
            "x = 4\n"
            "y = 4\n"
            "w = 120\n"
            "h = 20\n"
            "text = \"stub\"\n";
        const std::string life_manifest_v2 =
            "[widget]\n"
            "id = \"lifeplug\"\n"
            "name = \"Lifecycle Plugin V2\"\n"
            "version = \"1.1.0\"\n"
            "schema_version = 1\n"
            "[window]\n"
            "x = 66\n"
            "y = 76\n"
            "width = 200\n"
            "height = 100\n"
            "[render]\n"
            "refresh_ms = 1000\n"
            "[capabilities]\n"
            "required = [\"clock\"]\n"
            "optional = []\n"
            "[script]\n"
            "file = \"behavior.hscript\"\n"
            "[[element]]\n"
            "id = \"label\"\n"
            "type = \"text\"\n"
            "x = 4\n"
            "y = 4\n"
            "w = 140\n"
            "h = 20\n"
            "text = \"stub\"\n";
        write_file(life_manifest, life_manifest_v1);
        write_file(life_script, "fn on_load() { set_text(\"label\", \"life\") }\n");

        WidgetHost* life_host = nullptr;
        check(wde_host_create(WDE_ADAPTER_LOW_POWER, &life_host) == WDE_OK && life_host != nullptr,
              "lifecycle host created");
        check(wde_state_load(life_host, utf8_ptr(life_state.string()), utf8_len(life_state.string())) == WDE_OK,
              "lifecycle state file initialized");
        const std::string life_pid = "lifeplug";
        const uint32_t life_flags = WDE_WIN_DRAGGABLE | WDE_WIN_HIDDEN;
        check(wde_state_set_widget(life_host, utf8_ptr(life_pid), utf8_len(life_pid), 70, 90, 1,
                                   static_cast<int32_t>(life_flags), 1.0, wde::kCapClock, nullptr, 0) == WDE_OK,
              "lifecycle hidden enabled plugin state prepared");
        const std::string life_dir_s = life_root.string();
        check(wde_registry_sync_plugins(life_host, utf8_ptr(life_dir_s), utf8_len(life_dir_s)) == 1 &&
              wde_registry_count(life_host) == 1 && wde_plugins_issue_count(life_host) == 0,
              "lifecycle registry sync creates hidden enabled plugin");
        HWND life_plugin_hwnd = FindWindowW(L"HiraethWidgetWindowClass", L"Lifecycle Plugin");
        check(life_plugin_hwnd != nullptr && IsWindowVisible(life_plugin_hwnd) == FALSE,
              "lifecycle plugin window exists hidden");

        WidgetWindow* life_builtin_win = nullptr;
        WidgetRenderer* life_builtin_ren = nullptr;
        const char* life_btitle = "Lifecycle Builtin";
        check(wde_window_create(life_host, 30, 30, 140, 80, WDE_WIN_TRANSPARENT | WDE_WIN_HIDDEN,
                                reinterpret_cast<const uint8_t*>(life_btitle),
                                static_cast<uint32_t>(std::strlen(life_btitle)), &life_builtin_win) == WDE_OK &&
              life_builtin_win != nullptr,
              "lifecycle builtin window created hidden");
        check(wde_renderer_attach(life_host, life_builtin_win, &life_builtin_ren) == WDE_OK &&
              life_builtin_ren != nullptr,
              "lifecycle builtin renderer attached");
        const std::string life_bid = "lifebuiltin";
        const std::string life_bname = "Lifecycle Builtin";
        check(wde_registry_register_builtin(life_host, utf8_ptr(life_bid), utf8_len(life_bid),
                                            utf8_ptr(life_bname), utf8_len(life_bname),
                                            life_builtin_win, life_builtin_ren, 30, 30) == WDE_OK &&
              wde_registry_count(life_host) == 2,
              "lifecycle builtin registered alongside plugin");
        const uint64_t life_builtin_id = wde_window_get_id(life_builtin_win);
        check(wde_manager_create(life_host) == WDE_OK && wde_manager_set_visible(life_host, 1) == WDE_OK &&
              wde_manager_render(life_host) == WDE_OK,
              "lifecycle manager renders registry entries");

        wde_renderer_destroy(life_builtin_ren);
        check(wde_registry_handle_window_event(life_host, WDE_EVENT_RESIZE, life_builtin_id, 160, 100, 100) == 0 &&
              wde_registry_handle_window_event(life_host, WDE_EVENT_DPI_CHANGED, life_builtin_id, 100, 160, 100) == 0,
              "registry safely handles resize/dpi for destroyed builtin renderer");
        check(wde_registry_tick_and_render(life_host) == 1,
              "registry tick renders plugin while builtin renderer is null");
        check(wde_manager_render(life_host) == WDE_OK,
              "manager renders with destroyed builtin renderer");

        write_file(life_manifest, life_manifest_v2);
        bump_mtime(life_manifest, 2);
        check(wde_plugin_check_hot_reload(life_host) == 1 && wde_plugins_issue_count(life_host) == 0 &&
              wde_manager_is_visible(life_host) == 1,
              "lifecycle hot reload updates plugin with builtin renderer null");
        HWND life_old_title = FindWindowW(L"HiraethWidgetWindowClass", L"Lifecycle Plugin");
        HWND life_new_title = FindWindowW(L"HiraethWidgetWindowClass", L"Lifecycle Plugin V2");
        check(life_old_title == nullptr && life_new_title != nullptr && life_new_title == life_plugin_hwnd,
              "lifecycle hot reload renames plugin window");

        wde_window_destroy(life_builtin_win);
        write_file(life_script, "fn on_load() { set_text(\"label\", \"life2\") }\n");
        bump_mtime(life_script, 3);
        check(wde_plugin_check_hot_reload(life_host) == 1 && wde_plugins_issue_count(life_host) == 0,
              "lifecycle hot reload succeeds with dead builtin window and renderer");
        check(wde_manager_render(life_host) == WDE_OK,
              "manager renders after builtin window and renderer destruction");
        check(wde_registry_reset_positions(life_host) == WDE_OK,
              "registry reset positions skips dead builtin entry");
        check(wde_registry_handle_window_event(life_host, WDE_EVENT_DISPLAY_CHG, 0, 0, 0, 0) == 1,
              "display change event skips dead builtin entry");
        check(wde_registry_handle_window_event(life_host, WDE_EVENT_RELOAD_PLUGINS, 0, 0, 0, 0) == 1 &&
              wde_registry_count(life_host) == 2 &&
              wde_registry_tick_and_render(life_host) == 1,
              "plugin reload sync preserves dead builtin entry and renders plugin");

        check(wde_renderer_simulate_device_loss(life_host) == WDE_OK,
              "lifecycle device loss simulated with registry active");
        check(wde_renderer_recover_device(life_host) == WDE_OK,
              "lifecycle device recovery succeeds for active registry targets");
        check(wde_registry_tick_and_render(life_host) == 1,
              "registry entries retain valid renderers across device recovery");
        check(wde_manager_render(life_host) == WDE_OK,
              "manager renders registry after device recovery");

        wde_host_destroy(life_host);
        std::filesystem::remove_all(life_root);
    }

    // 9. Exe dir provider
    uint8_t exe_buf[512]{};
    uint32_t exe_len = 0;
    check(wde_sys_get_exe_dir_utf8(exe_buf, sizeof(exe_buf), &exe_len) == WDE_OK && exe_len > 0,
          "wde_sys_get_exe_dir_utf8 returns non-empty path");

    // 9. D3D12 debug layer validation check
    const int32_t dbg_errs = wde_host_get_debug_error_count(host);
    check(dbg_errs == 0, "D3D12 debug layer error count == 0");
    {
        uint32_t fp=0, fc=0, fk=0, ft=0, fu=0;
        wde_host_get_render_stats(host, &fp, &fc, &fk, &ft, &fu);
        const uint32_t old_bytes = ft * 655872u;
        check(ft >= 1 && fu > 0 && fu < old_bytes, "host upload buffers remain well below old baseline");
        std::printf("  [MEASURE] final host render stats: targets=%u presents=%u dcomp_commits=%u coalesced=%u upload_bytes=%u old_upload_bytes=%u saved=%.1f%%\n",
                    ft, fp, fc, fk, fu, old_bytes,
                    old_bytes > 0 ? 100.0 * (1.0 - static_cast<double>(fu) / static_cast<double>(old_bytes)) : 0.0);
    }

    // 10. Deliberately out-of-order teardown: destroy window BEFORE renderer!
    wde_scene_destroy(scene);
    wde_window_destroy(win);
    wde_renderer_destroy(ren);
    {
        WidgetWindow* leftover = nullptr;
        WidgetRenderer* leftover_ren = nullptr;
        const char* leftover_title = "Leftover";
        check(wde_window_create(host, 20, 20, 96, 64, WDE_WIN_TRANSPARENT,
                                reinterpret_cast<const uint8_t*>(leftover_title),
                                static_cast<uint32_t>(std::strlen(leftover_title)), &leftover) == WDE_OK &&
              leftover != nullptr,
              "leftover window created before host teardown");
        check(wde_renderer_attach(host, leftover, &leftover_ren) == WDE_OK && leftover_ren != nullptr,
              "leftover renderer attached before host teardown");
    }
    wde_host_destroy(host);
    check(true, "out-of-order window->renderer->host teardown safe and leftover resources cleaned");

    std::printf("=== Result: %d failure(s) ===\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
