# Third-Party Dependencies

## Microsoft DirectX-Headers (`d3dx12*.h`)
- **Repository:** https://github.com/microsoft/DirectX-Headers
- **Pinned release:** `v1.613.1` (published 2024-03-19; matches inbox Windows 11 SDK `10.0.26100.0` without requiring Agility SDK headers)
- **Commit SHA:** `de28d93dfa9ebf3e473127c1c657e1920a5345ee`
- **Vendored location:** `native/third_party/d3dx12/`
- **License:** MIT License (see `native/third_party/d3dx12/LICENSE`)

## Sailfin Toolchain
- **Project:** https://github.com/SailfinIO/sailfin (`https://sailfin.dev`)
- **Pinned version:** `0.12.0` (`x86_64-pc-windows-msvc`, Tier 2)
- **Install verification:** Ed25519 signature over `SHA256SUMS` + archive SHA-256 (`376f8eeab19ba2306fa8374a1d1e45dc537451df00664c96e78340b6bf48f316`)
- **License:** Upstream Sailfin project license (installed locally, not vendored in this repo)
