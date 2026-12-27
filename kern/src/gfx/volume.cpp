#include "kern/gfx/renderer.h"

namespace kern {
namespace {

constexpr const char* kVertex = R"GLSL(#version 300 es
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

constexpr const char* kIntegrate = R"GLSL(#version 300 es
precision highp float;
precision highp sampler2DShadow;
uniform sampler2DShadow uMap;
uniform mat4 uToLight;
uniform vec4 uGrid;
uniform vec4 uMedium; // view range, density, height falloff, eye height
uniform vec3 uUp;     // world z projected onto the scaled ray basis
out vec4 integral;
void main() {
  vec2 uv = gl_FragCoord.xy / uGrid.xy;
  int start = int(uv.x) * 3;
  vec3 ray = vec3(fract(uv.x) * 2.0 - 1.0, uv.y * 2.0 - 1.0, -1.0);
  vec3 origin = uToLight[3].xyz * 0.5 + 0.5;
  vec3 stepLight = (mat3(uToLight) * ray) * 0.5;
  float dz = dot(ray, uUp);
  float extinction = uMedium.y * length(vec3(ray.xy * uGrid.zw, -1.0));
  float blocked = 0.0, weight = 0.0, transmittance = 1.0;
  vec4 samples = vec4(0.0);
  // Midpoint integration. The same quadrature nodes are shared by all
  // tiles. Each interval contributes only its surviving optical energy.
  for (int k = 1; k <= 12; ++k) {
    if (k > start + 3) break;
    float t0 = float((k-1)*(k-1)) * (uMedium.x / 144.0);
    float dt = float(2*k-1) * (uMedium.x / 576.0);
    for (int j = 0; j < 4; ++j) {
      float t = t0 + (float(j) + 0.5) * dt;
      vec3 p = origin + stepLight * t;
      float sigma = extinction * exp(-uMedium.z * max(0.0, uMedium.w + dz * t));
      float dw = transmittance * (1.0 - exp(-sigma * dt));
      if (all(greaterThan(p, vec3(0.0))) && all(lessThan(p, vec3(1.0))))
        blocked += dw * (1.0 - textureLod(uMap, p, 0.0));
      weight += dw;
      transmittance -= dw;
    }
    if (k >= start) samples[k - start] = blocked / max(weight, 1e-6);
  }
  integral = samples;
}
)GLSL";

}  // namespace

bool Renderer::SunVolume::update(i32 width, i32 height, const Mat4& view, const Mat4& projection, Vec3 eye,
                       const SunShadowMap& shadow, f32 range, f32 density, f32 falloff, bool reused) {
  if (failed_) return false;
  if (!vao_) {
    if (!program_.build(kVertex, kIntegrate, "sun volume")) { failed_ = true; return false; }
    map_ = program_.location("uMap");
    transform_ = program_.location("uToLight");
    grid_ = program_.location("uGrid");
    medium_ = program_.location("uMedium");
    up_ = program_.location("uUp");
    vao_ = gl::createVertexArray();
    fbo_ = gl::createFramebuffer();
    texture_ = gl::createTexture();
    if (!vao_ || !fbo_ || !texture_) { failed_ = true; return false; }
  }
  const i32 w = min_of(192, (width + 9) / 10), h = min_of(108, (height + 9) / 10);
  Mat4 basis = Mat4::translate(eye);
  for (int j = 0; j < 3; ++j) {
    basis.m[j] = view.m[4 * j] / projection.m[0];
    basis.m[j + 4] = view.m[4 * j + 1] / projection.m[5];
    basis.m[j + 8] = view.m[4 * j + 2];
  }
  const Mat4 transform = shadow.matrix() * basis;
  const Vec4 medium{range, density, falloff, eye.z};
  const Vec3 up{basis.m[2], basis.m[6], basis.m[10]};
  if (reused && ready_ && w == w_ && h == h_ &&
      std::memcmp(&transform, &last_transform_, sizeof transform) == 0 &&
      std::memcmp(&medium, &last_medium_, sizeof medium) == 0 &&
      std::memcmp(&up, &last_up_, sizeof up) == 0) return true;
  gl::bindFramebuffer(gl::FRAMEBUFFER, fbo_);
  gl::activeTexture(gl::TEXTURE0);
  if (w != w_ || h != h_) {
    gl::bindTexture(gl::TEXTURE_2D, texture_);
    gl::texImage2D(gl::TEXTURE_2D, 0, gl::RGBA8, w * 4, h, gl::RGBA, gl::UNSIGNED_BYTE, nullptr, 0);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
    gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, texture_, 0);
    if (gl::checkFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) {
      gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
      failed_ = true;
      return false;
    }
    w_ = w;
    h_ = h;
  }
  gl::viewport(0, 0, w * 4, h);
  gl::disable(gl::DEPTH_TEST);
  gl::disable(gl::CULL_FACE);
  gl::disable(gl::SCISSOR_TEST);
  gl::disable(gl::BLEND);
  gl::bindTexture(gl::TEXTURE_2D, shadow.depth_texture());
  gl::bindVertexArray(vao_);
  program_.use();
  gl::uniform1i(map_, 0);
  gl::uniformMatrix4fv(transform_, transform.m, 1);
  gl::uniform4f(grid_, static_cast<f32>(w), static_cast<f32>(h), 1 / projection.m[0], 1 / projection.m[5]);
  gl::uniform4f(medium_, range, density, falloff, eye.z);
  gl::uniform3f(up_, up.x, up.y, up.z);
  gl::drawArrays(gl::TRIANGLES, 0, 3);
  gl::bindVertexArray(0);
  gl::bindTexture(gl::TEXTURE_2D, 0);
  gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
  last_transform_ = transform;
  last_medium_ = medium;
  last_up_ = up;
  ready_ = true;
  return true;
}

void Renderer::SunVolume::destroy(bool context_lost) {
  if (!context_lost) {
    if (vao_) gl::deleteVertexArray(vao_);
    if (texture_) gl::deleteTexture(texture_);
    if (fbo_) gl::deleteFramebuffer(fbo_);
  }
  program_.destroy(context_lost);
  texture_ = vao_ = fbo_ = 0;
  w_ = h_ = 0;
  ready_ = failed_ = false;
}

}  // namespace kern
