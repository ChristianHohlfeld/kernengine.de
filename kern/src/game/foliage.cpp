#include <algorithm>
#include <cmath>

#include "city_internal.h"

#include "kern/core/dmath.h"
#include "kern/geo/primitives.h"
#include "kern/gfx/renderer.h"

namespace kern::game {

// One linear coverage channel for the camera and the sun. Paint overlapping
// leaflets along sprays, so the gaps survive at the tips of the branches.
// A colourless texture also accepts all the editor's solid material tints.
u32 make_leaf_texture(Renderer& renderer) {
  constexpr int size = 512;
  std::vector<u8> rgba(size * size * 4);
  // Mip filtering mixes transparent texels into the surviving leaves.
  // Keep the leaf albedo in uncovered texels to avoid a dark fringe.
  for (int i = 0; i < size * size; ++i) std::fill_n(&rgba[i * 4], 3, u8{179});
  Rng rng(5381);
  auto leaf = [&](f32 x, f32 y, f32 angle, f32 length, f32 width, f32 value) {
    const f32 c = dm::cos(angle), s = dm::sin(angle);
    const int extent = static_cast<int>(length) + 1;
    const int x0 = max_of(0, static_cast<int>(x) - extent), x1 = min_of(size - 1, static_cast<int>(x) + extent);
    const int y0 = max_of(0, static_cast<int>(y) - extent), y1 = min_of(size - 1, static_cast<int>(y) + extent);
    for (int j = y0; j <= y1; ++j) {
      for (int i = x0; i <= x1; ++i) {
        const f32 a = ((i - x) * c + (j - y) * s) / length;
        const f32 b = ((j - y) * c - (i - x) * s) / width;
        if (a * a + std::fabs(b) >= 1) continue;
        const int k = (j * size + i) * 4;
        const f32 shade = value * (b < 0 ? 0.84f : 1.0f);
        rgba[k] = rgba[k + 1] = rgba[k + 2] = static_cast<u8>(shade * 255);
        rgba[k + 3] = 255;
      }
    }
  };
  for (int i = 0; i < 128; ++i) {
    const f32 angle = rng.range(0, 2 * kPi);
    const f32 radius = std::sqrt(rng.unit()) * 181;
    const f32 x = 256 + dm::cos(angle) * radius, y = 256 + dm::sin(angle) * radius;
    const f32 direction = angle + rng.range(-0.74f, 0.74f);
    const f32 c = dm::cos(direction), s = dm::sin(direction);
    leaf(x, y, direction, 55, 2.5f, 0.37f);
    for (int k = 0; k < 18; ++k) {
      const f32 u = k * 5 - 42, v = (k % 2 ? 1 : -1) * rng.range(6, 18);
      const f32 a = direction + (v > 0 ? 1 : -1) * rng.range(0.35f, 1.35f);
      const f32 length = rng.range(10, 21), value = rng.range(0.46f, 1);
      leaf(x + u * c - v * s, y + u * s + v * c, a, length, length * 0.48f, value);
    }
  }
  // The trunk and internal wood use a solid texel at the centre.
  for (int j = 252; j < 260; ++j)
    for (int i = 252; i < 260; ++i)
      std::fill_n(&rgba[(j * size + i) * 4], 4, u8{255});
  TextureDesc d;
  d.width = d.height = size;
  d.mipmaps = true;
  d.repeat = false;
  d.rgba = rgba.data();
  return renderer.create_texture(d);
}

// Local branch planes with outward canopy normals. No camera-facing billboards.
// The shared instance transforms, hit IDs and layout random sequence stay intact.
void build_foliage(CityRenderGeometry& geo) {
  std::fill(geo.trunk.uvs.begin(), geo.trunk.uvs.end(), 0.5f);
  MeshData& m = geo.crown;
  m = primitives::sphere(1, 5, 3, {0.35f, 0.43f, 0.24f});
  std::fill(m.uvs.begin(), m.uvs.end(), 0.5f);
  for (u32 v = 0; v < m.vertex_count(); ++v)
    m.positions[v * 3 + 2] = 1.45f + 1.52f * m.positions[v * 3 + 2];
  Rng rng(117);
  for (int ring = 0; ring < 3; ++ring) {
    const int count = 8 - 2 * ring;
    for (int i = 0; i < count; ++i) {
      const f32 theta = (i + 0.38f * ring) * (2 * kPi / count);
      const Vec3 radial{dm::cos(theta), dm::sin(theta), 0};
      const Vec3 side{-radial.y, radial.x, 0};
      const Vec3 up{0, 0, 1};
      const Vec3 center = radial * (1.22f - 0.33f * ring) + up * (1.17f + ring * 0.96f + rng.range(-0.18f, 0.18f));
      const f32 lean = rng.range(-0.46f, 0.25f) - 0.34f * ring;
      const Vec3 branch = normalize(up + radial * lean + side * rng.range(-0.4f, 0.4f));
      const Vec3 span = normalize(side + radial * rng.range(-0.68f, 0.68f));
      const u32 first = m.vertex_count();
      for (int corner = 0; corner < 4; ++corner) {
        const f32 u = corner == 1 || corner == 2 ? 1.0f : -1.0f, v = corner < 2 ? -1.0f : 1.0f;
        const Vec3 pos = center + span * (1.12f * u) + branch * (1.33f * v);
        const Vec3 normal = normalize(radial + side * (0.74f * u) + up * (0.55f * v + ring * 0.38f));
        const f32 light = clamp(0.63f + 0.15f * pos.z, 0.5f, 1.18f);
        m.push(pos, normal, Vec3{0.87f, 0.86f, 0.49f} * light, {0.5f + 0.5f * u, 0.5f + 0.5f * v});
      }
      m.indices.insert(m.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }
  }
}

}  // namespace kern::game
