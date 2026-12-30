#include "renderer_api.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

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

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::printf("=== Hiraeth C++ Hardening & ABI v4 Test Suite ===\n");

    // 1. ABI version & null safety
    check(wde_abi_version() == 7u, "wde_abi_version() == 7");
    check(wde_host_create(WDE_ADAPTER_LOW_POWER, nullptr) == WDE_ERR_INVALID_ARG, "wde_host_create(null) -> INVALID_ARG");
    check(wde_host_query_caps(nullptr) == 0u, "wde_host_query_caps(null) == 0");
    check(wde_window_create(nullptr, 0, 0, 100, 100, 0, nullptr, 0, nullptr) == WDE_ERR_INVALID_ARG, "wde_window_create(null) -> INVALID_ARG");
    wde_host_destroy(nullptr);
    wde_window_destroy(nullptr);
    wde_renderer_destroy(nullptr);
    wde_scene_destroy(nullptr);
    check(true, "idempotent null destroy calls");

    // 2. Host create + caps + log ring
    WidgetHost* host = nullptr;
    check(wde_host_create(WDE_ADAPTER_LOW_POWER, &host) == WDE_OK && host != nullptr, "wde_host_create(LOW_POWER)");

    const uint32_t caps = wde_host_query_caps(host);
    check((caps & WDE_CAP_D3D12) && (caps & WDE_CAP_DCOMP) && (caps & WDE_CAP_DWRITE_ATLAS) &&
          (caps & WDE_CAP_CLIP_RECT) && (caps & WDE_CAP_TEXTURES) && (caps & WDE_CAP_OPACITY) &&
          (caps & WDE_CAP_CIRCLE_RING) && (caps & WDE_CAP_PLUGIN_RUNTIME),
          "wde_host_query_caps reports all ABI v4 features");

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

    // No-op resize guard
    int32_t x=0, y=0, pw=0, ph=0;
    wde_window_get_bounds(win, &x, &y, &pw, &ph);
    const double dpi_s = static_cast<double>(wde_window_get_dpi_percent(win)) / 100.0;
    check(wde_renderer_resize(ren, static_cast<uint32_t>(pw), static_cast<uint32_t>(ph), dpi_s) == WDE_OK, "no-op resize fast path");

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

    // 7. Real plugin hot-reload test in temp directory
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hiraeth_hot_reload_test";
    const auto manifest = tmp_dir / "demo" / "widget.toml";
    std::filesystem::remove_all(tmp_dir);
    write_file(manifest,
        "[widget]\nid = \"demo\"\nname = \"Demo\"\nversion = \"0.1.0\"\n"
        "[capabilities]\nrequired = [\"clock\"]\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"{{time}}\"\n");
    const std::string dir_s = tmp_dir.string();
    check(wde_plugins_scan(host, reinterpret_cast<const uint8_t*>(dir_s.c_str()), static_cast<uint32_t>(dir_s.size())) == 1,
          "temp plugin scanned (count=1)");
    check(wde_plugin_check_hot_reload(host) == 0, "hot reload returns 0 when unchanged");

    // Advance file mtime and modify manifest.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    write_file(manifest,
        "[widget]\nid = \"demo\"\nname = \"Demo v2\"\nversion = \"0.2.0\"\n"
        "[capabilities]\nrequired = [\"clock\"]\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 4\ntext = \"{{time}}\"\n"
        "[[element]]\ntype = \"text\"\nx = 4\ny = 20\ntext = \"{{network.ip}}\"\n");
    auto now_ft = std::filesystem::last_write_time(manifest);
    std::filesystem::last_write_time(manifest, now_ft + std::chrono::seconds(2));

    check(wde_plugin_check_hot_reload(host) == 1, "hot reload detects modified widget.toml (count=1)");
    check(wde_plugin_render(host, 0, ren) == WDE_OK, "hot-reloaded plugin renders");
    check(wde_plugin_get_denied_count(host, 0) >= 1, "ungranted network.ip denied after hot reload");
    std::filesystem::remove_all(tmp_dir);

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
    std::filesystem::remove(state_file);

    check(wde_window_clear_hit_zones(win) == WDE_OK &&
          wde_window_add_hit_zone(win, 7, 10, 10, 40, 20, WDE_ZONE_BUTTON) == WDE_OK &&
          wde_window_add_hit_zone(win, 8, 0, 0, 300, 30, WDE_ZONE_DRAG) == WDE_OK,
          "interactive hit zones registered");

    check(wde_manager_create(host) == WDE_OK, "wde_manager_create");
    check(wde_manager_set_visible(host, 1) == WDE_OK && wde_manager_is_visible(host) == 1, "wde_manager_set_visible(1)");
    check(wde_manager_render(host) == WDE_OK, "wde_manager_render");
    check(wde_manager_handle_zone_click(host, 100) == WDE_OK && wde_manager_is_visible(host) == 0, "wde_manager close zone hides panel");
    wde_manager_destroy(host);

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

    // 9. Exe dir provider
    uint8_t exe_buf[512]{};
    uint32_t exe_len = 0;
    check(wde_sys_get_exe_dir_utf8(exe_buf, sizeof(exe_buf), &exe_len) == WDE_OK && exe_len > 0,
          "wde_sys_get_exe_dir_utf8 returns non-empty path");

    // 9. D3D12 debug layer validation check
    const int32_t dbg_errs = wde_host_get_debug_error_count(host);
    check(dbg_errs == 0, "D3D12 debug layer error count == 0");

    // 10. Deliberately out-of-order teardown: destroy window BEFORE renderer!
    wde_scene_destroy(scene);
    wde_window_destroy(win);
    wde_renderer_destroy(ren);
    wde_host_destroy(host);
    check(true, "out-of-order window->renderer->host teardown safe");

    std::printf("=== Result: %d failure(s) ===\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
