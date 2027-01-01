#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "sys_metrics.h"

#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace wde {
namespace {

uint64_t filetime_to_u64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

std::wstring utf8_to_wide(const uint8_t* s, uint32_t len) {
    if (s == nullptr || len == 0u) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(s), static_cast<int>(len), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(s), static_cast<int>(len), out.data(), needed);
    return out;
}

std::string wide_to_utf8(const std::wstring& s) {
    if (s.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

bool copy_str_out(const std::string& src, uint8_t* buf, uint32_t cap, uint32_t& out_len) {
    out_len = static_cast<uint32_t>(src.size());
    if (buf == nullptr || cap == 0u) return true;
    const uint32_t n = std::min(out_len, cap - 1u);
    if (n > 0u) std::memcpy(buf, src.data(), n);
    buf[n] = 0;
    return true;
}

uint64_t g_prev_idle = 0;
uint64_t g_prev_kernel = 0;
uint64_t g_prev_user = 0;
bool g_cpu_primed = false;
int32_t g_last_cpu_pct = 0;

}  // namespace

void sys_get_local_time(
    int32_t& year,
    int32_t& month,
    int32_t& day,
    int32_t& hour,
    int32_t& minute,
    int32_t& second,
    int32_t& ms) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    year   = st.wYear;
    month  = st.wMonth;
    day    = st.wDay;
    hour   = st.wHour;
    minute = st.wMinute;
    second = st.wSecond;
    ms     = st.wMilliseconds;
}

void sys_get_metrics(
    int32_t& cpu_pct,
    int32_t& ram_pct,
    int32_t& ram_used_mb,
    int32_t& ram_total_mb) {
    FILETIME ft_idle{}, ft_kernel{}, ft_user{};
    if (GetSystemTimes(&ft_idle, &ft_kernel, &ft_user)) {
        const uint64_t idle   = filetime_to_u64(ft_idle);
        const uint64_t kernel = filetime_to_u64(ft_kernel);
        const uint64_t user   = filetime_to_u64(ft_user);
        if (g_cpu_primed) {
            const uint64_t d_idle   = idle - g_prev_idle;
            const uint64_t d_kernel = kernel - g_prev_kernel;
            const uint64_t d_user   = user - g_prev_user;
            const uint64_t total    = d_kernel + d_user;
            if (total > 0u) {
                const uint64_t busy = (total > d_idle) ? (total - d_idle) : 0u;
                g_last_cpu_pct = static_cast<int32_t>(std::min<uint64_t>(100u, (busy * 100u) / total));
            }
        }
        g_prev_idle   = idle;
        g_prev_kernel = kernel;
        g_prev_user   = user;
        g_cpu_primed  = true;
    }
    cpu_pct = g_last_cpu_pct;

    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        const uint64_t total_mb = mem.ullTotalPhys / (1024ull * 1024ull);
        const uint64_t avail_mb = mem.ullAvailPhys / (1024ull * 1024ull);
        ram_total_mb = static_cast<int32_t>(total_mb);
        ram_used_mb  = static_cast<int32_t>((total_mb > avail_mb) ? (total_mb - avail_mb) : 0ull);
        ram_pct      = static_cast<int32_t>(mem.dwMemoryLoad);
    } else {
        ram_pct = 0;
        ram_used_mb = 0;
        ram_total_mb = 0;
    }
}

uint64_t sys_monotonic_ms() {
    return GetTickCount64();
}

void sys_sleep_ms(uint32_t ms) {
    Sleep(ms);
}

int32_t sys_get_arg_count() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv != nullptr) LocalFree(argv);
    return argc;
}

bool sys_get_arg_utf8(int32_t index, uint8_t* buf, uint32_t cap, uint32_t& out_len) {
    out_len = 0;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr || index < 0 || index >= argc) {
        if (argv != nullptr) LocalFree(argv);
        return false;
    }
    const std::string s = wide_to_utf8(argv[index]);
    LocalFree(argv);
    return copy_str_out(s, buf, cap, out_len);
}

bool sys_get_exe_dir_utf8(uint8_t* buf, uint32_t cap, uint32_t& out_len) {
    wchar_t path[MAX_PATH * 2]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(sizeof(path) / sizeof(path[0])));
    if (n == 0 || n >= sizeof(path) / sizeof(path[0])) {
        out_len = 0;
        return false;
    }
    std::wstring wp(path, n);
    const size_t slash = wp.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        wp.resize(slash);
    }
    return copy_str_out(wide_to_utf8(wp), buf, cap, out_len);
}

bool sys_write_file_utf8(const uint8_t* path_utf8, uint32_t path_len, const uint8_t* data, uint32_t data_len) {
    const std::wstring wpath = utf8_to_wide(path_utf8, path_len);
    if (wpath.empty()) return false;
    const size_t slash = wpath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        const std::wstring dir = wpath.substr(0, slash);
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
    // Atomic write: unique sibling temp then MoveFileExW(MOVEFILE_REPLACE_EXISTING) so crashes never corrupt state.
    static std::atomic<uint64_t> s_tmp_seq{ 0 };
    const std::wstring tmp_path = wpath + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetCurrentThreadId()) + L"." + std::to_wstring(s_tmp_seq.fetch_add(1, std::memory_order_relaxed));
    HANDLE h = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = (data_len == 0u) || WriteFile(h, data, data_len, &written, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || written != data_len) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    if (MoveFileExW(tmp_path.c_str(), wpath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != TRUE) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    return true;
}

namespace {
std::mutex g_net_mutex;
uint64_t g_net_prev_rx = 0;
uint64_t g_net_prev_tx = 0;
uint64_t g_net_prev_ms = 0;
bool g_net_primed = false;
int32_t g_last_down_kbps = 0;
int32_t g_last_up_kbps = 0;
HANDLE g_single_instance_mutex = nullptr;
constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"HiraethWidgetEngine";
}  // namespace

void sys_get_battery(int32_t& percent, int32_t& charging, int32_t& has_battery) {
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps) || sps.BatteryFlag == 128 || sps.BatteryLifePercent == 255) {
        percent = 100;
        charging = 1;
        has_battery = 0;
        return;
    }
    has_battery = 1;
    percent = static_cast<int32_t>(std::min<BYTE>(100, sps.BatteryLifePercent));
    charging = (sps.ACLineStatus == 1 || (sps.BatteryFlag & 8) != 0) ? 1 : 0;
}

void sys_get_network_kbps(int32_t& down_kbps, int32_t& up_kbps) {
    std::lock_guard<std::mutex> lock(g_net_mutex);
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) == NO_ERROR && table != nullptr) {
        uint64_t rx = 0, tx = 0;
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const auto& row = table->Table[i];
            if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            if (row.OperStatus != IfOperStatusUp) continue;
            rx += row.InOctets;
            tx += row.OutOctets;
        }
        FreeMibTable(table);
        const uint64_t now = GetTickCount64();
        if (g_net_primed && now > g_net_prev_ms) {
            const double dt_s = static_cast<double>(now - g_net_prev_ms) / 1000.0;
            if (dt_s > 0.05) {
                const uint64_t drx = (rx >= g_net_prev_rx) ? (rx - g_net_prev_rx) : 0;
                const uint64_t dtx = (tx >= g_net_prev_tx) ? (tx - g_net_prev_tx) : 0;
                const double max_kbps = static_cast<double>(std::numeric_limits<int32_t>::max());
                const double down = (static_cast<double>(drx) / 1024.0) / dt_s;
                const double up = (static_cast<double>(dtx) / 1024.0) / dt_s;
                g_last_down_kbps = static_cast<int32_t>(std::clamp(std::isfinite(down) ? down : 0.0, 0.0, max_kbps));
                g_last_up_kbps = static_cast<int32_t>(std::clamp(std::isfinite(up) ? up : 0.0, 0.0, max_kbps));
            }
        }
        g_net_prev_rx = rx;
        g_net_prev_tx = tx;
        g_net_prev_ms = now;
        g_net_primed = true;
    }
    down_kbps = g_last_down_kbps;
    up_kbps = g_last_up_kbps;
}

bool sys_is_dark_mode() {
    DWORD val = 0;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return (val == 0);
    }
    return true;
}

bool sys_open_shell_utf8(const uint8_t* target_utf8, uint32_t len) {
    std::wstring wt = utf8_to_wide(target_utf8, len);
    if (wt.empty()) return false;
    HINSTANCE r = ShellExecuteW(nullptr, L"open", wt.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(r) > 32;
}

bool sys_get_autostart() {
    wchar_t buf[MAX_PATH * 4]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunRegPath, kRunValueName, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t exe[MAX_PATH * 2]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(sizeof(exe) / sizeof(exe[0])));
    if (n == 0 || n >= sizeof(exe) / sizeof(exe[0])) return false;
    const std::wstring exe_path(exe, n);
    const std::wstring quoted = L"\"" + exe_path + L"\"";
    return _wcsicmp(buf, quoted.c_str()) == 0 || _wcsicmp(buf, exe_path.c_str()) == 0;
}

bool sys_set_autostart(bool enabled) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    LONG rc = ERROR_SUCCESS;
    if (enabled) {
        wchar_t exe[MAX_PATH * 2]{};
        const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(sizeof(exe) / sizeof(exe[0])));
        if (n == 0) { RegCloseKey(key); return false; }
        const std::wstring cmd = L"\"" + std::wstring(exe, n) + L"\"";
        rc = RegSetValueExW(key, kRunValueName, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(key, kRunValueName);
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool sys_acquire_single_instance() {
    if (g_single_instance_mutex != nullptr) return true;
    HANDLE h = CreateMutexW(nullptr, TRUE, L"Local\\HiraethWidgetEngine_SingleInstance");
    if (h == nullptr) return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return false;
    }
    g_single_instance_mutex = h;
    return true;
}

bool sys_read_file_utf8(const uint8_t* path_utf8, uint32_t path_len, uint8_t* buf, uint32_t cap, uint32_t& out_len) {
    out_len = 0;
    const std::wstring wpath = utf8_to_wide(path_utf8, path_len);
    if (wpath.empty()) return false;
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    const uint32_t len = static_cast<uint32_t>(sz.QuadPart);
    out_len = len;
    if (buf == nullptr || cap == 0u) {
        CloseHandle(h);
        return true;
    }
    const uint32_t to_read = std::min(len, cap - 1u);
    DWORD got = 0;
    const BOOL ok = (to_read == 0u) || ReadFile(h, buf, to_read, &got, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    buf[got] = 0;
    out_len = got;
    return true;
}

bool sys_read_file_all_utf8(const std::string& path_utf8, std::string& out_text, size_t max_bytes) {
    out_text.clear();
    const std::wstring wpath = utf8_to_wide(reinterpret_cast<const uint8_t*>(path_utf8.data()),
                                            static_cast<uint32_t>(path_utf8.size()));
    if (wpath.empty()) return false;
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || static_cast<uint64_t>(sz.QuadPart) > max_bytes) {
        CloseHandle(h);
        return false;
    }
    const size_t initial_cap = static_cast<size_t>(sz.QuadPart);
    out_text.reserve(initial_cap);
    uint8_t chunk[16384];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(h, chunk, static_cast<DWORD>(sizeof(chunk)), &got, nullptr)) {
            CloseHandle(h);
            out_text.clear();
            return false;
        }
        if (got == 0) break;
        if (out_text.size() + got > max_bytes) {
            CloseHandle(h);
            out_text.clear();
            return false;
        }
        out_text.append(reinterpret_cast<const char*>(chunk), got);
    }
    CloseHandle(h);
    return true;
}

bool sys_file_exists_utf8(const std::string& path_utf8) {
    const std::wstring wpath = utf8_to_wide(reinterpret_cast<const uint8_t*>(path_utf8.data()), static_cast<uint32_t>(path_utf8.size()));
    if (wpath.empty()) return false;
    const DWORD attrs = GetFileAttributesW(wpath.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool sys_get_state_path_utf8(uint8_t* buf, uint32_t cap, uint32_t& out_len) {
    wchar_t local_app[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app, MAX_PATH);
    std::wstring path;
    if (n > 0 && n < MAX_PATH) {
        path = std::wstring(local_app, n) + L"\\Hiraeth\\widgets_state.cfg";
    } else {
        path = L"hiraeth_state.cfg";
    }
    return copy_str_out(wide_to_utf8(path), buf, cap, out_len);
}

}  // namespace wde
