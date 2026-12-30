#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <stdint.h>
#include <deque>
#include <string>
#include <vector>

namespace wde {

struct PendingEvent {
    uint32_t kind = 0;
    uint64_t window_id = 0;
    int32_t a = 0;
    int32_t b = 0;
    int32_t c = 0;
    int32_t d = 0;
};

struct HitZone {
    int32_t zone_id = 0;
    int32_t lx = 0;
    int32_t ly = 0;
    int32_t lw = 0;
    int32_t lh = 0;
    int32_t kind = 0;  // 0 = button, 1 = drag
};

struct CustomMenuItem {
    int32_t item_id = 0;
    std::string label_utf8;
    bool checked = false;
};

struct NativeWindow {
    HWND hwnd = nullptr;
    uint64_t id = 0;
    int32_t x = 0;
    int32_t y = 0;
    int32_t logical_width = 0;
    int32_t logical_height = 0;
    int32_t width = 0;   // physical pixels
    int32_t height = 0;  // physical pixels
    uint32_t dpi_percent = 100;
    uint32_t flags = 0;
    std::string title_utf8;

    // Cross-process per-pixel click-through hit mask (1 byte/cell: non-zero = interactive).
    std::vector<uint8_t> hit_mask;
    uint32_t hit_mask_w = 0;
    uint32_t hit_mask_h = 0;

    // Interactive logical hit zones (buttons & drag handles).
    std::vector<HitZone> hit_zones;
    int32_t pressed_zone_id = -1;

    // Per-widget custom right-click menu items.
    std::vector<CustomMenuItem> custom_menu_items;

    // Optional sibling list pointer for magnetic snapping during WM_MOVING.
    std::vector<NativeWindow*>* snap_siblings = nullptr;
    bool* snap_enabled_ptr = nullptr;

    bool ex_transparent_applied = false;
    bool moving = false;
    bool initialized = false;
    float opacity = 1.0f;
    int32_t backdrop_mode = 0;

    // Reference back to event queue owner.
    std::deque<PendingEvent>* event_queue = nullptr;
};

void ensure_dpi_awareness();
bool register_widget_window_class();
HWND create_widget_hwnd(NativeWindow* state, const std::string& title_utf8);
void apply_window_mode(NativeWindow* state, uint32_t flags);
void apply_window_bounds(NativeWindow* state, int32_t x, int32_t y, int32_t logical_w, int32_t logical_h);
void apply_window_backdrop(NativeWindow* state, int32_t mode);
void update_click_through_state(NativeWindow* state);
std::string get_window_monitor_id(HWND hwnd);
uint32_t get_monitor_dpi_percent_at(int32_t x, int32_t y);
uint32_t get_window_dpi_percent(HWND hwnd);
bool ensure_window_on_screen(NativeWindow* state);
void register_reset_hotkey();
void unregister_reset_hotkey();
void pump_win32_messages(std::deque<PendingEvent>* global_queue);
void destroy_widget_hwnd(NativeWindow* state);

}  // namespace wde
