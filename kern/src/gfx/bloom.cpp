#include <string>

#include "kern/gfx/passes.h"
#include "kern/gfx/shader.h"
#include "environment.h"

namespace kern {

namespace {

constexpr f64 kDisableFrameMs = 27, kDisableAfterMs = 3500;
constexpr f32 kStrengthNear = 0.13f, kStrengthWide = 0.08f, kThreshold = 0.88f;

constexpr const char* kFullscreenVertex = R"GLSL(#version 300 es
out vec2 vUv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vUv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// highp samplers: the scene's HDR copy holds values far above 2, which the GLSL ES default (lowp)
// clamps and quantises on mobile GPUs.
constexpr const char* kHead = "#version 300 es\nprecision highp float;\nprecision highp sampler2D;\nin vec2 vUv;\nout vec4 o;\n";

constexpr const char* kBright = R"GLSL(
uniform sampler2D tSrc;
uniform float uThreshold;
void main() {
  vec3 c = max(texture(tSrc, vUv).rgb, 0.0);
  float m = max(c.r, max(c.g, c.b));
  o = vec4(c * smoothstep(uThreshold, uThreshold + 0.35, m), 1.0);
}
)GLSL";

constexpr const char* kBlur = R"GLSL(
uniform sampler2D tSrc;
uniform vec2 uDir;
void main() {
  vec3 c = texture(tSrc, vUv).rgb * 0.2270;
  c += texture(tSrc, vUv + uDir * 1.3846).rgb * 0.3162;
  c += texture(tSrc, vUv - uDir * 1.3846).rgb * 0.3162;
  c += texture(tSrc, vUv + uDir * 3.2308).rgb * 0.0703;
  c += texture(tSrc, vUv - uDir * 3.2308).rgb * 0.0703;
  o = vec4(c, 1.0);
}
)GLSL";

constexpr const char* kCopy = "uniform sampler2D tSrc;\nvoid main() { o = vec4(texture(tSrc, vUv).rgb, 1.0); }\n";

constexpr const char* kCombine = R"GLSL(
uniform sampler2D tScene, tHdr, tB1, tB2, tAoShare;
uniform sampler2D tAo, tDepth, tBounce;
uniform float uS1, uS2;
uniform int uGrade, uEffects;  // 1: AO, 2: edge filter, 4: reflection trace, 8: diffuse bounce, 16: resolve HDR
uniform vec2 uAoScale;  // AO size / scene size
uniform mat4 uView;
uniform vec4 uProj;     // P[0][0], P[1][1], P[2][2], P[3][2]
vec3 present(vec3 hdr) {
  vec3 rgb = acesFilmic(hdr);
  if (uGrade == 1) rgb = gradeColor(rgb);
  return linearToSrgb(clamp(rgb, 0.0, 1.0));
}
// GTAO visibility at a scene pixel: depth-aware bilinear upsample (texels of another surface get no weight).
vec3 bounceAt(ivec2 p) {
  if ((uEffects & 8) == 0) return vec3(0.0);
  vec3 encoded = texelFetch(tBounce, p, 0).rgb;
  return 4.0 * encoded * encoded;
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
// Screen-space specular transport in the existing composite. Reconstruct the
// normal from nearest-depth neighbours; at a silhouette the other side of a
// depth jump must not define the reflecting plane.
float linearDepth(float d) { return uProj.w / ((2.0 * d - 1.0) + uProj.z); }
vec3 viewPosition(vec2 uv) {
  return vec3((uv * 2.0 - 1.0) / uProj.xy, -1.0) * linearDepth(textureLod(tDepth, uv, 0.0).r);
}
vec3 closestSlope(vec3 p, vec2 offset) {
  vec3 a = viewPosition(vUv + offset) - p, b = p - viewPosition(vUv - offset);
  return abs(a.z) < abs(b.z) ? a : b;
}
vec4 traceReflection(float code, vec3 record) {
  vec2 texel = 1.0 / vec2(textureSize(tDepth, 0));
  vec3 p = viewPosition(vUv);
  vec3 normal;
  if ((uEffects & 16) != 0) {
    normal = mat3(uView) * decodeNormal(record);
  } else {
    vec3 dx = closestSlope(p, vec2(texel.x, 0.0));
    vec3 dy = closestSlope(p, vec2(0.0, texel.y));
    normal = cross(dx, dy);
  }
  if (dot(normal, normal) < 1e-22) return vec4(0.0);
  vec3 ray = normalize(p), n = normalize(normal);
  if (dot(ray, n) >= -0.035) return vec4(0.0);
  vec3 r = reflect(ray, n);
  // k is distance along the ray divided by the positive view depth at that
  // point. UV is affine in k; depth is reciprocal, never linearly interpolated.
  vec2 delta = 0.5 * uProj.xy * (r.xy - p.xy * r.z / p.z);
  float span = length(delta / texel);
  if (span < 4.0) return vec4(0.0);
  float lo = 0.0, k = 2.0 / span;
  for (int i = 0; i < 16; ++i) {
    vec2 uv = vUv + delta * k;
    float inv = 1.0 + k * r.z;
    if (inv < 0.04 || -p.z * k > 65.0 * inv || any(greaterThan(abs(uv - 0.5), vec2(0.499)))) break;
    float z = -p.z / inv;
    float gap = z - linearDepth(textureLod(tDepth, uv, 0.0).r);
    if (gap > 0.0) {
      // Only a front-to-back crossing is a candidate. Starting behind a
      // foreground occluder is a miss, not a reflection of the occluder.
      if (lo == 0.0) break;
      float hi = k;
      for (int j = 0; j < 6; ++j) {
        float mid = 0.5 * (lo + hi);
        float sceneZ = linearDepth(textureLod(tDepth, vUv + mid * delta, 0.0).r);
        if (-p.z > sceneZ * (1.0 + mid * r.z)) hi = mid;
        else lo = mid;
      }
      uv = vUv + delta * hi;
      z = -p.z / (1.0 + hi * r.z);
      gap = z - linearDepth(textureLod(tDepth, uv, 0.0).r);
      float confidence = 1.0 - smoothstep(0.05, 0.14 + 0.025 * z, gap);
      confidence *= smoothstep(2.0, 7.0, hi * span);
      vec2 edge = min(uv, 1.0 - uv);
      confidence *= smoothstep(0.0, 0.055, min(edge.x, edge.y)) * (1.0 - smoothstep(45.0, 65.0, hi * z));
      if (confidence <= 0.0) break;
      float rough = floor(code / 64.0) / 15.0;
      float weight = mod(code, 64.0) / 63.0;
      vec3 hit = textureLod(tHdr, uv, 0.0).rgb;
      if (rough > 0.35) {
        // Bound the footprint so a distant reflection cannot flood the frame.
        vec2 d = texel * min(6.0, 0.045 * rough * rough * hi * span);
        hit = (hit * 2.0 + textureLod(tHdr, uv + d, 0.0).rgb + textureLod(tHdr, uv - d, 0.0).rgb +
               textureLod(tHdr, uv + vec2(d.x, -d.y), 0.0).rgb + textureLod(tHdr, uv - vec2(d.x, -d.y), 0.0).rgb) / 6.0;
      }
      // Replace the same environment lobe used by the forward shader.
      // Reconstruct it only at a hit; no third scene target without GTAO.
      vec3 environment = mix(environmentReflection(dot(r, uView[2].xyz), 1.0),
                             environmentIrradiance(dot(n, uView[2].xyz)), rough * 0.57);
      return vec4(hit - environment, weight * confidence);
    }
    lo = k;
    k *= 1.52;
  }
  return vec4(0.0);
}
// Smooth stair steps in display space. A straight edge has no contrast along
// its tangent and isolated thin lines have opposite gradients: leave both alone.
// Reuse the scene texture with no extra pass.
vec3 displayAt(vec2 uv) {
  if ((uEffects & 16) != 0 && textureLod(tDepth, uv, 0.0).r < 1.0)
    return present(textureLod(tHdr, uv, 0.0).rgb);
  return textureLod(tScene, uv, 0.0).rgb;
}
vec3 resolveEdge(vec3 c) {
  // Most 2x2 groups are flat: reject them before touching neighbouring texels.
  float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
  if (fwidth(y) < 0.045) return c;
  vec2 d = 1.0 / vec2(textureSize(tScene, 0));
  vec3 w = displayAt(vUv - vec2(d.x, 0.0));
  vec3 e = displayAt(vUv + vec2(d.x, 0.0));
  vec3 s = displayAt(vUv - vec2(0.0, d.y));
  vec3 n = displayAt(vUv + vec2(0.0, d.y));
  const vec3 luma = vec3(0.2126, 0.7152, 0.0722);
  vec2 g = abs(vec2(dot(e - w, luma), dot(n - s, luma)));
  float corner = min(g.x, g.y), contrast = max(g.x, g.y);
  float blend = smoothstep(0.045, 0.18, corner) * corner / max(contrast, 0.045);
  return mix(c, (w + e + s + n) * 0.25, 0.65 * blend);
}
void main() {
  ivec2 px = ivec2(gl_FragCoord.xy);
  vec4 sampleColor = texelFetch(tScene, px, 0);
  // Sky and clear colour already have their final display values.
  bool resolve = (uEffects & 16) != 0 && texelFetch(tDepth, px, 0).r < 1.0;
  vec3 scene = sampleColor.rgb, edge = vec3(0.0);
  if ((uEffects & 2) != 0) {
    if (resolve) scene = present(texelFetch(tHdr, px, 0).rgb);
    edge = resolveEdge(scene) - scene;
    scene += edge;
  }
  vec3 b = vec3(0.0);
  if (uS1 > 0.0) b = texture(tB1, vUv).rgb * uS1 + texture(tB2, vUv).rgb * uS2;
  bool glow = max(b.r, max(b.g, b.b)) >= 1e-4;
  vec4 share = vec4(0.0);
  if ((uEffects & 1) != 0) share = texelFetch(tAoShare, px, 0);
  bool occluded = max(share.r, max(share.g, share.b)) > 0.002;
  bool trace = (uEffects & 4) != 0 && sampleColor.a == 1.0;
  bool receive = (uEffects & 8) != 0 && share.a > 0.0 && sampleColor.a == 1.0;
  if (!resolve && !glow && !occluded && !trace && !receive) { o = vec4(scene, 1.0); return; }
  vec4 hdr = texelFetch(tHdr, px, 0);
  vec3 h = max(hdr.rgb, 0.0), h2 = h;
  vec4 reflected = vec4(0.0);
  if (trace && hdr.a < 1.0 && hdr.a > 0.0 && texelFetch(tDepth, px, 0).r < 1.0)
    reflected = traceReflection(floor(hdr.a * 1024.0 + 0.5), sampleColor.rgb);
  if (!resolve && !glow && !occluded && !receive && reflected.a == 0.0) { o = vec4(scene, 1.0); return; }
  // Apply visibility once to the indirect light including the replacement.
  vec3 change = reflected.a * reflected.rgb;
  if (occluded || receive) {
    vec3 incoming;
    float v = aoVisibility(px, incoming);
    // The gathered term replaces the local albedo fit on diffuse receivers.
    // Only the blocked solid angle is populated. The source is HDR before AO.
    vec3 visibility = receive ? vec3(v) : aoMultiBounce(v, vec3(share.a));
    if (receive) h2 += incoming * share.a;
    h2 -= (h * share.rgb + change) * (1.0 - visibility);
  }
  h2 = max(h2 + change, 0.0);
  if (resolve) { o = vec4(clamp(present(h2 + b) + edge, 0.0, 1.0), 1.0); return; }
  if (!glow && h2 == h) { o = vec4(scene, 1.0); return; }
  o = vec4(clamp(scene + present(h2 + b) - present(h), 0.0, 1.0), 1.0);
}
)GLSL";

constexpr u32 kColorAttachment2 = 0x8CE2;

u32 make_texture(i32 w, i32 h, bool hdr) {
  const u32 t = gl::createTexture();
  gl::bindTexture(gl::TEXTURE_2D, t);
  gl::texImage2D(gl::TEXTURE_2D, 0, hdr ? gl::RGBA16F : gl::RGBA8, w, h, gl::RGBA, hdr ? gl::HALF_FLOAT : gl::UNSIGNED_BYTE, nullptr, 0);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::LINEAR);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::LINEAR);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
  return t;
}

void bind_unit(u32 unit, u32 texture) {
  gl::activeTexture(gl::TEXTURE0 + unit);
  gl::bindTexture(gl::TEXTURE_2D, texture);
}

}  // namespace

void BloomPass::bind_scene() const {
  gl::bindFramebuffer(gl::FRAMEBUFFER, main_.framebuffer);
  const u32 buffers[3] = {gl::COLOR_ATTACHMENT0, gl::COLOR_ATTACHMENT1, kColorAttachment2};
  gl::drawBuffers(buffers, main_.ao ? 3 : 2);
}

BloomState BloomPass::state() const {
  if (!options_.enabled) return BloomState::off;
  if (!supported_) return BloomState::unsupported;
  return glow_on_ ? BloomState::active : BloomState::disabled_slow_device;
}

bool BloomPass::init_programs() {
  if (!gl::has_extension("EXT_color_buffer_float") && !gl::has_extension("EXT_color_buffer_half_float")) {
    supported_ = false;
    return false;
  }
  std::string combine = kHead;
  combine += "uniform float uExposure;\n";
  combine += kGlslToneMap;
  combine += detail::kEnvironment;
  combine += kCombine;
  if (!bright_.build(kFullscreenVertex, std::string(kHead) + kBright, "bloom bright") ||
      !blur_.build(kFullscreenVertex, std::string(kHead) + kBlur, "bloom blur") ||
      !copy_.build(kFullscreenVertex, std::string(kHead) + kCopy, "bloom copy") ||
      !combine_.build(kFullscreenVertex, combine, "bloom combine")) {
    supported_ = false;
    log(LogLevel::warn, "bloom disabled: %s", last_error());
    return false;
  }
  bright_src_ = bright_.location("tSrc");
  bright_threshold_ = bright_.location("uThreshold");
  blur_src_ = blur_.location("tSrc");
  blur_dir_ = blur_.location("uDir");
  copy_src_ = copy_.location("tSrc");
  c_scene_ = combine_.location("tScene");
  c_hdr_ = combine_.location("tHdr");
  c_b1_ = combine_.location("tB1");
  c_b2_ = combine_.location("tB2");
  c_s1_ = combine_.location("uS1");
  c_s2_ = combine_.location("uS2");
  c_exposure_ = combine_.location("uExposure");
  c_grade_ = combine_.location("uGrade");
  c_effects_ = combine_.location("uEffects");
  c_ao_share_ = combine_.location("tAoShare");
  c_ao_ = combine_.location("tAo");
  c_bounce_ = combine_.location("tBounce");
  c_depth_ = combine_.location("tDepth");
  c_ao_scale_ = combine_.location("uAoScale");
  c_proj_ = combine_.location("uProj");
  c_view_ = combine_.location("uView");
  c_zenith_ = combine_.location("uEnvZenith");
  c_horizon_ = combine_.location("uEnvHorizon");
  c_ground_ = combine_.location("uEnvGround");
  vao_ = gl::createVertexArray();
  initialised_ = true;
  return true;
}

BloomPass::Target BloomPass::make_target(i32 w, i32 h, bool hdr) {
  Target t;
  t.w = w; t.h = h;
  t.texture = make_texture(w, h, hdr);
  t.framebuffer = gl::createFramebuffer();
  gl::bindFramebuffer(gl::FRAMEBUFFER, t.framebuffer);
  gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, t.texture, 0);
  return t;
}

// Allocate the light buffer only for a deferred frame. Neither attachment
// aliases a sampled surface. Failure keeps the forward path available.
bool BloomPass::prepare_lighting() {
  if (!lighting_supported_) return false;
  if (lit_.framebuffer) return true;
  lit_ = make_target(w_, h_, true);
  lit_.ao = make_texture(w_, h_, false);
  gl::bindFramebuffer(gl::FRAMEBUFFER, lit_.framebuffer);
  gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT1, gl::TEXTURE_2D, lit_.ao, 0);
  const u32 buffers[] = {gl::COLOR_ATTACHMENT0, gl::COLOR_ATTACHMENT1};
  gl::drawBuffers(buffers, 2);
  lighting_supported_ = lit_.texture && lit_.ao && lit_.framebuffer &&
                        gl::checkFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
  if (!lighting_supported_) {
    if (lit_.texture) gl::deleteTexture(lit_.texture);
    if (lit_.ao) gl::deleteTexture(lit_.ao);
    if (lit_.framebuffer) gl::deleteFramebuffer(lit_.framebuffer);
    lit_ = Target{};
  }
  bind_scene();
  return lighting_supported_;
}

void BloomPass::free_targets() {
  for (Target* t : {&main_, &lit_, &a1_, &b1_, &a2_, &b2_}) {
    if (t->texture) gl::deleteTexture(t->texture);
    if (t->hdr) gl::deleteTexture(t->hdr);
    if (t->depth) gl::deleteTexture(t->depth);
    if (t->ao) gl::deleteTexture(t->ao);
    if (t->framebuffer) gl::deleteFramebuffer(t->framebuffer);
    *t = Target{};
  }
  w_ = h_ = 0;
}

bool BloomPass::resize(i32 w, i32 h, bool record_ao) {
  if (w == w_ && h == h_ && main_.framebuffer && (main_.ao != 0) == record_ao && (a1_.texture != 0) == glow_on_) return true;
  free_targets();
  main_ = make_target(w, h, false);
  main_.hdr = make_texture(w, h, true);
  // Indirect-light share for ambient occlusion: RGBA8, so the three targets stay at 16 bytes per pixel
  // (the tile budget of tile-based mobile GPUs).
  if (record_ao) {
    main_.ao = make_texture(w, h, false);
    gl::bindTexture(gl::TEXTURE_2D, main_.ao);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::NEAREST);
    gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::NEAREST);
  }
  gl::bindFramebuffer(gl::FRAMEBUFFER, main_.framebuffer);
  gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT1, gl::TEXTURE_2D, main_.hdr, 0);
  if (record_ao) gl::framebufferTexture2D(gl::FRAMEBUFFER, kColorAttachment2, gl::TEXTURE_2D, main_.ao, 0);
  // Depth as a texture: ambient occlusion reads it after the depth prepass.
  main_.depth = gl::createTexture();
  gl::bindTexture(gl::TEXTURE_2D, main_.depth);
  gl::texImage2D(gl::TEXTURE_2D, 0, gl::DEPTH_COMPONENT24, w, h, gl::DEPTH_COMPONENT, gl::UNSIGNED_INT, nullptr, 0);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, gl::NEAREST);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, gl::NEAREST);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, gl::CLAMP_TO_EDGE);
  gl::texParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, gl::CLAMP_TO_EDGE);
  gl::bindTexture(gl::TEXTURE_2D, 0);
  gl::framebufferTexture2D(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::TEXTURE_2D, main_.depth, 0);
  bind_scene();
  if (!main_.framebuffer || !main_.texture || !main_.hdr || !main_.depth || (record_ao && !main_.ao) ||
      gl::checkFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) {
    gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
    free_targets();
    supported_ = false;
    return false;
  }
  if (glow_on_) {
    const i32 qw = max_of(1, w >> 2), qh = max_of(1, h >> 2), ew = max_of(1, w >> 3), eh = max_of(1, h >> 3);
    auto make = [&](Target& t, i32 width, i32 height) {
      t = make_target(width, height, true);
      return t.framebuffer && t.texture && gl::checkFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    };
    if (!make(a1_, qw, qh) || !make(b1_, qw, qh) || !make(a2_, ew, eh) || !make(b2_, ew, eh)) {
      gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
      free_targets();
      supported_ = false;
      return false;
    }
  }
  gl::bindFramebuffer(gl::FRAMEBUFFER, 0);
  w_ = w; h_ = h;
  return true;
}

bool BloomPass::begin(i32 width, i32 height, f64 now, bool page_hidden) {
  // Public callers may supply an occlusion record to end().
  return begin_scene(width, height, now, page_hidden, true);
}

bool BloomPass::begin_scene(i32 width, i32 height, f64 now, bool hidden, bool record_ao) {
  if (!options_.enabled || !supported_) return false;
  const f64 dt = now - last_frame_at_;
  if (hidden || last_frame_at_ <= 0 || dt <= 0 || dt >= 200) {
    slow_since_ = 0;
    frame_avg_ = 16;
  } else {
    frame_avg_ += (dt - frame_avg_) * 0.05;
    const bool change = glow_on_ ? frame_avg_ > kDisableFrameMs : frame_avg_ < 18;
    if (!change || options_.forced) slow_since_ = 0;
    else if (!slow_since_) slow_since_ = now;
    else if (now - slow_since_ >= (glow_on_ ? kDisableAfterMs : 8000)) {
      glow_on_ = !glow_on_;
      slow_since_ = 0;
    }
  }
  last_frame_at_ = hidden ? 0 : now;
  if (!glow_on_ && !record_ao) {
    if (main_.framebuffer) free_targets();
    return false;
  }
  if (!initialised_ && !init_programs()) return false;
  if (!resize(width, height, record_ao)) return false;
  bind_scene();
  return true;
}

void BloomPass::draw(const Program& p, const Target* target) {
  gl::bindFramebuffer(gl::FRAMEBUFFER, target ? target->framebuffer : 0);
  gl::viewport(0, 0, target ? target->w : w_, target ? target->h : h_);
  p.use();
  gl::drawArrays(gl::TRIANGLES, 0, 3);
}

void BloomPass::blur(Target& src, Target& tmp) {
  bind_unit(0, src.texture);
  blur_.use();
  gl::uniform1i(blur_src_, 0);
  gl::uniform2f(blur_dir_, 1.0f / static_cast<f32>(src.w), 0);
  draw(blur_, &tmp);
  bind_unit(0, tmp.texture);
  gl::uniform2f(blur_dir_, 0, 1.0f / static_cast<f32>(src.h));
  draw(blur_, &src);
}

void BloomPass::end(f32 exposure, const Occlusion* occlusion) {
  end_scene(exposure, occlusion, false, nullptr);
}

void BloomPass::end_scene(f32 exposure, const Occlusion* occlusion, bool edges, const Reflection* reflection, u32 bounce, bool resolve_hdr, bool deferred) {
  gl::disable(gl::DEPTH_TEST);
  gl::disable(gl::BLEND);
  gl::disable(gl::CULL_FACE);
  gl::disable(gl::SCISSOR_TEST);
  gl::depthMask(0);
  gl::bindVertexArray(vao_);
  if (glow_on_) {
    bind_unit(0, deferred ? lit_.texture : main_.hdr);
    bright_.use();
    gl::uniform1i(bright_src_, 0);
    gl::uniform1f(bright_threshold_, kThreshold);
    draw(bright_, &a1_);
    blur(a1_, b1_);
    bind_unit(0, a1_.texture);
    copy_.use();
    gl::uniform1i(copy_src_, 0);
    draw(copy_, &a2_);
    blur(a2_, b2_);
  }
  bind_unit(0, main_.texture);
  bind_unit(1, deferred ? lit_.texture : main_.hdr);
  // Even unused sampler units must be complete on WebGL.
  bind_unit(2, glow_on_ ? a1_.texture : main_.texture);
  bind_unit(3, glow_on_ ? a2_.texture : main_.texture);
  combine_.use();
  gl::uniform1i(c_scene_, 0);
  gl::uniform1i(c_hdr_, 1);
  gl::uniform1i(c_b1_, 2);
  gl::uniform1i(c_b2_, 3);
  gl::uniform1f(c_s1_, glow_on_ ? kStrengthNear : 0);
  gl::uniform1f(c_s2_, glow_on_ ? kStrengthWide : 0);
  gl::uniform1f(c_exposure_, exposure);
  gl::uniform1i(c_grade_, options_.grade ? 1 : 0);
  gl::uniform1i(c_ao_share_, 4);
  gl::uniform1i(c_ao_, 5);
  gl::uniform1i(c_depth_, 6);
  bind_unit(7, bounce ? bounce : main_.texture);
  gl::uniform1i(c_bounce_, 7);
  gl::uniform1i(c_effects_, (occlusion ? 1 : 0) | (edges ? 2 : 0) | (reflection ? 4 : 0) | (bounce ? 8 : 0) | (resolve_hdr ? 16 : 0));
  if (!occlusion) {
    bind_unit(4, main_.texture);
    bind_unit(5, main_.texture);
    bind_unit(6, main_.depth);
  } else {
    bind_unit(4, deferred ? lit_.ao : main_.ao);
    bind_unit(5, occlusion->texture);
    bind_unit(6, main_.depth);
    gl::uniform2f(c_ao_scale_, occlusion->scale_x, occlusion->scale_y);
  }
  if (reflection) {
    auto set = [](u32 loc, Vec3 v) { gl::uniform3f(loc, v.x, v.y, v.z); };
    gl::uniformMatrix4fv(c_view_, reflection->view.m, 1);
    set(c_zenith_, reflection->zenith);
    set(c_horizon_, reflection->horizon);
    set(c_ground_, reflection->ground);
  }
  if (occlusion || reflection) {
    const Mat4& p = occlusion ? occlusion->projection : reflection->projection;
    gl::uniform4f(c_proj_, p.m[0], p.m[5], p.m[10], p.m[14]);
  }
  draw(combine_, nullptr);
  // Unbind: a sampler left on a render target would be a feedback loop next frame.
  for (i32 i = 7; i >= 0; --i) bind_unit(static_cast<u32>(i), 0);
  gl::bindVertexArray(0);
  gl::depthMask(1);
}

void BloomPass::destroy(bool contextLost) {
  lighting_supported_ = true;
  if (!contextLost) {
    free_targets();
    if (vao_) gl::deleteVertexArray(vao_);
  } else {
    lit_ = main_ = a1_ = b1_ = a2_ = b2_ = Target{};
    w_ = h_ = 0;
  }
  vao_ = 0;
  bright_.destroy(contextLost);
  blur_.destroy(contextLost);
  copy_.destroy(contextLost);
  combine_.destroy(contextLost);
  initialised_ = false;
  supported_ = true;
  last_frame_at_ = slow_since_ = 0;
}

}  // namespace kern
