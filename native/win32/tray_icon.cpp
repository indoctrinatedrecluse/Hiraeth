#include "tray_icon.h"
#include "../abi/renderer_api.h"

#include <shellapi.h>

namespace wde {
namespace {

constexpr wchar_t kTrayClassName[] = L"HiraethTrayMsgWindow";
constexpr UINT kTrayMsgCallback = WM_APP + 42;
constexpr UINT kTrayIconId = 1;

constexpr UINT kTrayMenuOpenManager = 2001;
constexpr UINT kTrayMenuReload      = 2002;
constexpr UINT kTrayMenuResetCT     = 2003;
constexpr UINT kTrayMenuResetPos    = 2004;
constexpr UINT kTrayMenuQuit        = 2005;

bool g_tray_class_registered = false;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

}  // namespace

LRESULT CALLBACK TrayIcon::tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrayIcon* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<TrayIcon*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayIcon*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self != nullptr && msg == kTrayMsgCallback) {
        const UINT ev = LOWORD(lParam);
        if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
            // Shell delivers LButtonUp + LButtonDblClk for one double-click gesture.
            const ULONGLONG now = GetTickCount64();
            if (self->last_click_tick_ != 0 && (now - self->last_click_tick_) < 400) {
                self->last_click_tick_ = now;
                return 0;
            }
            self->last_click_tick_ = now;
            if (self->queue_ != nullptr) {
                PendingEvent pe{};
                pe.kind = WDE_EVENT_TRAY_CLICK;
                self->queue_->push_back(pe);
            }
            return 0;
        }
        if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
            self->show_menu();
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void TrayIcon::show_menu() {
    if (!hwnd_ || !queue_) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kTrayMenuOpenManager, L"Widget Manager (Ctrl+Alt+Shift+M)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayMenuReload, L"Reload Plugins");
    AppendMenuW(menu, MF_STRING, kTrayMenuResetCT, L"Reset All Click-Through (Ctrl+Alt+Shift+R)");
    AppendMenuW(menu, MF_STRING, kTrayMenuResetPos, L"Reset Widget Positions");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayMenuQuit, L"Quit Hiraeth");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    PendingEvent pe{};
    if (cmd == kTrayMenuOpenManager) pe.kind = WDE_EVENT_TRAY_CLICK;
    else if (cmd == kTrayMenuReload) pe.kind = WDE_EVENT_RELOAD_PLUGINS;
    else if (cmd == kTrayMenuResetCT) pe.kind = WDE_EVENT_RESET_CLICK_THROUGH;
    else if (cmd == kTrayMenuResetPos) pe.kind = WDE_EVENT_RESET_POSITIONS;
    else if (cmd == kTrayMenuQuit) pe.kind = WDE_EVENT_CLOSE;
    else return;
    queue_->push_back(pe);
}

bool TrayIcon::init(const std::string& tooltip_utf8, std::deque<PendingEvent>* event_queue) {
    if (active_) return true;
    queue_ = event_queue;

    if (!g_tray_class_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = tray_wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kTrayClassName;
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
        g_tray_class_registered = true;
    }

    hwnd_ = CreateWindowExW(
        0, kTrayClassName, L"HiraethTray", 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayMsgCallback;
    nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    std::wstring tip = utf8_to_wide(tooltip_utf8.empty() ? "Hiraeth Widget Engine" : tooltip_utf8);
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);

    active_ = (Shell_NotifyIconW(NIM_ADD, &nid) == TRUE);
    if (!active_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
        return false;
    }
    return true;
}

void TrayIcon::shutdown() {
    if (active_ && hwnd_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        active_ = false;
    }
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

}  // namespace wde
