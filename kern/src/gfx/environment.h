#pragma once

namespace kern::detail {

// Both passes use world-space elevation, even when tracing in view space.
inline constexpr const char* kEnvironment = R"GLSL(
uniform vec3 uEnvZenith, uEnvHorizon, uEnvGround;
vec3 environmentIrradiance(float nz) {
  vec3 sky = mix(uEnvHorizon, uEnvZenith, 0.35);
  return mix(uEnvGround, sky, smoothstep(-1.0, 1.0, nz));
}
vec3 environmentReflection(float rz, float sharpness) {
  vec3 upper = mix(uEnvHorizon, uEnvZenith, clamp(rz, 0.0, 1.0) * sharpness);
  return mix(upper, uEnvGround, smoothstep(0.0, 0.45, -rz));
}
)GLSL";

}  // namespace kern::detail
