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

enum ManagerFilter : int32_t {
    kManagerFilterAll     = 0,
    kManagerFilterPlugins = 1,
    kManagerFilterBuiltin = 2,
    kManagerFilterIssues  = 3,
    kManagerFilterDocs    = 4
};

struct ManagerPanelModel {
    int32_t filter = kManagerFilterAll;
    int32_t total_widgets = 0;
    int32_t plugin_count = 0;
    int32_t builtin_count = 0;
    int32_t issue_count = 0;
    std::string docs_query;
    int32_t docs_section = 0;
    int32_t docs_scroll = 0;
    int32_t list_scroll = 0;
};

constexpr int32_t kManagerPanelWidth = 580;
constexpr int32_t kManagerHeaderHeight = 52;
constexpr int32_t kManagerFilterBarHeight = 36;
constexpr int32_t kManagerRowHeight = 48;
constexpr int32_t kManagerFooterHeight = 84;
constexpr int32_t kManagerMaxVisibleIssues = 12;
constexpr int32_t kManagerDocsBodyHeight = 580;
constexpr int32_t kManagerDocsPageLines = 28;
constexpr int32_t kManagerDocsQueryMax = 64;
constexpr int32_t kManagerMaxVisibleDocRows = 14;
constexpr int32_t kManagerMaxVisibleRows = 8;

// Zone ID layout for the dogfooded D3D12 Widget Manager Panel:
//   100          : Close button (hide panel)
//   151..155     : Filter tabs (All, Plugins, Built-in, Issues, Docs)
//   201..206     : Footer actions (Reload, ResetPos, ResetCT, Autostart, Quit, OpenPluginsFolder)
//   300..303     : Docs search field, clear search, previous/next page
//   1000 + i*10 + 0 : Widget i Enable/Disable toggle
//   1000 + i*10 + 1 : Widget i Click-Through toggle
//   1000 + i*10 + 2 : Widget i TopMost toggle
//   1000 + i*10 + 3 : Widget i Opacity cycle (100% -> 75% -> 50%)
//   1000 + i*10 + 4 : Plugin i safe capability toggle (plugins only)
//   1000 + i*10 + 5 : Plugin i open folder button (plugins only)
//   2000 + i*10 + 0 : Issue i open folder button (Issues tab)
//   3100 + r         : Docs filtered section row r
namespace ManagerZone {
    constexpr int32_t kClose            = 100;
    constexpr int32_t kFilterAll        = 151;
    constexpr int32_t kFilterPlugins    = 152;
    constexpr int32_t kFilterBuiltin    = 153;
    constexpr int32_t kFilterIssues     = 154;
    constexpr int32_t kFilterDocs       = 155;
    constexpr int32_t kReloadPlugins    = 201;
    constexpr int32_t kResetPositions   = 202;
    constexpr int32_t kResetCT          = 203;
    constexpr int32_t kAutostart        = 204;
    constexpr int32_t kQuit             = 205;
    constexpr int32_t kOpenPluginsDir   = 206;
    constexpr int32_t kDocsSearchField  = 300;
    constexpr int32_t kDocsSearchClear  = 301;
    constexpr int32_t kDocsPrev         = 302;
    constexpr int32_t kDocsNext         = 303;

    constexpr int32_t kRowBase          = 1000;
    constexpr int32_t kRowStride        = 10;
    constexpr int32_t kColEnable        = 0;
    constexpr int32_t kColCT            = 1;
    constexpr int32_t kColTop           = 2;
    constexpr int32_t kColOpacity       = 3;
    constexpr int32_t kColCapToggle     = 4;
    constexpr int32_t kColOpenFolder    = 5;

    constexpr int32_t kIssueRowBase     = 2000;
    constexpr int32_t kIssueRowStride   = 10;
    constexpr int32_t kIssueColOpen     = 0;

    constexpr int32_t kDocsSectionBase  = 3100;
    constexpr int32_t kDocsSectionStride = 1;
}

bool build_manager_panel_scene(
    WidgetHost* host,
    const std::vector<ManagedWidgetEntry>& entries,
    WidgetWindow* panel_win,
    ManagerPanelModel& model,
    std::vector<uint8_t>& out_scene_bytes,
    int32_t& out_logical_h);

}  // namespace wde
