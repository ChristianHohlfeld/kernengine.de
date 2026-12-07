#include "lazy.h"

#include <cmath>

namespace cases {
namespace {
kern::f32 cost(kern::f32 x) {
  kern::f32 s = 0;
  for (int i = 0; i < 8; ++i) s += x * static_cast<kern::f32>(i);
  return s;
}
bool finite(kern::f32 x) { return x == x && x - x == 0; }
}  // namespace

kern::i32 tag(const Tags& t, std::string_view key) {
  for (std::size_t i = 0; i < t.tags.size(); ++i)
    if (t.tags[i] < t.keys.size() && t.keys[t.tags[i]] == key) return static_cast<kern::i32>(i);
  return -1;
}

bool usable(kern::f32 x, kern::f32 limit) { return x < limit && finite(x); }

kern::f32 picked(bool far, kern::f32 x) { return far ? cost(x) : x + 1; }
}  // namespace cases
