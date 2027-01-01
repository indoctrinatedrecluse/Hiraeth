cmake_minimum_required(VERSION 3.24)
project(hiraeth_native LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(wde_native SHARED
    abi/renderer_api.h
    abi/render_backend.h
    abi/wde_native.cpp
    common/log_ring.h
    win32/window_manager.h
    win32/window_manager.cpp
    win32/tray_icon.h
    win32/tray_icon.cpp
    registry/state_store.h
    registry/state_store.cpp
    ui/manager_panel.h
    ui/manager_panel.cpp
    ui/widget_docs.h
    ui/widget_docs.cpp
    text/glyph_atlas.h
    text/glyph_atlas.cpp
    d3d12/d3d12_backend.h
    d3d12/d3d12_backend.cpp
    plugins/manifest_contract.h
    plugins/manifest_contract.cpp
    plugins/behavior_script.h
    plugins/behavior_script.cpp
    plugins/plugin_runtime.h
    plugins/plugin_runtime.cpp
    providers/sys_metrics.h
    providers/sys_metrics.cpp
)

target_include_directories(wde_native
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/abi
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/d3dx12
)

target_compile_definitions(wde_native
    PRIVATE
        WDE_NATIVE_EXPORTS
        UNICODE
        _UNICODE
)

if(MSVC)
    target_compile_options(wde_native PRIVATE /W4 /permissive- /EHsc)
endif()

target_link_libraries(wde_native
    PRIVATE
        d3d12
        dxgi
        dcomp
        dwrite
        d3dcompiler
        dwmapi
        dxguid
        user32
        gdi32
        shell32
        shcore
        iphlpapi
        ws2_32
        advapi32
)

set_target_properties(wde_native PROPERTIES
    OUTPUT_NAME "wde_native"
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

enable_testing()

add_executable(wde_hardening_tests
    tests/wde_hardening_tests.cpp
    plugins/manifest_contract.cpp
    plugins/behavior_script.cpp
    ui/widget_docs.cpp
)
target_include_directories(wde_hardening_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/abi
    ${CMAKE_CURRENT_SOURCE_DIR}/plugins
)
target_link_libraries(wde_hardening_tests PRIVATE wde_native)
if(MSVC)
    target_compile_options(wde_hardening_tests PRIVATE /W4 /permissive- /EHsc)
endif()
add_test(NAME wde_hardening_tests COMMAND wde_hardening_tests)

# Requires an interactive Windows desktop session with D3D12, DirectComposition, and
# WARP available; creates real hidden Win32/D3D12 targets rather than mocking the device.
add_executable(wde_backend_internal_tests
    tests/backend_internal_tests.cpp
    d3d12/d3d12_backend.cpp
    text/glyph_atlas.cpp
)
target_include_directories(wde_backend_internal_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/abi
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/d3dx12
)
target_compile_definitions(wde_backend_internal_tests PRIVATE UNICODE _UNICODE WDE_BACKEND_TESTING)
if(MSVC)
    target_compile_options(wde_backend_internal_tests PRIVATE /W4 /permissive- /EHsc)
endif()
target_link_libraries(wde_backend_internal_tests PRIVATE
    d3d12
    dxgi
    dcomp
    dwrite
    d3dcompiler
    dxguid
    user32
    gdi32
)
add_test(NAME wde_backend_internal_tests COMMAND wde_backend_internal_tests)

add_executable(wde_validate_manifest
    validator/wde_validate_manifest.cpp
    plugins/manifest_contract.cpp
    plugins/behavior_script.cpp
)
target_include_directories(wde_validate_manifest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/plugins)
if(MSVC)
    target_compile_options(wde_validate_manifest PRIVATE /W4 /permissive- /EHsc)
endif()
add_test(NAME wde_validate_manifest_shipped COMMAND wde_validate_manifest "${CMAKE_CURRENT_SOURCE_DIR}/../plugins")

find_program(WDE_POWERSHELL_EXE NAMES powershell.exe)
if(WDE_POWERSHELL_EXE)
    add_test(NAME wde_tooling_script_tests
        COMMAND "${WDE_POWERSHELL_EXE}" -NoProfile -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/tooling_script_tests.ps1"
                -RepoRoot "${CMAKE_CURRENT_SOURCE_DIR}/.."
                -Validator "$<TARGET_FILE:wde_validate_manifest>")
    set_tests_properties(wde_tooling_script_tests PROPERTIES TIMEOUT 120)
endif()
