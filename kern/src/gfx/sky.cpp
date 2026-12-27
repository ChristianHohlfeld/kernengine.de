#include <cmath>
#include <string>

#include "kern/gfx/passes.h"
#include "kern/gfx/shader.h"
#include "atmosphere.h"

namespace kern {

namespace {

constexpr const char* kSkyVertex = R"GLSL(#version 300 es
precision highp float;
uniform vec3 uForward, uRight, uUp;
uniform vec2 uTanHalf, uSkew;
out vec3 vDir;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vec2 ndc = p * 2.0 - 1.0;
  // the eye's own frustum (an XR eye's is asymmetric): x / -z = (ndc.x + P[2][0]) / P[0][0]
  vDir = uForward + (ndc.x + uSkew.x) * uTanHalf.x * uRight + (ndc.y + uSkew.y) * uTanHalf.y * uUp;
  gl_Position = vec4(ndc, 1.0, 1.0);   // far plane: only uncovered pixels pass LEQUAL
}
)GLSL";

constexpr const char* kSkyFragmentHead = R"GLSL(#version 300 es
precision highp float;
in vec3 vDir;
uniform float uNight, uSunUp, uTime, uClouds, uExposure, uBlastAge;
uniform vec3 uSun, uMoon, uBlastDir;
uniform vec2 uWind;
uniform vec3 uFogColor, uSunColor, uSunLight;
uniform float uFogSunScatter, uFogHorizon;
uniform bool uHeightFog;
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outHdr;
layout(location=2) out vec4 outAo;  // scene target: no indirect share (WebGL needs every draw buffer written)
float h21(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
// the lattice wraps every 289 cells: the hash only ever sees small numbers (far out and late in the
// day the clouds stay smooth - no blocky seams from lost float precision), and the noise is still continuous
vec2 wrap289(vec2 i) { return i - floor(i / 289.0) * 289.0; }
float vnoise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  vec2 a = wrap289(i), b = wrap289(i + vec2(1.0));
  return mix(mix(h21(a), h21(vec2(b.x, a.y)), f.x), mix(h21(vec2(a.x, b.y)), h21(b), f.x), f.y);
}
float fbm(vec2 p) {
  float a = 0.5, s = 0.0;
  for (int i = 0; i < 5; i++) { s += a * vnoise(p); p = p * 2.03 + vec2(17.1, 9.3); a *= 0.5; }
  return s;
}
)GLSL";

constexpr const char* kSkyFragmentMain = R"GLSL(
void main() {
  vec3 d = normalize(vDir);
  float h = max(d.z, 0.0);
  vec3 s = normalize(uSun);
  float mu = max(dot(d, s), 0.0);
  // Approximate optical air mass, Rayleigh extinction and forward
  // scattering. The solar spectrum reddens along the grazing path.
  float dusk = 1.0 - smoothstep(0.0, 0.42, abs(s.z));
  float air = inversesqrt(0.016 + h * h);
  vec3 beta = vec3(0.065, 0.145, 0.33);
  vec3 transmittance = exp(-beta * air);
  vec3 solar = exp(-beta * (inversesqrt(0.008 + max(0.0, s.z) * max(0.0, s.z)) - 1.0));
  float angle = dot(d, s);
  float mie = 1.64 - 1.6 * angle;
  vec3 scatter = (1.0 - transmittance) * (1.0 + angle * angle) * vec3(0.82, 1.04, 1.36);
  vec3 hor = mix(vec3(0.58, 0.78, 1.0), vec3(0.022, 0.036, 0.085), uNight);
  vec3 col = scatter * (1.0 - 0.64 * dusk) + solar * (0.024 * air + 0.022 * inversesqrt(mie) / mie);
  col += dusk * vec3(1.0, 0.29, 0.075) * exp(-6.0 * h) * (0.28 + 1.3 * mu);
  col = mix(col, mix(hor, vec3(0.002, 0.006, 0.022), sqrt(h)), uNight);
  col += solar * smoothstep(0.99988, 0.99999, mu) * 32.0 * uSunUp;
  if (uNight > 0.01) {
    vec3 m = normalize(uMoon);
    float mm = max(dot(d, m), 0.0);
    col += uNight * (vec3(0.55, 0.65, 0.9) * pow(mm, 24.0) * 0.12 + vec3(0.9, 0.94, 1.0) * smoothstep(0.99989, 0.99993, mm) * 2.8);
    vec2 sp = vec2(atan(d.y, d.x) * 90.0, asin(clamp(d.z, 0.0, 1.0)) * 120.0);
    vec2 cell = floor(sp);
    float r = h21(cell);
    // Keep a small star footprint and suppress it in the bright twilight haze.
    float radius = 0.085 + 0.12 * h21(cell + 17.0);
    float star = step(0.985, r) * (1.0 - smoothstep(0.0, radius, length(fract(sp) - 0.5)));
    star *= smoothstep(0.55, 1.0, uNight) * (0.55 + 0.25 * sin(uTime * 1.2 + r * 40.0));
    col += uNight * vec3(0.9, 0.95, 1.0) * star * smoothstep(0.05, 0.3, d.z) * 0.9;
  }
  if (uClouds > 0.5 && d.z > 0.02) {
    vec2 uv = d.xy / (d.z + 0.12) * 1.6 + uWind * uTime;
    if (uBlastAge > 0.0) {
      vec3 b = normalize(uBlastDir);
      float ang = acos(clamp(dot(normalize(vec3(d.xy, 0.0)), normalize(vec3(b.xy, 0.0))), -1.0, 1.0));
      float push = uBlastAge * 0.35 * exp(-ang * 1.4);
      uv += normalize(d.xy - b.xy + 1e-4) * push;
    }
    float c = fbm(uv * 1.3);
    float cov = smoothstep(0.45, 0.70, c) * smoothstep(0.02, 0.22, d.z);
    if (cov > 0.0) {
      // Directional self-shadow on the cloud layer, bright thin edges
      // towards the light and a cooler, optically dense base.
      float ahead = fbm(uv * 1.3 + s.xy * 0.16);
      float lit = smoothstep(-0.15, 0.22, c - ahead + 0.55 - c * 0.92);
      float rim = (1.0 - cov) * pow(mu, 8.0);
      vec3 cc = mix(vec3(0.19, 0.26, 0.39), vec3(0.052, 0.043, 0.092), dusk);
      cc += solar * (lit * 1.52 + rim * 2.4) * uSunUp;
      cc = mix(cc, vec3(0.012, 0.020, 0.046) * (0.72 + lit), uNight);
      col = mix(col, cc, cov);
    }
  }
  col = mix(col, hor * 0.92, (1.0 - smoothstep(-0.2, 0.0, d.z)));
  if (uHeightFog && uFogHorizon > 0.0) {
    vec3 haze = airRadiance(uFogColor, uSunColor, uFogSunScatter, dot(d, normalize(uSunLight)), 1.0);
    col = mix(col, haze, uFogHorizon * (1.0 - smoothstep(-0.02, 0.16, d.z)));
  }
  outHdr = vec4(max(col, vec3(0.0)), 1.0);
  vec3 ldr = linearToSrgb(acesFilmic(col));
  if (!uHeightFog && uFogHorizon > 0.0) {
    // The horizon dissolves into the scene fog (same colour, same sun glow), so fogged
    // buildings melt into the sky instead of standing against a different colour.
    vec3 fogColor = uFogColor;
    if (uFogSunScatter > 0.0)
      fogColor = mix(fogColor, linearToSrgb(acesFilmic(uSunColor * 0.45)), uFogSunScatter * pow(max(dot(d, normalize(uSunLight)), 0.0), 8.0));
    ldr = mix(ldr, fogColor, uFogHorizon * (1.0 - smoothstep(-0.02, 0.16, d.z)));
  }
  outColor = vec4(ldr, 1.0);
  outAo = vec4(0.0);
}
)GLSL";

}  // namespace

bool SkyPass::init() {
  std::string fragment = kSkyFragmentHead;
  fragment += kGlslToneMap;
  fragment += detail::kAtmosphere;
  fragment += kSkyFragmentMain;
  if (!program_.build(kSkyVertex, fragment, "sky")) return false;
  u_forward_ = program_.location("uForward");
  u_right_ = program_.location("uRight");
  u_up_ = program_.location("uUp");
  u_tan_half_ = program_.location("uTanHalf");
  u_skew_ = program_.location("uSkew");
  u_night_ = program_.location("uNight");
  u_sun_up_ = program_.location("uSunUp");
  u_time_ = program_.location("uTime");
  u_clouds_ = program_.location("uClouds");
  u_exposure_ = program_.location("uExposure");
  u_blast_age_ = program_.location("uBlastAge");
  u_sun_ = program_.location("uSun");
  u_moon_ = program_.location("uMoon");
  u_blast_dir_ = program_.location("uBlastDir");
  u_wind_ = program_.location("uWind");
  u_fog_color_ = program_.location("uFogColor");
  u_sun_color_ = program_.location("uSunColor");
  u_sun_light_ = program_.location("uSunLight");
  u_fog_sun_scatter_ = program_.location("uFogSunScatter");
  u_height_fog_ = program_.location("uHeightFog");
  u_fog_horizon_ = program_.location("uFogHorizon");
  vao_ = gl::createVertexArray();
  cache_.reset();
  return true;
}

void SkyPass::destroy(bool contextLost) {
  if (vao_ && !contextLost) gl::deleteVertexArray(vao_);
  vao_ = 0;
  program_.destroy(contextLost);
  cache_.reset();
}

void SkyPass::draw(const Camera& camera, f32 aspect, const SkyState& state, f32 exposure, f64 time_seconds,
                   const SkyAtmosphere& atmosphere) {
  if (!program_.valid()) return;
  const Vec3 forward = normalize(camera.target - camera.eye, {0, 1, 0});
  Vec3 right = cross(forward, camera.up);
  right = length(right) > 1e-9f ? normalize(right) : normalize(cross(forward, Vec3{0, 1, 0}), Vec3{1, 0, 0});
  const Vec3 up = cross(right, forward);
  const f32 t = std::tan(camera.fov * 0.5f);
  const Vec3 sun = normalize(state.sun, {-0.45f, -0.52f, 0.72f});

  gl::enable(gl::DEPTH_TEST);
  gl::depthFunc(gl::LEQUAL);
  gl::depthMask(0);
  gl::disable(gl::BLEND);
  gl::disable(gl::CULL_FACE);
  program_.use();
  gl::bindVertexArray(vao_);
  cache_.set_vec3(u_forward_, forward);
  cache_.set_vec3(u_right_, right);
  cache_.set_vec3(u_up_, up);
  if (camera.has_projection && std::fabs(camera.projection.m[0]) > 1e-6f && std::fabs(camera.projection.m[5]) > 1e-6f) {
    // a given projection (WebXR eye): its half-angles and its off-centre
    const f32* m = camera.projection.m;
    cache_.set_vec2(u_tan_half_, 1.0f / m[0], 1.0f / m[5]);
    cache_.set_vec2(u_skew_, m[8], m[9]);
  } else {
    cache_.set_vec2(u_tan_half_, t * (aspect > 0 ? aspect : 1), t);
    cache_.set_vec2(u_skew_, 0, 0);
  }
  cache_.set_float(u_night_, clamp(state.night, 0.0f, 1.0f));
  cache_.set_float(u_sun_up_, clamp(0.5f + 12.0f * sun.z, 0.0f, 1.0f));
  cache_.set_float(u_time_, static_cast<f32>(std::fmod(time_seconds, 3600.0)));
  cache_.set_float(u_clouds_, state.clouds ? 1.0f : 0.0f);
  cache_.set_float(u_exposure_, exposure);
  cache_.set_float(u_blast_age_, state.blast_age);
  cache_.set_vec3(u_sun_, sun);
  cache_.set_vec3(u_moon_, normalize(state.moon, {0.4f, 0.5f, 0.76f}));
  cache_.set_vec3(u_blast_dir_, state.blast_direction);
  cache_.set_vec2(u_wind_, state.wind.x, state.wind.y);
  cache_.set_int(u_height_fog_, height_fog_ ? 1 : 0);
  cache_.set_float(u_fog_horizon_, atmosphere.horizon);
  if (atmosphere.horizon > 0) {
    cache_.set_vec3(u_fog_color_, height_fog_ ? detail::fog_radiance(atmosphere.fog_color) : atmosphere.fog_color);
    cache_.set_vec3(u_sun_color_, atmosphere.sun_color);
    cache_.set_vec3(u_sun_light_, atmosphere.sun_direction);
    cache_.set_float(u_fog_sun_scatter_, atmosphere.sun_scatter);
  }
  gl::drawArrays(gl::TRIANGLES, 0, 3);
  gl::bindVertexArray(0);
  gl::depthMask(1);
}

}  // namespace kern
