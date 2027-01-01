#include "window_manager.h"
#include "../abi/renderer_api.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

namespace wde {
namespace {

constexpr wchar_t kWindowClassName[] = L"HiraethWidgetWindowClass";
constexpr int kResetClickThroughHotkeyId = 0x4849;  // 'HI'
constexpr int kToggleManagerHotkeyId     = 0x484D;  // 'HM'
bool g_class_registered = false;
bool g_dpi_initialized = false;
bool g_hotkey_registered = false;
bool g_manager_hotkey_registered = false;

constexpr UINT kMenuToggleClickThrough = 1001;
constexpr UINT kMenuZOrderDesktop      = 1002;
constexpr UINT kMenuZOrderNormal       = 1003;
constexpr UINT kMenuZOrderTopMost      = 1004;
constexpr UINT kMenuReloadPlugins      = 1005;
constexpr UINT kMenuResetClickThrough  = 1006;
constexpr UINT kMenuQuit               = 1007;
constexpr UINT kMenuCustomBase         = 5000;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(const std::wstring& s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

int32_t scale_px(int32_t logical, uint32_t dpi_percent) {
    return std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(logical) * dpi_percent / 100.0)));
}

void push_event(NativeWindow* state, uint32_t kind, int32_t a = 0, int32_t b = 0, int32_t c = 0, int32_t d = 0) {
    if (state == nullptr || state->event_queue == nullptr) return;
    PendingEvent ev{};
    ev.kind = kind;
    ev.window_id = state->id;
    ev.a = a;
    ev.b = b;
    ev.c = c;
    ev.d = d;
    state->event_queue->push_back(ev);
}

const HitZone* find_hit_zone(const NativeWindow* state, int32_t client_x, int32_t client_y) {
    if (state == nullptr || state->hit_zones.empty()) return nullptr;
    const double scale = (state->dpi_percent > 0u) ? (static_cast<double>(state->dpi_percent) / 100.0) : 1.0;
    const int32_t lx = static_cast<int32_t>(client_x / scale);
    const int32_t ly = static_cast<int32_t>(client_y / scale);
    // Reverse order so top-most / later-registered zones win overlap.
    for (auto it = state->hit_zones.rbegin(); it != state->hit_zones.rend(); ++it) {
        if (lx >= it->lx && ly >= it->ly && lx < (it->lx + it->lw) && ly < (it->ly + it->lh)) {
            return &(*it);
        }
    }
    return nullptr;
}

bool hit_mask_allows_input(const NativeWindow* state, int32_t client_x, int32_t client_y) {
    if (state == nullptr) return true;
    if ((state->flags & WDE_WIN_CLICK_THROUGH) != 0u) return false;
    if (state->hit_mask.empty() || state->hit_mask_w == 0u || state->hit_mask_h == 0u) return true;
    if (state->width <= 0 || state->height <= 0) return false;
    if (client_x < 0 || client_y < 0 || client_x >= state->width || client_y >= state->height) return false;
    const uint32_t mx = std::min<uint32_t>(
        state->hit_mask_w - 1u,
        static_cast<uint32_t>((static_cast<int64_t>(client_x) * state->hit_mask_w) / state->width));
    const uint32_t my = std::min<uint32_t>(
        state->hit_mask_h - 1u,
        static_cast<uint32_t>((static_cast<int64_t>(client_y) * state->hit_mask_h) / state->height));
    return state->hit_mask[static_cast<size_t>(my) * state->hit_mask_w + mx] != 0u;
}

void show_context_menu(HWND hwnd, NativeWindow* state, POINT screen_pt) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    const bool ct = (state->flags & WDE_WIN_CLICK_THROUGH) != 0u;
    const bool top = (state->flags & WDE_WIN_ALWAYS_ON_TOP) != 0u;
    const bool desk = (state->flags & WDE_WIN_DESKTOP_ZORDER) != 0u && !top;

    if (!state->custom_menu_items.empty()) {
        const size_t max_custom_items = 64;
        for (size_t i = 0; i < state->custom_menu_items.size() && i < max_custom_items; ++i) {
            const auto& ci = state->custom_menu_items[i];
            std::wstring wlbl = utf8_to_wide(ci.label_utf8);
            AppendMenuW(menu, MF_STRING | (ci.checked ? MF_CHECKED : 0),
                        kMenuCustomBase + static_cast<UINT>(i), wlbl.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING | (ct ? MF_CHECKED : 0), kMenuToggleClickThrough, L"Click-Through");
    AppendMenuW(menu, MF_STRING, kMenuResetClickThrough, L"Reset All Click-Through (Ctrl+Alt+Shift+R)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (desk ? MF_CHECKED : 0), kMenuZOrderDesktop, L"Z-Order: Desktop");
    AppendMenuW(menu, MF_STRING | ((!top && !desk) ? MF_CHECKED : 0), kMenuZOrderNormal, L"Z-Order: Normal");
    AppendMenuW(menu, MF_STRING | (top ? MF_CHECKED : 0), kMenuZOrderTopMost, L"Z-Order: Always on Top");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuReloadPlugins, L"Reload Plugins");
    AppendMenuW(menu, MF_STRING, kMenuQuit, L"Quit Hiraeth");

    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, screen_pt.x, screen_pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    if (cmd >= kMenuCustomBase && cmd < kMenuCustomBase + static_cast<UINT>(state->custom_menu_items.size())) {
        const auto& ci = state->custom_menu_items[cmd - kMenuCustomBase];
        push_event(state, WDE_EVENT_MENU_CMD, ci.item_id);
        return;
    }

    switch (cmd) {
        case kMenuToggleClickThrough:
            apply_window_mode(state, state->flags ^ WDE_WIN_CLICK_THROUGH);
            break;
        case kMenuResetClickThrough:
            push_event(state, WDE_EVENT_RESET_CLICK_THROUGH);
            break;
        case kMenuZOrderDesktop:
            apply_window_mode(state, (state->flags & ~WDE_WIN_ALWAYS_ON_TOP) | WDE_WIN_DESKTOP_ZORDER);
            break;
        case kMenuZOrderNormal:
            apply_window_mode(state, state->flags & ~(WDE_WIN_ALWAYS_ON_TOP | WDE_WIN_DESKTOP_ZORDER));
            break;
        case kMenuZOrderTopMost:
            apply_window_mode(state, (state->flags & ~WDE_WIN_DESKTOP_ZORDER) | WDE_WIN_ALWAYS_ON_TOP);
            break;
        case kMenuReloadPlugins:
            push_event(state, WDE_EVENT_RELOAD_PLUGINS);
            break;
        case kMenuQuit:
            push_event(state, WDE_EVENT_CLOSE);
            break;
        default:
            break;
    }
}

LRESULT CALLBACK widget_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    NativeWindow* state = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = reinterpret_cast<NativeWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        if (state != nullptr) {
            state->hwnd = hwnd;
        }
    } else {
        state = reinterpret_cast<NativeWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (state == nullptr) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
        case WM_CLOSE:
            push_event(state, WDE_EVENT_CLOSE);
            return 0;

        case WM_SIZE: {
            const int32_t w = LOWORD(lParam);
            const int32_t h = HIWORD(lParam);
            if (state->initialized && w > 0 && h > 0 && wParam != SIZE_MINIMIZED) {
                state->width = w;
                state->height = h;
                state->dpi_percent = get_window_dpi_percent(hwnd);
                const double scale = (state->dpi_percent > 0u) ? (static_cast<double>(state->dpi_percent) / 100.0) : 1.0;
                if (state->moving) {
                    state->logical_width = std::max<int32_t>(120, static_cast<int32_t>(std::lround(w / scale)));
                    state->logical_height = std::max<int32_t>(64, static_cast<int32_t>(std::lround(h / scale)));
                }
                push_event(state, WDE_EVENT_RESIZE, w, h, static_cast<int32_t>(state->dpi_percent));
            }
            return 0;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            if (mmi) {
                mmi->ptMinTrackSize.x = scale_px(120, state->dpi_percent);
                mmi->ptMinTrackSize.y = scale_px(64, state->dpi_percent);
            }
            return 0;
        }

        case WM_MOVING: {
            // Magnetic snapping to monitor work area edges & sibling widget bounds.
            if (state->snap_enabled_ptr && *state->snap_enabled_ptr && lParam != 0) {
                auto* r = reinterpret_cast<RECT*>(lParam);
                const int32_t rw = r->right - r->left;
                const int32_t rh = r->bottom - r->top;
                const int32_t snap = scale_px(10, state->dpi_percent);

                HMONITOR mon = MonitorFromRect(r, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                bool snapped_x = false;
                bool snapped_y = false;

                auto try_snap_x = [&](LONG target_x, LONG cur_edge) {
                    if (!snapped_x && std::abs(cur_edge - target_x) <= snap) {
                        const LONG dx = target_x - cur_edge;
                        r->left += dx; r->right += dx;
                        snapped_x = true;
                    }
                };
                auto try_snap_y = [&](LONG target_y, LONG cur_edge) {
                    if (!snapped_y && std::abs(cur_edge - target_y) <= snap) {
                        const LONG dy = target_y - cur_edge;
                        r->top += dy; r->bottom += dy;
                        snapped_y = true;
                    }
                };

                if (GetMonitorInfoW(mon, &mi)) {
                    try_snap_x(mi.rcWork.left, r->left);
                    try_snap_x(mi.rcWork.right, r->right);
                    try_snap_y(mi.rcWork.top, r->top);
                    try_snap_y(mi.rcWork.bottom, r->bottom);
                }
                if (state->snap_siblings != nullptr) {
                    for (const auto* sib : *state->snap_siblings) {
                        if (!sib || sib == state || !sib->hwnd || !IsWindowVisible(sib->hwnd)) continue;
                        RECT sr{};
                        if (!GetWindowRect(sib->hwnd, &sr)) continue;
                        // Snap horizontally (gap = 8px scaled or flush).
                        try_snap_x(sr.left, r->left);
                        try_snap_x(sr.right, r->right);
                        try_snap_x(sr.right + scale_px(8, state->dpi_percent), r->left);
                        try_snap_x(sr.left - scale_px(8, state->dpi_percent), r->right);
                        try_snap_y(sr.top, r->top);
                        try_snap_y(sr.bottom, r->bottom);
                        try_snap_y(sr.bottom + scale_px(8, state->dpi_percent), r->top);
                        try_snap_y(sr.top - scale_px(8, state->dpi_percent), r->bottom);
                    }
                }
                r->right = r->left + rw;
                r->bottom = r->top + rh;
                return TRUE;
            }
            return 0;
        }

        case WM_ENTERSIZEMOVE:
            state->moving = true;
            return 0;

        case WM_MOVE: {
            RECT r{};
            if (GetWindowRect(hwnd, &r)) {
                state->x = r.left;
                state->y = r.top;
            } else {
                state->x = static_cast<int32_t>(static_cast<short>(LOWORD(lParam)));
                state->y = static_cast<int32_t>(static_cast<short>(HIWORD(lParam)));
            }
            return 0;
        }

        case WM_EXITSIZEMOVE: {
            state->moving = false;
            RECT r{};
            if (GetWindowRect(hwnd, &r)) {
                state->x = r.left;
                state->y = r.top;
            }
            push_event(state, WDE_EVENT_MOVED, state->x, state->y);
            return 0;
        }

        case WM_DPICHANGED: {
            const uint32_t dpi_x = LOWORD(wParam);
            state->dpi_percent = (dpi_x > 0u) ? static_cast<uint32_t>((dpi_x * 100u + 48u) / 96u) : 100u;
            const int32_t phys_w = scale_px(state->logical_width, state->dpi_percent);
            const int32_t phys_h = scale_px(state->logical_height, state->dpi_percent);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            const int32_t nx = suggested ? suggested->left : state->x;
            const int32_t ny = suggested ? suggested->top : state->y;
            state->x = nx;
            state->y = ny;
            state->width = phys_w;
            state->height = phys_h;
            SetWindowPos(hwnd, nullptr, nx, ny, phys_w, phys_h, SWP_NOZORDER | SWP_NOACTIVATE);
            push_event(state, WDE_EVENT_DPI_CHANGED, static_cast<int32_t>(state->dpi_percent), phys_w, phys_h);
            return 0;
        }

        case WM_WINDOWPOSCHANGING: {
            if ((state->flags & WDE_WIN_DESKTOP_ZORDER) != 0u && (state->flags & WDE_WIN_ALWAYS_ON_TOP) == 0u) {
                auto* wp = reinterpret_cast<WINDOWPOS*>(lParam);
                if (wp != nullptr && (wp->flags & SWP_NOZORDER) == 0u) {
                    wp->hwndInsertAfter = HWND_BOTTOM;
                }
            }
            return 0;
        }

        case WM_DISPLAYCHANGE:
            push_event(state, WDE_EVENT_DISPLAY_CHG, LOWORD(lParam), HIWORD(lParam));
            return 0;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMSUSPEND) {
                push_event(state, WDE_EVENT_POWER_CHG, 0);
            } else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                push_event(state, WDE_EVENT_POWER_CHG, 1);
            }
            return TRUE;

        case WM_NCHITTEST: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            if (!hit_mask_allows_input(state, pt.x, pt.y)) {
                return HTNOWHERE;
            }
            if (const HitZone* hz = find_hit_zone(state, pt.x, pt.y)) {
                return (hz->kind == WDE_ZONE_DRAG) ? HTCAPTION : HTCLIENT;
            }
            if ((state->flags & WDE_WIN_RESIZABLE) != 0u) {
                const int32_t grip = scale_px(10, state->dpi_percent);
                const bool on_r = pt.x >= (state->width - grip);
                const bool on_b = pt.y >= (state->height - grip);
                if (on_r && on_b) return HTBOTTOMRIGHT;
                if (on_r) return HTRIGHT;
                if (on_b) return HTBOTTOM;
            }
            return ((state->flags & WDE_WIN_DRAGGABLE) != 0u) ? HTCAPTION : HTCLIENT;
        }

        case WM_NCRBUTTONUP: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            show_context_menu(hwnd, state, pt);
            return 0;
        }

        case WM_RBUTTONUP: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ClientToScreen(hwnd, &pt);
            show_context_menu(hwnd, state, pt);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            const int32_t cx = GET_X_LPARAM(lParam);
            const int32_t cy = GET_Y_LPARAM(lParam);
            if (hit_mask_allows_input(state, cx, cy)) {
                push_event(state, WDE_EVENT_POINTER_DOWN, cx, cy, 0);
                if (const HitZone* hz = find_hit_zone(state, cx, cy)) {
                    if (hz->kind == WDE_ZONE_BUTTON) {
                        state->pressed_zone_id = hz->zone_id;
                        SetFocus(hwnd);
                        SetCapture(hwnd);
                        return 0;
                    }
                }
                if ((state->flags & WDE_WIN_DRAGGABLE) != 0u) {
                    ReleaseCapture();
                    SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const int32_t cx = GET_X_LPARAM(lParam);
            const int32_t cy = GET_Y_LPARAM(lParam);
            if (state->pressed_zone_id >= 0) {
                const int32_t pressed = state->pressed_zone_id;
                state->pressed_zone_id = -1;
                ReleaseCapture();
                const HitZone* hz = find_hit_zone(state, cx, cy);
                if (hz != nullptr && hz->kind == WDE_ZONE_BUTTON && hz->zone_id == pressed) {
                    push_event(state, WDE_EVENT_ZONE_CLICK, pressed, cx, cy);
                }
            }
            push_event(state, WDE_EVENT_POINTER_UP, cx, cy, 0);
            return 0;
        }

        case WM_CHAR: {
            if (wParam > 0 && wParam < 0x110000u) {
                push_event(state, WDE_EVENT_TEXT_INPUT, static_cast<int32_t>(wParam));
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            push_event(state, WDE_EVENT_WHEEL, GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

}  // namespace

void ensure_dpi_awareness() {
    if (g_dpi_initialized) return;
    g_dpi_initialized = true;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

bool register_widget_window_class() {
    if (g_class_registered) return true;
    ensure_dpi_awareness();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = widget_wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    g_class_registered = true;
    return true;
}

uint32_t get_monitor_dpi_percent_at(int32_t x, int32_t y) {
    HMONITOR mon = MonitorFromPoint(POINT{ x, y }, MONITOR_DEFAULTTONEAREST);
    UINT dpi_x = 96;
    UINT dpi_y = 96;
    if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) && dpi_x > 0u) {
        return static_cast<uint32_t>((dpi_x * 100u + 48u) / 96u);
    }
    const UINT sys_dpi = GetDpiForSystem();
    return (sys_dpi > 0u) ? static_cast<uint32_t>((sys_dpi * 100u + 48u) / 96u) : 100u;
}

HWND create_widget_hwnd(NativeWindow* state, const std::string& title_utf8) {
    if (!register_widget_window_class()) return nullptr;
    const std::wstring wtitle = utf8_to_wide(title_utf8);

    if (state->logical_width <= 0) state->logical_width = state->width;
    if (state->logical_height <= 0) state->logical_height = state->height;

    // Query exact target monitor DPI *before* CreateWindowExW so secondary monitors
    // with mixed DPI scale accurately on the very first frame with zero nested resize.
    const uint32_t target_dpi = get_monitor_dpi_percent_at(state->x, state->y);
    const int32_t phys_w = scale_px(state->logical_width, target_dpi);
    const int32_t phys_h = scale_px(state->logical_height, target_dpi);
    state->width = phys_w;
    state->height = phys_h;
    state->dpi_percent = target_dpi;
    state->initialized = false;

    DWORD ex_style = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW;
    if ((state->flags & WDE_WIN_ALWAYS_ON_TOP) != 0u) {
        ex_style |= WS_EX_TOPMOST;
    }
    if ((state->flags & WDE_WIN_CLICK_THROUGH) != 0u) {
        ex_style |= WS_EX_TRANSPARENT;
        state->ex_transparent_applied = true;
    }

    DWORD style = WS_POPUP;
    if ((state->flags & WDE_WIN_HIDDEN) == 0u) {
        style |= WS_VISIBLE;
    }

    HWND hwnd = CreateWindowExW(
        ex_style,
        kWindowClassName,
        wtitle.c_str(),
        style,
        state->x,
        state->y,
        phys_w,
        phys_h,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        state);
    if (hwnd == nullptr) return nullptr;

    state->hwnd = hwnd;
    const uint32_t actual_dpi = get_window_dpi_percent(hwnd);
    if (actual_dpi != state->dpi_percent) {
        state->dpi_percent = actual_dpi;
        state->width = scale_px(state->logical_width, actual_dpi);
        state->height = scale_px(state->logical_height, actual_dpi);
        SetWindowPos(hwnd, nullptr, state->x, state->y, state->width, state->height, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    apply_window_mode(state, state->flags);
    state->initialized = true;
    return hwnd;
}

void apply_window_mode(NativeWindow* state, uint32_t flags) {
    if (state == nullptr || state->hwnd == nullptr) return;
    state->flags = flags;

    LONG_PTR ex = GetWindowLongPtrW(state->hwnd, GWL_EXSTYLE);
    if ((flags & WDE_WIN_ALWAYS_ON_TOP) != 0u) {
        ex |= WS_EX_TOPMOST;
    } else {
        ex &= ~(static_cast<LONG_PTR>(WS_EX_TOPMOST));
    }
    SetWindowLongPtrW(state->hwnd, GWL_EXSTYLE, ex);

    HWND insert_after = HWND_NOTOPMOST;
    if ((flags & WDE_WIN_ALWAYS_ON_TOP) != 0u) {
        insert_after = HWND_TOPMOST;
    } else if ((flags & WDE_WIN_DESKTOP_ZORDER) != 0u) {
        insert_after = HWND_BOTTOM;
    }
    SetWindowPos(state->hwnd, insert_after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    ShowWindow(state->hwnd, (flags & WDE_WIN_HIDDEN) != 0u ? SW_HIDE : SW_SHOWNOACTIVATE);
    update_click_through_state(state);
}

void apply_window_bounds(NativeWindow* state, int32_t x, int32_t y, int32_t logical_w, int32_t logical_h) {
    if (state == nullptr || state->hwnd == nullptr) return;
    state->x = x;
    state->y = y;
    state->logical_width = logical_w;
    state->logical_height = logical_h;
    state->width = scale_px(logical_w, state->dpi_percent);
    state->height = scale_px(logical_h, state->dpi_percent);
    SetWindowPos(state->hwnd, nullptr, x, y, state->width, state->height, SWP_NOZORDER | SWP_NOACTIVATE);
}

void apply_window_backdrop(NativeWindow* state, int32_t mode) {
    if (state == nullptr || state->hwnd == nullptr) return;
    state->backdrop_mode = mode;
    // Windows 11 22H2+ DWM system backdrop (1=None, 2=MainWindow/Mica, 3=TransientWindow/Acrylic).
    const int dwm_val = (mode == WDE_BACKDROP_ACRYLIC) ? 3 : ((mode == WDE_BACKDROP_MICA) ? 2 : 1);
    DwmSetWindowAttribute(state->hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &dwm_val, sizeof(dwm_val));
    const int corner_pref = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(state->hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner_pref, sizeof(corner_pref));
}

void update_click_through_state(NativeWindow* state) {
    if (state == nullptr || state->hwnd == nullptr || state->moving) return;

    bool should_pass_through = false;
    if ((state->flags & WDE_WIN_CLICK_THROUGH) != 0u) {
        should_pass_through = true;
    } else if (!state->hit_mask.empty() && state->hit_mask_w > 0u && state->hit_mask_h > 0u) {
        POINT pt{};
        if (GetCursorPos(&pt)) {
            ScreenToClient(state->hwnd, &pt);
            if (pt.x >= 0 && pt.y >= 0 && pt.x < state->width && pt.y < state->height) {
                should_pass_through = !hit_mask_allows_input(state, pt.x, pt.y);
            } else {
                // Cursor outside widget: restore interactive style so next hover/entry registers cleanly.
                should_pass_through = false;
            }
        }
    }

    if (should_pass_through == state->ex_transparent_applied) return;

    LONG_PTR ex = GetWindowLongPtrW(state->hwnd, GWL_EXSTYLE);
    if (should_pass_through) {
        ex |= WS_EX_TRANSPARENT;
    } else {
        ex &= ~(static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
    }
    SetWindowLongPtrW(state->hwnd, GWL_EXSTYLE, ex);
    state->ex_transparent_applied = should_pass_through;
}

std::string get_window_monitor_id(HWND hwnd) {
    if (hwnd == nullptr) return "PRIMARY";
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        return wide_to_utf8(mi.szDevice);
    }
    return "PRIMARY";
}

uint32_t get_window_dpi_percent(HWND hwnd) {
    if (hwnd == nullptr) return 100u;
    const UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0u) return 100u;
    return static_cast<uint32_t>((dpi * 100u + 48u) / 96u);
}

bool ensure_window_on_screen(NativeWindow* state) {
    if (state == nullptr || state->hwnd == nullptr) return false;
    RECT wr{ state->x, state->y, state->x + state->width, state->y + state->height };
    HMONITOR mon = MonitorFromRect(&wr, MONITOR_DEFAULTTONEAREST);
    if (mon == nullptr) return false;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;

    const RECT& wa = mi.rcWork;
    auto clamp_axis = [](int32_t pos, int32_t size, int32_t lo, int32_t hi) -> int32_t {
        if (size >= (hi - lo)) return lo;
        const int32_t margin = std::min<int32_t>(16, (hi - lo - size) / 2);
        const int32_t min_pos = lo + margin;
        const int32_t max_pos = hi - size - margin;
        return std::clamp(pos, min_pos, std::max(min_pos, max_pos));
    };

    const int32_t nx = clamp_axis(state->x, state->width, wa.left, wa.right);
    const int32_t ny = clamp_axis(state->y, state->height, wa.top, wa.bottom);
    if (nx == state->x && ny == state->y) return false;

    state->x = nx;
    state->y = ny;
    SetWindowPos(state->hwnd, nullptr, nx, ny, state->width, state->height, SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}

void register_reset_hotkey() {
    if (!g_hotkey_registered) {
        if (RegisterHotKey(nullptr, kResetClickThroughHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'R')) {
            g_hotkey_registered = true;
        }
    }
    if (!g_manager_hotkey_registered) {
        if (RegisterHotKey(nullptr, kToggleManagerHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'M')) {
            g_manager_hotkey_registered = true;
        }
    }
}

void unregister_reset_hotkey() {
    if (g_hotkey_registered) {
        UnregisterHotKey(nullptr, kResetClickThroughHotkeyId);
        g_hotkey_registered = false;
    }
    if (g_manager_hotkey_registered) {
        UnregisterHotKey(nullptr, kToggleManagerHotkeyId);
        g_manager_hotkey_registered = false;
    }
}

void pump_win32_messages(std::deque<PendingEvent>* global_queue) {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_HOTKEY && global_queue != nullptr) {
            if (msg.wParam == kResetClickThroughHotkeyId) {
                PendingEvent ev{};
                ev.kind = WDE_EVENT_RESET_CLICK_THROUGH;
                global_queue->push_back(ev);
                continue;
            }
            if (msg.wParam == kToggleManagerHotkeyId) {
                PendingEvent ev{};
                ev.kind = WDE_EVENT_TRAY_CLICK;
                global_queue->push_back(ev);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void destroy_widget_hwnd(NativeWindow* state) {
    if (state == nullptr || state->hwnd == nullptr) return;
    HWND hwnd = state->hwnd;
    state->initialized = false;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    state->hwnd = nullptr;
    DestroyWindow(hwnd);
}

}  // namespace wde
