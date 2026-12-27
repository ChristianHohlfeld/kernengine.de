#include "kern/game/runtime.h"
#include "kern/game/materials.h"
#include "kern/game/interpreted_jobs.h"
#include "kern/game/project.h"
#include "kern/game/walker.h"
#include "kern/app/app.h"
#include "kern/core/dmath.h"
#include "kern/geo/roads.h"

#include "runtime_internal.h"
#include "city_internal.h"
#include "weather_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <map>
#include <unordered_set>

#include "kern/geo/primitives.h"

namespace kern::game {

/// The kickflip's roll (radians) at this moment: one full turn, eased in and out.
static f32 flip_roll_of(f32 left, f32 dir) {
  if (left <= 0) return 0;
  const f32 t = clamp(1 - left / 0.7f, 0.0f, 1.0f);
  return dir * 2 * kPi * t * t * (3 - 2 * t);
}


namespace {

constexpr f32 kDeg = kPi / 180.0f;
constexpr f32 kHitSpeed = 2;              // m/s: a hit for logic ("game.hit") and camera shake
constexpr f32 kMinImpactThreshold = 0.05f;  // m/s: the softest touch an impact sound can ask for

f32 smoothstep(f32 a, f32 b, f32 x) {
  const f32 t = clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}
Vec3 mix3(Vec3 a, Vec3 b, f32 t) { return a + (b - a) * t; }
f32 damp(f32 current, f32 target, f32 rate, f32 dt) { return target + (current - target) * kern::dm::exp(-rate * dt); }
Vec3 damp3(Vec3 current, Vec3 target, f32 rate, f32 dt) { return target + (current - target) * kern::dm::exp(-rate * dt); }

u64 fnv(const std::string& s, u64 h = 1469598103934665603ull) {
  for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
  return h;
}

Mat4 inverse(const Mat4& m) {
  f64 inv[16];
  Mat4 r;
  if (!invert(m, inv)) return r;
  for (int i = 0; i < 16; ++i) r.m[i] = static_cast<f32>(inv[i]);
  return r;
}

/// Rotation of a matrix with scale removed.
Quat matrix_rotation(const Mat4& m) {
  const Transform t = matrix_transform(m);
  return euler_to_quat(t.rotation);
}

Mat4 pose_matrix(Vec3 p, Quat q) { return Mat4::trs(p, q, {1, 1, 1}); }

Quat quat_normalize(Quat q) {
  const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return n > 1e-9f ? Quat{q.x / n, q.y / n, q.z / n, q.w / n} : Quat{};
}

f32 yaw_of(Quat q) {
  const Vec3 f = q.rotate({1, 0, 0});
  return kern::dm::atan2(f.y, f.x);
}

void push_line(std::vector<f32>& p, std::vector<f32>& c, Vec3 a, Vec3 b, Vec3 color) {
  p.insert(p.end(), {a.x, a.y, a.z, b.x, b.y, b.z});
  c.insert(c.end(), {color.x, color.y, color.z, color.x, color.y, color.z});
}

/// Local line segments (pairs) outlining a planned shape.
void shape_lines(const ShapePlan& s, std::vector<Vec3>& out) {
  auto circle = [&](Vec3 center, Vec3 u, Vec3 v, f32 r) {
    constexpr int n = 24;
    for (int i = 0; i < n; ++i) {
      const f32 a0 = i * 2 * kPi / n, a1 = (i + 1) * 2 * kPi / n;
      out.push_back(center + (u * kern::dm::cos(a0) + v * kern::dm::sin(a0)) * r);
      out.push_back(center + (u * kern::dm::cos(a1) + v * kern::dm::sin(a1)) * r);
    }
  };
  const Vec3 X = s.rotation.rotate({1, 0, 0}), Y = s.rotation.rotate({0, 1, 0}), Z = s.rotation.rotate({0, 0, 1});
  switch (s.kind) {
    case physics::ShapeKind::box: {
      const Vec3 h = s.size * 0.5f;
      Vec3 corners[8];
      for (int i = 0; i < 8; ++i)
        corners[i] = s.center + X * (i & 1 ? h.x : -h.x) + Y * (i & 2 ? h.y : -h.y) + Z * (i & 4 ? h.z : -h.z);
      const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
      for (const auto& k : e) { out.push_back(corners[k[0]]); out.push_back(corners[k[1]]); }
      break;
    }
    case physics::ShapeKind::sphere:
      circle(s.center, X, Y, s.radius);
      circle(s.center, X, Z, s.radius);
      circle(s.center, Y, Z, s.radius);
      break;
    case physics::ShapeKind::capsule: {
      const Vec3 a = s.center - Z * (s.length * 0.5f), b = s.center + Z * (s.length * 0.5f);
      circle(a, X, Y, s.radius);
      circle(b, X, Y, s.radius);
      for (Vec3 d : {X, Y, X * -1.0f, Y * -1.0f}) { out.push_back(a + d * s.radius); out.push_back(b + d * s.radius); }
      // Cap arcs.
      for (Vec3 u : {X, Y}) {
        constexpr int n = 12;
        for (int i = 0; i < n; ++i) {
          const f32 a0 = i * kPi / n, a1 = (i + 1) * kPi / n;
          out.push_back(b + (u * kern::dm::cos(a0) + Z * kern::dm::sin(a0)) * s.radius);
          out.push_back(b + (u * kern::dm::cos(a1) + Z * kern::dm::sin(a1)) * s.radius);
          out.push_back(a + (u * kern::dm::cos(a0) - Z * kern::dm::sin(a0)) * s.radius);
          out.push_back(a + (u * kern::dm::cos(a1) - Z * kern::dm::sin(a1)) * s.radius);
        }
      }
      break;
    }
    case physics::ShapeKind::mesh:
      // Triangle edges (every edge once).
      for (std::size_t t = 0; t + 2 < s.indices.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
          const u32 a = s.indices[t + k], b = s.indices[t + (k + 1) % 3];
          if (a < b && a < s.points.size() && b < s.points.size()) { out.push_back(s.points[a]); out.push_back(s.points[b]); }
        }
      break;
    case physics::ShapeKind::hull: {
      MeshData m;
      if (!physics::hull_mesh(Span<const Vec3>(s.points.data(), s.points.size()), m)) break;
      // Feature edges: edges between triangles with different normals.
      std::map<std::pair<std::array<i32, 3>, std::array<i32, 3>>, std::vector<Vec3>> edges;
      auto key = [](Vec3 p) { return std::array<i32, 3>{static_cast<i32>(std::lround(p.x * 1e4f)), static_cast<i32>(std::lround(p.y * 1e4f)), static_cast<i32>(std::lround(p.z * 1e4f))}; };
      for (u32 t = 0; t + 2 < m.vertex_count(); t += 3) {
        const Vec3 n = Vec3::load(&m.normals[t * 3]);
        for (u32 k = 0; k < 3; ++k) {
          Vec3 a = Vec3::load(&m.positions[(t + k) * 3]), b = Vec3::load(&m.positions[(t + (k + 1) % 3) * 3]);
          auto ka = key(a), kb = key(b);
          if (kb < ka) { std::swap(ka, kb); std::swap(a, b); }
          auto& list = edges[{ka, kb}];
          if (list.empty()) { list.push_back(a); list.push_back(b); }
          list.push_back(n);
        }
      }
      for (const auto& [k, v] : edges) {
        bool feature = v.size() < 4;
        for (std::size_t i = 3; i < v.size() && !feature; ++i) feature = dot(v[i], v[2]) < 0.999f;
        if (feature) { out.push_back(v[0]); out.push_back(v[1]); }
      }
      break;
    }
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// night windows

namespace {
// A small repeating material, generated once per city. All three signals
// are linear coverage values so trilinear filtering works on distant walls.
u32 make_facade(Renderer& renderer) {
  constexpr int size = 512;
  std::vector<u8> pixels(size * size * 4);
  auto noise = [](u32 x, u32 y) {
    u32 h = x * 0x9e3779b9u + y * 0x85ebca6bu;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    return static_cast<f32>((h ^ (h >> 15)) & 65535u) / 65535;
  };
  auto byte = [](f32 v) { return static_cast<u8>(clamp(v, 0.0f, 1.0f) * 255 + 0.5f); };
  for (int j = 0; j < size; ++j) {
    for (int i = 0; i < size; ++i) {
      const int x = i % 128, y = j % 128;
      const int a = min_of(x, 127 - x);
      const f32 room = noise(7 + i / 128, 1 + j / 128);
      const f32 grain = noise(i, j);
      // Stone panels, open joints, projecting lintel, drip marks and sill.
      f32 wall = 0.65f + 0.16f * grain + 0.10f * noise(i / 3, j / 42);
      if (x % 64 == 0 || y % 16 == 0) wall *= 0.48f;
      if (a < 3) wall = a == 0 ? 0.12f : 0.94f;
      if (y < 12) wall *= 0.24f + 0.06f * y;
      if (y > 122) wall = y < 126 ? 0.28f : 1;
      if (a > 8 && y < 22) wall *= 0.34f + 0.38f * noise(i, j / 128);
      if (a > 8 && y >= 17 && y <= 21) wall = y == 21 ? 1 : 0.24f;
      f32 reflection = 0, interior = 0;
      if (a > 11 && y >= 22 && y < 118) {
        wall = (x == 12 || y == 22) ? 0.45f : 0.028f;
        if (a > 15 && y > 25 && y < 114 && a < 62 && (y < 90 || y > 92)) {
          // A separate daylight reflection mask and room emission, including
          // lowered blinds, side drapes and lights recessed into the ceiling.
          const f32 reveal = min_of(1.0f, min_of(a - 15, 114 - y) * 0.16f);
          const bool blind = y > 112 - static_cast<int>(room * 67);
          const f32 curtain = a < 20 + room * 16 ? 0.22f + 0.10f * (x % 5) : 1;
          const f32 trans = blind ? (y % 4 == 0 ? 0.32f : 0.12f) : curtain;
          const f32 lamp = (y >= 81 && y < 85 && a > 32 && a < 57) ? 0.72f : 0;
          const f32 furniture = y < 32 + 11 * noise(i / 12, j / 128) ? 0.08f : 1;
          interior = reveal * trans * furniture * (0.08f + 0.0044f * (y - 26) + lamp);
          reflection = reveal * (0.40f + 0.31f * trans + 0.20f * room + 0.08f * (x / 64));
          wall = blind ? 0.11f : 0.014f;
        }
      }
      const int k = (j * size + i) * 4;
      pixels[k] = byte(wall);
      pixels[k + 1] = byte(reflection);
      pixels[k + 2] = byte(interior);
      pixels[k + 3] = 255;
    }
  }
  TextureDesc desc;
  desc.width = desc.height = size;
  desc.rgba = pixels.data();
  desc.repeat = desc.mipmaps = true;
  return renderer.create_texture(desc);
}

// Convert only the private, unpainted render batch. The exported metre
// coordinates and the UVs of user materials are independent of this map.
void map_facade(MeshData& mesh) {
  for (std::size_t v = 0; v < mesh.vertex_count(); ++v) {
    auto* wall = &mesh.extra[4 * v];
    if (wall[0] <= 0) { wall[0] = -7; continue; }
    const f32 width = wall[0], height = wall[1], seed = wall[2];
    const f32 bays = max_of(1.0f, std::round(width / (2.7f + 1.4f * seed)));
    const f32 floors = max_of(1.0f, std::round(height / wall[3]));
    mesh.uvs[2 * v] = mesh.uvs[2 * v] * (bays / width) + std::floor(4 * seed);
    mesh.uvs[2 * v + 1] *= floors / height;
    wall[0] = -6;
  }
}

constexpr ExtensionAttribute kWallAttribute[] = {{"wall", 4, "aWall"}};
}

Span<const ExtensionAttribute> NightWindows::attributes() const { return {kWallAttribute, 1}; }
const char* NightWindows::vertex_declarations() const { return "flat out vec4 vWall;\n"; }
const char* NightWindows::vertex() const {
  return R"GLSL(
  vWall = aWall;
  // A wall has a fixed bay count and storey height across all fragments.
  if (aWall.x > 0.0) {
    vWall.x = max(1.0, floor(aWall.x / mix(2.7, 4.1, aWall.z) + 0.5)) / aWall.x;
    vWall.w = 1.0 / aWall.w;
  }
  if (aWall.x == -6.0) vUV = aUV * 0.25;
  if (aWall.x == -3.0 || aWall.x == -4.0) vUV = aPosition.xy;
)GLSL";
}
const char* NightWindows::fragment_declarations() const {
  return R"GLSL(
// Flat building records: length, height, seed, storey. Roof and trim use -1 and -2.
// The generated material uses -6 (window grid) and -7 (solid roof and trim).
// Streets use -3 (asphalt) and -4 (paving), followed by pitch, half extent, road half width.
flat in vec4 vWall;
uniform float uNight;
float cityHash(vec2 p) {
  vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
  q += dot(q, q.yzx + 33.33);
  return fract((q.x + q.y) * q.z);
}
// Coverage of a thin strip, including its subpixel limit.
float cityStrip(float d, float halfWidth, float footprint) {
  return clamp((halfWidth - abs(d)) / footprint + 0.5, 0.0, min(1.0, 2.0 * halfWidth / footprint));
}
)GLSL";
}
const char* NightWindows::fragment_surface() const {
  return R"GLSL(
  if (vWall.x == -6.0 || vWall.x == -7.0) {
    vec3 albedo = vColor * uMaterial.rgb;
    base = linearInput ? albedo : srgbToLinear(albedo);
    if (vWall.x == -6.0) {
      vec2 grid = vUV * 4.0;
      vec2 pixel = fwidth(grid);
      float seed = vWall.z;
      float ground = 1.0 - step(1.0, grid.y);
      float room = cityHash(floor(grid) + floor(seed * 997.0));
      float shade = fract(room * 11.31 + seed);
      float lit = smoothstep(0.52, 0.60, room + 0.39 * ground) * uNight;
      float fade = 1.0 - smoothstep(0.13, 0.52, max(pixel.x, pixel.y));
      float pane = texel.g;
      base *= texel.r * (1.14 - 0.62 * ground);
      base += vec3(0.014, 0.029, 0.045) * pane;
      surfaceRoughness = 0.86 - 0.76 * pane;
#ifndef KERN_COMPACT_SURFACE
      float sky = clamp(kernUnit(vWorld - uEye).z * 2.8 + 0.32, 0.0, 1.0);
      surfaceGlass = pane * (0.12 + 0.73 * sky) * (1.0 - 0.94 * uNight);
#else
      // Retain the GGX reflection. Approximate the second glass layer
      // with the prefiltered horizon instead of a second reflection vector.
      emissive += uEnvHorizon * (uEnvIntensity * 0.18 * pane * (1.0 - uNight));
#endif
      vec3 tint = mix(vec3(1.0, 0.46, 0.16), vec3(0.63, 0.80, 1.0), smoothstep(0.56, 0.94, shade));
      emissive += texel.b * mix(vec3(0.36, 0.26, 0.18) * uNight, tint * lit * (0.38 + 2.75 * shade), fade);
    }
  } else if (vWall.x > 0.0 && abs(n.z) < 0.5) {
    // Fit whole bays to the face. Keep the recess in wall space as the camera moves.
    float seed = vWall.z;
    vec2 grid = vUV * vWall.xw;
    vec2 fw = max(fwidth(grid), vec2(0.0001));
    float pixel = max(fw.x, fw.y);
    float detail = 1.0 - smoothstep(0.025, 0.14, pixel);
    float fade = 1.0 - smoothstep(0.12, 0.5, pixel);
    vec2 cell = fract(grid), id = floor(grid);
    float room = cityHash(id + floor(seed * 997.0));
    float ground = 1.0 - step(1.0, grid.y);
    vec2 extent = mix(vec2(0.26 + 0.15 * seed, 0.31), vec2(0.43, 0.37), ground);
    vec2 xy = cell - vec2(0.5, 0.53);
    vec2 border = extent - abs(xy);
    float activeWall = step(vUV.y, vWall.y - 0.65);
    vec2 mask = smoothstep(-0.5 * fw, 0.5 * fw, border);
    float opening = mask.x * mask.y * activeWall * fade;
#ifdef KERN_COMPACT_SURFACE
    base = mix(base, vec3(0.035, 0.05, 0.077), opening);
    float lit = step(0.48 - 0.28 * ground, room) * uNight;
    vec3 tint = mix(vec3(1.0, 0.49, 0.20), vec3(0.63, 0.84, 1.0), fract(room * 11.31 + seed));
    emissive += opening * (uEnvHorizon * (0.18 * uEnvIntensity) + lit * tint * 0.72);
#else
    float reveal = min(border.x / fw.x, border.y / fw.y);
    float glass = opening * mix(1.0, smoothstep(0.0, 1.6, reveal), detail);
    // Recessed reveals, storey bands, panel joints and a dark plinth at street level.
    float seam = cityStrip(min(cell.x, 1.0 - cell.x), 0.008, fw.x);
    float band = cityStrip(cell.y - 0.065, 0.032, fw.y);
    float frame = cityStrip(border.x, 0.026, fw.x) * mask.y + cityStrip(border.y, 0.026, fw.y) * mask.x;
    float grain = cityHash(floor(vUV * 24.0)) - 0.5;
    base *= mix(0.47, 1.0, smoothstep(0.0, 1.35, vUV.y));
    base *= 1.0 - 0.28 * ground - fade * (0.32 * band + 0.22 * seam) + grain * 0.16 * detail;
    base *= 1.0 - 0.74 * min(1.0, frame) * fade;
    if (opening > 0.0) {
      float shade = fract(room * 11.31 + seed);
      float lit = step(0.48 - 0.28 * ground, room) * uNight;
      float clearPane = glass * (1.0 - 0.90 * detail * cityStrip(xy.x, 0.012, fw.x));
      float interior = 0.42 + 0.25 * xy.y;
      if (detail > 0.0) {
        vec3 eye = uEye - vWorld;
        vec2 slope = vec2(dot(eye, vec3(-n.y, n.x, 0.0)), eye.z) / max(0.22 * length(eye), dot(eye, n));
        vec2 inside = xy - slope * vec2(0.035, 0.04);
        vec2 pane = smoothstep(-fw, fw, extent - abs(inside));
        float bars = max(cityStrip(xy.x, 0.012, fw.x), cityStrip(xy.y - 0.14, 0.010, fw.y));
        clearPane = glass * mix(0.84, pane.x * pane.y * (1.0 - 0.94 * bars), detail);
        float blind = smoothstep(0.008, 0.04, inside.y - (shade - 0.5) * 0.62);
        float curtain = smoothstep(0.04, 0.09, abs(inside.x + 0.07 * (shade - 0.5)));
        interior = mix(interior, (1.0 - blind * 0.71) * (1.0 - 0.36 * curtain) *
                       (0.65 + 0.35 * smoothstep(-0.18, 0.20, inside.y)), detail);
      }
      vec3 tint = mix(vec3(1.0, 0.49, 0.20), vec3(0.63, 0.84, 1.0), smoothstep(0.38, 0.84, shade));
      base = mix(base, vec3(0.024, 0.033, 0.047), opening * 0.98);
      surfaceRoughness = mix(surfaceRoughness, 0.19, clearPane);
      surfaceGlass = clearPane * (1.0 - lit * 0.85) * (0.68 - uNight * 0.47);
      emissive += clearPane * lit * interior * tint * (0.44 + 1.55 * shade);
    }
#endif
    emissive += (1.0 - fade) * uNight * vec3(0.064, 0.046, 0.034);
  } else if (vWall.x == -5.0) {
    // Backlit leaves transmit a fraction of the key light.
    float back = max(0.0, -dot(n, sun));
    emissive += base * (vec3(0.10 * (1.0 - uNight)) + back * uSunColor * 0.085);
  } else if (vWall.x == -3.0 || vWall.x == -4.0) {
    vec2 fw = max(fwidth(vUV), vec2(0.0001));
#ifdef KERN_COMPACT_SURFACE
    const float grain = 0.0;
#else
    float pixel = max(fw.x, fw.y);
    float grain = (cityHash(floor(vUV * 22.0)) - 0.5) * (1.0 - smoothstep(0.026, 0.09, pixel));
#endif
    if (vWall.x == -3.0) {
      vec2 axis = clamp(floor((vUV + vWall.z) / vWall.y + 0.5) * vWall.y - vWall.z,
                        vec2(-vWall.z), vec2(vWall.z));
      vec2 offset = abs(vUV - axis);
      float across = min(offset.x, offset.y), along = max(offset.x, offset.y);
      float width = offset.x < offset.y ? fw.x : fw.y;
      float edge = vWall.w - across;
      float track = (1.0 - smoothstep(0.14, 0.56, abs(abs(across - vWall.w * 0.5) - 0.82))) *
                    (1.0 - smoothstep(0.2, 0.75, width));
      float paint = cityStrip(edge - 0.30, 0.065, width) * smoothstep(vWall.w, vWall.w + 0.3, along);
      float gutter = 1.0 - smoothstep(0.0, 0.27, edge);
      base *= (1.0 + grain * 0.64 - track * 0.13) * (1.0 - gutter * 0.60);
      base = mix(base, vec3(0.45, 0.45, 0.41), paint * (0.88 + 0.20 * grain));
      surfaceRoughness = 0.72 - 0.08 * track - 0.10 * uNight + 0.22 * grain;
    } else {
      vec2 slab = vUV / 0.84;
      vec2 d = abs(fract(slab) - 0.5) * 0.84;
      float joint = max(cityStrip(d.x, 0.012, fw.x), cityStrip(d.y, 0.012, fw.y));
      float stone = cityHash(floor(slab + 0.5));
      base *= 0.85 + stone * 0.20 - 0.48 * joint + 0.27 * grain;
      surfaceRoughness = 0.73 + 0.15 * stone;
    }
  }
)GLSL";
}
void NightWindows::bind(const Program& p) { u_night_ = p.location("uNight"); }
void NightWindows::frame_uniforms(UniformCache& cache, const Renderer&) { cache.set_float(u_night_, night); }

const char* game_status_name(GameStatus s) {
  static const char* names[] = {"inactive", "playing", "won", "lost"};
  return names[static_cast<u32>(s)];
}

// ---------------------------------------------------------------------------
// body planning

namespace {

struct Placement {
  Vec3 position;
  Quat rotation;
  Vec3 scale{1, 1, 1};
};

Placement placement_of(const Mat4& m) {
  const Transform t = matrix_transform(m);
  return {t.position, euler_to_quat(t.rotation), t.scale};
}

f32 max3(Vec3 v) { return max_of(std::fabs(v.x), max_of(std::fabs(v.y), std::fabs(v.z))); }

/// Adds the collider `c` of an actor whose matrix relative to the body frame is `rel`.
void add_shape(BodyPlan& body, ActorId actor, const ColliderComponent& c, const Mat4& rel, const MeshComponent* mesh, bool automatic) {
  ShapePlan s;
  s.actor = actor;
  s.source = c;
  s.automatic = automatic;
  const Mat4 local = rel * Mat4::trs(c.center, euler_to_quat(c.rotation), {1, 1, 1});
  const Placement p = placement_of(rel);
  const Placement lp = placement_of(local);
  s.center = lp.position;
  s.rotation = lp.rotation;
  // Moving shapes stay above 1 cm (Box3D "Units"); static ones may be thinner.
  const f32 smallest = body.motion == Motion::fixed ? 0.002f : 0.01f;
  switch (c.shape) {
    case ColliderShape::box:
      s.kind = physics::ShapeKind::box;
      s.size = {max_of(smallest, c.size.x * std::fabs(p.scale.x)), max_of(smallest, c.size.y * std::fabs(p.scale.y)), max_of(smallest, c.size.z * std::fabs(p.scale.z))};
      break;
    case ColliderShape::sphere:
      s.kind = physics::ShapeKind::sphere;
      s.radius = max_of(smallest * 0.5f, c.radius * max3(p.scale));
      break;
    case ColliderShape::capsule:
      s.kind = physics::ShapeKind::capsule;
      s.radius = max_of(smallest * 0.5f, c.radius * max_of(std::fabs(p.scale.x), std::fabs(p.scale.y)));
      s.length = max_of(0.0f, c.length * std::fabs(p.scale.z));
      break;
    case ColliderShape::automatic:
      if (mesh && body.motion == Motion::fixed && mesh->shape == Shape::torus) {
        // Concave and static: the exact triangles (a hull would fill the hole).
        const MeshData md = shape_mesh(*mesh);
        s.kind = physics::ShapeKind::mesh;
        for (u32 i = 0; i < md.vertex_count(); ++i)
          s.points.push_back(local.transform_point({md.positions[i * 3], md.positions[i * 3 + 1], md.positions[i * 3 + 2]}));
        if (md.indices.empty()) for (u32 i = 0; i < md.vertex_count(); ++i) s.indices.push_back(i);
        else s.indices = md.indices;
        // Mirrored scale flips the winding.
        if (p.scale.x * p.scale.y * p.scale.z < 0)
          for (std::size_t i = 0; i + 2 < s.indices.size(); i += 3) std::swap(s.indices[i + 1], s.indices[i + 2]);
        s.center = {};
        s.rotation = {};
        break;
      }
      [[fallthrough]];
    case ColliderShape::hull: {
      s.kind = physics::ShapeKind::hull;
      std::vector<Vec3> pts;
      if (!c.points.empty()) pts = c.points;  // explicit hull (imported robots: the mesh's hull)
      else if (mesh) pts = shape_hull_points(*mesh);
      else {
        const Vec3 h = c.size * 0.5f;
        for (int i = 0; i < 8; ++i) pts.push_back({i & 1 ? h.x : -h.x, i & 2 ? h.y : -h.y, i & 4 ? h.z : -h.z});
      }
      // Hull points in the body frame (scale exact); the shape frame is identity.
      for (Vec3& q : pts) q = local.transform_point(q);
      s.points = std::move(pts);
      s.center = {};
      s.rotation = {};
      break;
    }
  }
  body.shapes.push_back(std::move(s));
}

}  // namespace

std::vector<BodyPlan> plan_bodies(const Level& level) {
  std::vector<BodyPlan> plans;
  std::unordered_map<ActorId, std::size_t> index;
  std::unordered_map<ActorId, Mat4> world;
  for (const Actor& a : level.actors) world[a.id] = level.world_matrix(a.id);
  auto frame_of = [&](BodyPlan& b, const Mat4& m) {
    const Placement p = placement_of(m);
    b.position = p.position;
    b.rotation = p.rotation;
  };
  // 1. Bodies of actors with a body component.
  for (const Actor& a : level.actors) {
    if (!a.body || a.city) continue;
    BodyPlan b;
    b.owner = a.id;
    b.motion = a.body->motion;
    if (b.motion == Motion::fixed && (a.rotator || a.mover)) b.motion = Motion::kinematic;
    frame_of(b, world[a.id]);
    index[a.id] = plans.size();
    plans.push_back(std::move(b));
  }
  // 2. Implicit bodies: meshes with collision, pickups and triggers outside any body.
  for (const Actor& a : level.actors) {
    if (a.city || level.body_owner(a.id)) continue;
    const bool wants = !a.colliders.empty() || (a.mesh && a.mesh->collision) || a.pickup || a.trigger;
    if (!wants) continue;
    // Animated ancestors make the implicit body kinematic.
    bool animated = false;
    for (const Actor* p = &a; p; p = level.find(p->parent)) animated |= p->rotator.has_value() || p->mover.has_value();
    BodyPlan b;
    b.owner = a.id;
    b.implicit = true;
    b.motion = animated ? Motion::kinematic : Motion::fixed;
    frame_of(b, world[a.id]);
    index[a.id] = plans.size();
    plans.push_back(std::move(b));
  }
  // 3. Shapes: every actor contributes to its body owner (itself, an ancestor or its implicit body).
  std::unordered_map<ActorId, bool> has_explicit;
  for (const Actor& a : level.actors) {
    ActorId owner = level.body_owner(a.id);
    if (!owner && index.count(a.id)) owner = a.id;
    if (!owner || !index.count(owner)) continue;
    // An actor with its own implicit body does not weld into an ancestor's implicit body.
    BodyPlan& b = plans[index[owner]];
    const Mat4 frame = pose_matrix(b.position, b.rotation);
    const Mat4 rel = inverse(frame) * world[a.id];
    const bool trigger_like = a.pickup || a.trigger;
    if (!a.colliders.empty()) {
      for (const ColliderComponent& c : a.colliders) {
        ColliderComponent cc = c;
        if (cc.shape == ColliderShape::automatic && a.mesh) {
          const ColliderComponent fit = fit_collider(*a.mesh);
          cc.shape = fit.shape;
          cc.size = fit.size;
          cc.radius = fit.radius;
          cc.length = fit.length;
          cc.center = cc.center + fit.center;
        }
        add_shape(b, a.id, cc, rel, a.mesh ? &*a.mesh : nullptr, c.shape == ColliderShape::automatic);
      }
    } else if (a.mesh && (a.mesh->collision || trigger_like)) {
      ColliderComponent fit = fit_collider(*a.mesh);
      fit.friction = a.mesh->friction;
      fit.restitution = a.mesh->restitution;
      fit.rolling_resistance = a.mesh->rolling_resistance;
      fit.surface = a.mesh->surface;
      if (trigger_like) fit.sensor = true;
      add_shape(b, a.id, fit, rel, &*a.mesh, true);
    } else if (trigger_like) {
      ColliderComponent s;
      s.shape = ColliderShape::sphere;
      s.radius = 1;
      s.sensor = true;
      add_shape(b, a.id, s, rel, nullptr, true);
    }
  }
  // Bodies without any shape still simulate (point masses) unless they are implicit.
  plans.erase(std::remove_if(plans.begin(), plans.end(), [](const BodyPlan& b) { return b.implicit && b.shapes.empty(); }), plans.end());
  // 4. Cities: one static body with a box per building and pavement.
  for (const Actor& a : level.actors) {
    if (!a.city) continue;
    CityGeometry geo;
    if (!build_city(*a.city, geo)) continue;
    BodyPlan b;
    b.owner = a.id;
    b.motion = Motion::fixed;
    frame_of(b, world[a.id]);
    for (const CityBox& box : geo.colliders) {
      ShapePlan s;
      s.actor = a.id;
      s.kind = physics::ShapeKind::box;
      s.center = box.center;
      s.size = box.size;
      s.source.friction = 0.5f;
      b.shapes.push_back(s);
    }
    plans.push_back(std::move(b));
  }
  // 5. The endless ground.
  if (level.world.ground) {
    BodyPlan g;
    g.owner = 0;
    g.motion = Motion::fixed;
    ShapePlan s;
    s.kind = physics::ShapeKind::box;
    s.center = {0, 0, -1};
    s.size = {20000, 20000, 2};
    s.source.friction = level.world.ground_friction;
    s.source.restitution = level.world.ground_restitution;
    s.source.surface = level.world.ground_surface;
    g.shapes.push_back(s);
    plans.push_back(std::move(g));
  }
  return plans;
}

// ---------------------------------------------------------------------------
// world


struct GameWorld::CityVisual {
  u64 key = 0;
  std::vector<u32> chunk_meshes;  // one instance = the city matrix
  u32 trunk = 0, crown = 0, facade = 0, leaves = 0;
  CityRenderGeometry geo;
  std::unordered_map<u32, std::vector<u32>> parts;
  Mat4 world;
  bool visible = true;
};



struct GameWorld::Traffic {
  ActorId city = 0;
  bool horizontal = false;
  f32 line = 0, lane = 0, along = 0, speed = 0, dir = 1, span = 0;
  Vec4 tint{1, 1, 1, 1};
  physics::Body body;
  Mat4 city_matrix;
  Vec2 local() const { return horizontal ? Vec2{along, line + lane} : Vec2{line + lane, along}; }
  f32 yaw() const { return horizontal ? (dir > 0 ? 0.0f : kPi) : (dir > 0 ? kPi * 0.5f : -kPi * 0.5f); }
};

GameWorld::GameWorld(Renderer& renderer, NightWindows* windows) : r_(renderer), windows_(windows) { (void)logic_nodes_registered(); }

GameWorld::GameWorld(Engine& engine) : GameWorld(engine.renderer()) {
  project_ = engine.project();
  profile_ = engine.profile();   // (the device profile the program runs with: kern/app/project.h)
}

GameWorld::~GameWorld() {
  stop();
  clear();
  release_soldier_art();
}

void GameWorld::set_layers(u32 layers) {
  layers_ = layers ? layers : 1;
  if (weather_) weather_->layers();
  for (auto& [id, v] : visuals_) r_.set_layers(v->mesh, layers_);
  for (auto& [id, c] : cities_) {
    for (u32 m : c->chunk_meshes) r_.set_layers(m, layers_);
    if (c->trunk) r_.set_layers(c->trunk, layers_);
    if (c->crown) r_.set_layers(c->crown, layers_);
  }
  if (ground_mesh_) r_.set_layers(ground_mesh_, layers_);
  if (traffic_mesh_) r_.set_layers(traffic_mesh_, layers_);
}

void GameWorld::clear() {
  weather_.reset();
  release_soldier_art();
  for (auto& [id, v] : visuals_) if (v->mesh) r_.remove(v->mesh);
  visuals_.clear();
  for (auto& [id, c] : cities_) {
    for (u32 m : c->chunk_meshes) r_.remove(m);
    if (c->trunk) r_.remove(c->trunk);
    if (c->crown) r_.remove(c->crown);
    if (c->facade) r_.delete_texture(c->facade);
    if (c->leaves) r_.delete_texture(c->leaves);
  }
  cities_.clear();
  mesh_owner_.clear();
  if (ground_mesh_) r_.remove(ground_mesh_);
  ground_mesh_ = 0;
  ground_key_ = 0;
  if (traffic_mesh_) r_.remove(traffic_mesh_);
  traffic_mesh_ = 0;
  for (auto& [id, t] : textures_) if (t.handle) r_.delete_texture(t.handle);
  textures_.clear();
  if (particles_ready_) particles_.clear();
  world_.clear();
}

Material GameWorld::material_for(const MaterialDesc& m, u32* texture) const {
  Material out;
  out.color = {m.color.x, m.color.y, m.color.z, clamp(m.opacity, 0.0f, 1.0f)};
  out.alpha = m.opacity < 0.999f ? AlphaMode::blend : AlphaMode::opaque;
  out.roughness = clamp(m.roughness, 0.0f, 1.0f);
  out.metalness = clamp(m.metalness, 0.0f, 1.0f);
  out.emissive = srgb_to_linear(m.emissive) * max_of(0.0f, m.emissive_strength);
  out.unlit = m.unlit;
  out.double_sided = m.double_sided;
  out.cast_shadow = m.cast_shadow && m.opacity >= 0.999f;
  *texture = 0;
  if (!m.texture.empty() && level_.texture(m.texture)) {
    TextureSlot& slot = textures_[m.texture];
    if (slot.handle) *texture = slot.handle;
    else if (!slot.failed) slot.requested = true;
  }
  return out;
}

std::vector<std::string> GameWorld::pending_textures() const {
  std::vector<std::string> out;
  for (auto& [id, t] : textures_)
    if (t.requested && !t.handle && !t.failed) out.push_back(id);
  return out;
}

bool GameWorld::set_texture_pixels(const std::string& id, i32 width, i32 height, const u8* rgba) {
  TextureSlot& slot = textures_[id];
  slot.requested = false;
  if (width <= 0 || height <= 0 || !rgba) { slot.failed = true; return false; }
  TextureDesc d;
  d.rgba = rgba;
  d.width = width;
  d.height = height;
  d.repeat = true;
  d.mipmaps = true;
  if (slot.handle) r_.delete_texture(slot.handle);
  slot.handle = r_.create_texture(d);
  if (!slot.handle) { slot.failed = true; return false; }
  // Re-apply materials that use it.
  for (auto& [aid, v] : visuals_) v->key = 0;
  if (!running()) sync(level_);
  else {
    for (const Actor& a : level_.actors)
      if (a.mesh && a.mesh->material.texture == id) sync_actor_mesh(a, world_[a.id]);
  }
  return true;
}

void GameWorld::sync_ground(const WorldSettings& w) {
  const u64 key = w.ground ? fnv(hex_color(w.ground_color)) : 0;
  if (key == ground_key_ && (ground_mesh_ != 0) == w.ground) return;
  ground_key_ = key;
  if (!w.ground) {
    if (ground_mesh_) r_.remove(ground_mesh_);
    ground_mesh_ = 0;
    return;
  }
  MeshData g = primitives::plane(6000, 6000, w.ground_color);
  MeshInput in = g.as_input();
  in.material.cast_shadow = false;
  in.material.roughness = 1;
  in.layers = layers_;
  if (!ground_mesh_) ground_mesh_ = r_.allocate_id();
  // Below z = 0 so floors and pavements placed at 0 win the depth test, also far away and at
  // grazing angles on phones (with the game camera's near plane, see update_camera).
  const Mat4 t = Mat4::translate({0, 0, -0.035f});
  in.transforms = Span<const f32>(t.m, 16);
  if (!r_.upsert(ground_mesh_, in)) { r_.release_id(ground_mesh_); ground_mesh_ = 0; }
}

void GameWorld::sync_actor_mesh(const Actor& a, const Mat4& world) {
  auto& slot = visuals_[a.id];
  if (!slot) slot = std::make_unique<Visual>();
  Visual& v = *slot;
  json::Value desc = actor_to_json(a)["components"]["mesh"];
  u32 texture = 0;
  const Material mat = material_for(a.mesh->material, &texture);
  const u64 key = fnv(json::stringify(desc)) ^ (static_cast<u64>(texture) * 0x9e3779b97f4a7c15ull);
  bool visible = !a.hidden;
  for (const Actor* p = level_.find(a.parent); p && visible; p = level_.find(p->parent)) visible = !p->hidden;
  if (running()) visible = visible && alive_[a.id];
  if (key != v.key || !v.mesh) {
    const MeshData m = shape_mesh(*a.mesh);
    MeshInput in = m.as_input(kMaxExtensionAttributes);
    in.material = mat;
    in.texture = texture;
    in.layers = layers_;
    in.visible = visible;
    in.transforms = Span<const f32>(world.m, 16);
    if (!v.mesh) v.mesh = r_.allocate_id();
    if (!r_.upsert(v.mesh, in)) {
      if (!r_.mesh(v.mesh)) { r_.release_id(v.mesh); v.mesh = 0; }
      return;
    }
    mesh_owner_[v.mesh] = a.id;
    v.key = key;
    v.world = world;
    v.visible = visible;
    return;
  }
  if (std::memcmp(v.world.m, world.m, sizeof world.m) != 0) {
    r_.update_instances(v.mesh, Span<const f32>(world.m, 16), {});
    v.world = world;
  }
  if (visible != v.visible) {
    r_.set_visible(v.mesh, visible);
    v.visible = visible;
  }
}

u32 CityPicking::part_at(const GameWorld& world, const PickHit& hit) {
  const auto city = world.cities_.find(world.actor_for_mesh(hit.mesh));
  if (city == world.cities_.end()) return 0;
  const auto& c = *city->second;
  if (hit.mesh == c.trunk || hit.mesh == c.crown)
    return hit.instance < c.geo.tree_parts.size() ? c.geo.tree_parts[hit.instance] : 0;
  const auto it = c.parts.find(hit.mesh);
  return it != c.parts.end() && hit.triangle < it->second.size() ? it->second[hit.triangle] : 0;
}

void GameWorld::sync_city(const Actor& a, const Mat4& world) {
  auto& slot = cities_[a.id];
  if (!slot) slot = std::make_unique<CityVisual>();
  CityVisual& c = *slot;
  auto foliage_material = [&](MeshInput& in) {
    if (!c.leaves || in.texture) return;
    in.texture = c.leaves;
    if (in.material.alpha == AlphaMode::blend) return;
    in.material.alpha = AlphaMode::mask;
    in.material.alpha_cutoff = 0.32f;
  };
  const u64 key = fnv(json::stringify(actor_to_json(a)["components"]["city"]));
  const bool visible = !a.hidden;
  if (key != c.key) {
    for (u32 m : c.chunk_meshes) { mesh_owner_.erase(m); r_.remove(m); }
    c.chunk_meshes.clear();
    c.parts.clear();
    if (c.trunk) { mesh_owner_.erase(c.trunk); r_.remove(c.trunk); c.trunk = 0; }
    if (c.crown) { mesh_owner_.erase(c.crown); r_.remove(c.crown); c.crown = 0; }
    c.key = key;
    if (!build_city_render(*a.city, c.geo)) return;
    if (!c.geo.crown_transforms.empty()) {
      if (!c.leaves) c.leaves = make_leaf_texture(r_);
      if (c.leaves) build_foliage(c.geo);
    }
    for (CityBatch& batch : city_batches(*a.city, c.geo)) {
      const bool windows = batch.kind == CityPart::building && a.city->night_windows;
      // Reuse the existing extension stream on unpainted street batches.
      // Keep markings white, and preserve the UVs and PBR values of user materials.
      const bool street = windows_ && batch.preset.empty() &&
                          (batch.kind == CityPart::road || batch.kind == CityPart::pavement);
      if (street) {
        MeshData& m = batch.mesh;
        m.extra_size = 4;
        m.extra.reserve(4 * m.vertex_count());
        const RoadOptions ro;
        for (u32 v = 0; v < m.vertex_count(); ++v) {
          const f32 z = m.positions[3 * v + 2];
          const bool road = batch.kind == CityPart::road;
          const f32 kind = !road || z == static_cast<f32>(ro.curb_z) ? -4.0f :
                           z == static_cast<f32>(ro.surface_z) ? -3.0f : 0.0f;
          m.extra.insert(m.extra.end(), {kind, a.city->pitch, c.geo.half, a.city->street * 0.375f});
        }
      }
      const bool facade = windows_ && windows && batch.preset.empty() && batch.mesh.extra_size == 4;
      if (facade && !c.facade) c.facade = make_facade(r_);
      if (facade && c.facade) map_facade(batch.mesh);
      MeshInput in = batch.mesh.as_input(windows || street ? 0 : kMaxExtensionAttributes);
      if (facade) in.texture = c.facade;
      in.material.roughness = batch.kind == CityPart::pavement ? 0.95f : 1;
      if (const auto* preset = material_preset(batch.preset)) in.material = material_for(preset->look, &in.texture);
      if (batch.kind == CityPart::tree) foliage_material(in);
      if (batch.kind == CityPart::road) {
        in.material.cast_shadow = false;
        in.material.double_sided = true;
      }
      in.layers = layers_;
      in.visible = visible;
      in.transforms = Span<const f32>(world.m, 16);
      const u32 id = r_.allocate_id();
      if (!r_.upsert(id, in)) { r_.release_id(id); continue; }
      c.chunk_meshes.push_back(id);
      c.parts.emplace(id, std::move(batch.parts));
      mesh_owner_[id] = a.id;
    }
    c.world = Mat4{};
    c.world.m[0] = 0;  // force the tree upload below
  }
  // Trees: per-instance transforms combine the city matrix.
  if ((std::memcmp(c.world.m, world.m, sizeof world.m) != 0 || !c.trunk) && !c.geo.trunk_transforms.empty()) {
    auto instanced = [&](u32& id, const MeshData& mesh, const std::vector<f32>& local, const std::vector<f32>& tints) {
      std::vector<f32> t(local.size());
      for (std::size_t i = 0; i + 15 < local.size(); i += 16) {
        const Mat4 m = world * Mat4::load(&local[i]);
        std::memcpy(&t[i], m.m, sizeof m.m);
      }
      if (id && r_.mesh(id)) { r_.update_instances(id, Span<const f32>(t.data(), t.size()), Span<const f32>(tints.data(), tints.size())); return; }
      id = r_.allocate_id();
      MeshInput in = mesh.as_input(windows_ ? 0 : kMaxExtensionAttributes);
      in.layers = layers_;
      in.visible = visible;
      in.material.roughness = 0.9f;
      if (&mesh == &c.geo.crown) foliage_material(in);
      in.transforms = Span<const f32>(t.data(), t.size());
      in.tints = Span<const f32>(tints.data(), tints.size());
      if (!r_.upsert(id, in)) { r_.release_id(id); id = 0; return; }
      mesh_owner_[id] = a.id;
    };
    if (windows_ && c.geo.crown.extra.empty()) {
      c.geo.crown.extra_size = 4;
      for (u32 v = 0; v < c.geo.crown.vertex_count(); ++v)
        c.geo.crown.extra.insert(c.geo.crown.extra.end(), {-5, 0, 0, 0});
    }
    instanced(c.trunk, c.geo.trunk, c.geo.trunk_transforms, {});
    instanced(c.crown, c.geo.crown, c.geo.crown_transforms, c.geo.crown_tints);
  }
  if (std::memcmp(c.world.m, world.m, sizeof world.m) != 0) {
    for (u32 m : c.chunk_meshes) r_.update_instances(m, Span<const f32>(world.m, 16), {});
    c.world = world;
  }
  if (visible != c.visible) {
    for (u32 m : c.chunk_meshes) r_.set_visible(m, visible);
    if (c.trunk) r_.set_visible(c.trunk, visible);
    if (c.crown) r_.set_visible(c.crown, visible);
    c.visible = visible;
  }
}

void GameWorld::remove_visual(ActorId id) {
  if (auto it = visuals_.find(id); it != visuals_.end()) {
    if (it->second->mesh) { mesh_owner_.erase(it->second->mesh); r_.remove(it->second->mesh); }
    visuals_.erase(it);
  }
  if (auto it = cities_.find(id); it != cities_.end()) {
    for (u32 m : it->second->chunk_meshes) { mesh_owner_.erase(m); r_.remove(m); }
    if (it->second->trunk) { mesh_owner_.erase(it->second->trunk); r_.remove(it->second->trunk); }
    if (it->second->crown) { mesh_owner_.erase(it->second->crown); r_.remove(it->second->crown); }
    if (it->second->facade) r_.delete_texture(it->second->facade);
    if (it->second->leaves) r_.delete_texture(it->second->leaves);
    cities_.erase(it);
  }
}

namespace {

/// Initial traffic of a city (deterministic for the seed).
template <typename T>
void plan_traffic(const CityComponent& city, std::vector<T>& out) {
  Rng rng(city.seed ^ 0x7a3f1c9bu);
  const f32 half = city.blocks * city.pitch * 0.5f;
  for (i32 i = 0; i < city.traffic; ++i) {
    T c;
    c.horizontal = rng.unit() < 0.5f;
    c.line = -half + static_cast<f32>(rng.below(static_cast<u32>(city.blocks) + 1)) * city.pitch;
    c.dir = rng.unit() < 0.5f ? 1.0f : -1.0f;
    c.lane = c.dir * city.street * 0.175f;
    c.along = rng.range(-half, half);
    c.speed = rng.range(9, 15);
    c.span = half + 60;
    const Vec3 colors[5] = {{0.85f, 0.12f, 0.1f}, {0.1f, 0.3f, 0.8f}, {0.95f, 0.8f, 0.2f}, {0.9f, 0.9f, 0.9f}, {0.15f, 0.6f, 0.3f}};
    const Vec3 c3 = colors[rng.below(5)];
    c.tint = {c3.x, c3.y, c3.z, 1};
    out.push_back(c);
  }
}

MeshData traffic_car_mesh() {
  MeshData car;
  primitives::append(car, primitives::box({4.0f, 1.9f, 0.9f}, {1, 1, 1}), Mat4::translate({0, 0, 0.75f}));
  primitives::append(car, primitives::box({2.0f, 1.7f, 0.6f}, {0.1f, 0.12f, 0.16f}), Mat4::translate({-0.2f, 0, 1.5f}));
  return car;
}

}  // namespace

void GameWorld::sync(const Level& level) {
  if (running()) return;
  level_ = level;
  edit_level_ = level;
  time_of_day_ = level.world.time_of_day;
  if (!particles_ready_) particles_ready_ = particles_.init(r_, 512);
  sync_ground(level.world);
  world_.clear();
  for (const Actor& a : level_.actors) world_[a.id] = level_.world_matrix(a.id);
  std::unordered_set<ActorId> keep_mesh, keep_city;
  for (const Actor& a : level_.actors) {
    if (a.mesh) { sync_actor_mesh(a, world_[a.id]); keep_mesh.insert(a.id); }
    if (a.city) { sync_city(a, world_[a.id]); keep_city.insert(a.id); }
  }
  std::vector<ActorId> drop;
  for (auto& [id, v] : visuals_) if (!keep_mesh.count(id)) drop.push_back(id);
  for (ActorId id : drop) {
    if (auto it = visuals_.find(id); it != visuals_.end()) {
      if (it->second->mesh) { mesh_owner_.erase(it->second->mesh); r_.remove(it->second->mesh); }
      visuals_.erase(it);
    }
  }
  drop.clear();
  for (auto& [id, c] : cities_) if (!keep_city.count(id)) drop.push_back(id);
  // Only the city: the new level may give a mesh actor the same id (remove_visual would take that mesh too).
  for (ActorId id : drop) {
    if (auto it = cities_.find(id); it != cities_.end()) {
      for (u32 m : it->second->chunk_meshes) { mesh_owner_.erase(m); r_.remove(m); }
      if (it->second->trunk) { mesh_owner_.erase(it->second->trunk); r_.remove(it->second->trunk); }
      if (it->second->crown) { mesh_owner_.erase(it->second->crown); r_.remove(it->second->crown); }
      if (it->second->facade) r_.delete_texture(it->second->facade);
      if (it->second->leaves) r_.delete_texture(it->second->leaves);
      cities_.erase(it);
    }
  }
  // Parked traffic for the editor view.
  std::vector<f32> transforms, tints;
  for (const Actor& a : level_.actors) {
    if (!a.city || a.hidden || a.city->traffic <= 0) continue;
    std::vector<Traffic> cars;
    plan_traffic(*a.city, cars);
    for (const Traffic& t : cars) {
      const Vec2 p = t.local();
      const Mat4 m = world_[a.id] * Mat4::trs({p.x, p.y, 0}, Quat::axis_angle({0, 0, 1}, t.yaw()), {1, 1, 1});
      transforms.insert(transforms.end(), m.m, m.m + 16);
      tints.insert(tints.end(), {t.tint.x, t.tint.y, t.tint.z, t.tint.w});
    }
  }
  if (transforms.empty()) {
    if (traffic_mesh_) r_.set_visible(traffic_mesh_, false);
  } else if (traffic_mesh_ && r_.mesh(traffic_mesh_) && r_.mesh(traffic_mesh_)->instance_count == transforms.size() / 16) {
    r_.set_visible(traffic_mesh_, true);
    r_.update_instances(traffic_mesh_, Span<const f32>(transforms.data(), transforms.size()), Span<const f32>(tints.data(), tints.size()));
  } else {
    if (!traffic_mesh_) traffic_mesh_ = r_.allocate_id();
    const MeshData car = traffic_car_mesh();
    MeshInput in = car.as_input(kMaxExtensionAttributes);
    in.material.roughness = 0.4f;
    in.material.metalness = 0.2f;
    in.layers = layers_;
    in.transforms = Span<const f32>(transforms.data(), transforms.size());
    in.tints = Span<const f32>(tints.data(), tints.size());
    if (!r_.upsert(traffic_mesh_, in) && !r_.mesh(traffic_mesh_)) { r_.release_id(traffic_mesh_); traffic_mesh_ = 0; }
  }
}

ActorId GameWorld::actor_for_mesh(u32 mesh) const {
  const auto it = mesh_owner_.find(mesh);
  return it == mesh_owner_.end() ? 0 : it->second;
}

bool GameWorld::actor_matrix(ActorId id, Mat4& out) const {
  const auto it = world_.find(id);
  if (it == world_.end()) return false;
  out = it->second;
  return true;
}

bool GameWorld::actor_bounds(ActorId id, Aabb& out) const {
  out = Aabb{};
  const Actor* a = level_.find(id);
  if (!a) return false;
  const auto w = world_.find(id);
  if (w == world_.end()) return false;
  if (a->mesh) {
    const Aabb b = shape_bounds(*a->mesh);
    for (int i = 0; i < 8; ++i) out.extend(w->second.transform_point({i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z}));
  }
  if (a->city) {
    const f32 half = a->city->blocks * a->city->pitch * 0.5f;
    for (int i = 0; i < 8; ++i)
      out.extend(w->second.transform_point({i & 1 ? half : -half, i & 2 ? half : -half, i & 4 ? a->city->max_height : 0.0f}));
  }
  if (!out.valid()) {
    // Actors without geometry (lights, empties): a small box at the origin.
    const Vec3 p = w->second.translation();
    out.extend(p - Vec3{0.25f, 0.25f, 0.25f});
    out.extend(p + Vec3{0.25f, 0.25f, 0.25f});
  }
  return true;
}

void GameWorld::actor_meshes(ActorId id, std::vector<u32>& out) const {
  if (auto it = visuals_.find(id); it != visuals_.end() && it->second->mesh) out.push_back(it->second->mesh);
  if (auto it = cities_.find(id); it != cities_.end()) out.insert(out.end(), it->second->chunk_meshes.begin(), it->second->chunk_meshes.end());
}

// ---------------------------------------------------------------------------
// lighting

f32 GameWorld::apply_lighting(Vec3 eye) {
  const WorldSettings& w = level_.world;
  const f32 angle = (time_of_day_ - 0.25f) * 2 * kPi;  // 0.25 sunrise, 0.5 noon, 0.75 sunset
  const f32 az = w.sun_azimuth * kDeg;
  // Sun path: rises in the east of the azimuth, highest at noon.
  const Vec3 across{kern::dm::cos(az + kPi * 0.5f), kern::dm::sin(az + kPi * 0.5f), 0};
  const Vec3 toward{kern::dm::cos(az), kern::dm::sin(az), 0};
  const Vec3 sun = normalize(across * (-kern::dm::cos(angle) * 0.62f) + toward * 0.38f + Vec3{0, 0, kern::dm::sin(angle)});
  const Vec3 moon = normalize(Vec3{-sun.x, -sun.y, max_of(0.35f, -sun.z)});
  const f32 night = smoothstep(0.06f, -0.16f, sun.z);
  const f32 dusk = 1 - smoothstep(0.0f, 0.46f, std::fabs(sun.z));
  Lighting l = r_.lighting();
  // Daylight balance: one sky irradiance (the environment dome, no extra hemisphere light on top) with
  // a clear-sky sun : sky irradiance of about 5 : 1 on a horizontal surface, as measured outdoors
  // (sun ~100 klx, sky ~20 klx), and a ground bounce that follows from that light.
  const Vec3 day_sun{4.6f, 4.05f, 3.46f}, dusk_sun{4.95f, 1.68f, 0.48f}, moon_light{0.16f, 0.2f, 0.32f};
  // Do not rotate a still-bright sun onto the opposite horizon at sunset.
  l.sun_direction = sun.z >= 0 ? sun : moon;
  l.sun_color = sun.z >= 0 ? mix3(day_sun, dusk_sun, dusk) * smoothstep(0.0f, 0.095f, sun.z)
                           : moon_light * smoothstep(0.0f, 0.16f, -sun.z);
  // The hemisphere light only remains as the night fill it always was.
  l.sky_color = Vec3{0.035f, 0.05f, 0.1f} * night;
  l.ground_color = Vec3{0.012f, 0.012f, 0.02f} * night;
  l.fog_color = mix3(mix3({0.474f, 0.584f, 0.716f}, {0.62f, 0.45f, 0.36f}, dusk * 0.6f), {0.03f, 0.04f, 0.07f}, night);
  l.fog_density = w.fog_density;
  // Ground haze that clears above the roofs, glows toward the sun and meets the sky at the horizon.
  l.fog_height_falloff = 0.012f;
  l.fog_sun_scatter = 0.55f * (1 - night * 0.7f);
  l.fog_horizon = 0.85f;
  l.env_intensity = 0.53f - 0.41f * night;
  l.env_zenith = mix3({0.065f, 0.185f, 0.48f}, {0.012f, 0.022f, 0.06f}, night);
  l.env_horizon = mix3(mix3({0.50f, 0.66f, 0.86f}, {0.52f, 0.35f, 0.30f}, dusk), {0.05f, 0.075f, 0.13f}, night);
  {
    // Ground bounce: radiance of a ground of albedo 0.25 lit by the sun and the sky (E / pi), as the
    // lower half of the environment, so shadowed walls receive what the sunlit street throws back.
    const auto lum = [](Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
    const f32 sky_radiance = lum(mix3(l.env_horizon, l.env_zenith, 0.35f)) * l.env_intensity;
    const f32 irradiance = lum(l.sun_color) * max_of(sun.z, 0.0f) + kPi * sky_radiance;
    const Vec3 bounce = Vec3{1.0f, 0.95f, 0.85f} * (0.25f * irradiance / kPi / max_of(l.env_intensity, 1e-3f));
    l.env_ground = mix3(bounce, {0.105f, 0.127f, 0.084f}, night);
  }
  l.exposure = w.exposure * (1.0f + 0.35f * night);
  r_.set_lighting(l);
  r_.set_ambient_occlusion_radius(w.ao_radius);
  r_.set_shadow_distance(w.shadow_distance);
  SkyState sky = r_.sky();
  sky.sun = sun;
  sky.moon = moon;
  sky.night = night;
  sky.clouds = w.clouds;
  r_.set_sky(sky);
  if (windows_) windows_->night = night;
  // Point lights: every light component of a living, visible actor.
  for (const Actor& a : level_.actors) {
    if (!a.light || a.hidden) continue;
    if (running() && !alive_[a.id]) continue;
    const auto it = world_.find(a.id);
    if (it == world_.end()) continue;
    lights_.request(it->second.translation(), srgb_to_linear(a.light->color), a.light->intensity * (1 + 1.8f * night), a.light->range);
  }
  // Muzzle flash: a short, bright warm light at the last shot's muzzle.
  if (running() && now_ms_ < flash_until_) lights_.request(flash_at_, {1.0f, 0.72f, 0.38f}, 9.0f * (1 + night), 7.0f);
  r_.set_point_lights(lights_.resolve(eye));
  return night;
}

// ---------------------------------------------------------------------------
// presentation of a running level

Mat4 GameWorld::animated_local(const Actor& a, f32 time) const {
  Transform t = a.transform;
  Mat4 m = transform_matrix(t);
  if (!a.rotator && !a.mover) return m;
  Vec3 p = t.position;
  if (a.mover) {
    const MoverComponent& mv = *a.mover;
    const f32 u = time / max_of(0.05f, mv.period) + mv.phase;
    f32 k = 0;
    switch (mv.mode) {
      case MoverMode::sine: k = 0.5f - 0.5f * kern::dm::cos(u * 2 * kPi); break;
      case MoverMode::ping_pong: { const f32 f = u - std::floor(u); k = f < 0.5f ? f * 2 : 2 - f * 2; break; }
      case MoverMode::loop: k = u - std::floor(u); break;
    }
    p = p + mv.offset * k;
  }
  Quat q = euler_to_quat(t.rotation);
  if (a.rotator) {
    const Vec3 rate = a.rotator->rate;
    const f32 speed = length(rate);
    if (speed > 1e-6f) q = q * Quat::axis_angle(rate / speed, speed * kDeg * time);
  }
  return Mat4::trs(p, quat_normalize(q), t.scale);
}

void GameWorld::compute_world_matrices(f32 time, f32 alpha) {
  for (ActorId id : order_) {
    const Actor* a = level_.find(id);
    if (!a) continue;
    const auto parent = world_.find(a->parent);
    const Mat4 parent_m = a->parent && parent != world_.end() ? parent->second : Mat4{};
    if (mode_ == SimMode::replica) {
      if (auto r = replica_poses_.find(id); r != replica_poses_.end()) {
        const auto b = body_of_actor_.find(id);
        world_[id] = Mat4::trs(r->second.first, r->second.second, b != body_of_actor_.end() ? b->second->scale : placement_of(level_.world_matrix(id)).scale);
        continue;
      }
    }
    if (auto b = body_of_actor_.find(id); b != body_of_actor_.end() && b->second->body.valid()) {
      physics::Pose p = physics_.pose(b->second->body);
      if (alpha < 1 && b->second->has_prev) {
        // Fix Your Timestep: draw between the last two physics states, so motion is smooth at any frame rate.
        const physics::Pose& q = b->second->prev;
        p.position = q.position + (p.position - q.position) * alpha;
        Quat r = p.rotation;
        if (q.rotation.x * r.x + q.rotation.y * r.y + q.rotation.z * r.z + q.rotation.w * r.w < 0) r = Quat{-r.x, -r.y, -r.z, -r.w};
        p.rotation = quat_normalize(Quat{q.rotation.x + (r.x - q.rotation.x) * alpha, q.rotation.y + (r.y - q.rotation.y) * alpha,
                                         q.rotation.z + (r.z - q.rotation.z) * alpha, q.rotation.w + (r.w - q.rotation.w) * alpha});
      }
      if (id == player_) { presented_player_ = p; presented_player_id_ = id; }
      Mat4 m = Mat4::trs(p.position, p.rotation, b->second->scale);
      const Pawn* pawn = a->controller && a->controller->mode == ControlMode::hovercar ? pawn_of(id) : nullptr;
      if (pawn && mode_ != SimMode::replica) {
        // Hover bob and lean (visual only).
        const f32 bob = 0.07f * kern::dm::sin(sim_time_ * 3.1f);
        const Quat lean = Quat::axis_angle({1, 0, 0}, -pawn->steer_vis * 0.18f + flip_roll_of(pawn->flip, pawn->flip_dir)) * Quat::axis_angle({0, 1, 0}, -pawn->pitch_vis);
        m = Mat4::trs(p.position + Vec3{0, 0, bob}, quat_normalize(p.rotation * lean), b->second->scale);
      }
      world_[id] = m;
      continue;
    }
    const ActorId owner = level_.body_owner(id);
    if (owner && owner != id && !a->rotator && !a->mover) {
      // Welded into an ancestor's body: keep the start offset to the body frame.
      auto b = body_of_actor_.find(owner);
      auto ow = world_.find(owner);
      if (b != body_of_actor_.end() && ow != world_.end()) {
        world_[id] = parent_m * transform_matrix(a->transform);
        continue;
      }
    }
    world_[id] = parent_m * animated_local(*a, time);
  }
}

void GameWorld::present(f64 now_ms, Vec3 eye) {
  const f32 frame_dt = now_ms_ > 0 ? static_cast<f32>(clamp((now_ms - now_ms_) / 1000.0, 0.0, 0.1)) : 1.0f / 60;
  now_ms_ = now_ms;
  present_soldier_art(now_ms, frame_dt);
  if (weather_) weather_->present();
  if (running()) {
    // Poses and visibility only (geometry does not change while simulating).
    for (auto& [id, v] : visuals_) {
      if (!v->mesh) continue;
      const Mat4& world = world_[id];
      if (std::memcmp(v->world.m, world.m, sizeof world.m) != 0) {
        r_.update_instances(v->mesh, Span<const f32>(world.m, 16), {});
        v->world = world;
      }
      const Actor* a = level_.find(id);
      bool visible = a && !a->hidden && alive_[id] && !art_hidden_.count(id);
      bool own = interior_view_ && id == player_;
      for (const Actor* p = a ? level_.find(a->parent) : nullptr; p && visible; p = level_.find(p->parent)) {
        visible = !p->hidden;
        own = own || (interior_view_ && p->id == player_);
      }
      visible = visible && !own;
      if (visible != v->visible) { r_.set_visible(v->mesh, visible); v->visible = visible; }
    }
    // Moving traffic.
    if (traffic_mesh_ && !traffic_.empty()) {
      std::vector<f32> transforms;
      transforms.reserve(traffic_.size() * 16);
      for (const auto& t : traffic_) {
        const physics::Pose p = physics_.pose(t->body);
        const Mat4 m = Mat4::trs(p.position - p.rotation.rotate({0, 0, 0.8f}), p.rotation, {1, 1, 1});
        transforms.insert(transforms.end(), m.m, m.m + 16);
      }
      r_.update_instances(traffic_mesh_, Span<const f32>(transforms.data(), transforms.size()), {});
    }
  }
  if (running() && !shots_.empty()) present_soldier(now_ms);
  if (particles_ready_) particles_.tick(now_ms, eye);
}

// ---------------------------------------------------------------------------
// simulation

void GameWorld::create_joints(const Actor& a) {
  for (const JointComponent& j : a.joints) {
    auto ab = body_of_actor_.find(a.id);
    if (ab == body_of_actor_.end()) { events_.push_back("Joint on \"" + a.name + "\" ignored: the actor has no body"); continue; }
    physics::Body bb;
    const Mat4 aw = level_.world_matrix(a.id);
    const Vec3 anchor = aw.transform_point(j.anchor);
    const Vec3 axis = normalize(matrix_rotation(aw).rotate(j.axis));
    if (j.target) {
      // The target's body: its own, an ancestor's, or its implicit static body.
      ActorId owner = level_.body_owner(j.target);
      if (!owner || !body_of_actor_.count(owner)) owner = j.target;
      auto tb = body_of_actor_.find(owner);
      if (tb == body_of_actor_.end()) { events_.push_back("Joint on \"" + a.name + "\" ignored: the target has no body"); continue; }
      bb = tb->second->body;
    } else {
      // Anchor to the world: a static body at the anchor.
      auto sb = std::make_unique<SimBody>();
      physics::BodySettings bs;
      bs.type = physics::BodyType::fixed;
      bs.position = anchor;
      sb->body = physics_.create_body(bs);
      sb->plan.owner = 0;
      bb = sb->body;
      bodies_.push_back(std::move(sb));
    }
    // Box3D measures B relative to A. The actor moves relative to its target, so
    // the target is body A (positive slider travel / hinge angle / motor speed move
    // the actor); wheel joints keep Box3D's order (A = chassis = the actor, B = wheel).
    physics::Body ba = ab->second->body;
    if (j.kind != JointKind::wheel) std::swap(ba, bb);
    physics::JointSettings js;
    js.body_a = ba;
    js.body_b = bb;
    js.collide_connected = j.collide_connected;
    const bool x_axis = j.kind == JointKind::slider;
    physics::Pose world_frame = physics::frame_from_axis(anchor, axis, x_axis);
    if (j.kind == JointKind::wheel) {
      // Box3D wheel: spins about frame Z (the joint axis), suspension along frame X
      // (the chassis' up direction, made orthogonal to the spin axis).
      Vec3 up = matrix_rotation(aw).rotate({0, 0, 1});
      up = normalize(up - axis * dot(up, axis), {0, 0, 1});
      const Vec3 y = cross(axis, up);
      const Mat4 basis = [&] {
        Mat4 m;
        m.m[0] = up.x; m.m[1] = up.y; m.m[2] = up.z;
        m.m[4] = y.x; m.m[5] = y.y; m.m[6] = y.z;
        m.m[8] = axis.x; m.m[9] = axis.y; m.m[10] = axis.z;
        return m;
      }();
      world_frame.rotation = matrix_rotation(basis);
    }
    auto local_frame = [&](physics::Body b) {
      const physics::Pose p = physics_.pose(b);
      const Quat inv{-p.rotation.x, -p.rotation.y, -p.rotation.z, p.rotation.w};
      return physics::Pose{inv.rotate(world_frame.position - p.position), quat_normalize(inv * world_frame.rotation)};
    };
    js.frame_a = local_frame(ba);
    js.frame_b = local_frame(bb);
    if (j.kind == JointKind::hinge && j.reference != 0) {
      // The joint reads `reference` in the build pose: frame A turned back by it about the hinge axis.
      const Quat back = Quat::axis_angle({0, 0, 1}, -j.reference * kDeg);
      js.frame_a.rotation = quat_normalize(js.frame_a.rotation * back);
    }
    js.enable_spring = j.enable_spring;
    // Spring stiffness stays below half the step rate (Box3D "Distance Joint": stiffer springs go unstable).
    const f32 max_hertz = 0.5f * clamp(level_.world.step_hz, 15.0f, 480.0f) * static_cast<f32>(clamp(level_.world.substeps, 1, 16));
    js.hertz = min_of(j.spring_hertz, max_hertz);
    js.damping_ratio = j.spring_damping;
    js.enable_limit = j.enable_limit;
    js.enable_motor = j.enable_motor;
    if (j.constraint_hertz > 0) {
      js.constraint_hertz = min_of(j.constraint_hertz, max_hertz);
      js.constraint_damping_ratio = j.constraint_damping > 0 ? j.constraint_damping : 2;
    } else if (j.servo) {
      // Servo chains (small robots) need stiff joints: the default softness lets light links stretch
      // (Box3D clamps this to a quarter of the sub-step rate).
      js.constraint_hertz = min_of(240.0f, max_hertz);
      js.constraint_damping_ratio = 2;
    }
    switch (j.kind) {
      case JointKind::hinge:
        js.type = physics::JointType::revolute;
        js.lower = j.lower * kDeg;
        js.upper = j.upper * kDeg;
        js.motor_speed = j.motor_speed * kDeg;
        js.max_motor_torque = j.max_motor_force;
        js.armature = j.armature;
        break;
      case JointKind::slider:
        js.type = physics::JointType::prismatic;
        js.lower = j.lower;
        js.upper = j.upper;
        js.motor_speed = j.motor_speed;
        js.max_motor_force = j.max_motor_force;
        break;
      case JointKind::ball:
        js.type = physics::JointType::spherical;
        js.upper = j.upper * kDeg;
        js.max_motor_torque = j.enable_motor ? j.max_motor_force : 0;
        js.motor_velocity = axis * (j.motor_speed * kDeg);
        break;
      case JointKind::fixed:
        js.type = physics::JointType::weld;
        if (j.enable_spring) { js.linear_hertz = js.angular_hertz = min_of(j.spring_hertz, max_hertz); js.linear_damping_ratio = js.angular_damping_ratio = j.spring_damping; }
        break;
      case JointKind::distance: {
        js.type = physics::JointType::distance;
        // Body A (the target) holds the rope at its origin (or at the world anchor),
        // body B (the actor) at the actor's anchor.
        const physics::Pose pa = physics_.pose(ba);
        const Vec3 target_anchor = j.target ? level_.world_matrix(j.target).translation() : anchor;
        const Quat inva{-pa.rotation.x, -pa.rotation.y, -pa.rotation.z, pa.rotation.w};
        js.frame_a = {inva.rotate(target_anchor - pa.position), {}};
        js.frame_b = {js.frame_b.position, {}};
        js.length = j.length > 0 ? j.length : max_of(0.01f, distance(anchor, target_anchor));
        js.lower = j.lower;
        js.upper = j.upper;
        js.motor_speed = j.motor_speed;
        js.max_motor_force = j.max_motor_force;
        break;
      }
      case JointKind::wheel:
        js.type = physics::JointType::wheel;
        js.lower = j.lower;
        js.upper = j.upper;
        js.motor_speed = j.motor_speed * kDeg;
        js.max_motor_torque = j.max_motor_force;
        break;
      case JointKind::motor:
        js.type = physics::JointType::motor;
        js.linear_hertz = j.enable_spring ? min_of(j.spring_hertz, max_hertz) : 4;
        js.angular_hertz = js.linear_hertz;
        js.linear_damping_ratio = js.angular_damping_ratio = j.enable_spring ? j.spring_damping : 1;
        js.max_spring_force = j.max_motor_force;
        js.max_spring_torque = j.max_motor_force;
        js.angular_velocity = axis * (j.enable_motor ? j.motor_speed * kDeg : 0.0f);
        js.max_velocity_torque = j.enable_motor ? j.max_motor_force : 0;
        break;
      case JointKind::parallel:
        js.type = physics::JointType::parallel;
        js.hertz = j.enable_spring ? min_of(j.spring_hertz, max_hertz) : 8;
        js.damping_ratio = j.enable_spring ? j.spring_damping : 1;
        js.max_torque = j.max_motor_force;
        break;
      case JointKind::no_collision:
        js.type = physics::JointType::filter;
        break;
    }
    auto sj = std::make_unique<SimJoint>();
    sj->actor = a.id;
    sj->target = j.target;
    sj->kind = j.kind;
    sj->index = static_cast<std::size_t>(&j - a.joints.data());
    sj->a = ba;
    sj->b = bb;
    sj->frame_a = js.frame_a;
    sj->frame_b = js.frame_b;
    sj->joint = physics_.create_joint(js);
    if (!sj->joint.valid()) { events_.push_back("Joint on \"" + a.name + "\" rejected: " + last_error()); continue; }
    physics_.set_joint_thresholds(sj->joint, j.break_force, j.break_torque);
    // A free geared hinge's bearing (JointComponent::friction).
    if (!j.servo && j.kind == JointKind::hinge && j.armature > 0 && j.friction > 0) physics_.set_joint_friction(sj->joint, j.friction, j.friction_rate, j.friction_softness);
    // Gear play between a geared hinge's drive and its link (JointComponent::play).
    // The drive has to sit on the rotor's side of it: a servo with a motor model (servo.h) or no servo.
    // The spring law turns the link itself; there is no play to take up then.
    const bool rotor_driven = !j.servo || servo_motor(j.servo_motor) != nullptr;
    if (j.kind == JointKind::hinge && j.armature > 0 && j.play > 0 && !rotor_driven) events_.push_back("Joint on \"" + a.name + "\": gear play needs the servo's motor model, it runs without play");
    if (j.kind == JointKind::hinge && j.armature > 0 && j.play > 0 && j.play_armature > 0 && j.play_softness > 0 && rotor_driven) {
      physics::World::JointPlay play;
      play.lower = -j.play * kDeg;
      play.upper = j.play * kDeg;
      play.armature = j.play_armature;
      play.damping = j.play_damping;
      play.stiffness = j.play_stiffness;
      play.rate = j.play_rate;
      play.softness = j.play_softness;
      for (int k = 0; k < 5; ++k) play.impedance[k] = j.play_impedance[k];
      physics_.set_joint_play(sj->joint, play);
      sj->play = true;
      sj->play_def = play;
    }
    // A geared hinge's limits as a soft row of the step's solve (JointComponent::limit_softness).
    if (j.kind == JointKind::hinge && j.armature > 0 && j.enable_limit && j.limit_softness > 0) {
      physics::World::JointSoftLimit limit;
      limit.stiffness = j.limit_stiffness;
      limit.rate = j.limit_rate;
      limit.softness = j.limit_softness;
      for (int k = 0; k < 5; ++k) limit.impedance[k] = j.limit_impedance[k];
      physics_.set_joint_soft_limit(sj->joint, limit);
    }
    if (j.servo && j.kind == JointKind::hinge) {
      sj->servo = true;
      sj->servo_target = j.servo_target * kDeg;
      sj->servo_stiffness = j.servo_stiffness;
      sj->servo_damping = j.servo_damping;
      sj->servo_friction = j.servo_friction;
      sj->servo_torque = j.max_motor_force;
      sj->motor = servo_motor(j.servo_motor);
      sj->motor_scale = j.servo_scale;
      sj->motor_invweight = j.servo_invweight;
      sj->motor_voltage = j.servo_voltage;
      sj->motor_voltage_drop = j.servo_voltage_drop;
      sj->motor_friction_scale = j.servo_friction_scale;
      sj->motor_voltage_limit = j.servo_voltage_limit;
      if (!j.servo_motor.empty() && !sj->motor) events_.push_back("Joint on \"" + a.name + "\": no motor model \"" + j.servo_motor + "\", it runs on the spring law");
    }
    joints_.push_back(std::move(sj));
  }
}

physics::Body GameWorld::create_body(const BodyPlan& plan) {
  physics::BodySettings bs;
  bs.type = plan.motion == Motion::dynamic ? physics::BodyType::dynamic : plan.motion == Motion::kinematic ? physics::BodyType::kinematic : physics::BodyType::fixed;
  bs.position = plan.position;
  bs.rotation = plan.rotation;
  const Actor* owner = level_.find(plan.owner);
  const bool player = owner && owner->controller;
  if (owner && owner->body && !plan.implicit) {
    const BodyComponent& b = *owner->body;
    bs.linear_damping = b.linear_damping;
    bs.angular_damping = b.angular_damping;
    bs.gravity_scale = b.gravity_scale;
    bs.bullet = b.bullet;
    bs.awake = b.start_awake;
    bs.enable_sleep = b.allow_sleep;
    bs.linear_velocity = b.linear_velocity;
    bs.angular_velocity = b.angular_velocity * kDeg;
  }
  // Fast player vehicles are bullets: continuous collision against other dynamic bodies too (Box3D "Bullets").
  if (player && (owner->controller->mode == ControlMode::hovercar || owner->controller->mode == ControlMode::vehicle)) bs.bullet = true;
  if (player) bs.enable_sleep = false;
  bs.user = plan.owner;
  const physics::Body body = physics_.create_body(bs);
  if (!body.valid()) return body;
  // Events cost: Box3D reports contact / sensor / hit events when a shape asks for them,
  // so only the shapes whose events the game reads enable them ("Sensor Events", "Hit Events").
  const std::string body_sound = owner && owner->body ? owner->body->impact_sound : std::string();
  for (const ShapePlan& sp : plan.shapes) {
    // The collider's own impact sound, else its body's ("auto").
    const std::string& sound = sp.source.impact_sound == "auto" ? body_sound : sp.source.impact_sound;
    const bool impact_sound = !sound.empty() && sound != "none" && sound != "auto";
    physics::ShapeSettings ss;
    ss.kind = sp.kind;
    ss.center = sp.center;
    ss.rotation = sp.rotation;
    ss.size = sp.size;
    ss.radius = sp.radius;
    ss.length = sp.length;
    ss.points = Span<const Vec3>(sp.points.data(), sp.points.size());
    ss.indices = Span<const u32>(sp.indices.data(), sp.indices.size());
    ss.material.density = max_of(0.001f, sp.source.density);
    ss.material.friction = sp.source.friction;
    ss.material.restitution = sp.source.restitution;
    ss.material.rolling_resistance = sp.source.rolling_resistance;
    ss.material.soft_mass = sp.source.soft_mass;
    ss.material.soft_stiffness = sp.source.soft_stiffness;
    ss.material.soft_damping = sp.source.soft_damping;
    for (int k = 0; k < 5; ++k) ss.material.soft_impedance[k] = sp.source.soft_impedance[k];
    // Contact points of its own on flat ground, from a named model (real size: scaled here).
    std::vector<Vec3> contact_points;
    std::vector<i32> contact_starts, contact_edges;
    if (sp.kind == physics::ShapeKind::hull && !sp.source.contact_model.empty()) {
      if (const ContactModel* m = contact_model(sp.source.contact_model)) {
        const f32 scale = sp.source.contact_scale > 0 ? sp.source.contact_scale : 1.0f;
        contact_points.reserve(m->points.size / 3);
        for (std::size_t k = 0; k + 2 < m->points.size; k += 3) contact_points.push_back(Vec3{m->points[k], m->points[k + 1], m->points[k + 2]} * scale);
        contact_starts.assign(m->edge_start.begin(), m->edge_start.end());
        contact_edges.assign(m->edges.begin(), m->edges.end());
        ss.contact_points = Span<const Vec3>(contact_points.data(), contact_points.size());
        ss.contact_edge_start = Span<const i32>(contact_starts.data(), contact_starts.size());
        ss.contact_edges = Span<const i32>(contact_edges.data(), contact_edges.size());
        ss.contact_spacing = m->spacing * scale;
        ss.contact_band = m->band * scale;
      } else {
        events_.push_back("Collider of \"" + (level_.find(sp.actor) ? level_.find(sp.actor)->name : std::string("?")) + "\": unknown contact model \"" + sp.source.contact_model + "\"");
      }
    }
    physics::parse_surface(sp.source.surface, ss.material.surface);
    ss.material.priority = sp.source.priority;
    ss.material.condim = sp.source.condim;
    ss.material.sensor = sp.source.sensor;
    ss.material.category_bits = sp.source.category;
    ss.material.mask_bits = sp.source.mask;
    ss.material.group_index = sp.source.group;
    // Logic graphs listen to overlaps and hits of anything that moves.
    ss.material.sensor_events = sp.source.sensor || player || (logic_events_ && plan.motion != Motion::fixed);
    ss.material.contact_events = player;
    ss.material.hit_events = plan.motion == Motion::dynamic && (player || impact_sound || logic_events_);
    ss.material.user = sp.actor;
    const physics::Shape shape = physics_.create_shape(body, ss);
    if (shape.valid() && impact_sound) shape_sound_[shape.id] = sound;
    if (!shape.valid()) {
      const std::string why = last_error();
      events_.push_back("Collider of \"" + (level_.find(sp.actor) ? level_.find(sp.actor)->name : std::string("?")) + "\" skipped: " + why);
    }
  }
  if (owner) {
    if (owner->body && owner->body->mass > 0 && plan.motion == Motion::dynamic) {
      if (owner->body->explicit_inertia()) physics_.set_mass_data(body, owner->body->mass, owner->body->center_of_mass, owner->body->inertia);
      else physics_.set_mass(body, owner->body->mass);
    }
    physics::MotionLocks locks;
    if (owner->body) for (int i = 0; i < 3; ++i) { locks.linear[i] = owner->body->lock_linear[i]; locks.angular[i] = owner->body->lock_angular[i]; }
    if (owner->controller && owner->controller->mode != ControlMode::rolling && owner->controller->mode != ControlMode::walker)
      locks.angular[0] = locks.angular[1] = true;  // vehicles, characters and flyers stay upright
    physics_.set_motion_locks(body, locks);
  }
  return body;
}

bool GameWorld::start_level(std::string_view path, SimMode mode) {
  if (!project_) return fail("start_level %.*s: the world has no project - a program makes its world from its Engine (GameWorld(Engine&)) or as an object of its Blueprints, then it has the program's; a host without a program gives one (set_project)", static_cast<int>(path.size()), path.data());
  std::string why;
  const std::string* text = project_->level_text(path, &why);
  if (!text) return fail("start_level: %s", why.c_str());
  Level level;
  if (!from_text(*text, level, &why)) return fail("start_level %.*s: %s", static_cast<int>(path.size()), path.data(), why.c_str());
  return start(level, mode);
}

bool GameWorld::start(const Level& given, SimMode mode) {
  ++session_;
  if (mode == SimMode::none) return fail("choose Simulate or Play");
  // The device profile's world settings on the level's (kern/docs/project.md 2.: the level's, then the profile's keys).
  Level profiled;
  const bool overlay = project_ && !profile_.empty();
  if (overlay) {
    const DeviceProfile* d = project_->settings.profile(profile_);
    if (!d) {
      std::string names;
      for (const DeviceProfile& p : project_->settings.profiles) names += (names.empty() ? "" : ", ") + p.name;
      return fail("start: the device profile \"%s\" is none of the project's (it has: %s)", profile_.c_str(), names.empty() ? "none" : names.c_str());
    }
    profiled = given;
    std::string why;
    if (!overlay_world(d->world, profiled.world, &why)) return fail("start: the device profile \"%s\".world: %s", profile_.c_str(), why.c_str());
  }
  const Level& level = overlay ? profiled : given;
  if (running()) stop();
  for (const Issue& i : validate(level))
    if (i.error) return fail("%s", i.text.c_str());
  if (project_)
    for (const std::string& c : library_conflicts(level, *project_)) return fail("%s", c.c_str());
  // A template and its children are not in the world: the world keeps them apart for spawn (kern/docs/runtime_actors.md).
  Level world_part = level;
  world_part.actors.clear();
  templates_ = Level{};
  for (const Actor& a : level.actors) (template_of(level, a.id) ? templates_ : world_part).actors.push_back(a);
  sync(world_part);
  level_ = std::move(world_part);
  edit_level_ = level;
  physics::WorldSettings ws;
  ws.gravity = level.world.gravity;
  ws.contact_hertz = level.world.contact_hertz;
  ws.contact_damping_ratio = level.world.contact_damping;
  ws.contact_speed = level.world.contact_speed;
  // Box3D reports hits from this approach speed on. Logic and camera shake use kHitSpeed; impact
  // sounds may ask for softer touches (a small robot's plastic taps and steps).
  ws.hit_event_threshold = kHitSpeed;
  auto sounds = [](const std::string& s) { return !s.empty() && s != "none" && s != "auto"; };
  for (const Actor& a : level.actors) {
    if (!a.body || a.body->motion != Motion::dynamic) continue;
    bool any = sounds(a.body->impact_sound);
    for (const ColliderComponent& c : a.colliders) any |= sounds(c.impact_sound);
    if (any) ws.hit_event_threshold = min_of(ws.hit_event_threshold, max_of(kMinImpactThreshold, a.body->impact_threshold));
  }
  // A world with a Micro Duck combines friction as the simulator its policies were trained in
  // (MuJoCo: equal priority, the larger; physics::WorldSettings::mujoco_friction).
  for (const Actor& a : level.actors) ws.mujoco_friction = ws.mujoco_friction || (a.controller && a.controller->mode == ControlMode::walker);
  shape_sound_.clear();
  if (!physics_.create(ws)) return false;
  mode_ = mode;
  paused_ = false;
  accumulator_ = 0;
  sim_time_ = 0;
  step_count_ = 0;
  time_of_day_ = level.world.time_of_day;
  broken_joints_ = 0;
  events_.clear();
  respawns_.clear();
  alive_.clear();
  for (const Actor& a : level_.actors) alive_[a.id] = true;
  logic_events_ = !level_.logic.empty();
  for (const Actor& a : level_.actors) logic_events_ |= a.logic.has_value() && !a.logic->empty();

  // Hierarchy order: parents before children.
  order_.clear();
  std::unordered_set<ActorId> placed;
  std::vector<ActorId> stack;
  for (ActorId top : level_.children(0)) stack.push_back(top);
  std::reverse(stack.begin(), stack.end());
  while (!stack.empty()) {
    const ActorId id = stack.back();
    stack.pop_back();
    if (placed.count(id)) continue;
    placed.insert(id);
    order_.push_back(id);
    std::vector<ActorId> kids = level_.children(id);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) stack.push_back(*it);
  }
  for (const Actor& a : level_.actors)
    if (!placed.count(a.id)) order_.push_back(a.id);

  // Bodies.
  for (BodyPlan& plan : plan_bodies(level_)) {
    auto sb = std::make_unique<SimBody>();
    sb->body = create_body(plan);
    if (!sb->body.valid()) { stop(); return false; }
    if (const Actor* owner = level_.find(plan.owner)) {
      sb->scale = placement_of(level_.world_matrix(owner->id)).scale;
      sb->animated = plan.motion == Motion::kinematic && (owner->rotator || owner->mover);
      if (!sb->animated && plan.motion == Motion::kinematic) {
        for (const Actor* p = level_.find(owner->parent); p && !sb->animated; p = level_.find(p->parent)) sb->animated = p->rotator || p->mover;
      }
    }
    actor_of_body_[sb->body.id] = plan.owner;
    sb->plan = std::move(plan);
    if (sb->plan.owner && !level_.find(sb->plan.owner)->city) body_of_actor_[sb->plan.owner] = sb.get();
    bodies_.push_back(std::move(sb));
  }

  // Joints.
  for (const Actor& a : level_.actors) create_joints(a);
  learn_motions();
  create_walkers();

  // City traffic: kinematic cars on the lanes.
  for (const Actor& a : level_.actors) {
    if (!a.city || a.hidden || a.city->traffic <= 0) continue;
    std::vector<Traffic> cars;
    plan_traffic(*a.city, cars);
    const Mat4 cm = level_.world_matrix(a.id);
    const Placement cp = placement_of(cm);
    for (Traffic& t : cars) {
      auto car = std::make_unique<Traffic>(t);
      car->city = a.id;
      car->city_matrix = cm;
      const Vec2 p = t.local();
      physics::BodySettings bs;
      bs.type = physics::BodyType::kinematic;
      bs.position = cm.transform_point({p.x, p.y, 0.8f});
      bs.rotation = quat_normalize(cp.rotation * Quat::axis_angle({0, 0, 1}, t.yaw()));
      bs.enable_sleep = false;
      car->body = physics_.create_body(bs);
      physics::ShapeSettings ss;
      ss.kind = physics::ShapeKind::box;
      ss.size = {4.0f, 1.9f, 1.6f};
      ss.material.friction = 0.4f;
      physics_.create_shape(car->body, ss);
      traffic_.push_back(std::move(car));
    }
  }

  // The possessed player.
  player_ = 0;
  if (mode == SimMode::play) {
    auto possessable = [&](const Actor& a) {
      return a.controller && a.body && a.body->motion == Motion::dynamic && body_of_actor_.count(a.id) && body_of_actor_[a.id]->body.valid();
    };
    if (const Actor* chosen = level_.find(default_player(level_)); chosen && possessable(*chosen)) player_ = chosen->id;
    else
      for (const Actor& a : level_.actors)
        if (possessable(a)) { player_ = a.id; break; }
  }
  pawns_.clear();
  if (logic_jobs_) logic_jobs_->clear();
  logic_.reset();
  logic_host_.reset();
  overlaps_.clear();
  health_.clear();
  shots_.clear();
  view_valid_ = false;
  if (viewmodel_mesh_) { r_.remove(viewmodel_mesh_); r_.release_id(viewmodel_mesh_); viewmodel_mesh_ = 0; }
  release_soldier_art();  // fresh decals, tracers and rigs for every run
  idle_pawn_ = Pawn{};
  pw_ = &idle_pawn_;
  local_ = nullptr;
  alive_changes_.clear();
  replica_poses_.clear();
  if (player_) {
    auto pawn = std::make_unique<Pawn>();
    pawn->actor = pawn->source = player_;
    pawn->actors.push_back(player_);
    const physics::Pose p = physics_.pose(body_of_actor_[player_]->body);
    pawn->spawn_position = p.position;
    pawn->spawn_rotation = p.rotation;
    pawn->yaw = yaw_of(p.rotation) / kDeg;
    camera_yaw_ = pawn->yaw;
    local_ = pw_ = pawn.get();
    pawns_.push_back(std::move(pawn));
    possess_character(true);
  }
  camera_reset_ = true;
  camera_pitch_ = 18;
  camera_zoom_ = 1;
  shake_ = 0;
  last_impact_.clear();
  cues_.clear();

  // Rules.
  const f32 best = hud_.best;
  hud_ = Hud{};
  hud_.best = best;
  hud_.title = level_.world.title.empty() ? level_.name : level_.world.title;
  for (const Actor& a : level_.actors) if (a.pickup) ++hud_.pickups_total;
  hud_.status = mode == SimMode::play ? GameStatus::playing : GameStatus::inactive;
  if (level_.world.time_limit > 0) hud_.remaining = level_.world.time_limit;
  if (player_ && level_.find(player_)->controller->boost) hud_.boost = 1;
  if (mode == SimMode::play) say(hud_.title);

  health_.clear();
  shots_.clear();
  fov_now_ = 0;
  recoil_pitch_ = recoil_yaw_ = recoil_roll_ = shake_energy_ = land_dip_ = 0;
  for (const Actor& a : level_.actors) init_combat(a.id);
  if (player_ && level_.find(player_)->controller->mode == ControlMode::soldier) camera_pitch_ = 0;

  world_.clear();
  for (const Actor& a : level_.actors) world_[a.id] = level_.world_matrix(a.id);
  compute_world_matrices(0);
  // Logic graphs (the authority runs them; replicas switch them off in start_replica).
  start_logic();
  if (logic_) logic_->begin();
  return true;
}

void GameWorld::init_combat(ActorId id) {
  const Actor* a = level_.find(id);
  if (!a) return;
  if (a->health) health_[id] = HealthState{a->health->max_health, a->health->armor};
  if (a->weapon)
    if (Pawn* p = pawn_of(id)) { p->mag = a->weapon->magazine; p->reserve = a->weapon->reserve; }
}

void GameWorld::stop() {
  if (!running()) return;
  if (logic_) logic_->end();   // (End Play: while the world still is what it was)
  if (logic_jobs_) logic_jobs_->clear();   // (the jobs of its Blueprints the interpreter ran end with it: none runs on a thread when this returns)
  release_soldier_art();
  grab_.end();
  walkers_.clear();
  learned_.clear();
  joints_.clear();
  traffic_.clear();
  weather_.reset();
  bodies_.clear();
  body_of_actor_.clear();
  actor_of_body_.clear();
  physics_.destroy();
  mode_ = SimMode::none;
  player_ = 0;
  pawns_.clear();
  idle_pawn_ = Pawn{};
  pw_ = &idle_pawn_;
  local_ = nullptr;
  replica_poses_.clear();
  alive_changes_.clear();
  paused_ = false;
  if (particles_ready_) particles_.clear();
  hud_.status = GameStatus::inactive;
  cues_.clear();
  templates_ = Level{};
  sync(edit_level_);
}

bool GameWorld::set_mode(SimMode mode) {
  if (!running() || mode == SimMode::none) return false;
  if (mode == mode_) return true;
  if (mode == SimMode::play) {
    auto possessable = [&](const Actor& a) {
      return a.controller && body_of_actor_.count(a.id) && body_of_actor_[a.id]->body.valid() && physics_.body_type(body_of_actor_[a.id]->body) != physics::BodyType::fixed;
    };
    if (const Actor* chosen = level_.find(default_player(level_)); chosen && possessable(*chosen)) player_ = chosen->id;
    else
      for (const Actor& a : level_.actors)
        if (possessable(a)) { player_ = a.id; break; }
    if (!player_) return fail("no actor with a player controller to possess");
    hud_.status = GameStatus::playing;
    camera_reset_ = true;
    mode_ = mode;
    if (!local_ || local_->actor != player_) {
      // Possess a pawn for the player (the same state survives eject / possess).
      Pawn* existing = pawn_of(player_);
      if (!existing) {
        auto pawn = std::make_unique<Pawn>();
        pawn->actor = pawn->source = player_;
        pawn->actors.push_back(player_);
        const physics::Pose p = physics_.pose(body_of_actor_[player_]->body);
        pawn->spawn_position = p.position;
        pawn->spawn_rotation = p.rotation;
        existing = pawn.get();
        pawns_.push_back(std::move(pawn));
      }
      local_ = existing;
    }
    pw_ = local_;
    pw_->yaw = camera_yaw_;
    possess_character(true);
  } else {
    if (local_) { pw_ = local_; possess_character(false); }
    pw_ = &idle_pawn_;
    player_ = 0;
  }
  mode_ = mode;
  return true;
}

bool GameWorld::restart() {
  if (!running()) return false;
  const Level level = edit_level_;
  const SimMode mode = mode_;
  stop();
  return start(level, mode);
}

void GameWorld::step(f32 dt, const PlayInput& input) {
  last_input_ = input;
  if (!running() || paused_) return;
  if (shots_.size() > 192) shots_.erase(shots_.begin(), shots_.begin() + 64);  // nobody presents them (headless server)
  // Fix Your Timestep (Glenn Fiedler): the frame produces time, the simulation consumes it in fixed
  // steps h; the remainder carries over and the renderer draws between the last two states.
  // A long frame (a hitch, a background tab) is clamped, and so is the number of steps per frame
  // (the "spiral of death": a step that costs more than h would otherwise never catch up) - then
  // the game runs slower for a moment instead of dropping its fixed step.
  // The world's time scale (WorldSettings::time_scale) turns the frame's real time into simulated time.
  const f64 h = 1.0 / static_cast<f64>(clamp(level_.world.step_hz, 15.0f, 480.0f));
  const f64 scale = static_cast<f64>(level_.world.clock_scale());
  accumulator_ += clamp(static_cast<f64>(dt), 0.0, 0.25) * scale;
  const u32 max_steps = static_cast<u32>(std::ceil(0.1 * scale / h));  // at most 0.1 s of real time per frame
  u32 steps = 0;
  while (accumulator_ >= h && steps < max_steps) {
    for (auto& b : bodies_)
      if (b->body.valid() && b->plan.motion != Motion::fixed) { b->prev = physics_.pose(b->body); b->has_prev = true; }
    fixed_step(input, static_cast<f32>(h));
    accumulator_ -= h;
    ++steps;
  }
  if (accumulator_ >= h) accumulator_ = std::fmod(accumulator_, h);  // behind: drop whole steps, keep the phase
  warm_walker_voices();
  if (level_.world.day_length > 0) {
    time_of_day_ += dt / level_.world.day_length;
    time_of_day_ -= std::floor(time_of_day_);
  }
  const f32 alpha = static_cast<f32>(clamp(accumulator_ / h, 0.0, 1.0));
  compute_world_matrices(sim_time_ - (1 - alpha) * static_cast<f32>(h), alpha);
}

void GameWorld::step_once(const PlayInput& input) {
  if (!running()) return;
  fixed_step(input, 1.0f / clamp(level_.world.step_hz, 15.0f, 480.0f));
  compute_world_matrices(sim_time_);
}

void GameWorld::fixed_step(const PlayInput& input, f32 h) {
  if (hud_.status == GameStatus::playing)
    for (auto& pawn : pawns_) {
      if (mode_ == SimMode::simulate && pawn.get() == local_) continue;  // ejected: the local pawn rests
      pw_ = pawn.get();
      if (pawn->commanded && pawn.get() != local_ && run_commands(*pawn, h)) continue;
      PlayInput in = pawn.get() == local_ ? input : pawn->input;
      if (pawn.get() == local_) pawn->yaw = camera_yaw_;
      else if (in.has_view_yaw) pawn->yaw = in.view_yaw;
      pawn->pitch = pawn.get() == local_ ? camera_pitch_ : in.view_pitch;
      logic_inputs(*pawn, in);
      const Actor* pa = level_.find(pawn->actor);
      if (pa && pa->controller && pa->controller->mode == ControlMode::soldier) drive_soldier(in, h);
      else if (pa && pa->controller && pa->controller->mode == ControlMode::walker) drive_walker(in, h);
      else drive_player(in, h);
    }
  pw_ = local_ ? local_ : &idle_pawn_;
  // Kinematic animation targets.
  compute_world_matrices(sim_time_ + h);
  for (const auto& b : bodies_) {
    if (!b->animated || !b->body.valid()) continue;
    const Mat4& m = world_[b->plan.owner];
    // world_ for animated bodies came from the body; recompute from the parent chain.
    const Actor* a = level_.find(b->plan.owner);
    if (!a) continue;
    Mat4 parent;
    if (a->parent) parent = world_[a->parent];
    const Placement p = placement_of(parent * animated_local(*a, sim_time_ + h));
    physics_.set_target_pose(b->body, physics::Pose{p.position, p.rotation}, h);
    (void)m;
  }
  drive_traffic(h);
  drive_walkers(h);
  if (!controllers_only_) {   // (set_controllers_only: a world of fed controllers moves no body)
    drive_servos(h);
    grab_.update(h);
    if (weather_) weather_->tick(h);
    physics_.step(h, clamp(level_.world.substeps, 1, 64));
    if (weather_) weather_->contacts(h);
  }
  // Simulation time counts fixed steps (no float sum that drifts with the run's length).
  ++step_count_;
  sim_time_ = static_cast<f32>(static_cast<f64>(step_count_) / static_cast<f64>(clamp(level_.world.step_hz, 15.0f, 480.0f)));
  if (hud_.status == GameStatus::playing) {
    hud_.elapsed += h;
    if (level_.world.time_limit > 0) hud_.remaining = max_of(0.0f, level_.world.time_limit - hud_.elapsed);
  }
  handle_events();
  if (hud_.status == GameStatus::playing && !health_.empty()) update_health(h);
  // The order of a step's end (FixedStep): the program's fixed step, then the Blueprints' Event Tick.
  if (fixed_step_) fixed_step_->fixed_step(static_cast<f64>(h));
  if (logic_) logic_->tick(h);
  // Respawning pickups.
  for (std::size_t i = 0; i < respawns_.size();) {
    if (sim_time_ >= respawns_[i].at) {
      set_actor_alive(respawns_[i].id, true);
      respawns_.erase(respawns_.begin() + static_cast<std::ptrdiff_t>(i));
    } else ++i;
  }
  if (hud_.status == GameStatus::playing) {
    hud_.message_age += h;
    const WorldSettings& w = level_.world;
    if (w.time_limit > 0) {
      if (hud_.remaining <= 0) {
        if (w.goal == GameGoal::survive) finish(GameStatus::won, "Survived!");
        else finish(GameStatus::lost, "Time is up");
      }
    }
    for (auto& pawn : pawns_) {
      auto b = body_of_actor_.find(pawn->actor);
      if (b == body_of_actor_.end() || !b->second->body.valid()) continue;
      const physics::Body pb = b->second->body;
      pw_ = pawn.get();
      if (physics_.pose(pb).position.z < w.kill_z) respawn_player();
      if (pawn.get() == local_ && player_) hud_.speed = length(physics_.linear_velocity(pb));
    }
    pw_ = local_ ? local_ : &idle_pawn_;
    if (w.goal == GameGoal::score && w.score_target > 0 && hud_.score >= w.score_target) finish(GameStatus::won, "Target score reached!");
  } else {
    hud_.message_age += h;
  }
}

void GameWorld::predict_physics_step(f32 dt, bool live) {
  // A network client's physics step for its own driven player. Only it moves: the others are kinematic
  // where they are shown; the traffic (decoration) goes on with the live steps, not with replayed ones.
  std::vector<std::pair<physics::Body, physics::World::BodyState>> traffic;
  if (!live)
    for (const auto& t : traffic_)
      if (t->body.valid()) traffic.push_back({t->body, physics_.body_state(t->body)});
  if (live) drive_traffic(dt);
  physics_.step(dt, clamp(level_.world.substeps, 1, 64));
  for (const auto& [body, state] : traffic) physics_.set_body_state(body, state);
}

bool GameWorld::run_commands(Pawn& pawn, f32 h) {
  const Actor* a = level_.find(pawn.actor);
  if (!a || !a->controller || a->controller->mode == ControlMode::walker) return false;
  const ControlMode mode = a->controller->mode;
  auto run = [&](const PlayInput& in) {
    pawn.input = in;
    if (in.has_view_yaw) pawn.yaw = in.view_yaw;
    pawn.pitch = in.view_pitch;
    logic_inputs(pawn, in);
    if (mode == ControlMode::soldier) drive_soldier(in, h);
    else drive_player(in, h);
  };
  if (driven_mode(mode)) {
    // A driven player: one command a physics step. None there (late, or its client's clock behind):
    // its last input once more, counted - the client then runs a little ahead (time dilation).
    if (!pawn.commands.empty()) {
      const PawnCommand cmd = pawn.commands.front();
      pawn.commands.erase(pawn.commands.begin());
      run(cmd.input);
      pawn.command_last = cmd.sequence;
    } else {
      run(pawn.input);
      ++pawn.starved;
    }
    return true;
  }
  // A walking player runs its commands: one a step, more only with the steps it waited (at most a
  // quarter second of them) - never faster than the clock (Source's usercmds; no speed hack).
  const f32 burst = max_of(1.0f, clamp(level_.world.step_hz, 15.0f, 480.0f) * 0.25f);
  pawn.command_credit = min_of(burst, pawn.command_credit + 1);
  bool ran = false;
  while (pawn.command_credit >= 1 && !pawn.commands.empty()) {
    const PawnCommand cmd = pawn.commands.front();
    pawn.commands.erase(pawn.commands.begin());
    pawn.command_credit -= 1;
    run(cmd.input);
    pawn.command_last = cmd.sequence;
    ran = true;
  }
  if (!ran) {
    ++pawn.starved;
    // Waiting for its next command: it stands where its last one left it.
    auto it = body_of_actor_.find(pawn.actor);
    if (pawn.use_mover && it != body_of_actor_.end() && it->second->body.valid()) {
      const physics::Body body = it->second->body;
      const Quat facing = mode == ControlMode::soldier ? Quat::axis_angle({0, 0, 1}, pawn.yaw * rt::kDegree)
                          : pawn.faces                 ? Quat::axis_angle({0, 0, 1}, pawn.facing)
                                                       : physics_.pose(body).rotation;
      physics_.set_target_pose(body, physics::Pose{pawn.mover.position() + Vec3{0, 0, pawn.mover_lift}, facing}, h);
    }
  }
  return true;
}

bool GameWorld::grounded(physics::Body body, f32 reach) const {
  // A sphere sweep (not a single ray) so ledges and gaps under the centre still count.
  const physics::Pose p = physics_.pose(body);
  const f32 r = clamp(reach * 0.4f, 0.05f, 0.5f);
  const physics::RayHit hit = physics_.cast_sphere(p.position, r, Vec3{0, 0, -(reach - r)}, ~0ull, body);
  return hit.hit && hit.normal.z > 0.5f;
}

void GameWorld::possess_character(bool on) {
  auto it = body_of_actor_.find(pw_->actor);
  const Actor* a = pw_->actor ? level_.find(pw_->actor) : nullptr;
  if (!a || !a->controller || it == body_of_actor_.end() || !it->second->body.valid()) { pw_->use_mover = false; return; }
  const physics::Body body = it->second->body;
  if (a->controller->mode != ControlMode::character && a->controller->mode != ControlMode::soldier) { pw_->use_mover = false; return; }
  if (!on) {
    if (pw_->use_mover) {
      physics_.set_body_type(body, physics::BodyType::dynamic);
      physics_.set_linear_velocity(body, pw_->mover.velocity());
      physics_.set_awake(body, true);
    }
    pw_->use_mover = false;
    return;
  }
  // Size of the capsule from the body's shapes: feet at the lowest point, head at the highest.
  f32 bottom = 0, top = 0, radius = 0.4f;
  bool any = false;
  for (const ShapePlan& sp : it->second->plan.shapes) {
    if (sp.source.sensor) continue;
    f32 lo = sp.center.z, hi = sp.center.z, r = 0.4f;
    switch (sp.kind) {
      case physics::ShapeKind::box: lo -= sp.size.z * 0.5f; hi += sp.size.z * 0.5f; r = min_of(sp.size.x, sp.size.y) * 0.5f; break;
      case physics::ShapeKind::sphere: lo -= sp.radius; hi += sp.radius; r = sp.radius; break;
      case physics::ShapeKind::capsule: lo -= sp.radius + sp.length * 0.5f; hi += sp.radius + sp.length * 0.5f; r = sp.radius; break;
      case physics::ShapeKind::mesh:
      case physics::ShapeKind::hull: {
        f32 mx = 0;
        for (const Vec3& p : sp.points) { lo = min_of(lo, p.z); hi = max_of(hi, p.z); mx = max_of(mx, std::sqrt(p.x * p.x + p.y * p.y)); }
        r = mx;
        break;
      }
    }
    bottom = any ? min_of(bottom, lo) : lo;
    top = any ? max_of(top, hi) : hi;
    radius = any ? max_of(radius, r) : r;
    any = true;
  }
  if (!any) { pw_->use_mover = false; return; }
  const ControllerComponent& c = *a->controller;
  physics::CharacterMover::Settings ms;
  ms.height = max_of(0.4f, top - bottom);
  ms.radius = clamp(radius, 0.1f, ms.height * 0.45f);
  ms.step_height = clamp(ms.height * 0.22f, 0.05f, max_of(0.05f, ms.height - 2 * ms.radius - 0.02f));
  ms.max_speed = max_of(0.1f, c.max_speed);
  ms.sprint = c.boost ? max_of(1.0f, c.boost_speed / ms.max_speed) : 1.0f;
  ms.jump_speed = c.jump_speed;
  // Quake-style ground movement: terminal speed = accelerate * max_speed / friction, above max_speed.
  ms.friction = 6;
  ms.stop_speed = 1.5f;
  ms.accelerate = clamp(c.acceleration / ms.max_speed * 2.0f, 8.0f, 30.0f);
  const f32 g = length(physics_.gravity()) * (a->body ? a->body->gravity_scale : 1.0f);
  // Characters fall a little faster than the world (snappier); soldiers use real gravity
  // so jumps match shooter conventions (3.6 m/s -> 0.66 m).
  ms.gravity = max_of(0.0f, c.mode == ControlMode::soldier ? g : g * 1.5f);
  pw_->mover.settings = ms;
  pw_->mover_lift = -bottom;
  const physics::Pose pose = physics_.pose(body);
  physics_.set_body_type(body, physics::BodyType::kinematic);
  physics_.set_linear_velocity(body, {});
  physics_.set_angular_velocity(body, {});
  pw_->mover.reset(pose.position - Vec3{0, 0, pw_->mover_lift});
  pw_->use_mover = true;
}

void GameWorld::drive_player(const PlayInput& in, f32 dt) {
  const Actor* a = level_.find(pw_->actor);
  auto it = body_of_actor_.find(pw_->actor);
  if (!a || !a->controller || it == body_of_actor_.end()) return;
  const ControllerComponent& c = *a->controller;
  const physics::Body body = it->second->body;
  const physics::Pose pose = physics_.pose(body);
  const f32 m = max_of(0.001f, physics_.mass(body));
  const Vec3 v = physics_.linear_velocity(body);
  const Vec3 g = physics_.gravity() * (a->body ? a->body->gravity_scale : 1.0f);
  const bool jump_pressed = in.jump && !pw_->jump_latch;
  pw_->jump_latch = in.jump;
  pw_->clock += dt;
  // Reach of the body below its origin (for ground probes).
  f32 reach = 0.5f;
  for (const ShapePlan& s : it->second->plan.shapes) {
    if (s.source.sensor) continue;
    switch (s.kind) {
      case physics::ShapeKind::box: reach = max_of(reach, -s.center.z + s.size.z * 0.5f); break;
      case physics::ShapeKind::sphere: reach = max_of(reach, -s.center.z + s.radius); break;
      case physics::ShapeKind::capsule: reach = max_of(reach, -s.center.z + s.radius + s.length * 0.5f); break;
      case physics::ShapeKind::mesh:
      case physics::ShapeKind::hull: for (const Vec3& p : s.points) reach = max_of(reach, -p.z); break;
    }
  }
  const f32 turn = c.turn_rate * kDeg;
  // Camera-relative directions (rolling, character, flyer).
  const Vec3 cam_fwd{kern::dm::cos(pw_->yaw * kDeg), kern::dm::sin(pw_->yaw * kDeg), 0};
  const Vec3 cam_right{cam_fwd.y, -cam_fwd.x, 0};
  Vec3 move = cam_right * clamp(in.move_x, -1.0f, 1.0f) + cam_fwd * clamp(in.move_y, -1.0f, 1.0f);
  if (length(move) > 1) move = normalize(move);
  // A tap boosts too: a short press keeps boosting for a moment (touch buttons are tapped).
  if (in.boost && !pw_->boost_latch) pw_->boost_hold = 0.6f;
  pw_->boost_latch = in.boost;
  pw_->boost_hold = max_of(0.0f, pw_->boost_hold - dt);
  bool boosting = c.boost && (in.boost || pw_->boost_hold > 0) && pw_->boost > 0.02f;
  // Hover car lift thrusters (the jump button): hold to rise, a tap fires them briefly. They share the boost tank.
  const bool hover_lift = c.mode == ControlMode::hovercar && c.jump_speed > 0;
  if (hover_lift && jump_pressed) pw_->lift_hold = 0.25f;
  pw_->lift_hold = max_of(0.0f, pw_->lift_hold - dt);
  pw_->lifting = hover_lift && (in.jump || pw_->lift_hold > 0) && pw_->boost > 0.02f;
  const f32 drain = (boosting ? 0.45f : 0.0f) + (pw_->lifting ? 0.5f : 0.0f);
  pw_->boost = c.boost || hover_lift ? clamp(pw_->boost + (drain > 0 ? -drain : 0.22f) * dt, 0.0f, 1.0f) : 0.0f;
  if ((c.boost || hover_lift) && pw_ == local_) hud_.boost = pw_->boost;
  if (pw_ == local_) hud_.boosting = boosting || pw_->lifting;
  // The thrusters pulse while they fire (the sound the empty tank makes, on purpose).
  if (boosting || pw_->lifting) {
    pw_->boost_pulse -= dt;
    if (pw_->boost_pulse <= 0) {
      cue(c.boost_sound, pose.position, boosting ? 0.55f : 0.45f, pw_->lifting && !boosting ? 0.8f : 1.0f, true, audio::Bus::sfx, pw_->actor);
      pw_->boost_pulse = 0.085f;
    }
  } else {
    pw_->boost_pulse = 0;
  }
  pw_->was_boosting = boosting;
  // Landing: the first ground contact after falling.
  if (c.mode != ControlMode::hovercar && c.mode != ControlMode::flyer && !pw_->use_mover) {
    const bool down = grounded(body, reach + 0.12f);
    if (!down) pw_->fall_speed = max_of(pw_->fall_speed, -v.z);
    if (down && pw_->airborne && pw_->fall_speed > 3.5f) cue("builtin:land", pose.position - Vec3{0, 0, reach}, clamp(pw_->fall_speed / 14.0f, 0.25f, 1.0f), 1, true, audio::Bus::sfx, pw_->actor);
    if (down) pw_->fall_speed = 0;
    pw_->airborne = !down;
  }

  switch (c.mode) {
    case ControlMode::hovercar:
    case ControlMode::vehicle: {
      Vec3 forward = pose.rotation.rotate({1, 0, 0});
      forward.z = 0;
      forward = normalize(forward, {1, 0, 0});
      const Vec3 side{-forward.y, forward.x, 0};
      const f32 throttle = clamp(in.move_y, -1.0f, 1.0f);
      // Steering response: gentle around the centre, full lock at the rim (analog sticks;
      // keys are -1/0/1 and stay the same).
      const f32 sx = clamp(-in.move_x, -1.0f, 1.0f);
      const f32 steer = sx * (0.3f + 0.7f * sx * sx);
      const f32 fwd = dot(v, forward), lat = dot(v, side);
      const bool hover = c.mode == ControlMode::hovercar;
      const bool on_ground = hover || grounded(body, reach + 0.25f);
      if (on_ground) {
        // Throttle against the motion brakes hard, so reverse comes at once; reverse itself pulls well.
        f32 accel;
        if (throttle < 0 && fwd > 0.5f) accel = throttle * c.acceleration * 2.6f;        // braking
        else if (throttle > 0 && fwd < -0.5f) accel = throttle * c.acceleration * 2.6f;  // braking out of reverse
        else accel = throttle * (throttle > 0 ? c.acceleration : c.acceleration * 1.5f);
        if (boosting) accel += 42;
        const f32 cap = boosting ? c.boost_speed : c.max_speed;
        if (fwd > cap) accel = min_of(accel, -(fwd - cap) * 4);
        if (fwd < -cap * 0.45f) accel = max_of(accel, (-cap * 0.45f - fwd) * 4);
        if (throttle == 0 && !boosting) accel -= fwd * 0.6f;  // rolling drag
        // Handbrake: the rear locks - the car slows, the tail lets go and it turns in tighter (drift).
        if (in.handbrake) accel = accel * 0.3f - fwd * 1.1f;
        physics_.apply_force_to_center(body, forward * (accel * m));
        // Lateral grip as a force (steady impulses fight the solver; Box3D "Forces and Impulses").
        pw_->grip = damp(pw_->grip, in.handbrake ? 0.7f : 7.5f, in.handbrake ? 12.0f : 2.5f, dt);
        physics_.apply_force_to_center(body, side * (-lat * (1 - kern::dm::exp(-pw_->grip * dt)) / dt * m));
        const f32 grip = clamp(std::fabs(fwd) / 9.0f, 0.0f, 1.0f) * (fwd >= 0 ? 1.0f : -1.0f);
        const f32 drift_turn = in.handbrake ? 1.7f : 1.0f + (7.5f - pw_->grip) / 7.5f * 0.5f;
        const Vec3 w = physics_.angular_velocity(body);
        physics_.set_angular_velocity(body, {w.x, w.y, steer * turn * grip * drift_turn});
        pw_->steer_vis = damp(pw_->steer_vis, steer * grip, 6, dt);
        // Nose dips when braking, lifts when accelerating (per 60 Hz step like Orb Run).
        const f32 accel_pitch = clamp((fwd - pw_->last_forward) * 0.02f * (1.0f / (60.0f * dt)), -0.12f, 0.12f);
        pw_->pitch_vis = damp(pw_->pitch_vis, accel_pitch, 5, dt);
        pw_->last_forward = fwd;
      }
      if (hover) {
        // Hover spring over whatever is below (Box3D ray cast).
        const f32 probe = c.hover_height * 4 + reach;
        const physics::RayHit hit = physics_.cast_ray(pose.position, Vec3{0, 0, -probe}, ~0ull, body);
        // Lift thrusters: rise while they fire, then fall back onto the hover spring.
        if (pw_->lifting) {
          const f32 up = v.z < 9 ? (-g.z + 15) : -g.z;
          physics_.apply_force_to_center(body, Vec3{0, 0, up * m});
        }
        // Kickflip: double tap left or right - a sideways hop with a full roll (the roll is drawn).
        const f32 mx = in.move_x;
        const f32 tap = mx > 0.6f ? 1.0f : mx < -0.6f ? -1.0f : 0.0f;
        if (tap != 0 && pw_->steer_released) {
          if (tap == pw_->tap_dir && pw_->clock - pw_->tap_time < 0.3f && pw_->flip <= 0 && hit.hit) {
            pw_->flip = 0.7f;
            pw_->flip_dir = tap;
            physics_.apply_linear_impulse_to_center(body, (Vec3{0, 0, 6.5f - min_of(v.z, 0.0f)} - side * (tap * 6.0f)) * m);
            cue(c.jump_sound, pose.position, 0.8f, 1.1f, true, audio::Bus::sfx, pw_->actor);
            pw_->tap_dir = 0;
          } else {
            pw_->tap_dir = tap;
            pw_->tap_time = pw_->clock;
          }
          pw_->steer_released = false;
        }
        if (std::fabs(mx) < 0.3f) pw_->steer_released = true;
        pw_->flip = max_of(0.0f, pw_->flip - dt);
        if (hit.hit && !pw_->lifting && pw_->flip < 0.25f) {
          const f32 dist = hit.fraction * probe - reach;
          const f32 accel = (c.hover_height - dist) * 60 - v.z * 9 - g.z;
          physics_.apply_force_to_center(body, Vec3{0, 0, clamp(accel, -40.0f, 80.0f) * m});
        }
      }
      break;
    }
    case ControlMode::rolling: {
      physics_.apply_force_to_center(body, move * (c.acceleration * m));
      if (jump_pressed && c.jump_speed > 0 && grounded(body, reach + 0.15f)) {
        physics_.apply_linear_impulse_to_center(body, Vec3{0, 0, (c.jump_speed - v.z) * m});  // a jump is an impulse
        cue(c.jump_sound, pose.position, 0.8f, 1, true, audio::Bus::sfx, pw_->actor);
      }
      const f32 hs = std::sqrt(v.x * v.x + v.y * v.y);
      if (hs > c.max_speed) physics_.apply_force_to_center(body, Vec3{v.x, v.y, 0} * (-(hs - c.max_speed) / hs * 4 * m));
      break;
    }
    case ControlMode::walker: break;  // drive_walker
    case ControlMode::soldier:
    case ControlMode::character: {
      if (pw_->use_mover) {
        const bool was_ground = pw_->mover.on_ground();
        const f32 fall = -pw_->mover.velocity().z;
        const bool jumped = pw_->mover.step(physics_, dt, move, jump_pressed && c.jump_speed > 0, boosting, body);
        if (jumped) cue(c.jump_sound, pose.position, 0.8f, 1, true, audio::Bus::sfx, pw_->actor);
        if (pw_->mover.on_ground() && !was_ground && fall > 3.5f) cue("builtin:land", pw_->mover.position(), clamp(fall / 14.0f, 0.25f, 1.0f), 1, true, audio::Bus::sfx, pw_->actor);
        // Face the walking direction (smoothly), the body follows the mover kinematically. (The facing
        // is the pawn's: a network client moves its own character with it, its body only shows it.)
        f32 yaw = pw_->faces ? pw_->facing : yaw_of(pose.rotation);
        const Vec3 hv{pw_->mover.velocity().x, pw_->mover.velocity().y, 0};
        if (length(move) > 0.1f && length(hv) > 0.3f) {
          const f32 want = kern::dm::atan2(move.y, move.x);
          f32 d = want - yaw;
          while (d > kPi) d -= 2 * kPi;
          while (d < -kPi) d += 2 * kPi;
          yaw += clamp(d, -turn * dt, turn * dt);
        }
        pw_->facing = yaw;
        pw_->faces = true;
        physics_.set_target_pose(body, physics::Pose{pw_->mover.position() + Vec3{0, 0, pw_->mover_lift}, Quat::axis_angle({0, 0, 1}, yaw)}, dt);
        // Footsteps.
        const f32 hs = length(hv);
        if (pw_->mover.on_ground() && hs > 0.6f) {
          pw_->stride += hs * dt;
          const f32 stride_length = clamp(0.55f + hs * 0.09f, 0.6f, 1.6f);
          if (pw_->stride >= stride_length) {
            pw_->stride -= stride_length;
            ++pw_->steps;
            const f32 vary = 0.9f + 0.2f * static_cast<f32>((pw_->steps * 2654435761u >> 16) % 1000) / 1000.0f;
            cue("builtin:step", pw_->mover.position(), clamp(0.25f + hs * 0.05f, 0.25f, 0.7f), vary, true, audio::Bus::sfx, pw_->actor);
          }
        } else if (!pw_->mover.on_ground()) {
          pw_->stride = 0.5f;
        }
        // Triggers and pickups the mover walked into (kinematic bodies get no contacts with static shapes).
        for (const physics::MoverPlane& mp : pw_->mover.planes()) touched(mp.shape, mp.body);
        break;
      }
      const f32 speed = boosting ? c.boost_speed : c.max_speed;
      const Vec3 target = move * speed;
      const bool on_ground = grounded(body, reach + 0.12f);
      const f32 control = on_ground ? 10.0f : 2.0f;
      const Vec3 dv{target.x - v.x, target.y - v.y, 0};
      physics_.apply_force_to_center(body, dv * (m * min_of(1.0f, control * dt) / dt));
      if (jump_pressed && c.jump_speed > 0 && on_ground) {
        physics_.apply_linear_impulse_to_center(body, Vec3{0, 0, (c.jump_speed - v.z) * m});  // a jump is an impulse
        cue(c.jump_sound, pose.position, 0.8f, 1, true, audio::Bus::sfx, pw_->actor);
      }
      // Footsteps every stride while walking on the ground.
      const f32 hs = std::sqrt(v.x * v.x + v.y * v.y);
      if (on_ground && hs > 0.6f) {
        pw_->stride += hs * dt;
        const f32 stride_length = clamp(0.55f + hs * 0.09f, 0.6f, 1.6f);
        if (pw_->stride >= stride_length) {
          pw_->stride -= stride_length;
          ++pw_->steps;
          const f32 vary = 0.9f + 0.2f * static_cast<f32>((pw_->steps * 2654435761u >> 16) % 1000) / 1000.0f;
          cue("builtin:step", pose.position - Vec3{0, 0, reach}, clamp(0.25f + hs * 0.05f, 0.25f, 0.7f), vary, true, audio::Bus::sfx, pw_->actor);
        }
      } else if (!on_ground) {
        pw_->stride = 0.5f;
      }
      // Face the walking direction.
      if (length(move) > 0.1f) {
        const f32 yaw = yaw_of(pose.rotation), want = kern::dm::atan2(move.y, move.x);
        f32 d = want - yaw;
        while (d > kPi) d -= 2 * kPi;
        while (d < -kPi) d += 2 * kPi;
        physics_.set_angular_velocity(body, {0, 0, clamp(d * 10, -turn, turn)});
      } else {
        physics_.set_angular_velocity(body, {0, 0, 0});
      }
      break;
    }
    case ControlMode::flyer: {
      const f32 speed = boosting ? c.boost_speed : c.max_speed;
      const Vec3 target = move * speed + Vec3{0, 0, clamp(in.up, -1.0f, 1.0f) * speed * 0.6f};
      const Vec3 accel = (target - v) * clamp(c.acceleration / max_of(1.0f, speed), 0.5f, 20.0f) - g;
      physics_.apply_force_to_center(body, accel * m);
      const f32 yaw = yaw_of(pose.rotation);
      f32 d = pw_->yaw * kDeg - yaw;
      while (d > kPi) d -= 2 * kPi;
      while (d < -kPi) d += 2 * kPi;
      physics_.set_angular_velocity(body, {0, 0, clamp(d * 6, -turn, turn)});
      break;
    }
  }
}

void GameWorld::drive_traffic(f32 dt) {
  if (traffic_.empty()) return;
  Vec3 player_pos{1e9f, 1e9f, 1e9f};
  if (player_) player_pos = physics_.pose(body_of_actor_[player_]->body).position;
  for (auto& t : traffic_) {
    const Vec2 p = t->local();
    const Vec2 ahead = t->horizontal ? Vec2{t->dir, 0} : Vec2{0, t->dir};
    const Mat4 inv = inverse(t->city_matrix);
    const Vec3 lp = inv.transform_point(player_pos);
    const Vec2 rel{lp.x - p.x, lp.y - p.y};
    const bool blocked = dot(rel, ahead) > 0 && dot(rel, ahead) < 10 && std::fabs(cross(ahead, rel)) < 2.5f;
    t->along += t->dir * (blocked ? 0.0f : t->speed) * dt;
    bool wrapped = false;
    if (t->along > t->span) { t->along = -t->span; wrapped = true; }
    if (t->along < -t->span) { t->along = t->span; wrapped = true; }
    const Vec2 q = t->local();
    const Placement cp = placement_of(t->city_matrix);
    const physics::Pose target{t->city_matrix.transform_point({q.x, q.y, 0.8f}), quat_normalize(cp.rotation * Quat::axis_angle({0, 0, 1}, t->yaw()))};
    if (wrapped) physics_.set_pose(t->body, target);
    else physics_.set_target_pose(t->body, target, dt);
  }
}

ActorId GameWorld::actor_for_body(physics::Body body) const {
  const auto it = actor_of_body_.find(body.id);
  return it == actor_of_body_.end() ? 0 : it->second;
}

void GameWorld::touched(physics::Shape shape, physics::Body body) {
  // The player touched `shape` of `body`: the actor is the shape's contributor
  // (a welded child) or the body's owner. (A client predicting its player: the server decides.)
  if (predicting_) return;
  ActorId target = static_cast<ActorId>(physics_.shape_user(shape));
  if (!target) target = actor_for_body(body);
  const Actor* a = level_.find(target);
  if (!a || !alive_[target]) return;
  if (a->pickup) collect(target);
  else if (a->trigger) trigger(target);
}

void GameWorld::handle_events() {
  if (mode_ == SimMode::play)
    for (auto& pawn : pawns_) {
      auto b = body_of_actor_.find(pawn->actor);
      if (b == body_of_actor_.end() || !b->second->body.valid()) continue;
      const physics::Body pb = b->second->body;
      pw_ = pawn.get();  // checkpoints move this pawn's spawn
      for (const physics::TouchEvent& e : physics_.sensor_begin())
        if (e.body_b == pb) touched(e.shape_a, e.body_a);  // a = sensor, b = visitor
      for (const physics::TouchEvent& e : physics_.contact_begin()) {
        if (e.body_a == pb) touched(e.shape_b, e.body_b);
        else if (e.body_b == pb) touched(e.shape_a, e.body_a);
      }
    }
  pw_ = local_ ? local_ : &idle_pawn_;
  // Logic: overlaps (both sides get the event) and hits.
  if (logic_) {
    auto who = [&](physics::Shape shape, physics::Body body) {
      ActorId id = static_cast<ActorId>(physics_.shape_user(shape));
      return id ? id : actor_for_body(body);
    };
    // Visitors count as their whole actor (a player's capsule and head are one visitor): an
    // overlap begins with the first shape inside and ends with the last one leaving.
    auto visitor_of = [&](physics::Shape shape, physics::Body body) {
      const ActorId owner = actor_for_body(body);
      return owner ? owner : who(shape, body);
    };
    for (const physics::TouchEvent& e : physics_.sensor_begin()) {
      const ActorId sensor = who(e.shape_a, e.body_a), visitor = visitor_of(e.shape_b, e.body_b);
      if (!sensor || !visitor || !alive_[sensor]) continue;
      if (overlaps_[{sensor, visitor}]++ > 0) continue;
      logic_fire("game.overlap_begin", sensor, visitor);
      logic_fire("game.overlapped_begin", visitor, sensor);
    }
    for (const physics::TouchEvent& e : physics_.sensor_end()) {
      const ActorId sensor = who(e.shape_a, e.body_a), visitor = visitor_of(e.shape_b, e.body_b);
      if (!sensor || !visitor) continue;
      auto it = overlaps_.find({sensor, visitor});
      if (it == overlaps_.end() || --it->second > 0) continue;
      overlaps_.erase(it);
      logic_fire("game.overlap_end", sensor, visitor);
      logic_fire("game.overlapped_end", visitor, sensor);
    }
    u32 n = 0;
    for (const physics::HitEvent& h : physics_.hits()) {
      if (h.approach_speed < kHitSpeed) continue;  // softer touches only sound
      if (++n > 32) break;
      const ActorId a = who(h.shape_a, h.body_a), b = who(h.shape_b, h.body_b);
      const std::vector<std::pair<std::string, logic::Value>> extra{{"speed", logic::Value::number(h.approach_speed)},
                                                                     {"point", logic::Value::vector(h.point)},
                                                                     {"normal", logic::Value::vector(h.normal)}};
      if (a) logic_fire("game.hit", a, b, extra);
      if (b) logic_fire("game.hit", b, a, extra);
    }
  }
  // Camera shake from hard player hits, impact sounds for bodies that have one.
  u32 impacts = 0;
  for (const physics::HitEvent& h : physics_.hits()) {
    if (player_ && body_of_actor_.count(player_)) {
      const physics::Body pb = body_of_actor_[player_]->body;
      if ((h.body_a == pb || h.body_b == pb) && h.approach_speed >= kHitSpeed) shake_ = max_of(shake_, clamp(h.approach_speed / 30.0f, 0.15f, 0.8f));
    }
    if (impacts >= 6) continue;  // at most a handful per step; the mixer would steal them anyway
    for (const auto& [hs, hb] : {std::pair{h.shape_a, h.body_a}, std::pair{h.shape_b, h.body_b}}) {
      const ActorId id = actor_for_body(hb);
      const Actor* a = id ? level_.find(id) : nullptr;
      const auto ss = shape_sound_.find(hs.id);
      if (!a || !a->body || ss == shape_sound_.end()) continue;
      const f32 threshold = max_of(kMinImpactThreshold, a->body->impact_threshold);
      if (h.approach_speed < threshold) continue;
      // One sound per touch: a sole rocks heel to toe and settles in a few small bounces, which
      // Box3D reports as separate hits - a step is heard once (0.5 s), a knock 0.09 s apart.
      const bool step = ss->second.find("step") != std::string::npos;
      f32& last = last_impact_[id];
      if (last > 0 && sim_time_ - last < (step ? 0.5f : 0.09f)) continue;
      last = sim_time_ + 1e-6f;
      const f32 strength = clamp((h.approach_speed - threshold) / (threshold * 5) + 0.2f, 0.2f, 1.0f);
      std::string sound = ss->second;
      if (sound == "builtin:impact" && h.approach_speed < threshold * 2.2f) sound = "builtin:impact_light";
      const f32 mass = physics_.mass(hb);
      // Heavier sounds lower; light things only a little higher (pitched far up, taps turn glassy).
      const f32 pitch = clamp(1.05f - kern::dm::log10(max_of(0.1f, mass)) * 0.1f, 0.7f, 1.15f);
      cue(sound, h.point, strength, pitch, true, audio::Bus::sfx, id);
      ++impacts;
      break;
    }
  }
  // Breaking joints.
  for (const physics::Joint& j : physics_.joint_events()) {
    for (auto& sj : joints_) {
      if (sj->broken || !(sj->joint == j)) continue;
      physics_.destroy_joint(sj->joint, true);
      sj->broken = true;
      ++broken_joints_;
      const Actor* a = level_.find(sj->actor);
      events_.push_back(std::string("Joint on \"") + (a ? a->name : std::string("?")) + "\" broke");
      if (a && sj->index < a->joints.size()) {
        const auto w = world_.find(sj->actor);
        cue(a->joints[sj->index].break_sound, w != world_.end() ? w->second.translation() : Vec3{}, 1, 1, true, audio::Bus::sfx, sj->actor);
      }
    }
  }
}

void GameWorld::set_actor_alive(ActorId id, bool alive) {
  if (alive_.count(id) && alive_[id] != alive) alive_changes_.push_back({id, alive});
  // The actor and its subtree.
  std::vector<ActorId> stack{id};
  while (!stack.empty()) {
    const ActorId x = stack.back();
    stack.pop_back();
    alive_[x] = alive;
    for (ActorId k : level_.children(x)) stack.push_back(k);
  }
  auto it = body_of_actor_.find(id);
  if (it != body_of_actor_.end()) {
    SimBody& b = *it->second;
    if (!alive && b.body.valid()) {
      actor_of_body_.erase(b.body.id);
      physics_.destroy_body(b.body);
      b.body = {};
    } else if (alive && !b.body.valid()) {
      // Same body as at the start (damping, locks, mass, filters, events).
      b.body = create_body(b.plan);
      if (!b.body.valid()) return;
      actor_of_body_[b.body.id] = b.plan.owner;
    }
  }
}

void GameWorld::burst(Vec3 at, Vec3 color) {
  if (!particles_ready_) return;
  Rng rng(static_cast<u32>(sim_time_ * 1000) + 77);
  for (u32 k = 0; k < 28; ++k) {
    const f32 a = rng.range(0, 2 * kPi), up = rng.range(4, 11), out = rng.range(3, 9);
    ParticleSpec spark;
    spark.position = at;
    spark.velocity = {kern::dm::cos(a) * out, kern::dm::sin(a) * out, up};
    spark.color = {color.x, color.y, color.z, 1};
    spark.start_ms = now_ms_;
    spark.life_ms = rng.range(600, 1100);
    spark.size = rng.range(0.25f, 0.5f);
    spark.gravity = 14;
    spark.fade_extra = 0.3f;
    particles_.emit(spark);
  }
}

void GameWorld::collect(ActorId id) {
  const Actor* a = level_.find(id);
  if (!a || !a->pickup || !alive_[id] || hud_.status != GameStatus::playing) return;
  // A health pack stays where it is while the collector is at full health.
  if (a->pickup->heal > 0 && a->pickup->ammo <= 0 && a->pickup->points == 0) {
    const auto h = health_.find(pw_->actor);
    const Actor* who = level_.find(pw_->actor);
    if (h == health_.end() || h->second.dead || (who && who->health && h->second.hp >= who->health->max_health)) return;
  }
  if (a->pickup->heal > 0) heal(pw_->actor, a->pickup->heal);
  if (a->pickup->ammo > 0) give_ammo(pw_->actor, a->pickup->ammo);
  const Vec3 at = world_[id].translation();
  set_actor_alive(id, false);
  hud_.score += a->pickup->points;
  ++hud_.pickups;
  cue(a->pickup->sound, at, 0.9f, 1 + 0.04f * static_cast<f32>(hud_.pickups % 5), true, audio::Bus::sfx, id);
  burst(at, srgb_to_linear(a->pickup->burst_color) * 1.6f);
  logic_fire("game.pickup", id, pw_->actor, {{"points", logic::Value::number(a->pickup->points)}});
  if (a->pickup->respawn > 0) respawns_.push_back({id, sim_time_ + a->pickup->respawn});
  else if (level_.world.goal == GameGoal::collect_all && hud_.pickups >= hud_.pickups_total) {
    bool has_goal = false;
    for (const Actor& x : level_.actors) has_goal |= x.trigger && x.trigger->action == TriggerAction::goal;
    if (has_goal) say("All collected - reach the goal!");
    else finish(GameStatus::won, "All collected!");
  }
}

void GameWorld::trigger(ActorId id) {
  const Actor* a = level_.find(id);
  if (!a || !a->trigger || hud_.status != GameStatus::playing) return;
  const TriggerComponent& t = *a->trigger;
  const Vec3 at = world_[id].translation();
  logic_fire("game.trigger", id, pw_->actor);
  if (!level_.find(id)) return;  // the graph destroyed it
  auto sound = [&](const char* fallback) {
    cue(t.sound == "auto" ? std::string(fallback) : t.sound, at, 1, 1, true, audio::Bus::sfx, id);
  };
  switch (t.action) {
    case TriggerAction::goal:
      if (level_.world.goal == GameGoal::collect_all && hud_.pickups < hud_.pickups_total) {
        if (hud_.message != "Collect everything first" || hud_.message_age > 1.5f) cue("builtin:error", at, 0.6f, 1, false, audio::Bus::ui);
        say("Collect everything first");
        return;
      }
      sound("builtin:goal");
      finish(GameStatus::won, t.message.empty() ? "Goal reached!" : t.message, false);
      break;
    case TriggerAction::hazard:
      sound("builtin:hazard");
      finish(GameStatus::lost, t.message.empty() ? "Hit a hazard" : t.message);
      break;
    case TriggerAction::checkpoint:
      sound("builtin:checkpoint");
      pw_->spawn_position = world_[id].translation() + Vec3{0, 0, 1};
      say(t.message.empty() ? "Checkpoint" : t.message);
      break;
    case TriggerAction::message:
      sound("builtin:confirm");
      say(t.message);
      break;
    case TriggerAction::launch: {
      // Up with `strength`, and forward along the pad's X axis with half of it.
      Vec3 fwd = matrix_rotation(world_[id]).rotate({1, 0, 0});
      fwd.z = 0;
      const Vec3 v = normalize(fwd, {0, 0, 0}) * (t.strength * 0.5f) + Vec3{0, 0, t.strength};
      if (pw_->use_mover) { pw_->mover.set_velocity(Vec3{v.x, v.y, 0} + Vec3{0, 0, 0}); pw_->mover.jump(v.z); }
      else if (const physics::Body b = actor_body(pw_->actor); b.valid()) physics_.set_linear_velocity(b, physics_.linear_velocity(b) * Vec3{1, 1, 0} + v);
      sound("builtin:boost");
      if (!t.message.empty()) say(t.message);
      break;
    }
    case TriggerAction::teleport: {
      if (sim_time_ < pw_->teleport_until) return;
      Mat4 to;
      if (!t.target || !actor_matrix(t.target, to)) { say("The teleporter has no target"); return; }
      pw_->teleport_until = sim_time_ + 1.0f;
      const Vec3 arrive = to.translation() + Vec3{0, 0, pw_->use_mover ? pw_->mover_lift + 0.1f : 1.0f};
      Vec3 rot = matrix_transform(to).rotation;
      teleport(pw_->actor, arrive, &rot);
      if (pw_ == local_) camera_yaw_ = rot.z;
      set_actor_velocity(pw_->actor, {});
      sound("builtin:powerup");
      burst(arrive, {0.4f, 0.8f, 1.6f});
      if (!t.message.empty()) say(t.message);
      return;  // teleporters stay usable
    }
    case TriggerAction::damage:
      damage(pw_->actor, t.strength, 0, false, at);
      if (!t.message.empty()) say(t.message);
      break;
    case TriggerAction::event:
      if (!t.message.empty()) say(t.message);
      break;
  }
  if (t.once && t.action != TriggerAction::goal && t.action != TriggerAction::hazard) set_actor_alive(id, false);
}

void GameWorld::cue(const std::string& sound, Vec3 at, f32 volume, f32 pitch, bool spatial, audio::Bus bus, ActorId actor) {
  if (sound.empty() || sound == "none" || sound == "auto" || muted_) return;
  if (cues_.size() >= 64) cues_.erase(cues_.begin());  // nobody drains them (headless): keep the newest
  SoundCue c;
  c.sound = sound;
  c.position = at;
  c.volume = volume;
  c.pitch = pitch;
  c.spatial = spatial;
  c.bus = bus;
  c.actor = actor;
  cues_.push_back(std::move(c));
}

bool GameWorld::actor_alive(ActorId id) const {
  const auto it = alive_.find(id);
  return it == alive_.end() || it->second;
}

void GameWorld::finish(GameStatus status, std::string message, bool jingle) {
  if (hud_.status != GameStatus::playing) return;
  hud_.status = status;
  if (jingle) cue(status == GameStatus::won ? "builtin:goal" : "builtin:lose", {}, 0.9f, 1, false, audio::Bus::ui);
  say(std::move(message));
  if (status == GameStatus::won && (level_.world.goal == GameGoal::collect_all || level_.world.goal == GameGoal::reach_goal))
    if (hud_.best <= 0 || hud_.elapsed < hud_.best) hud_.best = hud_.elapsed;
  events_.push_back(status == GameStatus::won ? "Game won: " + hud_.message : "Game lost: " + hud_.message);
  if (logic_) {
    logic::Event e;
    e.type = "game.over";
    e.args.push_back({"won", logic::Value::boolean(status == GameStatus::won)});
    e.args.push_back({"message", logic::Value::text(hud_.message)});
    logic_->fire(e);
  }
}

void GameWorld::say(std::string message) {
  hud_.message = std::move(message);
  hud_.message_age = 0;
}

void GameWorld::respawn_player() {
  auto it = body_of_actor_.find(pw_->actor);
  if (it == body_of_actor_.end()) return;
  physics_.set_pose(it->second->body, {pw_->spawn_position, pw_->spawn_rotation});
  physics_.set_linear_velocity(it->second->body, {});
  physics_.set_angular_velocity(it->second->body, {});
  if (pw_->use_mover) pw_->mover.reset(pw_->spawn_position - Vec3{0, 0, pw_->mover_lift});
  pw_->faces = false;  // (it faces where it spawns)
  if (pw_ == local_) camera_reset_ = true;
  cue("builtin:powerup", pw_->spawn_position, 0.6f, 0.8f, false, audio::Bus::ui);
  say("Respawned");
}


// ---------------------------------------------------------------------------
// players (multiplayer)

GameWorld::Pawn* GameWorld::pawn_of(ActorId actor) {
  for (auto& p : pawns_)
    if (p->actor == actor) return p.get();
  return nullptr;
}

std::vector<ActorId> GameWorld::pawns() const {
  std::vector<ActorId> out;
  for (const auto& p : pawns_) out.push_back(p->actor);
  return out;
}

ActorId GameWorld::pawn_source(ActorId pawn) const {
  for (const auto& p : pawns_)
    if (p->actor == pawn) return p->source;
  return 0;
}

void GameWorld::set_pawn_input(ActorId pawn, const PlayInput& input) {
  if (Pawn* p = pawn_of(pawn)) p->input = input;
}

void GameWorld::queue_pawn_commands(ActorId pawn, const std::vector<PawnCommand>& commands) {
  Pawn* p = pawn_of(pawn);
  if (!p || commands.empty() || p == local_) return;
  const Actor* a = level_.find(p->actor);
  if (!a || !a->controller) return;
  if (a->controller->mode == ControlMode::walker) {
    // A walker (its network decides its steps) drives with the newest input; a press in any of the
    // commands still counts.
    const PawnCommand* newest = &commands.front();
    for (const PawnCommand& c : commands)
      if (c.sequence > newest->sequence) newest = &c;
    if (p->commanded && newest->sequence <= p->command_last) return;
    PlayInput in = newest->input;
    for (const PawnCommand& c : commands)
      if (c.sequence > p->command_last) in.jump |= c.input.jump, in.fire |= c.input.fire, in.reload |= c.input.reload, in.interact |= c.input.interact;
    p->input = in;
    p->command_last = newest->sequence;
    p->commanded = true;  // (sequence bookkeeping only: it runs no commands)
    return;
  }
  // In order, each once. The first command it hears starts its count.
  const u32 after = p->commanded ? (p->commands.empty() ? p->command_last : p->commands.back().sequence) : 0;
  std::vector<PawnCommand> fresh;
  for (const PawnCommand& c : commands)
    if (c.sequence > after) fresh.push_back(c);
  std::sort(fresh.begin(), fresh.end(), [](const PawnCommand& x, const PawnCommand& y) { return x.sequence < y.sequence; });
  if (fresh.empty()) return;
  if (!p->commanded) {
    p->commanded = true;
    p->command_last = fresh.front().sequence - 1;
    p->command_credit = 0;
  }
  u32 next = p->commands.empty() ? p->command_last + 1 : p->commands.back().sequence + 1;
  for (const PawnCommand& c : fresh) {
    if (c.sequence < next) continue;  // (a repeat in this batch)
    // Lost on the way (none of the redundant copies came): the one before it again.
    while (next < c.sequence) {
      PawnCommand lost;
      lost.sequence = next++;
      lost.input = p->commands.empty() ? p->input : p->commands.back().input;
      lost.input.jump = lost.input.fire = lost.input.reload = lost.input.interact = false;
      p->commands.push_back(lost);
    }
    p->commands.push_back(c);
    next = c.sequence + 1;
  }
  // A client far ahead (its clock runs fast, or it floods): what is older than a second goes.
  const std::size_t keep = static_cast<std::size_t>(clamp(level_.world.step_hz, 15.0f, 480.0f));
  if (p->commands.size() > keep) {
    const std::size_t drop = p->commands.size() - keep;
    p->command_last = p->commands[drop - 1].sequence;
    p->commands.erase(p->commands.begin(), p->commands.begin() + static_cast<std::ptrdiff_t>(drop));
  }
}

void GameWorld::set_local_pawn(ActorId pawn) {
  Pawn* p = pawn_of(pawn);
  if (!p) return;
  local_ = p;
  pw_ = p;
  player_ = pawn;
  camera_reset_ = true;
}

ActorId GameWorld::add_pawn(std::string_view template_name, ActorId id) {
  if (!running()) { fail("add pawn \"%.*s\": the world does not run", static_cast<int>(template_name.size()), template_name.data()); return 0; }
  if (id && pawn_of(id)) return id;  // known already (a network client hears about pawns more than once)
  const Actor* src = find_template(template_name);
  if (!src) return 0;
  if (!src->controller) { fail("add pawn: the template \"%s\" has no player controller", src->name.c_str()); return 0; }
  // Next to the spawn: a ring around the level's player start (the template where none is), one place per pawn; the
  // template's own scale.
  const u32 n = static_cast<u32>(pawns_.size());
  const f32 angle = static_cast<f32>(n) * 2.39996323f;
  const f32 radius = 3.5f + 1.2f * std::sqrt(static_cast<f32>(n));
  const ActorId start = default_player(edit_level_);
  Transform at = matrix_transform(start ? edit_level_.world_matrix(start) : transform_matrix(src->transform));
  at.scale = src->transform.scale;
  at.position += Vec3{kern::dm::cos(angle) * radius, kern::dm::sin(angle) * radius, 0.3f};
  const std::vector<ActorId> created = place_copy(*src, at, id);
  if (created.empty()) {
    const std::string why = last_error();
    fail("add pawn %s", why.c_str());
    return 0;
  }
  const ActorId root = created[0];
  auto pawn = std::make_unique<Pawn>();
  pawn->source = src->id;
  pawn->actor = root;
  pawn->actors = created;
  if (auto b = body_of_actor_.find(root); b != body_of_actor_.end()) {
    const physics::Pose p = physics_.pose(b->second->body);
    pawn->spawn_position = p.position;
    pawn->spawn_rotation = p.rotation;
    pawn->yaw = yaw_of(p.rotation) / kDeg;
  }
  Pawn* raw = pawn.get();
  pawns_.push_back(std::move(pawn));
  for (ActorId aid : created) init_combat(aid);
  begin_copies(created);
  if (logic_) logic_fire("game.pawn_added", root, 0);
  if (mode_ == SimMode::play || mode_ == SimMode::replica) {  // replicas: the capsule size for the camera
    Pawn* keep = pw_;
    pw_ = raw;
    possess_character(true);
    pw_ = keep;
  }
  return root;
}

bool GameWorld::remove_pawn(ActorId pawn) {
  for (std::size_t i = 0; i < pawns_.size(); ++i) {
    Pawn& p = *pawns_[i];
    if (p.actor != pawn || p.actor == p.source) continue;  // the level's own player stays
    for (ActorId aid : p.actors) {
      // Joints touching the pawn, its bodies, its visuals and its actors.
      for (auto& j : joints_)
        if (!j->broken && (j->actor == aid || j->target == aid)) { physics_.destroy_joint(j->joint, true); j->broken = true; }
      if (auto b = body_of_actor_.find(aid); b != body_of_actor_.end()) {
        actor_of_body_.erase(b->second->body.id);
        if (b->second->body.valid()) physics_.destroy_body(b->second->body);
        b->second->body = {};
        body_of_actor_.erase(b);
      }
      remove_visual(aid);
      world_.erase(aid);
      alive_.erase(aid);
      replica_poses_.erase(aid);
      order_.erase(std::remove(order_.begin(), order_.end(), aid), order_.end());
    }
    for (ActorId aid : p.actors)
      for (std::size_t k = 0; k < level_.actors.size(); ++k)
        if (level_.actors[k].id == aid) { level_.actors.erase(level_.actors.begin() + static_cast<std::ptrdiff_t>(k)); break; }
    const std::vector<ActorId> gone = p.actors;
    bodies_.erase(std::remove_if(bodies_.begin(), bodies_.end(), [&](const std::unique_ptr<SimBody>& b) {
      return std::find(gone.begin(), gone.end(), b->plan.owner) != gone.end();
    }), bodies_.end());
    if (local_ == &p) { local_ = nullptr; player_ = 0; }
    if (pw_ == &p) pw_ = local_ ? local_ : &idle_pawn_;
    pawns_.erase(pawns_.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
  }
  return false;
}

void GameWorld::take_alive_changes(std::vector<std::pair<ActorId, bool>>& out) {
  out.insert(out.end(), alive_changes_.begin(), alive_changes_.end());
  alive_changes_.clear();
}

std::vector<ActorId> GameWorld::dead_actors() const {
  std::vector<ActorId> out;
  for (const Actor& a : level_.actors) {
    if (!(a.pickup || a.trigger)) continue;
    const auto it = alive_.find(a.id);
    if (it != alive_.end() && !it->second) out.push_back(a.id);
  }
  return out;
}

void GameWorld::set_alive(ActorId id, bool alive) {
  if (!level_.find(id)) return;
  const bool was = actor_alive(id);
  set_actor_alive(id, alive);
  alive_changes_.clear();  // set from outside (a network replica): not a change of ours to report
  if (was && !alive)
    if (const Actor* a = level_.find(id); a && a->pickup) burst(world_[id].translation(), srgb_to_linear(a->pickup->burst_color) * 1.6f);
}

void GameWorld::networked_actors(std::vector<ActorId>& out) const {
  out.clear();
  for (const auto& b : bodies_) {
    if (!b->body.valid() || !b->plan.owner || b->plan.motion == Motion::fixed) continue;
    const auto it = alive_.find(b->plan.owner);
    if (it != alive_.end() && !it->second) continue;
    out.push_back(b->plan.owner);
  }
}

bool GameWorld::start_replica(const Level& level) {
  starting_replica_ = true;
  const bool ok = start(level, SimMode::play);
  starting_replica_ = false;
  if (!ok) return false;
  // Rules run on the server: every body only follows the poses it sends.
  for (auto& b : bodies_) {
    if (!b->body.valid() || b->plan.motion == Motion::fixed) continue;
    physics_.set_body_type(b->body, physics::BodyType::kinematic);
    physics_.set_linear_velocity(b->body, {});
    physics_.set_angular_velocity(b->body, {});
  }
  for (auto& p : pawns_) p->use_mover = false;
  mode_ = SimMode::replica;
  return true;
}

void GameWorld::set_replica_pose(ActorId id, Vec3 position, Quat rotation) {
  if (mode_ != SimMode::replica || !level_.find(id)) return;
  replica_poses_[id] = {position, rotation};
  if (auto b = body_of_actor_.find(id); b != body_of_actor_.end() && b->second->body.valid()) physics_.set_pose(b->second->body, {position, rotation});
}

void GameWorld::step_replica(f32 dt, f32 time, const PlayInput& input) {
  last_input_ = input;
  if (mode_ != SimMode::replica) return;
  // Traffic is decoration: it drives locally - with the steps of this machine's driven player when it
  // moves it here (predict_local: one physics world, one clock).
  bool own_steps = false;
  if (local_) {
    const Actor* a = level_.find(local_->actor);
    auto b = body_of_actor_.find(local_->actor);
    own_steps = a && a->controller && driven_mode(a->controller->mode) && b != body_of_actor_.end() && b->second->body.valid() &&
                physics_.body_type(b->second->body) == physics::BodyType::dynamic;
  }
  if (!own_steps) {
    drive_traffic(clamp(dt, 0.0f, 0.1f));
    if (!traffic_.empty()) physics_.step(clamp(dt, 0.001f, 0.1f), 1);
  }
  sim_time_ = max_of(0.0f, time);
  replica_soldier(input, clamp(dt, 0.0f, 0.1f));
  if (level_.world.day_length > 0) {
    time_of_day_ += dt / level_.world.day_length;
    time_of_day_ -= std::floor(time_of_day_);
  }
  compute_world_matrices(sim_time_);
}

bool GameWorld::update_camera(Camera& cam, f32 dt, const PlayInput& in) {
  if (!player_) return false;
  const Actor* a = level_.find(player_);
  auto it = body_of_actor_.find(player_);
  if (!a || !a->controller || it == body_of_actor_.end()) return false;
  const ControllerComponent& c = *a->controller;
  const physics::Body body = it->second->body;
  if (c.mode == ControlMode::soldier && local_ && local_->actor == player_ && mode_ != SimMode::simulate) {
    soldier_camera(cam, dt, in, c);
    view_camera_ = cam;
    view_valid_ = true;
    return true;
  }
  view_valid_ = false;
  const physics::Pose pose = presented_player_id_ == player_ ? presented_player_ : physics_.pose(body);
  const Vec3 v = physics_.linear_velocity(body);
  const f32 speed = length(v);
  camera_yaw_ -= in.look_x;
  camera_pitch_ = clamp(camera_pitch_ + in.look_y, -80.0f, 85.0f);
  camera_zoom_ = clamp(camera_zoom_ * (1 + in.zoom * 0.0012f), 0.35f, 4.0f);
  const Vec3 center = pose.position;
  cam.up = {0, 0, 1};
  cam.orthographic = false;
  cam.far = 4000;
  cam.near = 0.15f;  // depth precision: floors at z = 0 over the endless ground do not flicker
  Vec3 eye, target;
  const bool vehicle = c.mode == ControlMode::hovercar || c.mode == ControlMode::vehicle;
  if (in.camera && !camera_latch_ && vehicle) { interior_view_ = !interior_view_; camera_reset_ = true; }
  camera_latch_ = in.camera;
  if (!vehicle) interior_view_ = false;
  hud_.interior = interior_view_;
  {
    const bool thrust = local_ && (local_->was_boosting || local_->lifting);
    const f32 kick = vehicle ? clamp(in.move_y, 0.0f, 1.0f) * 4 + (thrust ? 12.0f : 0.0f) : 0.0f;
    fov_kick_ = camera_reset_ ? kick : damp(fov_kick_, kick, thrust ? 6.0f : 3.0f, dt);
  }
  if (interior_view_) {
    // Low interior view: no chassis, the eye a hand above the street for the sense of speed.
    Vec3 forward = pose.rotation.rotate({1, 0, 0});
    forward.z = 0;
    forward = normalize(forward, {1, 0, 0});
    const physics::RayHit hit = physics_.cast_ray(center, Vec3{0, 0, -6}, ~0ull, body);
    const f32 ground = hit.hit ? center.z - hit.fraction * 6 : center.z - 1;
    interior_ground_ = camera_reset_ ? ground : interior_ground_ + (ground - interior_ground_) * (1 - kern::dm::exp(-10 * dt));
    eye = Vec3{center.x, center.y, max_of(interior_ground_ + 0.45f, center.z - 0.6f)} + forward * 1.2f;
    camera_yaw_ = kern::dm::atan2(forward.y, forward.x) / kDeg;
    target = eye + forward * 20 + Vec3{0, 0, -0.35f};
    camera_eye_ = eye;
    camera_reset_ = false;
    // Boosting: the view trembles a little.
    if (local_ && (local_->was_boosting || local_->lifting)) {
      Rng rng(static_cast<u32>(sim_time_ * 1999.0f) + 7);
      eye += Vec3{rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)} * 0.025f;
    }
    cam.eye = eye;
    cam.target = target;
    // A kickflip rolls the view with the car.
    const Pawn* pp = pawn_of(player_);
    cam.up = pp ? Quat::axis_angle(forward, flip_roll_of(pp->flip, pp->flip_dir)).rotate({0, 0, 1}) : Vec3{0, 0, 1};
    cam.near = 0.08f;
    cam.fov = (c.camera_fov + 10 + clamp(speed - 20, 0.0f, 40.0f) * 0.4f + fov_kick_) * kDeg;
    return true;
  }
  switch (c.camera) {
    case CameraMode::first_person: {
      if (c.mode == ControlMode::hovercar || c.mode == ControlMode::vehicle) camera_yaw_ = yaw_of(pose.rotation) / kDeg + 0;
      const Vec3 dir{kern::dm::cos(camera_yaw_ * kDeg) * kern::dm::cos(-camera_pitch_ * kDeg * 0.5f), kern::dm::sin(camera_yaw_ * kDeg) * kern::dm::cos(-camera_pitch_ * kDeg * 0.5f),
                     kern::dm::sin(-camera_pitch_ * kDeg * 0.5f)};
      eye = center + Vec3{0, 0, c.camera_height * 0.25f};
      target = eye + dir * 10;
      camera_eye_ = eye;
      break;
    }
    case CameraMode::top_down: {
      target = center;
      eye = center + Vec3{0, -c.camera_distance * 0.35f * camera_zoom_, c.camera_distance * 1.6f * camera_zoom_};
      camera_eye_ = camera_reset_ ? eye : damp3(camera_eye_, eye, 6, dt);
      eye = camera_eye_;
      break;
    }
    case CameraMode::chase: {
      if (c.mode == ControlMode::hovercar || c.mode == ControlMode::vehicle) {
        Vec3 forward = pose.rotation.rotate({1, 0, 0});
        forward.z = 0;
        forward = normalize(forward, {1, 0, 0});
        const f32 heading = kern::dm::atan2(forward.y, forward.x);
        const f32 dist = c.camera_distance * camera_zoom_ + speed * 0.12f;
        const Vec3 desired = center - forward * dist + Vec3{0, 0, c.camera_height * 0.8f + dist * 0.28f};
        camera_eye_ = camera_reset_ ? desired : damp3(camera_eye_, desired, 4.5f, dt);
        eye = camera_eye_;
        target = center + forward * 5 + Vec3{0, 0, 1.2f};
        camera_yaw_ = heading / kDeg;
      } else {
        const f32 dist = c.camera_distance * camera_zoom_;
        // View direction: positive pitch looks down at the player (the camera rises),
        // so moving the mouse up looks up - the same sense as the first-person view.
        const Vec3 dir{kern::dm::cos(camera_yaw_ * kDeg) * kern::dm::cos(camera_pitch_ * kDeg), kern::dm::sin(camera_yaw_ * kDeg) * kern::dm::cos(camera_pitch_ * kDeg),
                       -kern::dm::sin(camera_pitch_ * kDeg)};
        target = center + Vec3{0, 0, c.camera_height * 0.25f};
        Vec3 desired = target - dir * dist;
        // Keep the camera out of walls (Box3D ray from the target).
        // A robot's own links are not walls (the ray starts inside its body).
        const WalkerBrain* robot = c.mode == ControlMode::walker ? walker_brain(player_) : nullptr;
        const physics::RayHit hit = robot ? physics_.cast_ray_ignoring(target, desired - target, Span<const physics::Body>(robot->bodies, WalkerBrain::kBodies))
                                          : physics_.cast_ray(target, desired - target, ~0ull, body);
        if (hit.hit) desired = target + (desired - target) * max_of(0.05f, hit.fraction - 0.04f);
        camera_eye_ = camera_reset_ ? desired : damp3(camera_eye_, desired, 12, dt);
        eye = camera_eye_;
      }
      break;
    }
  }
  camera_reset_ = false;
  shake_ *= kern::dm::exp(-5 * dt);
  if (shake_ > 0.01f) {
    Rng rng(static_cast<u32>(sim_time_ * 997.0f) + 13);
    eye += Vec3{rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)} * shake_ * 0.35f;
  }
  cam.eye = eye;
  cam.target = target;
  cam.fov = (c.camera_fov + clamp(speed - 30, 0.0f, 30.0f) * 0.35f + fov_kick_) * kDeg;
  return true;
}

SimStats GameWorld::stats() const {
  SimStats s;
  if (!running()) return s;
  s.bodies = physics_.body_count();
  s.awake = static_cast<u32>(physics_.awake_body_count());
  for (const auto& b : bodies_) s.shapes += static_cast<u32>(b->plan.shapes.size());
  for (const auto& j : joints_) s.joints += j->broken ? 0 : 1;
  s.broken_joints = broken_joints_;
  s.steps = physics_.step_count();
  return s;
}

physics::Body GameWorld::actor_body(ActorId actor) const {
  ActorId owner = level_.body_owner(actor);
  if (!owner || !body_of_actor_.count(owner)) owner = actor;
  const auto it = body_of_actor_.find(owner);
  return it == body_of_actor_.end() ? physics::Body{} : it->second->body;
}

bool GameWorld::begin_grab(ActorId actor, Vec3 point) {
  if (!running()) return false;
  const ActorId owner = level_.body_owner(actor) ? level_.body_owner(actor) : actor;
  auto it = body_of_actor_.find(owner);
  if (it == body_of_actor_.end() || !it->second->body.valid()) return false;
  bool trunk = false, posing = false;
  for (const auto& w : walkers_) {
    if (w->trunk != it->second->body) continue;
    trunk = true;
    if (w->pose_edit) {
      // The puppet taken by its trunk: no mouse joint (the trunk is held, not pulled) - the hand
      // moves the whole weightless robot (move_grab).
      pose_drag_ = w->actor;
      pose_drag_from_ = point;
      pose_drag_lift_ = w->pose_lift_to;
      pose_drag_pitch_ = w->pose_pitch_to;
      return true;
    }
  }
  for (auto& w : walkers_) {
    if (!w->pose_edit) continue;
    for (const physics::Body b : w->bodies)
      if (b == it->second->body) { posing = true; break; }
    // A pose being shown ends where the hand takes over: the other joints hold where they are.
    if (posing && w->pose_servo) hold_walker_pose(*w);
  }
  // Damped, responsive Box3D mouse motor during keyframe authoring. It never
  // teleports the link: the solver and physical hinge limits do all movement.
  return grab_.begin(physics_, it->second->body, point, posing ? 16.0f : 7.5f, trunk);
}
void GameWorld::move_grab(Vec3 target) {
  if (pose_drag_) {
    // Up and down lifts the robot by as much; forward and back pitches it (8 cm of its size: 1 rad).
    for (const auto& w : walkers_) {
      if (w->actor != pose_drag_) continue;
      const Vec3 d = target - pose_drag_from_;
      const f32 ahead = dot(d, w->pose_origin.rotation.rotate({1, 0, 0}));
      set_walker_pose_body(pose_drag_, pose_drag_lift_ + d.z / kWalkerScale, pose_drag_pitch_ + ahead / (0.08f * kWalkerScale));
    }
    return;
  }
  grab_.set_target(target);
}
void GameWorld::end_grab() {
  pose_drag_ = 0;
  if (!grab_.active()) return;
  const physics::Body released = grab_.body();
  grab_.end();
  for (auto& w : walkers_) {
    if (!w->pose_edit) continue;
    bool ours = false;
    for (const physics::Body b : w->bodies) if (b == released) { ours = true; break; }
    if (!ours) continue;
    // Latch the *measured* Box3D angles at release, never the mouse target
    // (which could be unreachable because of hard physical joint limits).
    hold_walker_pose(*w);
    break;
  }
}

void GameWorld::debug_lines(bool colliders, bool contacts, bool joints, std::vector<f32>& p, std::vector<f32>& c) const {
  const Vec3 kStatic{0.45f, 0.85f, 0.45f}, kKinematic{0.45f, 0.65f, 1.0f}, kDynamic{1.0f, 0.62f, 0.25f}, kSensor{0.85f, 0.4f, 1.0f}, kSleep{0.55f, 0.55f, 0.55f};
  std::vector<Vec3> local;
  if (colliders) {
    auto draw_plan = [&](const BodyPlan& plan, Vec3 pos, Quat rot, bool awake) {
      for (const ShapePlan& s : plan.shapes) {
        if (s.actor && level_.find(s.actor) && level_.find(s.actor)->city && !running()) continue;  // thousands of boxes: too noisy while editing
        local.clear();
        shape_lines(s, local);
        const Vec3 color = s.source.sensor ? kSensor : !awake ? kSleep : plan.motion == Motion::dynamic ? kDynamic : plan.motion == Motion::kinematic ? kKinematic : kStatic;
        for (std::size_t i = 0; i + 1 < local.size(); i += 2) push_line(p, c, pos + rot.rotate(local[i]), pos + rot.rotate(local[i + 1]), color);
      }
    };
    if (running()) {
      for (const auto& b : bodies_) {
        if (!b->body.valid() || !b->plan.owner) continue;
        const physics::Pose pose = physics_.pose(b->body);
        draw_plan(b->plan, pose.position, pose.rotation, b->plan.motion != Motion::dynamic || physics_.awake(b->body));
      }
      for (const auto& t : traffic_) {
        const physics::Pose pose = physics_.pose(t->body);
        ShapePlan s;
        s.kind = physics::ShapeKind::box;
        s.size = {4.0f, 1.9f, 1.6f};
        local.clear();
        shape_lines(s, local);
        for (std::size_t i = 0; i + 1 < local.size(); i += 2) push_line(p, c, pose.position + pose.rotation.rotate(local[i]), pose.position + pose.rotation.rotate(local[i + 1]), kKinematic);
      }
    } else {
      for (const BodyPlan& plan : plan_bodies(level_)) {
        if (!plan.owner) continue;
        draw_plan(plan, plan.position, plan.rotation, true);
      }
    }
  }
  if (contacts && running()) {
    std::vector<physics::ContactPoint> points;
    for (const auto& b : bodies_)
      if (b->body.valid() && b->plan.motion == Motion::dynamic) physics_.contact_points(b->body, points);
    for (const physics::ContactPoint& cp : points) {
      push_line(p, c, cp.point, cp.point + cp.normal * 0.4f, {1, 0.2f, 0.2f});
      push_line(p, c, cp.point - Vec3{0.06f, 0, 0}, cp.point + Vec3{0.06f, 0, 0}, {1, 1, 0.2f});
      push_line(p, c, cp.point - Vec3{0, 0.06f, 0}, cp.point + Vec3{0, 0.06f, 0}, {1, 1, 0.2f});
    }
  }
  if (joints) {
    const Vec3 kJoint{0.3f, 0.9f, 1.0f}, kAxis{1.0f, 0.85f, 0.2f};
    if (running()) {
      for (const auto& j : joints_) {
        if (j->broken) continue;
        const physics::Pose pa = physics_.pose(j->a), pb = physics_.pose(j->b);
        const Vec3 wa = pa.position + pa.rotation.rotate(j->frame_a.position), wb = pb.position + pb.rotation.rotate(j->frame_b.position);
        push_line(p, c, pa.position, wa, kJoint);
        push_line(p, c, wa, wb, kJoint);
        push_line(p, c, pb.position, wb, kJoint);
        const bool x_axis = j->kind == JointKind::slider;
        const Vec3 axis = (pa.rotation * j->frame_a.rotation).rotate(x_axis ? Vec3{1, 0, 0} : Vec3{0, 0, 1});
        push_line(p, c, wa - axis * 0.5f, wa + axis * 0.5f, kAxis);
      }
    } else {
      for (const Actor& a : level_.actors)
        for (const JointComponent& j : a.joints) {
          const Mat4 aw = level_.world_matrix(a.id);
          const Vec3 anchor = aw.transform_point(j.anchor);
          const Vec3 axis = normalize(matrix_rotation(aw).rotate(j.axis));
          push_line(p, c, aw.translation(), anchor, kJoint);
          if (j.target && level_.find(j.target)) push_line(p, c, anchor, level_.world_matrix(j.target).translation(), kJoint);
          push_line(p, c, anchor - axis * 0.6f, anchor + axis * 0.6f, kAxis);
        }
    }
  }
}

std::vector<BlueprintRunning> blueprints_running(const logic::Runtime& logic) {
  std::vector<BlueprintRunning> out;
  out.reserve(logic.instances().size());
  for (const auto& inst : logic.instances()) out.push_back({inst->name(), inst->tier(), inst->graph().functions.size(), inst->graph().nodes.size(), inst->disabled()});
  return out;
}

}  // namespace kern::game
