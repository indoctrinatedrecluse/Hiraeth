# ADR-0001: M0 Toolchain, Scalar C ABI, and Core Technical Direction

- **Status:** Accepted
- **Date:** 2026-12-30

## Context
Before building the D3D12 renderer and Win32/DirectComposition host (M1–M2), we need a minimal, reproducible M0 spike proving Sailfin (`x86_64-pc-windows-msvc`) cleanly links against and invokes a C++20 native DLL compiled with MSVC and the Windows 11 SDK.

## Decisions
1. **Pin Sailfin `0.12.0` (`x86_64-pc-windows-msvc`)** alongside VS Enterprise 18.12.1 (MSVC `14.52.37025`), Windows 11 SDK `10.0.26100.0`, and LLVM/LLD `23.1.7`.
2. **Pin `microsoft/DirectX-Headers` `v1.613.1`** (`de28d93dfa9ebf3e473127c1c657e1920a5345ee`) in `native/third_party/d3dx12/`. This matches inbox Windows 11 SDK `10.0.26100.0` cleanly without requiring Agility SDK preview headers (`v1.621.0` failed to compile against inbox `d3d12.h` due to `D3D12_RESOURCE_DESC2`).
3. **Scalar / opaque-handle / flat-buffer C ABI only.** Never pass or return C structs by value across `extern fn` (Sailfin explicitly restricts inline `extern fn` aggregates with `E0805`). Strings cross as `(const uint8_t* ptr, uint32_t len)` UTF-8 spans.
4. **No exceptions across the ABI boundary.** All C++ exceptions are caught inside `native/abi/` and reported via `int32_t` status codes plus `wde_last_error_utf8()`.
5. **Pull-based event polling** (`wde_host_poll_event`) instead of re-entrant Win32 `WndProc` callbacks into Sailfin.
6. **Note on Sailfin integer literals:** Use decimal constants in `.sfn` bindings where needed to match runtime convention (avoiding any legacy hex-literal issues in older seeds).

## Consequences
- M1–M3 can evolve `native/` internals (DXGI 1.6 low-power adapter, D3D12 device/swapchain, DirectComposition, DirectWrite grayscale glyph atlas) without changing the FFI conventions established in M0.
