// Ground-Truth Ambient Occlusion, see passes.h.
//
// References:
//   Jimenez, Wu, Pesce, Jarabo: "Practical Real-Time Strategies for Accurate
//   Indirect Occlusion", SIGGRAPH 2016 course / Activision tech report.
//   Intel XeGTAO (MIT): https://github.com/GameTechDev/XeGTAO - slice and
//   horizon math, falloff, sample distribution and quality presets follow it.
#include <cmath>

#include "kern/gfx/passes.h"

namespace kern {

namespace {

constexpr f64 kSlowFrameMs = 27, kSlowForMs = 3500;

constexpr const char* kFullscreenVertex = R"GLSL(#version 300 es
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// Main pass: one AO texel per fragment, written as (visibility, view depth).
constexpr const char* kMain = R"GLSL(#version 300 es
precision highp float;
precision highp sampler2D;
uniform sampler2D tRadiance;
uniform sampler2D tDepth;   // hardware depth of the scene, full resolution
uniform vec2 uFullSize, uAoSize;
uniform vec4 uProj;         // P[0][0], P[1][1], P[2][2], P[3][2] of the GL perspective matrix
uniform float uRadius, uPower;
uniform int uSlices, uSteps;
uniform bool uGather;
layout(location=0) out vec4 o;
layout(location=1) out vec4 light;
const float PI = 3.14159265358979, HALF_PI = 1.57079632679490;

float viewDepth(float d) { return uProj.w / ((d * 2.0 - 1.0) + uProj.z); }
// Keep relative offsets on the depth grid. Never reconstruct a pixel centre from
// a texture address: the int -> float round trip lost the half pixel past 1024.
float depthAt(ivec2 p) { return texelFetch(tDepth, p, 0).r; }
// XeGTAO_FastACos (Lagarde): max error 0.0068 rad.
float fastAcos(float x) {
  float a = abs(x), r = (-0.156583 * a + HALF_PI) * sqrt(1.0 - a);
  return x >= 0.0 ? r : PI - r;
}
// 4x4 ordered pattern: every 4x4 block holds each slice rotation once, so the 4x4 denoise integrates it exactly.
float bayer(ivec2 p) {
  int i = (p.x & 3) + (p.y & 3) * 4;
  const float b[16] = float[16](0., 8., 2., 10., 12., 4., 14., 6., 3., 11., 1., 9., 15., 7., 13., 5.);
  return b[i];
}

void main() {
  light = vec4(0.0);
  // Every second depth pixel at half resolution, including the last pixel of an odd extent.
  float stride = uAoSize.x < uFullSize.x ? 2.0 : 1.0;
  vec2 pixel = floor(gl_FragCoord.xy) * stride;
  float d = depthAt(ivec2(pixel));
  if (d >= 1.0) { o = vec4(1.0, 65000.0, 0.0, 1.0); return; }
  float w = viewDepth(d);
  // Effect radius in AO pixels at this depth (capped: very close surfaces would sample the whole screen).
  float pxPerUnit = uProj.x * 0.5 * (uFullSize.x / stride) / w;
  float screenRadius = min(uRadius * pxPerUnit, uAoSize.y * 0.2);
  if (screenRadius < 1.5) { o = vec4(1.0, w, 0.0, 1.0); return; }

  vec2 stepXY = 2.0 / (uFullSize * uProj.xy);
  vec2 ray = (pixel + 0.5 - 0.5 * uFullSize) * stepXY;
  vec3 V = normalize(vec3(-ray, 1.0));

  // Hardware depth is affine on a plane. Use the smaller one-sided slope,
  // always pointing inwards at the border, then unproject the gradient once.
  ivec2 home = ivec2(pixel), last = ivec2(uFullSize) - 1;
  ivec2 prev = max(home - 1, ivec2(0)), next = min(home + 1, last);
  vec2 back = d - vec2(depthAt(ivec2(prev.x, home.y)), depthAt(ivec2(home.x, prev.y)));
  vec2 ahead = vec2(depthAt(ivec2(next.x, home.y)), depthAt(ivec2(home.x, next.y))) - d;
  float dx = home.x == 0 || (home.x < last.x && abs(ahead.x) < abs(back.x)) ? ahead.x : back.x;
  float dy = home.y == 0 || (home.y < last.y && abs(ahead.y) < abs(back.y)) ? ahead.y : back.y;
  vec2 slope = vec2(dx, dy) * (-2.0 * w / uProj.w) / stepXY;
  vec3 N = normalize(vec3(slope, 1.0 + dot(ray, slope)));

  float falloffMul = -1.0 / (0.615 * uRadius), falloffAdd = 1.0 / 0.615;
  float minS = 1.3 / screenRadius;

  ivec2 pix = ivec2(gl_FragCoord.xy);
  float sliceNoise = (bayer(pix) + 0.5) / 16.0;
  float stepNoise = fract((bayer(pix.yx) + 0.5) / 16.0 + 0.3125);

  ivec2 room = last - home;
  vec3 incoming = vec3(0.0);
  float visibility = 0.0, openVisibility = 0.0;
  for (int slice = 0; slice < uSlices; ++slice) {
    float phi = (float(slice) + sliceNoise) / float(uSlices) * PI;
    vec2 omega = vec2(cos(phi), sin(phi));
    vec3 dir = vec3(omega, 0.0);
    vec3 orthoDir = dir - dot(dir, V) * V;
    vec3 axis = normalize(cross(orthoDir, V));
    vec3 projN = N - axis * dot(N, axis);
    float projLen = length(projN);
    float signN = sign(dot(orthoDir, projN));
    float cosN = clamp(dot(projN, V) / max(projLen, 1e-5), 0.0, 1.0);
    float n = signN * fastAcos(cosN);
    float sinN = sin(n);
    float low0 = -sinN, low1 = sinN;
    float hc0 = low0, hc1 = low1;
    ivec2 hit0 = home, hit1 = home;
    for (int s = 0; s < uSteps; ++s) {
      float sn = fract(stepNoise + float(slice + s * uSteps) * 0.6180339887);
      float t = (float(s) + sn) / float(uSteps);
      t = t * t + minS;  // sample distribution power 2, skip the centre texel
      vec2 offset = round(t * omega * (screenRadius * stride));
      ivec2 delta = ivec2(offset);
      // A ray leaving the viewport has no sample. Never bend it along the border.
      ivec2 a = clamp(delta, -home, room), b = clamp(-delta, -home, room);
      float z0 = viewDepth(depthAt(home + a)), z1 = viewDepth(depthAt(home + b));
      vec2 dr = offset * stepXY;
      vec3 d0 = vec3(ray * (z0 - w) + dr * z0, w - z0);
      vec3 d1 = vec3(ray * (z1 - w) - dr * z1, w - z1);
      float l0 = dot(d0, d0), l1 = dot(d1, d1);
      float inv0 = inversesqrt(max(l0, 1e-10)), inv1 = inversesqrt(max(l1, 1e-10));
      float c0 = mix(low0, dot(d0, V) * inv0, clamp(l0 * inv0 * falloffMul + falloffAdd, 0.0, 1.0));
      float c1 = mix(low1, dot(d1, V) * inv1, clamp(l1 * inv1 * falloffMul + falloffAdd, 0.0, 1.0));
      if (a == delta && c0 > hc0) { hc0 = c0; hit0 = home + a; }
      if (b == -delta && c1 > hc1) { hc1 = c1; hit1 = home + b; }
    }
    float h0 = -fastAcos(clamp(hc1, -1.0, 1.0)), h1 = fastAcos(clamp(hc0, -1.0, 1.0));
    h0 = n + clamp(h0 - n, -HALF_PI, HALF_PI);
    h1 = n + clamp(h1 - n, -HALF_PI, HALF_PI);
    float arc0 = (cosN + 2.0 * h0 * sinN - cos(2.0 * h0 - n)) * 0.25;
    float arc1 = (cosN + 2.0 * h1 * sinN - cos(2.0 * h1 - n)) * 0.25;
    visibility += projLen * (arc0 + arc1);
    // Divide by the integral of the same slices with open horizons (n +/- pi/2).
    // This removes rotation-dependent darkening of clear surfaces at low sample counts.
    float openArc = cosN + n * sinN;
    openVisibility += projLen * openArc;
    // The part removed from either side of the open arc subtends the
    // horizon sample. Gather its outgoing radiance, not that of the sky
    // or a point behind it. Clamp isolated specular peaks before filtering.
    if (uGather) {
      float left = 0.5 * (openArc + HALF_PI * sinN);
      float right = openArc - left;
      if (hit0 != home && left > arc1)
        incoming += min(texelFetch(tRadiance, hit0, 0).rgb, vec3(4.0)) * (projLen * (left - arc1));
      if (hit1 != home && right > arc0)
        incoming += min(texelFetch(tRadiance, hit1, 0).rgb, vec3(4.0)) * (projLen * (right - arc0));
    }
  }
  // Square-root encoding preserves dim colours in the auxiliary RGBA8 target.
  if (uGather) light = vec4(sqrt(max(incoming, vec3(0.0)) / max(openVisibility, 1e-5)) * 0.5, 1.0);
  visibility = pow(clamp(visibility / max(openVisibility, 1e-5), 0.0, 1.0), uPower);
  o = vec4(max(visibility, 0.03), w, 0.0, 1.0);
}
)GLSL";

// Depth-aware 4x4 filter: removes the 4x4 slice pattern without bleeding across depth edges.
constexpr const char* kDenoise = R"GLSL(#version 300 es
precision highp float;
precision highp sampler2D;  // (visibility, view depth in metres): lowp, the GLSL ES default, is 8 bit within +-2
uniform sampler2D tAo, tLight;
uniform bool uGather;
layout(location=0) out vec4 o;
layout(location=1) out vec4 light;
void main() {
  light = vec4(0.0);
  vec3 radiance = vec3(0.0);
  ivec2 c = ivec2(gl_FragCoord.xy), last = textureSize(tAo, 0) - 1;
  vec2 centre = texelFetch(tAo, c, 0).rg;
  if (centre.g > 60000.0) { o = vec4(1.0, centre.g, 0.0, 1.0); return; }
  float tolerance = centre.g * 0.04 + 0.05, sum = 0.0, weights = 0.0;
  for (int y = -2; y < 2; ++y)
    for (int x = -2; x < 2; ++x) {
      ivec2 sampleAt = clamp(c + ivec2(x, y), ivec2(0), last);
      vec2 s = texelFetch(tAo, sampleAt, 0).rg;
      float wt = max(0.0, 1.0 - abs(s.g - centre.g) / tolerance);
      if (uGather) {
        vec3 encoded = texelFetch(tLight, sampleAt, 0).rgb;
        radiance += encoded * encoded * wt;
      }
      sum += s.r * wt;
      weights += wt;
    }
  if (uGather) light = vec4(sqrt(radiance / max(weights, 1e-4)), 1.0);
  o = vec4(weights > 1e-4 ? sum / weights : centre.r, centre.g, 0.0, 1.0);
}
)GLSL";

constexpr i32 kSlices[4] = {1, 2, 3, 9};
constexpr i32 kSteps[4] = {2, 2, 3, 3};

constexpr u32 RG = 0x8227, RG16F = 0x822F;

}  // namespace

void AmbientOcclusionPass::configure(const AoOptions& options) {
  options_ = options;
  options_.radius = std::isfinite(options.radius) && options.radius > 0.05f ? options.radius : 1.6f;
  options_.power = std::isfinite(options.power) && options.power > 0.1f ? options.power : 2.2f;
  if (static_cast<u8>(options_.quality) > static_cast<u8>(AoQuality::ultra)) options_.quality = AoQuality::medium;
  quality_ = options_.quality;
  half_ = options_.half_resolution;
  frame_avg_ = 16;
  last_frame_at_ = slow_since_ = 0;
}

bool AmbientOcclusionPass::init_programs() {
  if (!gl::has_extension("EXT_color_buffer_float") && !gl::has_extension("EXT_color_buffer_half_float")) {
    supported_ = false;
    return false;
  }
  if (!main_.build(kFullscreenVertex, kMain, "gtao") || !denoise_.build(kFullscreenVertex, kDenoise, "gtao denoise")) {
    supported_ = false;
    log(LogLevel::warn, "ambient occlusion disabled: %s", last_error());
    return false;
  }
  m_hdr_ = main_.location("tRadiance");
  m_gather_ = main_.location("uGather");
  d_light_ = denoise_.location("tLight");
  d_gather_ = denoise_.location("uGather");
  m_depth_ = main_.location("tDepth");
  m_full_ = main_.location("uFullSize");
  m_ao_size_ = main_.location("uAoSize");
  m_proj_ = main_.location("uProj");
  m_radius_ = main_.location("uRadius");
  m_power_ = main_.location("uPower");
  m_slices_ = main_.location("uSlices");
  m_steps_ = main_.location("uSteps");
  d_src_ = denoise_.location("tAo");
  vao_ = gl::createVertexArray();
  initialised_ = true;
  return true;
}

void AmbientOcclusionPass::free_targets() {
  for (Target* t : {&a_, &b_}) {
    if (t->bounce) gl::deleteTexture(t->bounce);
    if (t->texture) gl::deleteTexture(t->texture);
    if (t->framebuffer) gl::deleteFramebuffer(t->framebuffer);
    *t = Target{};
  }
}

bool AmbientOcclusionPass::resize(i32 w, i32 h) {
  if (w == a_.w && h == a_.h && a_.framebuffer) return true;
  free_targets();
  for (Target* t : {&a_, &b_}) {
    t->w = w;
    t->h = h;
    t->texture = gl::createTexture();
    gl::bindTexture(gl::TEXTURE_2D, t->texture);
    gl::texImage2D(gl::TEXTURE_2D, 0, static_cast<i32>(RG16F), w, h, RG, gl::HALF_FLOAT, nullptr, 0);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::NEAREST);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::NEAREST);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
    t->framebuffer = gl::createFramebuffer();
    gl::bindFramebuffer(gl::FRAMEBUFFER, t->framebuffer);
    gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, t->texture, 0);
    if (gl::checkFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) {
      gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
      free_targets();
      supported_ = false;
      log(LogLevel::warn, "ambient occlusion disabled: RG16F target unsupported");
      return false;
    }
  }
  gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
  gl::bindTexture(gl::TEXTURE_2D, 0);
  return true;
}

bool AmbientOcclusionPass::compute(u32 depth, i32 width, i32 height, const Mat4& projection, f64 now) {
  return compute_scene(depth, width, height, projection, now, 0);
}

// Lazy sidecars. Keep the public RG16F visibility/depth pair and reuse
// the two existing raster passes, resolutions and bilateral weights.
bool AmbientOcclusionPass::attach_bounce() {
  if (!bounce_supported_) return false;
  if (b_.bounce) return true;
  for (Target* t : {&a_, &b_}) {
    t->bounce = gl::createTexture();
    gl::bindTexture(gl::TEXTURE_2D, t->bounce);
    gl::texImage2D(gl::TEXTURE_2D, 0, gl::RGBA8, t->w, t->h, gl::RGBA, gl::UNSIGNED_BYTE, nullptr, 0);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::NEAREST);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::NEAREST);
    gl::bindFramebuffer(gl::FRAMEBUFFER, t->framebuffer);
    gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT1, gl::TEXTURE_2D, t->bounce, 0);
    if (!t->bounce || gl::checkFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) {
      for (Target* u : {&a_, &b_}) {
        gl::bindFramebuffer(gl::FRAMEBUFFER, u->framebuffer);
        gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT1, gl::TEXTURE_2D, 0, 0);
        if (u->bounce) gl::deleteTexture(u->bounce);
        u->bounce = 0;
      }
      bounce_supported_ = false;
      return false;
    }
  }
  return true;
}

bool AmbientOcclusionPass::compute_scene(u32 depth, i32 width, i32 height, const Mat4& projection, f64 now, u32 hdr) {
  gathered_ = false;
  if (!options_.enabled || !(options_.radius > 0) || !supported_ || !depth || width < 4 || height < 4) return false;
  if (!initialised_ && !init_programs()) return false;

  // Conservative hysteresis: shed a step after 3.5 s of overload. Restore
  // one after 10 s of sustained headroom, never beyond the selected profile.
  const f64 dt = now - last_frame_at_;
  if (!options_.adaptive || last_frame_at_ <= 0 || dt <= 0 || dt > 1000) {
    frame_avg_ = 16;
    slow_since_ = 0;
  } else {
    // A very slow sequence still counts. Limit the effect of a single
    // stall, and use the same pause boundary as the frame controller.
    frame_avg_ += (min_of(dt, 100.0) - frame_avg_) * 0.05;
    const bool lower = frame_avg_ > kSlowFrameMs && (quality_ != AoQuality::low || !half_);
    const bool raise = frame_avg_ < 18 && (quality_ != options_.quality || half_ != options_.half_resolution);
    // Sign records which direction we are timing. A switch starts a new window.
    if (!lower && !raise) slow_since_ = 0;
    else if (lower && slow_since_ <= 0) slow_since_ = now;
    else if (raise && slow_since_ >= 0) slow_since_ = -now;
    else if (now - std::abs(slow_since_) >= (lower ? kSlowForMs : 10000)) {
      if (lower) {
        if (quality_ != AoQuality::low) quality_ = static_cast<AoQuality>(static_cast<u8>(quality_) - 1);
        else half_ = true;
      } else if (half_ != options_.half_resolution) half_ = options_.half_resolution;
      else quality_ = static_cast<AoQuality>(static_cast<u8>(quality_) + 1);
      slow_since_ = 0;
      frame_avg_ = 16;
    }
  }
  last_frame_at_ = now;

  const i32 w = half_ ? max_of(1, (width + 1) / 2) : width, h = half_ ? max_of(1, (height + 1) / 2) : height;
  if (!resize(w, h)) return false;
  full_w_ = width;
  full_h_ = height;
  const i32 q = static_cast<i32>(quality_);
  gl::activeTexture(gl::TEXTURE0);
  gathered_ = hdr && q > 0 && attach_bounce();
  const u32 buffers[] = {gl::COLOR_ATTACHMENT0, gl::COLOR_ATTACHMENT1};

  gl::disable(gl::DEPTH_TEST);
  gl::disable(gl::BLEND);
  gl::disable(gl::CULL_FACE);
  gl::disable(gl::SCISSOR_TEST);
  gl::depthMask(0);
  gl::bindVertexArray(vao_);
  gl::viewport(0, 0, w, h);

  gl::bindFramebuffer(gl::FRAMEBUFFER, a_.framebuffer);
  gl::drawBuffers(buffers, gathered_ ? 2 : 1);
  gl::activeTexture(gl::TEXTURE0 + 7);
  gl::bindTexture(gl::TEXTURE_2D, gathered_ ? hdr : depth);
  gl::activeTexture(gl::TEXTURE0);
  gl::bindTexture(gl::TEXTURE_2D, depth);
  main_.use();
  gl::uniform1i(m_hdr_, 7);
  gl::uniform1i(m_gather_, gathered_ ? 1 : 0);
  gl::uniform1i(m_depth_, 0);
  gl::uniform2f(m_full_, static_cast<f32>(width), static_cast<f32>(height));
  gl::uniform2f(m_ao_size_, static_cast<f32>(w), static_cast<f32>(h));
  gl::uniform4f(m_proj_, projection.m[0], projection.m[5], projection.m[10], projection.m[14]);
  gl::uniform1f(m_radius_, options_.radius);
  gl::uniform1f(m_power_, options_.power);
  gl::uniform1i(m_slices_, kSlices[q]);
  gl::uniform1i(m_steps_, kSteps[q]);
  gl::drawArrays(gl::TRIANGLES, 0, 3);

  gl::bindFramebuffer(gl::FRAMEBUFFER, b_.framebuffer);
  gl::drawBuffers(buffers, gathered_ ? 2 : 1);
  gl::activeTexture(gl::TEXTURE0 + 7);
  gl::bindTexture(gl::TEXTURE_2D, gathered_ ? a_.bounce : depth);
  gl::activeTexture(gl::TEXTURE0);
  gl::bindTexture(gl::TEXTURE_2D, a_.texture);
  denoise_.use();
  gl::uniform1i(d_light_, 7);
  gl::uniform1i(d_gather_, gathered_ ? 1 : 0);
  gl::uniform1i(d_src_, 0);
  gl::drawArrays(gl::TRIANGLES, 0, 3);

  gl::activeTexture(gl::TEXTURE0 + 7);
  gl::bindTexture(gl::TEXTURE_2D, 0);
  gl::activeTexture(gl::TEXTURE0);
  gl::bindTexture(gl::TEXTURE_2D, 0);
  gl::bindVertexArray(0);
  gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
  gl::depthMask(1);
  return true;
}

void AmbientOcclusionPass::destroy(bool contextLost) {
  bounce_supported_ = true;
  if (!contextLost) {
    free_targets();
    if (vao_) gl::deleteVertexArray(vao_);
  } else {
    a_ = b_ = Target{};
  }
  vao_ = 0;
  main_.destroy(contextLost);
  denoise_.destroy(contextLost);
  initialised_ = false;
  supported_ = true;
}

}  // namespace kern
