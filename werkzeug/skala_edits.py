import os
os.chdir('/home/claude/kernengine.de')
def edit(p, pairs):
    s=open(p).read()
    for old,new in pairs:
        assert s.count(old)==1, (p, old[:60], s.count(old))
        s=s.replace(old,new)
    open(p,'w').write(s)

# walker.h
p='kern/include/kern/game/walker.h'; s=open(p).read()
old=s[s.index('/// The fixed physics rate a walker'):s.index('/// Micro Duck (Pollen Robotics')]
new='''/// The Micro Duck is built this many times its real size, with every quantity converted by its
/// dimension (lengths x S, time x sqrt S, masses x S^3): a change of units, not of the robot
/// (docs/walker.md "Skala"). KERN_WALKER_SCALE builds another scale to prove exactly that: the
/// reference run is the same bit for bit at 1, 4 and 16 (CI job "skala").
#ifndef KERN_WALKER_SCALE
#define KERN_WALKER_SCALE 4
#endif
constexpr f32 kWalkerScale = KERN_WALKER_SCALE;
/// sqrt(kWalkerScale): simulated time runs this much slower than real time. A power of four keeps
/// both factors powers of two, so that the conversion is exact in floating point.
constexpr f32 kWalkerSlow = KERN_WALKER_SCALE == 1 ? 1.0f : KERN_WALKER_SCALE == 4 ? 2.0f : KERN_WALKER_SCALE == 16 ? 4.0f : 0.0f;
static_assert(kWalkerSlow > 0, "KERN_WALKER_SCALE must be 1, 4 or 16");
/// Box3D's tolerances are fixed lengths of its own unit (linear slop 5 mm, speculative distance
/// 20 mm, AABB margins): the robot is simulated with them at a quarter of that in its real size
/// (1.25 mm, 5 mm). At scale 4 that is Box3D as it comes; a build at another scale sets Box3D's
/// length unit to match (physics::set_length_units(kWalkerLengthUnits) at program start).
constexpr f32 kWalkerLengthUnits = kWalkerScale / 4;
/// The fixed physics rate a walker's controller is built for: the Micro Duck was trained at 200 Hz
/// physics / 50 Hz control in real time, a policy step every 4 physics steps (100 Hz at scale 4).
constexpr f32 kWalkerStepHz = 200 / kWalkerSlow;
/// Box3D sub-steps per fixed step for a walker. Its servos carry their rotors on the joints
/// (JointComponent::armature): in a chain of such joints the rotor rows converge over the sub-steps,
/// and the legs of a small robot - two rotors joined by a link of a few grams - need this many
/// (docs/referenzvergleich.md: measured against Pollen's simulator).
constexpr i32 kWalkerSubsteps = 64;

'''
s=s.replace(old,new,1); open(p,'w').write(s)

edit('kern/include/kern/physics/physics.h', [('struct KERN_BLUEPRINT_TYPE WorldSettings {','''/// Box3D's length unit, for the whole process: how many of its units are one metre (Box3D
/// "b3SetLengthUnitsPerMeter"; default 1). Its tolerances - linear slop, speculative distance, AABB
/// margins - are fixed lengths of that unit. Call before the first world is created.
void set_length_units(f32 units_per_metre);
f32 length_units();

struct KERN_BLUEPRINT_TYPE WorldSettings {''')])
edit('kern/src/physics/physics.cpp', [('bool World::create(const WorldSettings& s) {','''void set_length_units(f32 units_per_metre) {
  if (std::isfinite(units_per_metre) && units_per_metre > 0) b3SetLengthUnitsPerMeter(units_per_metre);
}
f32 length_units() { return b3GetLengthUnitsPerMeter(); }

bool World::create(const WorldSettings& s) {''')])
edit('kern/include/kern/game/level.h', [('''  f32 break_force = 0, break_torque = 0;  // N / N*m, 0 = unbreakable
''','''  f32 break_force = 0, break_torque = 0;  // N / N*m, 0 = unbreakable
  // Stiffness of the joint's rigid rows (Box3D joint "constraint hertz" and damping ratio): how hard
  // it holds its two bodies together. 0 = the default (Box3D's 60 Hz; a servo: 240 Hz).
  f32 constraint_hertz = 0, constraint_damping = 0;
''')])
edit('kern/src/game/level.cpp', [('''      if (j.armature != 0) x.set("armature", num(j.armature));
''','''      if (j.armature != 0) x.set("armature", num(j.armature));
      if (j.constraint_hertz > 0) x.set("constraintHertz", num(j.constraint_hertz));
      if (j.constraint_damping > 0) x.set("constraintDamping", num(j.constraint_damping));
'''),('''        jr.number("armature", j.armature, 0, 1e9);
''','''        jr.number("armature", j.armature, 0, 1e9);
        jr.number("constraintHertz", j.constraint_hertz, 0, 1e6f);
        jr.number("constraintDamping", j.constraint_damping, 0, 1e3f);
''')])
edit('kern/src/game/runtime.cpp', [('''    if (j.servo) {
      // Servo chains (small robots) need stiff joints: the default softness lets light links stretch
      // (Box3D clamps this to a quarter of the sub-step rate).
      js.constraint_hertz = min_of(240.0f, max_hertz);
      js.constraint_damping_ratio = 2;
    }''','''    if (j.constraint_hertz > 0) {
      js.constraint_hertz = min_of(j.constraint_hertz, max_hertz);
      js.constraint_damping_ratio = j.constraint_damping > 0 ? j.constraint_damping : 2;
    } else if (j.servo) {
      // Servo chains (small robots) need stiff joints: the default softness lets light links stretch
      // (Box3D clamps this to a quarter of the sub-step rate).
      js.constraint_hertz = min_of(240.0f, max_hertz);
      js.constraint_damping_ratio = 2;
    }''')])
edit('kern/src/game/walker.cpp', [
('''  l.world.step_hz = kWalkerStepHz;
  l.world.substeps = kWalkerSubsteps;
  return base;''','''  l.world.step_hz = kWalkerStepHz;
  l.world.substeps = kWalkerSubsteps;
  l.world.contact_hertz = kContactHertz / kWalkerSlow;
  l.world.contact_speed = kContactSpeed * kWalkerSlow;
  return base;'''),
('''// Timing in real (unscaled) seconds; Kern's simulation runs sqrt(S) slower.''','''// The solver's own quantities are converted like the robot's (walker.h, kWalkerScale). In real units:
// Box3D's contact softness 60 Hz with a push-out of at most 1.5 m/s (its own tuning - 30 Hz, 3 m/s -
// at scale 4; the damping ratio has no unit), and how stiff it holds a joint's two bodies together
// (JointComponent::constraint_hertz): the servo joints 480 Hz, the roller wheels' bearings 120 Hz.
constexpr f32 kContactHertz = 60.0f, kContactSpeed = 1.5f;
constexpr f32 kServoJointHertz = 480.0f, kWheelJointHertz = 120.0f;

// Timing in real (unscaled) seconds; Kern's simulation runs sqrt(S) slower.'''),
('''      j.armature *= s5;
      if (j.servo) j.servo_scale = kDuckScale;''','''      j.armature *= s5;
      j.constraint_hertz /= rs;  // Hz: per time (sqrt s)
      if (j.servo) j.servo_scale = kDuckScale;'''),
('''      j.armature = kWheelArmature;  // (MJCF passive_wheel: on the joint)
''','''      j.armature = kWheelArmature;  // (MJCF passive_wheel: on the joint)
      j.constraint_hertz = kWheelJointHertz;
'''),
('''      j.servo = true;
      j.servo_target = i == kMouthLink''','''      j.servo = true;
      j.constraint_hertz = kServoJointHertz;
      j.servo_target = i == kMouthLink'''),
])
edit('kern/tools/kern_lehrer.cpp', [('''int main(int argc, char** argv) {
''','''int main(int argc, char** argv) {
  physics::set_length_units(game::kWalkerLengthUnits);  // Box3D's tolerances in the robot's real size (walker.h)
''')])
edit('kern/tools/lehrer.sh', [('''hip="${KERN_LEHRER_HIP:-0}"
# CPU and HIP objects must never share a build cache.
modefile="$out/.lehrer-mode"
if [ -f "$modefile" ] && [ "$(cat "$modefile")" != "$hip" ]; then
  echo "Use a separate output directory for CPU and HIP builds" >&2; exit 2
fi
printf '%s\\n' "$hip" > "$modefile"
''','''hip="${KERN_LEHRER_HIP:-0}"
# KERN_WALKER_SCALE=1|4|16 builds the Micro Duck at another scale (include/kern/game/walker.h): the
# same robot in other units, to prove that the scale changes nothing (CI job "skala").
scale="${KERN_WALKER_SCALE:-4}"
mode="$hip"
if [ "$scale" != 4 ]; then mode="$hip scale=$scale"; fi
# CPU and HIP objects, and objects of different scales, must never share a build cache.
modefile="$out/.lehrer-mode"
if [ -f "$modefile" ] && [ "$(cat "$modefile")" != "$mode" ]; then
  echo "Use a separate output directory for CPU and HIP builds and for each KERN_WALKER_SCALE" >&2; exit 2
fi
printf '%s\\n' "$mode" > "$modefile"
'''),('''if [ "$hip" = 1 ]; then flags+=(-DKERN_LEHRER_HIP); fi
''','''if [ "$hip" = 1 ]; then flags+=(-DKERN_LEHRER_HIP); fi
if [ "$scale" != 4 ]; then flags+=(-DKERN_WALKER_SCALE="$scale"); fi
''')])
# Box3D
b='kern/third_party/box3d/src/'
edit(b+'contact_solver_wide.inl', [('''				b3FloatW mask = b3GreaterThanW( lengthSquared, b3MulAddW( epsilonW, maxImpulse, maxImpulse ) );

				// No approximate _mm_rsqrt_ps here to maintain cross-platform determinism
				b3FloatW normalize = b3DivW( maxImpulse, b3AddW( b3SqrtW( lengthSquared ), epsilonW ) );
''','''				// KERN: units - no absolute epsilon (an impulse, squared): a bound below it would not hold at all,
				// and a change of units would change the result. Where the mask holds, the length is above zero.
				b3FloatW mask = b3GreaterThanW( lengthSquared, b3MulW( maxImpulse, maxImpulse ) );

				// No approximate _mm_rsqrt_ps here to maintain cross-platform determinism
				b3FloatW normalize = b3DivW( maxImpulse, b3SqrtW( lengthSquared ) );
'''),('''				// No approximate _mm_rsqrt_ps here to maintain cross-platform determinism. Add epsilon to avoid divide by
				// zero.
				b3FloatW normalize = b3DivW( maxImpulse, b3AddW( b3SqrtW( lengthSquared ), epsilonW ) );
''','''				// No approximate _mm_rsqrt_ps here to maintain cross-platform determinism.
				// KERN: units - no absolute epsilon (an impulse) on the length: where the mask holds, it is above zero
				b3FloatW normalize = b3DivW( maxImpulse, b3SqrtW( lengthSquared ) );
'''),('''	b3FloatW epsilonW = b3SplatW( FLT_EPSILON );
''','')])
edit(b+'contact_solver.c', [('''				if ( magSqr > maxImpulse * maxImpulse + FLT_EPSILON )
''','''				// KERN: units - no absolute epsilon (an impulse, squared), as in the wide solver
				if ( magSqr > maxImpulse * maxImpulse )
''')])
for f in ('convex_manifold.c','triangle_manifold.c'):
    s=open(b+f).read()
    old='''	if ( distanceOutput.distance > 100.0f * FLT_EPSILON )
'''
    new='''	// KERN: units - a length, like every other tolerance
	if ( distanceOutput.distance > 100.0f * FLT_EPSILON * b3GetLengthUnitsPerMeter() )
'''
    assert s.count(old)>=1; open(b+f,'w').write(s.replace(old,new))
