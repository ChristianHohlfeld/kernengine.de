#pragma once

namespace kern::detail {

// Both passes use world-space elevation, even when tracing in view space.
inline constexpr const char* kEnvironment = R"GLSL(
vec3 decodeNormal(vec3 rgb) {
  vec3 bytes = floor(rgb * 255.0 + 0.5);
  vec2 q = bytes.xy * 16.0 + vec2(mod(bytes.z, 16.0), floor(bytes.z / 16.0));
  vec2 oct = q * (2.0 / 4095.0) - 1.0;
  vec3 n = vec3(oct, 1.0 - dot(abs(oct), vec2(1.0)));
  n.xy -= clamp(-n.z, 0.0, 1.0) * mix(vec2(-1.0), vec2(1.0), step(vec2(0.0), n.xy));
  return normalize(n);
}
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
