#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <deque>
#include <string>

#include "window_manager.h"

namespace wde {

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon() { shutdown(); }

    bool init(const std::string& tooltip_utf8, std::deque<PendingEvent>* event_queue);
    void shutdown();
    bool is_active() const { return active_; }

private:
    static LRESULT CALLBACK tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void show_menu();

    HWND hwnd_ = nullptr;
    std::deque<PendingEvent>* queue_ = nullptr;
    bool active_ = false;
    ULONGLONG last_click_tick_ = 0;
};

}  // namespace wde
