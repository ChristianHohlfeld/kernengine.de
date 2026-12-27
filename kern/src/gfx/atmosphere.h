#pragma once

namespace kern::detail {

// Linear radiance of the participating medium. The source term is shared
// by opaque and transparent geometry and the horizon of the sky pass.
inline constexpr const char* kAtmosphere = R"GLSL(
vec3 airRadiance(vec3 fog, vec3 sun, float scatter, float mu, float visibility) {
  // Henyey-Greenstein phase function with g = 0.68.
  float den = 1.4624 - 1.36 * clamp(mu, -1.0, 1.0);
  float phase = 0.5376 * inversesqrt(den) / den;
  vec3 ambient = srgbToLinear(fog);
  return ambient * (0.42 + 0.58 * visibility) + sun * (scatter * visibility * (0.034 + 0.088 * phase));
}
)GLSL";

}  // namespace kern::detail
