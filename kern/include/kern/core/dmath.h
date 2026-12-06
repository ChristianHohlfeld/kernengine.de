// Deterministic transcendental functions: the same bits on every platform Kern runs on (x86 and ARM
// natively, WebAssembly in every browser), so a simulation, a training run or a replayed robot log
// comes out identical everywhere (docs/lehrer.md, determinism).
//
// The platform's own libm (glibc, Apple's, Android's bionic, wasi-libc) rounds sin, exp, atan2 ...
// differently in the last bit; a robot simulation amplifies one bit into a different walk within
// seconds. These are musl's implementations (MIT, kern/third_party/musl_math), compiled the same way
// everywhere: no FMA contraction, no platform-specific paths. sqrt, fabs and floor are exact in IEEE
// arithmetic and stay std::.
//
// Use kern::dm:: instead of std:: for sin, cos, tan, asin, acos, atan, atan2, exp, expm1, log,
// log10, pow, hypot, sinh, cosh, tanh, asinh, acosh, atanh, log2, log1p, exp2, cbrt, ldexp and remainder in everything
// that feeds the simulation. (sinh ... atanh are the engine's own, kern/src/math/hyperbolic.c; log2, log1p, exp2, cbrt,
// ldexp, remainder kern/src/math/elementary.c - musl has them not here. ldexp and remainder are exact.)
#pragma once

#include <type_traits>

// Each of them is a function of its arguments alone: it reads no memory that changes and writes none (musl's mathematics
// sets no errno; its tables are constant). Said to the compiler (`pure`), what a Blueprint's class read before such a call -
// an item of a list, a field - is known to be the same after it: not read again. The call is made all the same, its
// result bit for bit what it was.
#if defined(__GNUC__) || defined(__clang__)
#define KERN_DM_PURE __attribute__((pure))
#else
#define KERN_DM_PURE
#endif
extern "C" {
KERN_DM_PURE double kern_musl_sin(double); KERN_DM_PURE double kern_musl_cos(double); KERN_DM_PURE double kern_musl_tan(double);
KERN_DM_PURE double kern_musl_asin(double); KERN_DM_PURE double kern_musl_acos(double); KERN_DM_PURE double kern_musl_atan(double);
KERN_DM_PURE double kern_musl_atan2(double, double); KERN_DM_PURE double kern_musl_exp(double); KERN_DM_PURE double kern_musl_expm1(double);
KERN_DM_PURE double kern_musl_log(double); KERN_DM_PURE double kern_musl_log10(double); KERN_DM_PURE double kern_musl_pow(double, double);
KERN_DM_PURE double kern_musl_hypot(double, double);
KERN_DM_PURE float kern_musl_sinf(float); KERN_DM_PURE float kern_musl_cosf(float); KERN_DM_PURE float kern_musl_tanf(float);
KERN_DM_PURE float kern_musl_asinf(float); KERN_DM_PURE float kern_musl_acosf(float); KERN_DM_PURE float kern_musl_atanf(float);
KERN_DM_PURE float kern_musl_atan2f(float, float); KERN_DM_PURE float kern_musl_expf(float); KERN_DM_PURE float kern_musl_expm1f(float);
KERN_DM_PURE float kern_musl_logf(float); KERN_DM_PURE float kern_musl_log10f(float); KERN_DM_PURE float kern_musl_powf(float, float);
KERN_DM_PURE float kern_musl_hypotf(float, float);
// The engine's own (kern/src/math/hyperbolic.c, not musl - musl_math has none): from the definitions, over musl's exp,
// expm1 and log and sqrt.
KERN_DM_PURE double kern_math_sinh(double); KERN_DM_PURE double kern_math_cosh(double); KERN_DM_PURE double kern_math_tanh(double); KERN_DM_PURE double kern_math_asinh(double);
KERN_DM_PURE float kern_math_sinhf(float); KERN_DM_PURE float kern_math_coshf(float); KERN_DM_PURE float kern_math_tanhf(float); KERN_DM_PURE float kern_math_asinhf(float);
KERN_DM_PURE double kern_math_acosh(double); KERN_DM_PURE double kern_math_atanh(double); KERN_DM_PURE float kern_math_acoshf(float); KERN_DM_PURE float kern_math_atanhf(float);
// (kern/src/math/elementary.c)
KERN_DM_PURE double kern_math_log2(double); KERN_DM_PURE double kern_math_log1p(double); KERN_DM_PURE double kern_math_exp2(double); KERN_DM_PURE double kern_math_cbrt(double);
KERN_DM_PURE float kern_math_log2f(float); KERN_DM_PURE float kern_math_log1pf(float); KERN_DM_PURE float kern_math_exp2f(float); KERN_DM_PURE float kern_math_cbrtf(float);
KERN_DM_PURE double kern_math_ldexp(double, int); KERN_DM_PURE float kern_math_ldexpf(float, int);
KERN_DM_PURE double kern_math_remainder(double, double); KERN_DM_PURE float kern_math_remainderf(float, float);
}

namespace kern::dm {

#define KERN_DM_UNARY(name)                                                         \
  inline float name(float x) { return kern_musl_##name##f(x); }                     \
  inline double name(double x) { return kern_musl_##name(x); }                      \
  template <class T, class = std::enable_if_t<std::is_integral_v<T>>>               \
  inline double name(T x) { return kern_musl_##name(static_cast<double>(x)); }
KERN_DM_UNARY(sin)
KERN_DM_UNARY(cos)
KERN_DM_UNARY(tan)
KERN_DM_UNARY(asin)
KERN_DM_UNARY(acos)
KERN_DM_UNARY(atan)
KERN_DM_UNARY(exp)
KERN_DM_UNARY(expm1)
KERN_DM_UNARY(log)
KERN_DM_UNARY(log10)
#undef KERN_DM_UNARY
#define KERN_DM_OWN(name)                                                           \
  inline float name(float x) { return kern_math_##name##f(x); }                     \
  inline double name(double x) { return kern_math_##name(x); }                      \
  template <class T, class = std::enable_if_t<std::is_integral_v<T>>>               \
  inline double name(T x) { return kern_math_##name(static_cast<double>(x)); }
KERN_DM_OWN(sinh)
KERN_DM_OWN(cosh)
KERN_DM_OWN(tanh)
KERN_DM_OWN(asinh)
KERN_DM_OWN(acosh)
KERN_DM_OWN(atanh)
KERN_DM_OWN(log2)
KERN_DM_OWN(log1p)
KERN_DM_OWN(exp2)
KERN_DM_OWN(cbrt)
#undef KERN_DM_OWN
// x * 2^n, exact (as std::ldexp: a whole number for n; a whole-number x is a double).
inline float ldexp(float x, int n) { return kern_math_ldexpf(x, n); }
inline double ldexp(double x, int n) { return kern_math_ldexp(x, n); }
template <class T, class = std::enable_if_t<std::is_integral_v<T>>>
inline double ldexp(T x, int n) { return kern_math_ldexp(static_cast<double>(x), n); }

// Two arguments promote as std:: does: both float -> float, anything else -> double.
#define KERN_DM_BINARY(name)                                                                          \
  inline float name(float a, float b) { return kern_musl_##name##f(a, b); }                           \
  template <class A, class B, class = std::enable_if_t<std::is_arithmetic_v<A> && std::is_arithmetic_v<B> && \
                                                       !(std::is_same_v<A, float> && std::is_same_v<B, float>)>> \
  inline double name(A a, B b) { return kern_musl_##name(static_cast<double>(a), static_cast<double>(b)); }
KERN_DM_BINARY(atan2)
KERN_DM_BINARY(pow)
KERN_DM_BINARY(hypot)
#undef KERN_DM_BINARY
// IEEE 754's remainder, exact (kern/src/math/elementary.c); promoted as std::remainder.
inline float remainder(float a, float b) { return kern_math_remainderf(a, b); }
template <class A, class B, class = std::enable_if_t<std::is_arithmetic_v<A> && std::is_arithmetic_v<B> &&
                                                     !(std::is_same_v<A, float> && std::is_same_v<B, float>)>>
inline double remainder(A a, B b) { return kern_math_remainder(static_cast<double>(a), static_cast<double>(b)); }

}  // namespace kern::dm
