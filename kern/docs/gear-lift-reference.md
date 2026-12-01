# Native gear reference: Erin Catto's GearLift

Source: [Box3D f36d061b, samples/sample_joint.cpp, GearLift](https://github.com/erincatto/box3d/blob/f36d061ba26998c87cb7dc593a4065aaa03fb7eb/samples/sample_joint.cpp#L2690).

Use the native contact solver, not a computed gear constraint or a mass tensor modification. The production drivetrain consists of independently rotating shaft bodies connected to their common housing with native revolute bearings. Actual teeth are native convex hull colliders; the rotor torque is transmitted by contacts. Neither the tooth count nor the derived ratio sets a body angle or velocity. The BAM motor law applies rotor and housing torques and the output hinge retains its physical limits.

The regression fixture `robot_physical_gear_contacts_transmit_torque_in_shared_bench_runtime` uses Catto's complete shaft collision construction: two 24-sided disk cores of radius 1, an axle of radius 0.2 with 12 sides, two tapered 16-tooth rings at z = ±1.5, tooth half depth 0.125, tooth radial half extent 0.11, base half width 0.09, tip half width 0.06, and shaft separation (2,1,0). One body carries both rings and the axle, as in the original sample. The test substitutes a specified synthetic bench inertia and our torque-controlled motor, not the sample's lift load and speed motor. It does not claim exact manufacturer geometry, gear efficiency, backlash or hardware validation. No invented gears are inserted into Microduck.

## Upstream license

MIT License

Copyright (c) 2026 Erin Catto

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

