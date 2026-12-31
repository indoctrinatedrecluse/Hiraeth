#include "renderer_api.h"
#include "behavior_script.h"
#include "manifest_contract.h"
#include "../ui/manager_panel.h"
#include "../ui/widget_docs.h"

#include <chrono>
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
    std::printf("=== Hiraeth C++ Hardening & ABI v7 Test Suite ===\n");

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
          "wde_host_query_caps reports all ABI v7 features");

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

    // 6b. Behavior scripting contract: [script], element ids, [[zone]] and sandbox.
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
