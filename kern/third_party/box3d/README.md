# Box3D (vendored)

Erin Catto's [Box3D](https://github.com/erincatto/box3d) physics engine, MIT license (see `LICENSE`).

- Upstream commit: `c49bcc63b0a4adabab43042cdcafd6cf9d5cedf3` (2026-11-30, "fix wayland display scale (#242)").
- Only `include/box3d/*.h` and `src/*.{c,h,inl}` are copied, unmodified.
- Kern compiles it as C17 with wasi-sdk (`kern/build.sh --physics`) in scalar mode
  (`-DBOX3D_DISABLE_SIMD`, `simd_scalar.h`; no SSE/NEON on wasm32, single worker, no threads)
  and with `-ffp-contract=off`, so results do not depend on FMA contraction.
- Kern code uses it only through `kern/physics/physics.h`.
