#include "mathf.h"
#include <cmath>
namespace cases {
f32 dist(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
f32 turn(f32 x) { return std::cos(x) + std::sin(x); }
f32 yaw(f32 a, f32 b) { return std::atan2(a, b) * 57.29578f; }
f32 bend(Vec2 a, Vec2 b) {
  const Vec2 m = (a + b) * 0.5f;
  return kern::cross(a - m, b - m) + kern::length(m) - kern::dot(a, b);
}
Vec2 sum(const std::vector<Vec2>& ring) {
  Vec2 s{};
  for (const Vec2 p : ring) s += p;
  s.y = s.y * 2.0f;
  return s;
}
}
