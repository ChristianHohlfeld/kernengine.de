#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "kern/math/math.h"
namespace cases {
struct Tags {
  std::vector<std::string> keys;
  std::vector<kern::u32> tags;
};
/// The index of `key` among the tags - a text compared only where the index lies in the keys (as C++ evaluates &&).
kern::i32 tag(const Tags& t, std::string_view key);
/// Is x a number to use: compared, then asked a function only when the first part holds.
bool usable(kern::f32 x, kern::f32 limit);
/// A choice whose branch calls a function: made only when chosen.
kern::f32 picked(bool far, kern::f32 x);
}
