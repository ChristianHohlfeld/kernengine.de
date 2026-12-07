# Proposal for Box3D: joint armature (reflected rotor inertia) on the revolute joint

This is the text of the request to file at https://github.com/erincatto/box3d/issues. The patch it
describes is `kern-armature.patch` in this folder, against upstream `c49bcc6`.

---

**Title:** Revolute joint: armature (reflected rotor inertia) for geared drives

**What is missing**

A servo or any geared motor drives its joint through a gearbox. The rotor's inertia `J` acts at the
joint multiplied by the square of the gear ratio: `Ia = N² J`. For small robots this term dominates:
a Dynamixel XL330-M288 has `Ia ≈ 1.8e-3 kg·m²`, while the links it moves have about `1e-5 kg·m²`.
Simulators for robotics carry it as a joint property (MuJoCo: `armature`, added to the diagonal of
the joint-space inertia). Policies trained there do not transfer to a simulation without it: the
joints accelerate a hundred times faster.

Box3D has no place for it, and nothing public can stand in for it:

- Added to a **body's inertia** (a disc on the joint axis), it also resists the two bodies turning
  together. A robot built this way had 4 to 14 times the rotational inertia of the real one about
  its centre of mass; it tips and turns far too slowly.
- A **real rotor body with a gear** needs a gear constraint at a ratio of 288:1, or tooth contacts.
- An **explicit torque** `-Ia * acceleration` is unstable as soon as `Ia` exceeds the link's inertia.

**What we propose**

One scalar per revolute joint, `b3RevoluteJointDef::armature` (kg·m², default 0), with
`b3RevoluteJoint_SetArmature` / `GetArmature`. In the solver the rotor is one more state of the joint,
its speed as the joint sees it (`rotorSpeed`), and one rigid row holds it to the joint speed:

```
jointSpeed - rotorSpeed = 0
lambda = -(jointSpeed - rotorSpeed) / (k + 1 / armature)
```

`lambda` turns the two bodies about the axis (inverse axial mass `k`) and the rotor the other way
(`rotorSpeed -= lambda / armature`). It acts on the relative rotation only: the angular momentum of
the pair is untouched, and bodies turning together do not turn the rotor. The joint's own axial rows
(spring, motor, limits) move link and rotor together, so they use the axial mass `1/k + armature`,
and the rotor row is solved again right after them, after the warm start, and after the point and
axis constraints. What one pass leaves of the difference stays in `rotorSpeed` for the next pass,
so no momentum is lost.

A first version re-based the rotor on the joint speed at every sub-step. It was exact for one joint
and wrong for chains: whatever a pass had not converged was forgotten, and the rotors lost inertia.

**Measured** (scalar path, 100 Hz, 4 sub-steps, link inertia 1e-3, armature 0.1, one second):

| Case | Result | Expected |
|---|---|---|
| Torque 0.5 N·m on a link hinged to a fixed body | 4.95051 rad/s | `tau t / (I + Ia)` = 4.95049 |
| Torque pair on two free bodies | 4.97513 rad/s, total spin 0.000000 | `tau t / (I/2 + Ia)` = 4.97512, 0 |
| Two free bodies turning together at 3 rad/s | 3.00000, 3.00000 | unchanged |
| Joint friction 0.05 N·m (motor at speed 0) from 4 rad/s | 3.50495 rad/s | `4 - 0.05 / (I + Ia)` = 3.50495 |
| Strong motor to 2 rad/s | 2.00000 rad/s | 2 |

**Chains.** A double pendulum (20 g link, 300 g tip, both hinges with an armature far above the link's
inertia, 0.4 s from horizontal; reference: the Lagrangian mass matrix plus `diag(armature)`):

| Passes per step (sub-steps x iterations) | second joint angle | reference 0.4608 |
|---|---|---|
| 4 | 0.9488 | |
| 16 | 0.6511 | |
| 64 | 0.5247 | |
| 256 (16 sub-steps, 16 iterations) | 0.4690 | |
| 1024 | 0.4613 | |

It converges, but slowly: two heavy rotors joined by a light link is the mass-ratio case sequential
impulses are weak at. A small biped needs 64 sub-steps to walk as in the reference simulator. The
direct joint solver on your roadmap would remove that cost; the armature belongs in it.

**Size of the change:** five files, about 120 added lines, no change for joints with armature 0.

**Open points we would like your view on**

- The setter is not recorded for replay (`B3_REC`); the definition field is not serialised yet.
- The same term applies to the wheel joint's spin axis and the prismatic joint (reflected mass).
- A body whose velocity is set directly keeps its rotor's speed; whether that should re-base the rotor.

---

# Second request for Box3D: three tolerances without a unit

The same patch file carries this separate, small correction (marked `KERN: units`). It is its own
request upstream, independent of the armature.

**Title:** Unit invariance: three absolute epsilons (friction clamp, rolling resistance, shallow distance)

**What happens**

Box3D's tolerances are lengths of its own unit (`b3SetLengthUnitsPerMeter`), so a world can be built
in other units and step the same. Three places use a bare `FLT_EPSILON` instead:

1. `contact_solver_wide.inl`, central friction: `normalize = maxImpulse / ( sqrt( lengthSquared ) + FLT_EPSILON )`.
   The epsilon is added to an impulse. For light bodies it is not small: a 0.5 kg robot at a
   sub-step of 1/12800 s carries about 2e-4 N·s per sub-step.
2. `contact_solver_wide.inl` and `contact_solver.c`, rolling resistance:
   `magSqr > maxImpulse * maxImpulse + FLT_EPSILON`. The epsilon is added to an impulse squared: below
   `sqrt( FLT_EPSILON ) = 3.5e-4` N·s the bound does not act at all.
3. `convex_manifold.c` (two places) and `triangle_manifold.c`:
   `distanceOutput.distance > 100.0f * FLT_EPSILON`, a length that does not follow the length unit.

**What we propose**

1. and 2.: compare without the epsilon. Where the mask holds, `lengthSquared > maxImpulse² >= 0`, so
   the square root is above zero and nothing divides by zero; the other lanes are blended away, as
   `b3InvertSymW` and `b3PerpW` already do.
3.: `100.0f * FLT_EPSILON * b3GetLengthUnitsPerMeter()`.

**How we tested it**

A 14-joint biped (Pollen Robotics' Micro Duck) with hull feet on a floor, policy-driven: standing,
walking, turning, roller skates. Built at 1x, 4x and 16x its size (lengths x S, time x sqrt S, masses
x S^3, the solver's frequencies and speeds converted, the length unit S / 4) it steps the same bit
for bit over every run with the correction. Without it the runs agree until the first foot slides
and differ in the last bit from there, which a walking robot amplifies within seconds.

# What else the patch file carries (not a request upstream)

`kern-armature.patch` is one file; besides the two requests above it holds what Kern needs to step
a robot the way MuJoCo steps it, because Pollen Robotics train and test the Micro Duck in MuJoCo and
a policy has to behave the same in both. These parts are specific to that purpose and are not
proposed for Box3D; a world that does not call their functions steps as upstream does.

- `KERN: tree` - the joints with an armature that form a tree are solved together, exactly (a direct
  solve from the leaves to the root, 6 by 6 per joint), and once per step the tree is integrated as
  MuJoCo integrates (one solve of joints, soft contacts and joint friction for the whole step, the
  speeds change once, `b3_kernStepIntegrated`). `b3RevoluteJoint_SetFrictionLoss`,
  `b3RevoluteJoint_GetFrictionTorque`: MuJoCo's frictionloss on such a joint.
  `b3RevoluteJoint_SetRotorDrive`, `b3RevoluteJoint_GetRotorSpeed`: the drive on the rotor, its
  damping integrated as MuJoCo's Euler step does. `b3RevoluteJoint_SetPlay`,
  `b3RevoluteJoint_GetPlayAngle`: gear play between rotor and link (MuJoCo: a "backlash" hinge in
  series), its limits as soft rows. `b3RevoluteJoint_SetSoftLimit`,
  `b3RevoluteJoint_GetSoftLimitTorque`: the joint's own limits as a soft row of the same solve
  (MuJoCo's joint limit), instead of Box3D's rigid row in the sub-steps.
- `KERN: contact points` - `b3Shape_SetContactPoints`: MuJoCo's rule for the contact points of a
  mesh on a plane (`mjc_PlaneConvex`), or MuJoCo Warp's (`plane_convex`, up to four points).
- `KERN: soft contact` - `b3Shape_SetSoftContact`: MuJoCo's contact law (friction pyramid, solref,
  solimp, `body_invweight0`).
- `KERN: armature` - `b3RevoluteJoint_GetStepMotorTorque`.

`README.md` in this folder says what each does; `kern/docs/physics.md` and
`kern/docs/referenzvergleich.md` how it is tested against the pinned simulator.
