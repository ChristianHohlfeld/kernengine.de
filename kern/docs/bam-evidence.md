# Importing external BAM evidence

This work branch adds source-preserving import and replay support for publicly
released actuator recordings. The importer accepts the actual BAM pendulum
schema (timestamp, position, goal_position, speed, input_volts, torque_enable,
mass, length, kp, and arm_mass or historical arm-mass). Both spellings must agree
if present; missing arm mass is rejected, not substituted with zero. The
uniform rod and point tip model is the original BAM idealization; it is not
a measured 3-D mass tensor or internal gear model. The output's inertia is
about the combined centre of mass; its pivot inertia exactly matches the
source formula. No motor current is invented from load/PWM telemetry.

The converter records source SHA-256, file path, raw initial timestamp,
metadata, duplicate and rejected-file status. It shifts time to the first
recorded observation, linearly interpolates measured angle/speed to a declared
grid, and holds the last command, torque-enable flag and terminal voltage.
No fabricated prehistory, command interpolation, extrapolation or automatic
fit/holdout selection. Processed and raw recordings can represent the same
underlying experiment even if their byte hashes differ. A manifest is a
catalog, not a claim that every entry is independent or suitable for fitting.

Run:

    python3 tools/import_bam_evidence.py --self-test
    python3 tools/import_bam_evidence.py xl330.zip --device xl330 --kp-ref 200 --out evidence/xl330
    python3 tools/import_bam_evidence.py hd1910.tar.gz --device hd1910 --kp-ref 32 --out evidence/hd1910

The default 5 ms real-time grid matches the scaled preview. For an explicit
physical rig use a grid equal to its real-time step (e.g. 10 ms for a scale-1
100 Hz rig), and ensure the recorded starting angle and speed agree with its
authored initial state. The six-column CSV is accepted by the Lehrer bench
parser and both replay paths. The original three-/eight-column formats remain
supported. Torque-off disconnects the active drive while retaining passive
gearbox friction. Logged terminal voltage is not subjected to a second bus-sag
model; recorded per-run P gain scales the profile's K. For a physical rig,
terminal-voltage override requires a single servo.

The original XL330 profile and the HD1910 are separate. The supplied source
archive is not a profile; select the correct independently documented
electrical/firmware law before fitting. P gain alone cannot identify D gain,
encoder alignment, current-limit semantics or firmware timing. Do not mix
devices, firmware modes, or use M5/M6 values as individual gear inertias.
Measured data acquisition and import run on the dedicated GitHub workflow.
Calibration and held-out comparisons remain separate from this acquisition.
Hardware release remains blocked until measured gear geometry/tensors, whole
robot convergence, hardware trajectories and all existing acceptance tests
are verified.

A source-declared zero arm mass is retained as a point-load idealization in the CSV and flagged in the manifest. This is not a measured rigid-body inertia: do not replay a zero-inertia CSV as a physical rigid load without a separately measured rig. A missing arm mass is still rejected.
