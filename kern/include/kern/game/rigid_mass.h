// Rigid mass aggregation for imported robot links. No solver modifications.
// All values are SI; inertia is about the centre of mass in the link's axes.
#pragma once
#include "kern/math/math.h"
#include <cmath>

namespace kern::game {

struct RigidMass {
  f32 mass = 0;
  Vec3 center;
  f32 inertia[6] = {}; // xx yy zz xy xz yz
};

// Merge a rigidly attached link B into A. b_origin and b_rotation describe B's
// frame in A's frame. Parallel-axis theorem, with a rotation of the full tensor.
// Preconditions: positive finite masses, physically valid tensors, unit quaternion.
// This is an asset operation, not a weld constraint or a mass-ratio correction.
inline RigidMass merge_rigid_mass(const RigidMass& a, const RigidMass& b, Vec3 b_origin, Quat b_rotation = {}) {
  const Vec3 bc = b_origin + b_rotation.rotate(b.center);
  const f64 m = static_cast<f64>(a.mass) + b.mass;
  RigidMass result;
  result.mass = static_cast<f32>(m);
  const f64 ca[3] = {a.center.x, a.center.y, a.center.z};
  const f64 cb[3] = {bc.x, bc.y, bc.z};
  f64 center[3];
  for (int i = 0; i < 3; ++i) center[i] = (a.mass * ca[i] + b.mass * cb[i]) / m;
  result.center = {static_cast<f32>(center[0]), static_cast<f32>(center[1]), static_cast<f32>(center[2])};
  const f64 ia[3][3] = {{a.inertia[0], a.inertia[3], a.inertia[4]},
                         {a.inertia[3], a.inertia[1], a.inertia[5]},
                         {a.inertia[4], a.inertia[5], a.inertia[2]}};
  const f64 ib[3][3] = {{b.inertia[0], b.inertia[3], b.inertia[4]},
                         {b.inertia[3], b.inertia[1], b.inertia[5]},
                         {b.inertia[4], b.inertia[5], b.inertia[2]}};
  const Vec3 x = b_rotation.rotate({1, 0, 0}), y = b_rotation.rotate({0, 1, 0}), z = b_rotation.rotate({0, 0, 1});
  const f64 r[3][3] = {{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}};
  f64 da[3], db[3], aa = 0, bb = 0;
  for (int i = 0; i < 3; ++i) {
    da[i] = ca[i] - center[i]; db[i] = cb[i] - center[i];
    aa += da[i] * da[i]; bb += db[i] * db[i];
  }
  constexpr int pairs[6][2] = {{0,0},{1,1},{2,2},{0,1},{0,2},{1,2}};
  for (int k = 0; k < 6; ++k) {
    const int i = pairs[k][0], j = pairs[k][1];
    f64 v = ia[i][j];
    for (int p = 0; p < 3; ++p)
      for (int q = 0; q < 3; ++q) v += r[i][p] * ib[p][q] * r[j][q];
    v += a.mass * ((i == j ? aa : 0.0) - da[i] * da[j]);
    v += b.mass * ((i == j ? bb : 0.0) - db[i] * db[j]);
    result.inertia[k] = static_cast<f32>(v);
  }
  return result;
}

} // namespace kern::game
