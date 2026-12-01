// Physical mass data for rigid bodies. Independent of Box3D and robot morphology.
#pragma once
#include "kern/math/math.h"
#include <algorithm>
#include <cmath>

namespace kern::physics {

// I is the full symmetric inertia tensor about the centre of mass, in kg m^2.
// A valid body has I positive definite and C = trace(I)/2 * E - I positive
// semidefinite (C is the second mass moment). The latter enforces the triangle
// inequalities for the principal moments, including non-diagonal tensors.
// Normalize first: no absolute tolerance in kg m^2 that would depend on scale.
inline bool valid_mass_properties(f32 mass, Vec3 center, const f32 I[6]) {
  if (!I || !std::isfinite(mass) || !(mass > 0) ||
      !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)) return false;
  f64 scale = 0;
  for (int i = 0; i < 6; ++i) {
    if (!std::isfinite(I[i])) return false;
    scale = std::max(scale, std::fabs(static_cast<f64>(I[i])));
  }
  if (!(scale > 0)) return false;
  const f64 x=I[0]/scale, y=I[1]/scale, z=I[2]/scale;
  const f64 a=I[3]/scale, b=I[4]/scale, c=I[5]/scale;
  auto det = [](f64 x, f64 y, f64 z, f64 a, f64 b, f64 c) {
    return x*y*z + 2*a*b*c - x*c*c - y*b*b - z*a*a;
  };
  if (!(x > 0 && y > 0 && z > 0 && x*y-a*a > 0 && det(x,y,z,a,b,c) > 0)) return false;
  // Allow only rounding error from float asset data. Testing C + eps*E
  // checks all three principal moment inequalities in a rotation-independent way.
  constexpr f64 eps = 2e-6;
  const f64 h = (x+y+z)*0.5;
  const f64 X=h-x+eps, Y=h-y+eps, Z=h-z+eps;
  return X >= 0 && Y >= 0 && Z >= 0 &&
         X*Y >= a*a && X*Z >= b*b && Y*Z >= c*c &&
         det(X,Y,Z,-a,-b,-c) >= 0;
}

} // namespace kern::physics
