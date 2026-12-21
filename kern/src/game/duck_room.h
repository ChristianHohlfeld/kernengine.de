// Visual variants for the existing Micro Duck primitives. The actor, collision
// shape, sensor target and material stay independent of the decorative triangles.
#pragma once

#include "kern/game/geometry.h"
#include "kern/game/walker.h"
#include "kern/geo/primitives.h"

namespace kern::game::duck_room {

constexpr u32 light[] = {
#include "duck_light.inc"
};
static_assert(sizeof(light) / sizeof(light[0]) == 17 * (17 + 4 * 6));

inline Vec3 tint(int x, int y) {
  const u32 c = light[y * 17 + x];
  return Vec3{f32(c >> 16), f32((c >> 8) & 255), f32(c & 255)} / 220.0f;
}

inline void cell(MeshData& m, u32 a, u32 stride, bool reverse = false) {
  const u32 b = a + 1, c = b + stride, d = a + stride;
  if (reverse) m.indices.insert(m.indices.end(), {a, d, c, a, c, b});
  else m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
}

// Replace just the inner face of a box. The far edges of the floor extend
// outside the walls. Keep the same UV grid on both sides of that boundary.
inline void surface(MeshData& m, Vec3 size, int face, f32 tiling) {
  const bool floor = face == 0;
  const int u = face == 2 || face == 4 ? 1 : 0, v = floor ? 1 : 2;
  const Vec3 normals[] = {{0,0,1}, {0,-1,0}, {1,0,0}, {0,1,0}, {-1,0,0}};
  const Vec3 normal = normals[face];
  for (std::size_t i = 0; i < m.indices.size(); i += 6) {
    if (Vec3::load(&m.normals[m.indices[i] * 3]) == normal) {
      m.indices.erase(m.indices.begin() + i, m.indices.begin() + i + 6);
      break;
    }
  }
  const int rows = floor ? 16 : 5, border = floor ? 1 : 0;
  const u32 base = m.vertex_count(), stride = 17 + 2 * border;
  const Vec3 half = size * 0.5f;
  const f32 room = min_of(1.25f * kWalkerScale - 0.2f, min_of(half.x, half.y) * 0.99f);
  auto at = [&](int i, int last, int axis) {
    const f32 edge = half[axis];
    if (i < 0) return -edge;
    if (i > last) return edge;
    return (2.0f * i / last - 1.0f) * (floor ? room : edge);
  };
  for (int j = -border; j <= rows + border; ++j) {
    for (int i = -border; i <= 16 + border; ++i) {
      Vec3 p = normal * half;
      p[u] = at(i, 16, u);
      p[v] = !floor && j == 0 ? -half.z + size.z*0.11f : at(j, rows, v);
      const bool outside = i < 0 || j < 0 || i > 16 || j > rows;
      const Vec3 color = outside ? Vec3{1,1,1} : tint(i, floor ? j : 17 + (face-1) * 6 + j);
      m.push(p, normal, color, {(p[u] + half[u]) * tiling, (p[v] + half[v]) * tiling});
      if (j < rows + border && i < 16 + border)
        cell(m, base + (j + border) * stride + i + border, stride, face == 3 || face == 4);
    }
  }
  if (!floor) {
    // Flush trim and a thin reveal, both inside the collision bounds.
    const u32 first = m.vertex_count();
    for (int j = 0; j < 3; ++j) for (int side : {-1, 1}) {
      Vec3 p = normal * half;
      p[u] = half[u] * side;
      p.z = -half.z + size.z * (j == 0 ? 0.0f : j == 1 ? 0.1f : 0.11f);
      const Vec3 color = j == 2 ? Vec3{.68f,.65f,.62f} : Vec3{1.09f,1.10f,1.12f};
      m.push(p, normal, color, {(p[u]+half[u])*tiling, (p.z+half.z)*tiling});
    }
    for (int j : {0, 2}) cell(m, first + j, 2, face == 3 || face == 4);
  }
}

// Chamfered covers, lids and rims catch highlights without a normal map.
inline void block(MeshData& m, Vec3 centre, Vec3 size, Vec3 color, f32 radius, f32 yaw = 0) {
  if (radius <= 0 && yaw == 0) {
    primitives::append(m, primitives::box(size, color), Mat4::translate(centre));
    return;
  }
  const f32 co = dm::cos(yaw), si = dm::sin(yaw);
  auto rotate = [co,si](Vec3 p) { return Vec3{p.x*co - p.y*si, p.x*si + p.y*co, p.z}; };
  const Vec3 half = size * 0.5f;
  radius = min_of(radius, 0.9f * min_of(half.x, min_of(half.y, half.z)));
  const Vec3 inner = half - Vec3{radius, radius, radius};
  for (int side : {-1, 1}) for (int k = 0; k < 3; ++k) {
    const int u = (k + 1) % 3, v = (k + 2) % 3;
    auto step = [&](int axis, int i) { return (i < 2 ? -1 : 1) * (i == 0 || i == 3 ? half[axis] : inner[axis]); };
    const u32 start = m.vertex_count();
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
      Vec3 p;
      p[k] = half[k] * side;
      p[u] = step(u, x);
      p[v] = step(v, y);
      Vec3 q;
      for (int a = 0; a < 3; ++a) q[a] = clamp(p[a], -inner[a], inner[a]);
      const Vec3 n = normalize(p - q);
      m.push(centre + rotate(q + n * radius), rotate(n), color, {x / 3.0f, y / 3.0f});
      if (x < 3 && y < 3) cell(m, start + y*4 + x, 4, side < 0);
    }
  }
}

inline MeshData furniture(Vec3 size, bool books, bool crate) {
  MeshData m;
  auto part = [&](Vec3 p, Vec3 s, Vec3 color, f32 bevel, f32 yaw = 0) {
    block(m, p * size, s * size, color, bevel * size.z, yaw);
  };
  if (books) {
    const Vec3 covers[] = {{.11f,.25f,.5f}, {.055f,.43f,.44f}, {.21f,.43f,.78f}};
    const Vec3 paper{.92f,.86f,.75f};
    for (int i = 0; i < 3; ++i) {
      const f32 z = (i - 1) / 3.0f, yaw = i == 1 ? -.09f : (i == 2 ? .06f : 0);
      const f32 w = i ? .90f : 1.0f, d = i ? .84f : .985f;
      for (f32 dz : {-.146f,.146f}) part({0,0,z+dz}, {w,d,.041f}, covers[i], .014f, yaw);
      part({0,0,z}, {w-.04f,d-.05f,.254f}, paper, .01f, yaw);
      const Vec3 spine = {dm::sin(yaw)*(d-.069f)*size.y*.5f, -dm::cos(yaw)*(d-.069f)*size.y*.5f, z*size.z};
      block(m, spine, size * Vec3{w,.069f,.33f}, covers[i], .018f*size.z, yaw);
      for (f32 x : {-.38f, -.33f, .34f}) {
        const f32 a = x * size.x * w, b = -.035f * size.y;
        const Vec3 delta{a*dm::cos(yaw) - b*dm::sin(yaw), a*dm::sin(yaw) + b*dm::cos(yaw), 0};
        primitives::append(m, primitives::box(size * Vec3{.012f,.004f,.23f}, {.87f,.73f,.43f}),
                           Mat4::trs(spine + delta, {0,0,dm::sin(yaw*.5f),dm::cos(yaw*.5f)}, {1,1,1}));
      }
    }
  } else {
    part({0,0,-.093f}, {.964f,.964f,.814f}, {1,1,1}, .018f);
    part({0,0,.407f}, {1,1,.186f}, {1.08f,1.08f,1.08f}, .014f);
    if (crate) {
      for (f32 x : {-.435f,.435f}) part({x,0,-.093f}, {.10f,1,.814f}, {.85f,.81f,.77f}, .01f);
    } else {
      part({0,-.484f,0}, {.34f,.008f,.32f}, {1.18f,2.85f,3.2f}, 0);
    }
  }
  return m;
}

inline MeshData planter(f32 r, f32 h) {
  MeshData m;
  // Lathe a terracotta pot with a rolled lip. Finish with the soil disc.
  constexpr Vec2 profile[] = {{.67f,0}, {.71f,.018f}, {.92f,.56f}, {.98f,.56f}, {1,.58f},
                              {1,.69f}, {.96f,.71f}, {.84f,.71f}, {.81f,.69f}, {.79f,.61f}, {0,.61f}};
  const Vec3 clay{.76f,.39f,.245f}, dark{.62f,.26f,.15f}, soil{.21f,.125f,.09f};
  const Vec3 colors[] = {dark,clay,dark,clay,clay,clay,{.83f,.48f,.31f},clay,dark,soil};
  constexpr int steps = 32;
  for (int j = 0; j < 10; ++j) {
    const Vec2 d = profile[j+1] - profile[j];
    const u32 start = m.vertex_count();
    for (int k = 0; k < 2; ++k) for (int i = 0; i <= steps; ++i) {
      const f32 u = f32(i)/steps, a = u*2*kPi;
      const Vec3 radial{dm::cos(a),dm::sin(a),0};
      const Vec2 p = profile[j+k];
      const Vec3 n = normalize(radial*(h*d.y) - Vec3{0,0,r*d.x});
      m.push(radial*(r*p.x) + Vec3{0,0,h*(p.y-.5f)}, n, colors[j], {u,p.y});
    }
    for (int i = 0; i < steps; ++i) {
      const u32 a = start + i;
      if (j == 9) m.indices.insert(m.indices.end(), {a,a+1,a+steps+1});
      else cell(m, a, steps+1);
    }
  }
  primitives::append(m, primitives::cylinder(.67f*r, .005f*h, steps, dark), Mat4::translate({0,0,-.5f*h}));
  // A low rosette inside the original cylinder's bounds.
  for (int leaf = 0; leaf < 19; ++leaf) {
    const f32 a = leaf * 2.39996323f, f = leaf / 18.0f;
    const Vec3 front{dm::cos(a), dm::sin(a), 0}, right{-front.y,front.x,0};
    const u32 start = m.vertex_count();
    for (int j = 0; j <= 5; ++j) {
      const f32 t = j / 5.0f, lean = (1-f)*1.38f;
      const Vec3 centre = front*(r * (.05f + .90f*t) * dm::sin(lean))
                          + Vec3{0,0,h*(.102f + t*(.19f+.18f*f) + .08f*dm::sin(t*kPi))};
      const f32 width = r * (.28f-.12f*f) * (.04f+.96f*dm::sin(t*kPi));
      for (int i = 0; i <= 6; ++i) {
        const f32 theta = i*kPi/3, x = dm::cos(theta), y = dm::sin(theta);
        const Vec3 out = front*dm::cos(lean) - Vec3{0,0,dm::sin(lean)};
        const Vec3 p = centre + (right*x + out*(.32f*y-.2f*x*x))*width;
        const Vec3 c = Vec3{.14f+.11f*f,.4f+.13f*f,.26f}*(.58f+.73f*t);
        m.push(p, normalize(right*(.45f*x) + out*y), c, {i/6.0f,t});
        if (j < 5 && i < 6) cell(m, start + j*7 + i, 7, true);
      }
    }
  }
  return m;
}

inline MeshData ball(f32 r, u32 seg) {
  const u32 rings = max_of<u32>(8, seg * 2 / 3);
  MeshData m = primitives::sphere(r, seg, rings, {.97f,.77f,.1f});
  // Split the stripe's vertices so its edges stay sharp as the ball rolls.
  const u32 first = (rings/2 - 1) * (seg+1), base = m.vertex_count();
  for (u32 i = first; i < first + 2*(seg+1); ++i) {
    const Vec3 p = Vec3::load(&m.positions[3*i]), n = Vec3::load(&m.normals[3*i]);
    m.push(p, n, {1,.96f,.79f}, {m.uvs[2*i],m.uvs[2*i+1]});
  }
  for (std::size_t i = 0; i < m.indices.size(); i += 3) {
    const u32 a = m.indices[i], b = m.indices[i+1], c = m.indices[i+2];
    if (min_of(a,min_of(b,c)) >= first && max_of(a,max_of(b,c)) < first+2*(seg+1))
      for (int k = 0; k < 3; ++k) m.indices[i+k] += base-first;
  }
  return m;
}

}  // namespace kern::game::duck_room
