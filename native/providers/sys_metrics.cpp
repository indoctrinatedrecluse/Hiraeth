#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "sys_metrics.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstring>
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
    // Ensure parent directory exists.
    const size_t slash = wpath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        const std::wstring dir = wpath.substr(0, slash);
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = (data_len == 0u) || WriteFile(h, data, data_len, &written, nullptr);
    CloseHandle(h);
    return ok && (written == data_len);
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
