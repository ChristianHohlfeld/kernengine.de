# Box3D (vendored)

Erin Catto's [Box3D](https://github.com/erincatto/box3d) physics engine, MIT license (see `LICENSE`).

- Upstream commit: `c49bcc63b0a4adabab43042cdcafd6cf9d5cedf3` (2026-11-30, "fix wayland display scale (#242)").
- Only `include/box3d/*.h` and `src/*.{c,h,inl}` are copied - unmodified but for **one patch**,
  `kern-armature.patch` (every changed place is marked `KERN`): the revolute joint gets an
  `armature`, the rotor inertia of a geared drive as the joint sees it (MuJoCo's joint armature).
  Box3D has no such thing, and a body's inertia cannot stand in for it: it would also resist the
  two bodies turning together. The rotor's speed is a state of the joint, and one rigid row holds it
  to the joint speed (the joint's spring, motor and limits move link and rotor together). Exact for
  one joint; a chain of such joints is solved together (`KERN: tree` below).
  Kern's test `physics_joint_armature_is_inertia_of_the_joint_only` holds it to the formula.
  The same patch file carries a second, small correction, marked `KERN: units`: three tolerances
  that were absolute numbers without a unit. The friction clamp and the rolling-resistance clamp
  added `FLT_EPSILON` to an impulse (wide solver) or to its square (overflow solver), and the
  manifold functions took `100 * FLT_EPSILON` as "the shapes are apart" without Box3D's length
  unit. The clamps now compare without the epsilon (where the mask holds, the length is above
  zero, so nothing divides by zero), and the length follows `b3GetLengthUnitsPerMeter()` like every
  other tolerance. With that, a change of units changes nothing: Kern's Micro Duck built at 1x, 4x
  and 16x steps the same bit for bit (CI job "skala", `kern/docs/physics.md`).
  The patch file also carries what Kern needs to step a robot the way MuJoCo steps it (Pollen
  Robotics train and test the Micro Duck in MuJoCo; `kern/docs/physics.md`, `kern/docs/referenzvergleich.md`).
  None of it changes a world that does not ask for it:
  - `KERN: tree` - the joints with an armature that form a tree (a robot) are solved together and
    exactly: per joint the point, the alignment of the axis and the rotor, folded from the leaves to
    the root (6 by 6 per joint, in double). Rows solved one after the other pass momentum through a
    link of a few grams between two rotors only as fast as that link carries it. And **once per
    step**, before the sub-steps, the tree is solved for the whole step as MuJoCo solves its step:
    from the speeds the step starts with and its forces (gravity, forces and torques applied), with
    the joints, the soft contacts and the joints' friction in one solve; the speeds of the tree's
    bodies then change once (v += dt a, a body flag `b3_kernStepIntegrated`: Box3D adds no forces
    to them again in the sub-steps and leaves them out of continuous collision), and the sub-steps
    move the bodies with the new speeds and keep the joints together.
    `b3RevoluteJoint_SetFrictionLoss` gives such a joint MuJoCo's friction (frictionloss): a soft
    row on the joint's speed, part of that one solve, as a state of the joint's rotor.
    `b3RevoluteJoint_SetRotorDrive` puts a torque and a viscous damping on the rotor; the damping
    is taken as MuJoCo's Euler integrator takes a joint's: after the solve one more pass with the
    friction's, the limits' and the contacts' impulses as found and the damping implicit
    (`M + h D`). `b3RevoluteJoint_SetPlay` gives the joint gear play, as MuJoCo has a second hinge
    in series with a servo's ("backlash"): the rotor and the link are two speeds, joined by the
    play's own inertia and damping and, beyond an end of its range, by a soft row like MuJoCo's
    joint limit. Rotor, friction, play and limit are one chain behind the joint's axial row
    (`b3KernDriveRow`), so the tree's solve stays what it was.
    `b3RevoluteJoint_SetSoftLimit` makes the joint's own limits (`enableLimit`, `lowerAngle`,
    `upperAngle`) such a row too, as MuJoCo has a joint's range: beyond an end of the range, at the
    step's start, a soft row on the rotor's speed, part of the one solve with the contacts.
    Box3D's own limit is a row of each sub-step, after that solve: a motor pressing its joint
    into the stop was first answered by the floor's friction and only then taken back by the
    stop - a standing robot crept (14.6 mm/s with the Micro Duck's neck in its stop; Pollen's
    simulator: none). In a tree, a joint with a soft limit leaves Box3D's limit row out.
  - `KERN: contact points` - `b3Shape_SetContactPoints`: a hull can carry the points it touches a
    flat face with and their neighbours along the hull's edges; against a face of a static hull the
    contact points are then found by MuJoCo's rule for a mesh on a plane. `band` 0: MuJoCo's own
    (`mjc_PlaneConvex`: the deepest point by climbing along the edges from point 0, and up to two of
    its neighbours that are below the face and far enough from it). `band` > 0: MuJoCo Warp's, the
    simulator robots are trained in (`plane_convex`: up to four points below the face and within
    `band` of the deepest - the deepest, the one furthest from it, the one furthest from their line,
    the one furthest from the other two sides of that triangle; each found by climbing along the
    edges).
  - `KERN: soft contact` - `b3Shape_SetSoftContact`: the contact points of a shape follow MuJoCo's
    contact law instead of Box3D's: per point a friction pyramid of four edges, each a force
    `f >= 0` with `R f = aref - a`, `aref = -b v + k d(r) r`, `R = 2 mu^2 (1 + mu^2) (1 - d) / (d m)`
    (`k`, `b` from solref, the impedance `d(r)` from solimp, `m` the point mass, 1 / MuJoCo's
    `body_invweight0`), from the state the step starts with; a point not in touch then carries
    nothing in that step. Against a body that does not move the rows are part of the tree's one
    solve per step (a body on no joint is a tree of one body); between two moving bodies they are
    solved row by row in the sub-steps. Such contacts sit in the overflow colour; Box3D's own
    contact solver leaves them out. The law holds where that is exact: against the static or
    kinematic world, or where both shapes have it (the robot and itself). Against a dynamic body
    without it - a light thing the robot pushes or grips, which moves in Box3D's sub-steps - the
    contact is Box3D's own (a beak's frame closing on a sock went through it).
  - `KERN: armature` also adds `b3RevoluteJoint_GetStepMotorTorque` (the motor's torque as its mean
    over the step's sub-steps).
  To update Box3D: copy upstream, then `patch -p1 < kern-armature.patch` in this folder.
- Kern compiles it as C17 with wasi-sdk (`kern/build.sh --physics`) in scalar mode
  (`-DBOX3D_DISABLE_SIMD`, `simd_scalar.h`; no SSE/NEON on wasm32, single worker, no threads)
  and with `-ffp-contract=off`, so results do not depend on FMA contraction.
- Kern code uses it only through `kern/physics/physics.h`.
