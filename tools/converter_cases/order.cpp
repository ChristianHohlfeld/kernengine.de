#include "order.h"
#include <cmath>
namespace cases {
kern::f32 held(const kern::Input& in, kern::Key k) { return in.down(k) ? 1.0f : 0.0f; }
kern::f32 height(const kern::Input& in) {
  return held(in, kern::Key::space) - ((in.down(kern::Key::shift_left) || in.down(kern::Key::shift_right)) ? 1.0f : 0.0f);
}
kern::f32 span_of(kern::f32 a, kern::f32 b, kern::f32 c) { return std::fmax(0.0f, std::fmax(a - b, b - c)) - std::fmin(a, std::fmin(b, c)); }
}
