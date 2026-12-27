#pragma once

#include "kern/math/math.h"
#include "kern/core/dmath.h"

namespace kern::detail {

// Compute this once per view. The public fog colour is in display space.
inline Vec3 fog_radiance(Vec3 c) {
  auto channel = [](f32 v) { return v <= 0.04045f ? v / 12.92f : dm::pow((v + 0.055f) / 1.055f, 2.4f); };
  return {channel(c.x), channel(c.y), channel(c.z)};
}

// Linear radiance of the participating medium. The source term is shared
// by opaque and transparent geometry and the horizon of the sky pass.
inline constexpr const char* kAtmosphere = R"GLSL(
vec3 airRadiance(vec3 fog, vec3 sun, float scatter, float mu, float visibility) {
  // Henyey-Greenstein phase function with g = 0.68.
  float den = 1.4624 - 1.36 * clamp(mu, -1.0, 1.0);
  float phase = 0.5376 * inversesqrt(den) / den;
  return fog * (0.42 + 0.58 * visibility) + sun * (scatter * visibility * (0.034 + 0.088 * phase));
}
)GLSL";

}  // namespace kern::detail
