// The IMU board's block, decoded as Pollen's runtime decodes it (duck-control/src/imu.rs SflpDecoder).
#include <cmath>
#include <cstdio>

#include "kern/robot/robot.h"

namespace kern::robot {

namespace {
constexpr f64 kPi = 3.14159265358979323846;
constexpr f64 kGyroRadPerLsb = 0.0175 * kPi / 180.0;   // +-500 dps at 17.5 mdps/LSB

void mul(const f64 a[4], const f64 b[4], f64 o[4]) {
  o[0] = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
  o[1] = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
  o[2] = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1];
  o[3] = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0];
}
void cross_terms(const f64 q[4], const f64 v[3], f64 t[3], f64 c[3]) {
  const f64 x = q[1], y = q[2], z = q[3];
  t[0] = (y * v[2] - z * v[1]) * 2.0;
  t[1] = (z * v[0] - x * v[2]) * 2.0;
  t[2] = (x * v[1] - y * v[0]) * 2.0;
  c[0] = y * t[2] - z * t[1];
  c[1] = z * t[0] - x * t[2];
  c[2] = x * t[1] - y * t[0];
}
void rotate(const f64 q[4], const f64 v[3], f64 o[3]) {
  f64 t[3], c[3];
  cross_terms(q, v, t, c);
  for (i32 i = 0; i < 3; ++i) o[i] = v[i] + q[0] * t[i] + c[i];
}
void rotate_inverse(const f64 q[4], const f64 v[3], f64 o[3]) {
  f64 t[3], c[3];
  cross_terms(q, v, t, c);
  for (i32 i = 0; i < 3; ++i) o[i] = v[i] - q[0] * t[i] + c[i];
}
void normalise(f64 v[3]) {
  const f64 mag = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (mag > 0.1) { v[0] /= mag; v[1] /= mag; v[2] /= mag; }
  else { v[0] = 0; v[1] = 0; v[2] = -1; }
}
f64 med3(f64 a, f64 b, f64 c) { return std::fmax(std::fmin(std::fmax(a, b), c), std::fmin(a, b)); }
}  // namespace

f64 half_to_f64(u16 bits) {
  const f64 sign = (bits & 0x8000) ? -1.0 : 1.0;
  const i32 exp = (bits >> 10) & 0x1F;
  const f64 frac = bits & 0x3FF;
  if (exp == 0) return sign * frac * std::ldexp(1.0, -24);
  if (exp == 0x1F) return frac == 0 ? sign * INFINITY : NAN;
  return sign * (1.0 + frac / 1024.0) * std::ldexp(1.0, exp - 15);
}

u16 f64_to_half(f64 v) {
  // round to nearest even binary16 (normal range and below; what a quaternion component needs)
  u16 sign = std::signbit(v) ? 0x8000 : 0;
  f64 a = std::fabs(v);
  if (a == 0) return sign;
  if (a >= 65520.0) return sign | 0x7C00;
  i32 e = 0;
  std::frexp(a, &e);   // a = m * 2^e, m in [0.5, 1)
  i32 exp = e - 1 + 15;
  if (exp <= 0) {      // subnormal: units of 2^-24
    const f64 m = std::nearbyint(a * std::ldexp(1.0, 24));
    return sign | static_cast<u16>(m);
  }
  f64 m = std::nearbyint((a / std::ldexp(1.0, e - 1) - 1.0) * 1024.0);
  if (m >= 1024) { m = 0; ++exp; }
  if (exp >= 31) return sign | 0x7C00;
  return sign | static_cast<u16>(exp << 10) | static_cast<u16>(m);
}

ImuDecoder::ImuDecoder(const f64 mount[4]) {
  for (i32 i = 0; i < 4; ++i) mount_[i] = mount[i];
}

ImuData ImuDecoder::decode(const u8 raw[kImuBlockLen]) { return decode_checked(raw, true); }

bool ImuDecoder::decode_reply(const Reply& reply, ImuData& out, f64 now_ms, f64 took_ms) {
  auto refuse = [&](std::string why) { refused_ = std::move(why); return false; };
  auto ms = [](f64 v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return std::string(b); };
  if (!reply.ok()) return refuse("no answer");
  if (reply.id != kImuId) return refuse("an answer of id " + std::to_string(reply.id) + ", not the board's");
  if (reply.params.size() != 15) return refuse(std::to_string(reply.params.size()) + " bytes, not the block's 15");
  if (reply.error) return refuse("the board reports an error with its answer (" + std::to_string(reply.error) + ")");
  const u8* raw = reply.params.data();
  if (raw[14]) return refuse("the block's reserved byte is " + std::to_string(raw[14]) + ", not 0: not this block");
  const u8 status = raw[13];
  if (status & 0xF0) return refuse("status bits this block does not have (" + std::to_string(status) + "): not this block");
  if (status & 0x02) return refuse("the board says its sample is old (status bit 1: no new one for over 30 ms, or its sensor lost)");
  if (status & 0x04) return refuse("the board reports an error (status bit 2: its self-test)");
  if (status & 0x01) return refuse("no orientation yet (status bit 0: the fusion is not ready)");
  const u16 packed[3] = {static_cast<u16>(raw[6] | raw[7] << 8), static_cast<u16>(raw[8] | raw[9] << 8), static_cast<u16>(raw[10] | raw[11] << 8)};
  if (!(packed[0] | packed[1] | packed[2])) return refuse("no orientation yet (the quaternion is all zero)");
  const f64 x = half_to_f64(packed[0]), y = half_to_f64(packed[1]), z = half_to_f64(packed[2]);
  const f64 norm_sq = x * x + y * y + z * z;
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(norm_sq)) return refuse("the quaternion is not a number");
  if (norm_sq > 1.02) return refuse("the quaternion is longer than a unit's (x y z squared: " + std::to_string(norm_sq) + ")");
  // In time: the board answers for a sample at most 30 ms old (its bit 1); a read that took longer than
  // kReadBudgetMs brings data that may be older than 50 ms by now.
  if (took_ms > kReadBudgetMs) return refuse("its read took " + ms(took_ms) + " ms (over " + ms(kReadBudgetMs) + "): the data may be older than 50 ms by now");
  // New by this side's clock: the counter goes on with each new sample. While it moves, or stood for no longer
  // than a sample may be old, the data is new; a count that stands longer is a sensor that has stopped.
  const u8 count = raw[12];
  const bool moved = !has_counter_ || count != last_counter_;
  if (moved) {
    has_counter_ = true;
    last_counter_ = count;
    counted_at_ms_ = now_ms;
  } else if (now_ms - counted_at_ms_ > kFreshMs) {
    return refuse("the same sample for " + ms(now_ms - counted_at_ms_) + " ms (counter " + std::to_string(count) + "): the sensor has stopped");
  }
  refused_.clear();
  out = decode_checked(raw, moved);
  return true;
}

ImuData ImuDecoder::decode_checked(const u8 raw[kImuBlockLen], bool counts) {
  auto s16 = [&](i32 at) { return static_cast<i16>(static_cast<u16>(raw[at] | raw[at + 1] << 8)); };
  const f64 gyro_sensor[3] = {s16(0) * kGyroRadPerLsb, s16(2) * kGyroRadPerLsb, s16(4) * kGyroRadPerLsb};
  f64 gyro[3];
  rotate(mount_, gyro_sensor, gyro);
  const u16 packed[3] = {static_cast<u16>(raw[6] | raw[7] << 8), static_cast<u16>(raw[8] | raw[9] << 8), static_cast<u16>(raw[10] | raw[11] << 8)};
  if (packed[0] || packed[1] || packed[2]) {   // all zero: the chip has not written its table yet - keep the last
    const f64 x = half_to_f64(packed[0]), y = half_to_f64(packed[1]), z = half_to_f64(packed[2]);
    const f64 norm_sq = x * x + y * y + z * z;
    if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && norm_sq <= 1.02) {
      const f64 w = std::sqrt(std::fmax(1.0 - norm_sq, 0.0));
      const f64 qs[4] = {w, x, y, z};
      const f64 inv[4] = {mount_[0], -mount_[1], -mount_[2], -mount_[3]};
      f64 q[4];
      mul(qs, inv, q);
      const f64 norm = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
      if (norm > 0.5) {
        for (i32 i = 0; i < 4; ++i) last_quat_[i] = q[i] / norm;
        if (counts && quat_samples_ < 0xFFFFFFFFu) ++quat_samples_;   // (ready() counts samples, not reads of the same one)
      }
    }
  }
  const f64 down[3] = {0, 0, -1};
  f64 gravity[3];
  rotate_inverse(last_quat_, down, gravity);
  normalise(gravity);
  ImuData out;
  for (i32 i = 0; i < 3; ++i) {
    out.gyro[i] = med3(gyro_hist_[0][i], gyro_hist_[1][i], gyro[i]);
    out.gravity[i] = med3(grav_hist_[0][i], grav_hist_[1][i], gravity[i]);
  }
  for (i32 i = 0; i < 4; ++i) out.quat[i] = last_quat_[i];
  for (i32 i = 0; i < 3; ++i) {
    gyro_hist_[0][i] = gyro_hist_[1][i];
    gyro_hist_[1][i] = gyro[i];
    grav_hist_[0][i] = grav_hist_[1][i];
    grav_hist_[1][i] = gravity[i];
  }
  return out;
}

}  // namespace kern::robot
