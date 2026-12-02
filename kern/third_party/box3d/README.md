# Box3D (vendored)

Erin Catto's [Box3D](https://github.com/erincatto/box3d) physics engine, MIT license (see `LICENSE`).

- Upstream commit: `c49bcc63b0a4adabab43042cdcafd6cf9d5cedf3` (2026-11-30, "fix wayland display scale (#242)").
- Only `include/box3d/*.h` and `src/*.{c,h,inl}` are copied - unmodified but for **one patch**,
  `kern-armature.patch` (every changed place is marked `KERN`): the revolute joint gets an
  `armature`, the rotor inertia of a geared drive as the joint sees it (MuJoCo's joint armature).
  Box3D has no such thing, and a body's inertia cannot stand in for it: it would also resist the
  two bodies turning together. The rotor's speed is a state of the joint, and one rigid row holds it
  to the joint speed (the joint's spring, motor and limits move link and rotor together). Exact for
  one joint; in a chain of joints the rows converge over the sub-steps like the other constraints.
  Kern's test `physics_joint_armature_is_inertia_of_the_joint_only` holds it to the formula.
  The same patch file carries a second, small correction, marked `KERN: units`: three tolerances
  that were absolute numbers without a unit. The friction clamp and the rolling-resistance clamp
  added `FLT_EPSILON` to an impulse (wide solver) or to its square (overflow solver), and the
  manifold functions took `100 * FLT_EPSILON` as "the shapes are apart" without Box3D's length
  unit. The clamps now compare without the epsilon (where the mask holds, the length is above
  zero, so nothing divides by zero), and the length follows `b3GetLengthUnitsPerMeter()` like every
  other tolerance. With that, a change of units changes nothing: Kern's Micro Duck built at 1x, 4x
  and 16x steps the same bit for bit (CI job "skala", `kern/docs/physics.md`).
  To update Box3D: copy upstream, then `patch -p1 < kern-armature.patch` in this folder.
- Kern compiles it as C17 with wasi-sdk (`kern/build.sh --physics`) in scalar mode
  (`-DBOX3D_DISABLE_SIMD`, `simd_scalar.h`; no SSE/NEON on wasm32, single worker, no threads)
  and with `-ffp-contract=off`, so results do not depend on FMA contraction.
- Kern code uses it only through `kern/physics/physics.h`.
