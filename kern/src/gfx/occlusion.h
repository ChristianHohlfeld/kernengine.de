#pragma once

namespace kern::detail {

// Used by both the forward composite and deferred lighting. Only the
// forward composite consumes screen-space bounce radiance.
inline constexpr const char* kOcclusion = R"GLSL(
uniform sampler2D tAo, tDepth;
uniform vec2 uAoScale;
uniform vec4 uProj;  // P[0][0], P[1][1], P[2][2], P[3][2]
// GTAO visibility at a scene pixel: depth-aware bilinear upsample (texels of another surface get no weight).
vec3 bounceAt(ivec2 p) {
#ifdef KERN_LIGHT_PASS
  return vec3(0.0);
#else
  if ((uEffects & 8) == 0) return vec3(0.0);
  vec3 encoded = texelFetch(tBounce, p, 0).rgb;
  return 4.0 * encoded * encoded;
#endif
}
float aoVisibility(ivec2 px, out vec3 incoming) {
  if (uAoScale.x == 1.0) {
    incoming = bounceAt(px);
    return texelFetch(tAo, px, 0).r;
  }
  incoming = vec3(0.0);
  float w = uProj.w / ((texelFetch(tDepth, px, 0).r * 2.0 - 1.0) + uProj.z);
  // At half resolution AO texel i represents scene texel 2*i, even for odd sizes.
  ivec2 b = px / 2, last = textureSize(tAo, 0) - 1;
  vec2 f = vec2(px & ivec2(1)) * 0.5;
  float tolerance = w * 0.03 + 0.03, sum = 0.0, weights = 0.0;
  for (int j = 0; j < 2; ++j)
    for (int i = 0; i < 2; ++i) {
      ivec2 tap = clamp(b + ivec2(i, j), ivec2(0), last);
      vec2 s = texelFetch(tAo, tap, 0).rg;
      float wt = ((i == 0 ? 1.0 - f.x : f.x) * (j == 0 ? 1.0 - f.y : f.y) + 1e-3) * max(0.0, 1.0 - abs(s.g - w) / tolerance);
      incoming += bounceAt(tap) * wt;
      sum += s.r * wt;
      weights += wt;
    }
  incoming /= max(weights, 1e-5);
  return weights > 1e-5 ? sum / weights : 1.0;
}
// Multi-bounce fit of GTAO (Jimenez et al. 2016): bright albedo regains light bounced between occluders.
vec3 aoMultiBounce(float v, vec3 albedo) {
  vec3 a = 2.0404 * albedo - 0.3324, b = -4.7951 * albedo + 0.6417, c = 2.7552 * albedo + 0.6903;
  return max(vec3(v), ((v * a + b) * v + c) * v);
}
)GLSL";

}  // namespace kern::detail
