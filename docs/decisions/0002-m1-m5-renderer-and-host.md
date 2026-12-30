# ADR-0002: M1–M5 Architecture & Sailfin 0.12.0 Implementation Notes

- **Status:** Accepted
- **Date:** 2026-12-30

## Context
M1 through M5 bring up the real Win32 + DirectComposition + Direct3D 12 + DirectWrite widget engine behind the hardened scalar C ABI and Sailfin multi-widget host.

## Key Decisions
1. **Desktop Z-order without `SetParent(WorkerW)`:** Keep desktop-pinned widgets as top-level `WS_POPUP | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE` windows ordered with `HWND_BOTTOM` via `WM_WINDOWPOSCHANGING`. This avoids brittle undocumented `Progman`/`WorkerW` parenting that breaks DirectComposition hit-testing on Windows 11 24H2.
2. **Cross-process click-through:** Dynamically toggle `WS_EX_TRANSPARENT` based on cursor position against a widget's compact hit mask (instead of relying on same-thread `WM_NCHITTEST` `HTTRANSPARENT`).
3. **Pure-D3D12 DirectWrite grayscale glyph atlas:** Rasterize glyphs via `IDWriteGlyphRunAnalysis::CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1)` and average RGB subpixel coverage into an `R8_UNORM` shelf-packed `1024×1024` texture atlas for crisp, fringe-free text on transparent premultiplied surfaces.
4. **Unified instanced uber-shader (`vs_5_1` / `ps_5_1` via `D3DCompile`):** Single PSO renders analytical SDF rounded rects (with optional inner borders), vertical gradients, anti-aliased capsule lines, and grayscale glyphs with premultiplied alpha blending (`ONE`, `INV_SRC_ALPHA`).
5. **Opaque `WidgetScene` command builder:** Builds little-endian `'WDE1'` command streams on the native side while keeping the raw `wde_renderer_submit_scene()` entry point intact.
6. **Fence-safe atlas uploads:** Drain the shared queue before overwriting `atlas_upload_` on rare new-glyph uploads so multiple widget targets never race on the staging buffer.

## Sailfin 0.12.0 Interop Findings (Recorded for M6+)
- **Cross-module `extern fn` mangling:** Importing a raw `extern fn` across Sailfin modules mangles the linker symbol (e.g., `foo__native_abi`). Keep `extern fn` declarations private to `sailfin/app/src/native_abi.sfn` and export thin Sailfin wrapper `fn`s.
- **Floating-point FFI:** Use `f64` (`double` in C ABI) for floating-point parameters across Sailfin `0.12.0` FFI boundaries (Sailfin float literals are `f64`, and mixed `i32 as f32 / f64` expressions fail LLVM lowering with `E1002`).
- **`if` is a statement, not an expression** (`E0834`).
- **String ABI:** `extern fn` cannot return `string` (`E0801`); use `*u8` + byte length (and `sfn_str_from_byte` / `sfn_str_read_byte` for buffer conversion).
