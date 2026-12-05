#pragma once
#include "kern/core/base.h"
#include "kern/app/app.h"
#include "kern/input/actions.h"
namespace cases {
/// 1 while the key is held (a function of the program that asks the engine).
kern::f32 held(const kern::Input& in, kern::Key k);
/// The height axis: Space up, either Shift down - the engine is asked for Space first, as the source writes it.
kern::f32 height(const kern::Input& in);
/// The bounds of two numbers (std::fmin / std::fmax, one as the value of the other).
kern::f32 span_of(kern::f32 a, kern::f32 b, kern::f32 c);
}
