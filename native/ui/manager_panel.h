#pragma once

#include <stdint.h>
#include <string>
#include <vector>

struct WidgetHost;
struct WidgetWindow;
struct WidgetRenderer;

namespace wde {

struct ManagedWidgetEntry {
    std::string id;
    std::string name;
    bool is_plugin = false;
    int32_t plugin_index = -1;
    bool enabled = true;
    int32_t default_x = 40;
    int32_t default_y = 40;
    WidgetWindow* window = nullptr;
    WidgetRenderer* renderer = nullptr;
};

// Zone ID layout for the dogfooded D3D12 Widget Manager Panel:
//   100          : Close button (hide panel)
//   201..204     : Footer actions (Reload, ResetPos, ResetCT, Quit)
//   1000 + i*10 + 0 : Widget i Enable/Disable toggle
//   1000 + i*10 + 1 : Widget i Click-Through toggle
//   1000 + i*10 + 2 : Widget i TopMost toggle
//   1000 + i*10 + 3 : Widget i Opacity cycle (100% -> 75% -> 50%)
namespace ManagerZone {
    constexpr int32_t kClose          = 100;
    constexpr int32_t kReloadPlugins  = 201;
    constexpr int32_t kResetPositions = 202;
    constexpr int32_t kResetCT        = 203;
    constexpr int32_t kAutostart      = 204;
    constexpr int32_t kQuit           = 205;

    constexpr int32_t kRowBase        = 1000;
    constexpr int32_t kRowStride      = 10;
    constexpr int32_t kColEnable      = 0;
    constexpr int32_t kColCT          = 1;
    constexpr int32_t kColTop         = 2;
    constexpr int32_t kColOpacity     = 3;
    constexpr int32_t kColCapToggle   = 4;
}

bool build_manager_panel_scene(
    WidgetHost* host,
    const std::vector<ManagedWidgetEntry>& entries,
    WidgetWindow* panel_win,
    std::vector<uint8_t>& out_scene_bytes,
    int32_t& out_logical_h);

}  // namespace wde
