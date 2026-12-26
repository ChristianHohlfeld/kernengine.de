// The duck on its bus (kern/robot/robot.h): the runtime's tick - one sync read of the IMU board and the
// 15 servos (hardware/imu_to_dxl/总线协议.md: address 56, 15 bytes, ids [20..24, 30..34, 10..14] with the board,
// 200, at the place it answers at: ImuPlace),
// one sync write of the goals - and the arming of the replica's Studio (servo_ops.py apply_gains).
#include <cmath>

#include "kern/robot/robot.h"

namespace kern::robot {

namespace {
constexpr f64 kTau = 6.283185307179586476925;
std::vector<u8> gains_bytes(Gains g) { return {static_cast<u8>(g.limit & 0xFF), static_cast<u8>(g.limit >> 8), g.kp, g.kd}; }
}  // namespace

Robot::Robot(Bus& bus, Calibration calibration) : bus_(bus), cal_(std::move(calibration)), imu_(cal_.imu_mount_quat) {}

std::vector<u8> Robot::scan(bool imu) {
  std::vector<u8> found;
  for (u8 id : kJointIds) if (bus_.ping(id) >= 0) found.push_back(id);
  if (imu && bus_.ping(kImuId) >= 0) found.push_back(kImuId);
  return found;
}

std::vector<u8> state_ids(Span<const u8> servo_ids, ImuPlace place) {
  std::vector<u8> ids;
  ids.reserve(servo_ids.size + 1);
  if (place == ImuPlace::first) ids.push_back(kImuId);
  ids.insert(ids.end(), servo_ids.begin(), servo_ids.end());
  if (place == ImuPlace::last) ids.push_back(kImuId);
  return ids;
}

ImuFound find_imu_place(Bus& bus, Span<const u8> servo_ids, i32 rounds) {
  ImuFound found;
  found.rounds = rounds;
  for (ImuPlace place : {ImuPlace::last, ImuPlace::first}) {
    const std::vector<u8> ids = state_ids(servo_ids, place);
    const std::size_t board = place == ImuPlace::first ? 0 : ids.size() - 1;
    i32 ok = 0;
    for (i32 k = 0; k < rounds; ++k) {
      const std::vector<Reply> r = bus.sync_read(Span<const u8>(ids), kRegPresent, kStateLen);
      ok += r[board].ok();
    }
    (place == ImuPlace::first ? found.first_ok : found.last_ok) = ok;
  }
  found.place = found.first_ok > found.last_ok ? ImuPlace::first : ImuPlace::last;
  return found;
}

bool Robot::read(Sensors& out) {
  // The IMU board at its place among the ids (ImuPlace: boards answer at the end or at the front, not at both).
  const std::vector<u8> ids = state_ids(Span<const u8>(kJointIds), imu_place_);
  const std::size_t board_at = imu_place_ == ImuPlace::first ? 0 : static_cast<std::size_t>(kJoints);
  const std::size_t servos_at = imu_place_ == ImuPlace::first ? 1 : 0;
  // (each servo's own: two that are set differently count their speed in units fifty times apart. One whose unit is not
  // known yet has no speed, and a tick without it is no tick)
  if (!units_known_) {
    const std::vector<Reply> ph = bus_.sync_read(Span<const u8>(kJointIds), kRegPhase, 1);
    units_known_ = true;
    for (i32 i = 0; i < kJoints; ++i) {
      const Reply& one = ph[static_cast<std::size_t>(i)];
      if (one.ok() && !one.params.empty()) speed_unit_[i] = (one.params[0] & 0x04) ? 1.0 : 50.0;
      if (speed_unit_[i] == 0) units_known_ = false;
    }
  }
  const f64 asked_ms = bus_.wire().now_ms();
  std::vector<Reply> r = bus_.sync_read(Span<const u8>(ids), kRegPresent, kStateLen);
  const f64 answered_ms = bus_.wire().now_ms();
  const Reply& board = r[board_at];
  // (checked before it is used - ImuDecoder::decode_reply: an answer that is not valid, not read in time or not new
  // is no IMU)
  out.imu_ok = imu_.decode_reply(board, out.imu, answered_ms, answered_ms - asked_ms);
  bool all = out.imu_ok;
  for (i32 i = 0; i < kJoints; ++i) {
    const Reply& rep = r[servos_at + static_cast<std::size_t>(i)];
    out.joint_ok[i] = rep.ok() && speed_unit_[i] != 0;
    out.faults[i] = 0;
    if (!out.joint_ok[i]) { all = false; continue; }
    const JointCalibration* j = cal_.joint(kJointIds[i]);
    const ServoState s = decode_state(rep.error, Span<const u8>(rep.params));
    out.raw[i] = s;
    out.faults[i] = servo_faults(s) & ~kFaultEncoder;
    // (a servo that says its encoder is at fault says an angle nobody measured)
    if (servo_faults(s) & kFaultEncoder) { out.joint_ok[i] = false; all = false; continue; }
    out.positions[i] = raw_to_rad(*j, s.pos);
    out.velocities[i] = j->direction * s.speed * speed_unit_[i] * (kTau / 4096.0);
    out.currents_ma[i] = std::fabs(s.current_ma);
    out.volts[i] = s.volt;
    out.load[i]=s.load; out.temp[i]=s.temp; out.moving[i]=s.moving; out.error[i]=rep.error;
  }
  return all;
}

void Robot::write(const f64 targets[kJoints]) {
  std::vector<std::pair<u8, std::vector<u8>>> v;
  for (i32 i = 0; i < kJoints; ++i) {
    const JointCalibration* j = cal_.joint(kJointIds[i]);
    f64 rad = targets[i];
    if (j->has_limits) rad = clamp(rad, j->min_rad, j->max_rad);
    const i32 raw = static_cast<i32>(clamp(std::round(rad_to_raw(*j, rad)), 0.0, 4095.0));
    v.push_back({kJointIds[i], {static_cast<u8>(raw & 0xFF), static_cast<u8>(raw >> 8)}});
  }
  bus_.sync_write(kRegGoal, 2, Span<const std::pair<u8, std::vector<u8>>>(v));
}

std::vector<u8> Robot::arm(Span<const u8> ids, Gains g) {
  const std::vector<u8> want = gains_bytes(g);
  std::map<u8, std::vector<u8>> cur;
  auto read_gains = [&](const std::vector<u8>& which) {
    std::vector<Reply> r = bus_.sync_read(Span<const u8>(which), kRegTorqueLimit, 4);
    for (std::size_t k = 0; k < which.size(); ++k) {
      if (r[k].ok()) { cur[which[k]] = r[k].params; continue; }
      Reply one = bus_.read(which[k], kRegTorqueLimit, 4);   // the bus drops a packet now and then
      cur[which[k]] = one.ok() ? one.params : std::vector<u8>{};
    }
  };
  std::vector<u8> all(ids.begin(), ids.end());
  read_gains(all);
  std::vector<u8> todo;
  for (u8 id : all) if (cur[id] != want) todo.push_back(id);
  for (i32 attempt = 0; attempt < 2 && !todo.empty(); ++attempt) {
    std::vector<std::pair<u8, std::vector<u8>>> v;
    for (u8 id : todo) v.push_back({id, want});
    bus_.sync_write(kRegTorqueLimit, 4, Span<const std::pair<u8, std::vector<u8>>>(v));
    read_gains(todo);
    std::vector<u8> still;
    for (u8 id : todo) if (cur[id] != want) still.push_back(id);
    todo = still;
  }
  std::vector<u8> bad, ready;
  for (u8 id : all) {
    if (cur[id] != want) { bad.push_back(id); continue; }
    // the goal onto the present reading first: the torque comes on where the joint is (no jump). Read back, for a write
    // the bus dropped would leave the goal of last time, and the joint would jump there.
    bool there = false;
    for (i32 attempt = 0; attempt < 3 && !there; ++attempt) {
      const Reply p = bus_.read(id, kRegPresent, 2);
      if (!p.ok() || p.params.size() < 2) continue;
      const u16 goal = enc15(sign15(static_cast<u32>(p.params[0] | p.params[1] << 8)));
      bus_.write_u16(id, kRegGoal, goal);
      const Reply g = bus_.read(id, kRegGoal, 2);
      there = g.ok() && g.params.size() == 2 && (g.params[0] | g.params[1] << 8) == goal;
    }
    if (there) ready.push_back(id); else bad.push_back(id);
  }
  if (!bad.empty()) return bad;   // (all or none: not one of them is switched on)
  for (i32 attempt = 0; attempt < 3 && !ready.empty(); ++attempt) {
    for (u8 id : ready) bus_.write_u8(id, kRegTorque, 1);
    const std::vector<Reply> on = bus_.sync_read(Span<const u8>(ready), kRegTorque, 1);
    std::vector<u8> still;
    for (std::size_t k = 0; k < ready.size(); ++k) if (!on[k].ok() || on[k].params.empty() || on[k].params[0] != 1) still.push_back(ready[k]);
    ready = still;
  }
  bad = ready;
  return bad;
}

void Robot::torque_off(Span<const u8> ids) {
  std::vector<std::pair<u8, std::vector<u8>>> v;
  for (u8 id : ids) v.push_back({id, {0}});
  bus_.sync_write(kRegTorque, 1, Span<const std::pair<u8, std::vector<u8>>>(v));
}

}  // namespace kern::robot
