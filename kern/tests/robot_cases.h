// The real Micro Duck's bus, IMU board and calibration (kern/robot/robot.h, docs/roboter.md), proven
// against the originals: the replica Studio's bus master and simulator (robot_vectors.inc, recorded by
// kern/tools/robot_vectors.py) and Pollen's IMU decoder (its unit tests, duck-control/src/imu.rs).
#include "kern/robot/robot.h"
#include "robot_vectors.inc"

namespace robot_cases {
using namespace kern::robot;

/// The virtual bus, every byte that crosses it written down as the reference's recorder writes it.
struct Recording : Transport {
  VirtualBus& bus;
  std::vector<std::pair<char, std::vector<unsigned char>>> log;
  explicit Recording(VirtualBus& b) : bus(b) {}
  void reset_input() override { bus.reset_input(); }
  void write(kern::Span<const kern::u8> bytes) override {
    log.push_back({'w', std::vector<unsigned char>(bytes.begin(), bytes.end())});
    bus.write(bytes);
  }
  kern::i32 read(kern::u8* out, kern::i32 n, kern::i32 timeout_us) override {
    const kern::i32 k = bus.read(out, n, timeout_us);
    log.push_back({'r', std::vector<unsigned char>(out, out + k)});
    return k;
  }
  void sleep_ms(kern::f64 ms) override { bus.sleep_ms(ms); }
  kern::f64 now_ms() override { return bus.now_ms(); }
};

std::string hex(const std::vector<kern::u8>& b) {
  std::string s;
  char t[3];
  for (kern::u8 x : b) { std::snprintf(t, sizeof t, "%02x", x); s += t; }
  return s;
}
std::string num(kern::f64 v) {   // Python's "%g"
  char t[32];
  std::snprintf(t, sizeof t, "%g", v);
  return t;
}

std::string run(Bus& bus, const RobotOp& op) {
  const kern::u8 id = static_cast<kern::u8>(op.id);
  auto status = [](kern::i32 r) { return r < 0 ? std::string("none") : std::to_string(r); };
  const std::string kind = op.kind;
  if (kind == "ping") return status(bus.ping(id));
  if (kind == "read") {
    Reply r = bus.read(id, static_cast<kern::u8>(op.addr), static_cast<kern::u8>(op.n));
    if (r.status == Status::timeout) return "timeout";
    if (r.status == Status::error) return "error";
    return std::to_string(r.error) + ":" + hex(r.params);
  }
  if (kind == "write") return status(bus.write(id, static_cast<kern::u8>(op.addr), kern::Span<const kern::u8>(op.data.data(), op.data.size())));
  if (kind == "write_u16") return status(bus.write_u16(id, static_cast<kern::u8>(op.addr), static_cast<kern::u16>(op.data[0] | op.data[1] << 8)));
  if (kind == "sync_write") {
    std::vector<std::pair<kern::u8, std::vector<kern::u8>>> v;
    for (std::size_t k = 0; k < op.ids.size(); ++k) v.push_back({op.ids[k], std::vector<kern::u8>(op.data.begin() + k * op.n, op.data.begin() + (k + 1) * op.n)});
    bus.sync_write(static_cast<kern::u8>(op.addr), static_cast<kern::u8>(op.n), kern::Span<const std::pair<kern::u8, std::vector<kern::u8>>>(v));
    return "-";
  }
  if (kind == "sync_read") {
    std::vector<Reply> r = bus.sync_read(kern::Span<const kern::u8>(op.ids.data(), op.ids.size()), static_cast<kern::u8>(op.addr), static_cast<kern::u8>(op.n));
    std::string s;
    for (std::size_t k = 0; k < op.ids.size(); ++k) {
      if (k) s += " ";
      s += std::to_string(op.ids[k]) + "=" + (r[k].ok() ? std::to_string(r[k].error) + ":" + hex(r[k].params) : std::string("none"));
    }
    return s;
  }
  if (kind == "states") {
    std::vector<ServoState> st;
    std::vector<std::pair<kern::u8, bool>> got = bus.states(kern::Span<const kern::u8>(op.ids.data(), op.ids.size()), st);
    std::string s;
    for (std::size_t k = 0; k < op.ids.size(); ++k) {
      if (k) s += " ";
      s += std::to_string(op.ids[k]) + "=";
      if (!got[k].second) { s += "none"; continue; }
      const ServoState& x = st[k];
      s += std::to_string(x.pos) + "," + std::to_string(x.speed) + "," + std::to_string(x.load) + "," + std::to_string(x.goal) + "," +
           num(x.current_ma) + "," + num(x.volt) + "," + std::to_string(x.temp) + "," + std::to_string(x.status);
    }
    return s;
  }
  if (kind == "calibrate") return status(bus.calibrate_to(id));
  if (kind == "calibrate_to") return status(bus.calibrate_to(id, op.data[0] | op.data[1] << 8));
  if (kind == "reboot") { bus.reboot(id); return "-"; }
  if (kind == "set_id") return bus.set_id(id, op.data[0]) ? "true" : "false";
  return "?";
}
}  // namespace robot_cases

TEST(robot_bus_is_byte_identical_to_the_replica) {
  using namespace robot_cases;
  const kern::u8 ids[] = {20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14};
  VirtualBus vb{kern::Span<const kern::u8>(ids)};
  for (kern::u8 id : ids) vb.servo(id)->angle_limits = false;   // (as the replica's simulator, whose answers these are)
  Recording rec(vb);
  Bus bus(rec);
  for (const RobotOp& op : kRobotOps) {
    const std::size_t start = rec.log.size();
    const std::string got = run(bus, op);
    const bool same_result = got == op.result;
    if (!same_result) std::printf("  %s %d: result '%s', the replica '%s'\n", op.kind, op.id, got.c_str(), op.result);
    CHECK(same_result);
    std::vector<std::pair<char, std::vector<unsigned char>>> wire(rec.log.begin() + static_cast<std::ptrdiff_t>(start), rec.log.end());
    if (wire != op.wire) std::printf("  %s %d: %zu wire records, the replica %zu\n", op.kind, op.id, wire.size(), op.wire.size());
    CHECK(wire == op.wire);
  }
}

TEST(robot_calibration_reads_and_writes_as_the_replica) {
  using namespace kern::robot;
  Calibration c;
  std::string err;
  CHECK(parse_calibration(kFactoryCalibration, c, &err));
  CHECK(c.joints.size() == 15);
  CHECK(c.joints[5].name == "neck_pitch" && c.joints[5].id == 30 && c.joints[5].zero_raw == 2048 && c.joints[5].direction == -1 && !c.joints[5].calibrated);
  CHECK(!c.motion_enabled && !c.imu_mount_verified);
  CHECK_NEAR(c.imu_mount_quat[0], 0.7071067811865476, 1e-16);
  // what Studio writes, Kern reads and writes again character for character
  Calibration s;
  CHECK(parse_calibration(kStudioCalibration, s, &err));
  CHECK(format_calibration(s) == kStudioCalibration);
  CHECK(s.motion_enabled && s.joints[14].has_limits && s.joints[14].zero_raw == 2316);
  // and the factory file, rendered, is the Studio's rendering of it (a quat like 1e-05 in Python's form)
  Calibration f = Calibration::factory();
  CHECK(f.joints.size() == 15 && f.joints[10].name == "right_hip_yaw" && f.joints[10].id == 10);
  // a file of 14 joints, a wrong order, a direction of 2: refused
  std::string bad = kStudioCalibration;
  bad.replace(bad.find("direction = -1"), 14, "direction = 2");
  CHECK(!parse_calibration(bad, s, &err));
  CHECK(err == "joint 1 (left_hip_yaw): direction: 1 or -1");
  // The same calibration in the other form this TOML has - quoted keys, the joints as one line of inline tables, as
  // the FT6 runtime's packaging writes it (hd1910-calibration.robot.toml): the same calibration, to the last digit.
  // (Read line by line it had no joints: the daemon took the factory values for a calibrated duck.)
  auto inline_form = [](const Calibration& c) {
    auto num = [](f64 v) { char b[40]; std::snprintf(b, sizeof b, "%.17g", v); return std::string(b); };
    auto yes = [](bool v) { return std::string(v ? "true" : "false"); };
    std::string t = "\"motion_enabled\" = " + yes(c.motion_enabled) + "\n\"imu_mount_verified\" = " + yes(c.imu_mount_verified) + "\n\"imu_mount_quat\" = [" +
                    num(c.imu_mount_quat[0]) + ", " + num(c.imu_mount_quat[1]) + ", " + num(c.imu_mount_quat[2]) + ", " + num(c.imu_mount_quat[3]) + "]\n\"current_ma_per_count\" = " +
                    num(c.current_ma_per_count) + "\n\"units_verified\" = " + yes(c.units_verified) + "\n\"joints\" = [";
    for (std::size_t i = 0; i < c.joints.size(); ++i) {
      const JointCalibration& j = c.joints[i];
      t += std::string(i ? ", " : "") + "{ \"name\" = \"" + j.name + "\", \"id\" = " + std::to_string(j.id) + ", \"zero_raw\" = " + std::to_string(j.zero_raw) + ", \"direction\" = " +
           std::to_string(j.direction) + ", \"calibrated\" = " + yes(j.calibrated);
      if (j.has_limits) t += ", \"min_rad\" = " + num(j.min_rad) + ", \"max_rad\" = " + num(j.max_rad);
      t += " }";
    }
    return t + "]\n";
  };
  Calibration studio, other;
  CHECK(parse_calibration(kStudioCalibration, studio, &err));
  const bool inline_read = parse_calibration(inline_form(studio), other, &err);
  if (!inline_read) std::printf("  the inline form: %s\n", err.c_str());
  CHECK(inline_read);
  CHECK(format_calibration(other) == kStudioCalibration);
  // ... and as a file from another machine: \r\n line ends, comments, a table of another runtime with a list over
  // several lines before the joints' blocks - theirs, skipped whole
  std::string foreign;
  for (char ch : std::string(kStudioCalibration)) foreign += ch == '\n' ? std::string("\r\n") : std::string(1, ch);
  const std::size_t first_joint = foreign.find("[[joints]]");
  foreign.insert(first_joint, "# kept by another runtime\r\nimu_bus_protocol = 'ft6'  # a literal string\r\n");
  foreign += "\r\n[imu_mounts.candidate]\r\nquat = [\r\n  0.5, 0.5,  # two a line\r\n  0.5, 0.5,\r\n]\r\nnote = \"\"\"\r\nthree quotes,\r\ntwo lines\"\"\"\r\n";
  const bool foreign_read = parse_calibration(foreign, other, &err);
  if (!foreign_read) std::printf("  the foreign form: %s\n", err.c_str());
  CHECK(foreign_read);
  CHECK(format_calibration(other) == kStudioCalibration);
  // what is not this file says so, with the line or the joint: a list that does not end, a key twice, a flag that is
  // no flag, a joint too few, a zero outside a turn
  auto refused = [&](std::string text, const char* why) {
    Calibration keep = studio;
    const bool ok = parse_calibration(text, keep, &err);
    if (ok || err != why) std::printf("  expected '%s', got %s'%s'\n", why, ok ? "a calibration and " : "", err.c_str());
    return !ok && err == why && format_calibration(keep) == kStudioCalibration;   // (and what was there is left as it was)
  };
  const std::string good = kStudioCalibration;
  CHECK(refused("imu_mount_quat = [1, 0, 0\n" + good, "line 2: expected , or ] in a list"));
  CHECK(refused(good.substr(0, good.find('\n') + 1) + good, "line 2: 'motion_enabled' is set twice"));
  CHECK(refused("motion_enabled = \"true\"\n" + good.substr(good.find('\n') + 1), "motion_enabled: true or false"));
  CHECK(refused(good.substr(0, good.rfind("[[joints]]")), "the file has 14 joints, 15 expected"));
  std::string far = good;
  far.replace(far.find("zero_raw = "), 15, "zero_raw = 4202");
  CHECK(refused(far, "joint 1 (left_hip_yaw): zero_raw: 0-4095"));
  CHECK(refused("motion_enabled = true junk\n", "line 1: unexpected 'j' after the value"));
  for (const RawRad& v : kRawRad) {
    JointCalibration j;
    j.zero_raw = v.zero;
    j.direction = v.dir;
    CHECK(rad_to_raw(j, v.rad) == v.raw);
    CHECK_NEAR(raw_to_rad(j, v.raw), v.rad, 1e-12);
  }
}

TEST(robot_official_poses_stand_where_the_controller_reads_them) {
  using namespace kern::robot;
  // a duck whose joints have their zero elsewhere than at 2048 (the zeros of a real calibration file):
  // the pose the panel sends reads back, through the same calibration, as the pose's own angles
  static const kern::i32 kZero[kJoints] = {2083, 2029, 2108, 2073, 2071, 2186, 2273, 2068, 1982, 2062, 2048, 2048, 2048, 2048, 2048};
  Calibration cal = Calibration::factory();
  for (JointCalibration& j : cal.joints)
    for (kern::i32 i = 0; i < kJoints; ++i)
      if (j.id == kJointIds[i]) j.zero_raw = kZero[i];
  kern::u8 ids[kJoints];
  for (kern::i32 i = 0; i < kJoints; ++i) ids[i] = kJointIds[i];
  VirtualBus vb{kern::Span<const kern::u8>(ids)};
  Bus bus(vb);
  ServoOps ops(bus);
  const kern::f64 tick = 2 * 3.14159265358979323846 / 4096.0;
  for (const char* key : {"zero", "stand"}) {
    kern::f64 rad[kJoints];
    bool has[kJoints];
    CHECK(official_pose(key, rad, has, true));
    Goals moved = ops.official_goals(key, cal), plain = ops.official_goals(key, Calibration::factory());
    CHECK(moved.size() == plain.size());
    if (moved.size() != plain.size()) continue;
    std::size_t at = 0;
    for (kern::i32 i = 0; i < kJoints; ++i) {
      if (!has[i]) continue;
      CHECK(moved[at].first == kJointIds[i]);
      CHECK(std::fabs(raw_to_rad(*cal.joint(kJointIds[i]), moved[at].second) - rad[i]) <= tick / 2 + 1e-12);
      // and a joint calibrated at 2048 gets what it always got
      CHECK(moved[at].second - plain[at].second == kZero[i] - 2048);
      ++at;
    }
  }
}

TEST(robot_imu_decodes_as_pollens_runtime) {
  using namespace kern::robot;
  // duck-control/src/imu.rs tests, one for one
  CHECK(half_to_f64(0x0000) == 0.0 && half_to_f64(0x3C00) == 1.0 && half_to_f64(0xBC00) == -1.0 && half_to_f64(0x3800) == 0.5);
  CHECK(std::fabs(half_to_f64(0x3555) - 0.333) < 1e-3);
  for (kern::u32 b = 0; b < 0x7C00; b += 7) CHECK(f64_to_half(half_to_f64(static_cast<kern::u16>(b))) == b);
  {
    ImuDecoder d;
    CHECK(!d.ready());
    kern::u8 zero[kImuBlockLen] = {};
    ImuData z = d.decode(zero);
    CHECK(z.quat[0] == 1 && z.quat[1] == 0 && z.quat[2] == 0 && z.quat[3] == 0);
    CHECK(!d.ready());
    kern::u8 block[kImuBlockLen] = {};
    block[6] = 0x00; block[7] = 0x30;   // x = 0.125
    ImuData live = d.decode(block);
    CHECK(!(live.quat[0] == 1 && live.quat[1] == 0));
    ImuData held = d.decode(zero);
    CHECK(held.quat[0] == live.quat[0] && held.quat[1] == live.quat[1] && held.quat[2] == live.quat[2] && held.quat[3] == live.quat[3]);
  }
  {
    ImuDecoder d;
    kern::u8 block[kImuBlockLen] = {};
    block[7] = 0x30;
    for (int i = 0; i < 24; ++i) d.decode(block);
    CHECK(!d.ready());
    d.decode(block);
    CHECK(d.ready());
  }
  {
    ImuDecoder d;
    kern::u8 block[kImuBlockLen] = {};
    for (kern::u16 packed : {0x0000, 0x3000, 0x3800, 0xB000}) {
      block[6] = static_cast<kern::u8>(packed & 0xFF);
      block[7] = static_cast<kern::u8>(packed >> 8);
      d.decode(block);
      d.decode(block);
      ImuData g = d.decode(block);
      CHECK(std::fabs(std::sqrt(g.gravity[0] * g.gravity[0] + g.gravity[1] * g.gravity[1] + g.gravity[2] * g.gravity[2]) - 1) < 1e-9);
    }
  }
  {
    ImuDecoder d;
    kern::u8 block[kImuBlockLen] = {};
    d.decode(block);
    block[7] = 0x38;
    ImuData g = d.decode(block);
    const kern::f64 mag = std::sqrt(g.gravity[0] * g.gravity[0] + g.gravity[1] * g.gravity[1] + g.gravity[2] * g.gravity[2]);
    CHECK(mag > 0.5 && mag <= 1.0 + 1e-9);
  }
  {
    ImuDecoder d;
    kern::u8 block[kImuBlockLen] = {};
    const kern::i16 g = -1000;
    block[0] = static_cast<kern::u8>(static_cast<kern::u16>(g) & 0xFF);
    block[1] = static_cast<kern::u8>(static_cast<kern::u16>(g) >> 8);
    d.decode(block);
    d.decode(block);
    ImuData out = d.decode(block);
    const kern::f64 expected = 1000.0 * 0.0175 * 3.14159265358979323846 / 180.0;
    CHECK(std::fabs(std::fabs(out.gyro[0]) + std::fabs(out.gyro[1]) + std::fabs(out.gyro[2]) - expected) < 1e-9);
  }
}

TEST(robot_reads_and_drives_the_virtual_duck) {
  using namespace kern::robot;
  kern::u8 ids[kJoints];
  for (int i = 0; i < kJoints; ++i) ids[i] = kJointIds[i];
  VirtualBus vb{kern::Span<const kern::u8>(ids), true};
  // the board says: upright (sensor x up under Pollen's mount), turning at 1.75 dps about its x
  const kern::f64 gyro[3] = {1.75 * 3.14159265358979323846 / 180, 0, 0};
  const kern::f64 q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};   // the board reads its mount: trunk upright
  vb.imu()->set(gyro, q, 7);
  Bus bus(vb);
  Calibration cal = Calibration::factory();
  cal.joints[3].zero_raw = 2000;   // left knee: its zero 48 steps below the middle
  Robot robot(bus, cal);
  CHECK(robot.scan().size() == 16);
  Sensors s;
  for (int k = 0; k < 3; ++k) CHECK(robot.read(s));
  CHECK(s.imu_ok);
  CHECK_NEAR(s.imu.gravity[2], -1.0, 1e-3);
  CHECK_NEAR(s.positions[0], 0.0, 1e-12);
  CHECK_NEAR(s.positions[3], -48 * 6.283185307179586 / 4096, 1e-12);   // direction -1
  // armed with the runtime's gains, then driven: the servos stand where they were told
  std::vector<kern::u8> bad = robot.arm(kern::Span<const kern::u8>(ids), Gains{});
  CHECK(bad.empty());
  for (kern::u8 id : ids) {
    VirtualServo* v = vb.servo(id);
    CHECK(v->r[kRegTorque] == 1 && v->r[kRegPRun] == 5 && v->r[kRegDRun] == 0 && (v->r[48] | v->r[49] << 8) == 1000);
  }
  kern::f64 t[kJoints] = {};
  t[2] = 0.4579;   // left hip pitch
  t[3] = 0.1;
  robot.write(t);
  CHECK(robot.read(s));
  CHECK_NEAR(s.positions[2], 0.4579, 6.2832 / 4096);
  CHECK_NEAR(s.positions[3], 0.1, 6.2832 / 4096);
  CHECK(vb.servo(22)->goal == static_cast<int>(std::round(2048 - 0.4579 * 4096 / 6.283185307179586)));
  // a joint with limits is held inside them
  robot.calibration().joints[2].has_limits = true;
  robot.calibration().joints[2].min_rad = -0.2;
  robot.calibration().joints[2].max_rad = 0.2;
  robot.write(t);
  CHECK(robot.read(s));
  CHECK_NEAR(s.positions[2], 0.2, 6.2832 / 4096);
  robot.torque_off(kern::Span<const kern::u8>(ids));
  CHECK(vb.servo(20)->r[kRegTorque] == 0);
}

// Switched on only where it stands: a goal the bus dropped would be the one of last time, and the joint would jump to it.
// A wire that loses `times` writes of `reg` to servo 23, after the first `skip`.
struct Dropping : kern::robot::Transport {
  kern::robot::VirtualBus& bus;
  kern::u8 reg = 0;
  int times = 0, skip = 0, lost = 0;
  explicit Dropping(kern::robot::VirtualBus& b) : bus(b) {}
  void reset_input() override { bus.reset_input(); }
  void write(kern::Span<const kern::u8> b) override {
    if (b.size > 5 && b[2] == 23 && b[4] == 3 && b[5] == reg && skip-- <= 0 && lost < times) { ++lost; return; }
    bus.write(b);
  }
  kern::i32 read(kern::u8* out, kern::i32 n, kern::i32 us) override { return bus.read(out, n, us); }
  void sleep_ms(kern::f64 ms) override { bus.sleep_ms(ms); }
  kern::f64 now_ms() override { return bus.now_ms(); }
};
// That the offset changed is not that it is right (docs/roboter.md "Schutz"): a servo that sinks with its torque off gets
// that made good, and where this does not arrive it is not calibrated - and trying the direction leaves no offset behind.
TEST(robot_calibrated_is_what_reads_back_right) {
  using namespace kern::robot;
  struct Case { int skip, times; bool ok, probe; };
  // the writes of register 31 to servo 23: the probe's step and its way back, then what is made good after 0x0B
  for (const Case c : {Case{0, 0, true, false}, Case{2, 99, false, false}, Case{1, 2, true, true}, Case{1, 99, false, true}}) {
    VirtualBus vb{kern::Span<const kern::u8>(kJointIds), true};
    vb.latency_ms = 1.5;
    VirtualServo& v = *vb.servo(23);
    v.phys = 2300;
    Dropping wire(vb);
    wire.reg = kRegOffset;
    wire.skip = c.skip;
    wire.times = c.times;
    Bus bus(wire);
    ServoOps ops(bus);
    const kern::u8 ids[] = {23};
    CHECK(ops.torque_on_aligned(kern::Span<const kern::u8>(ids)).bad.empty());
    v.droop = 5;   // (steps a millisecond as soon as it is let go)
    const ServoOps::Calibrated r = ops.calibrate(kern::Span<const kern::u8>(ids));
    const bool taken = r.ok.size() == 1;
    std::printf("  %d writes lost: %s%s\n", wire.lost, taken ? "calibrated" : "refused: ", taken ? "" : r.bad.at(23).c_str());
    CHECK(taken == c.ok);
    CHECK(v.r[kRegLock] == 1);
    if (taken) CHECK(std::abs(2300 + v.off - 2048) <= 5);   // where it stood reads as the zero
    else if (c.probe) CHECK(v.calibrations == 0 && r.bad.at(23).find("did not take back its offset") != std::string::npos);
    else CHECK(r.bad.at(23).find("its offset leaves") != std::string::npos);
  }
}
// Switched on or off is what register 40 reads back, not what was sent: a packet for all of them that got lost is said again,
// and a servo that never confirms is named - held by nobody's word, let go by nobody's word (docs/roboter.md "Schutz").
struct DroppingSync : kern::robot::Transport {
  kern::robot::VirtualBus& bus;
  int times = 0, lost = 0;   // writes to register 40 of several servos at once (sync write), lost for all of them
  explicit DroppingSync(kern::robot::VirtualBus& b) : bus(b) {}
  void reset_input() override { bus.reset_input(); }
  void write(kern::Span<const kern::u8> b) override {
    if (b.size > 5 && b[4] == 0x83 && b[5] == kern::robot::kRegTorque && lost < times) { ++lost; return; }
    bus.write(b);
  }
  kern::i32 read(kern::u8* out, kern::i32 n, kern::i32 us) override { return bus.read(out, n, us); }
  void sleep_ms(kern::f64 ms) override { bus.sleep_ms(ms); }
  kern::f64 now_ms() override { return bus.now_ms(); }
};
TEST(robot_on_and_off_are_what_reads_back) {
  using namespace kern::robot;
  const kern::u8 ids[] = {20, 21, 22};
  for (const int times : {0, 1, 2, 99}) {
    VirtualBus vb{kern::Span<const kern::u8>(kJointIds), true};
    DroppingSync wire(vb);
    Bus bus(wire);
    ServoOps ops(bus);
    wire.times = times;
    vb.servo(21)->droop = 0.2;   // (it sinks while it is still limp)
    const TorqueResult t = ops.hold(kern::Span<const kern::u8>(ids));
    const bool came = times < 3;
    CHECK(t.on.size() == (came ? 3u : 0u) && t.bad.size() == (came ? 0u : 3u));
    for (kern::u8 id : ids) CHECK((vb.servo(id)->r[kRegTorque] == 1) == came);
    if (!came) { CHECK(t.bad.at(21).find("does not say that its torque is on") != std::string::npos); continue; }
    const kern::i32 stands = vb.servo(21)->pos(), goal = vb.servo(21)->r[kRegGoal] | vb.servo(21)->r[kRegGoal + 1] << 8;
    CHECK(std::abs(stands - goal) <= 3);   // (told where it is now, not where it was at the first try)
    // off: the joint a person turns next
    wire.lost = 0;
    CHECK(ops.free(kern::Span<const kern::u8>(ids + 1, 1)).empty() && vb.servo(21)->r[kRegTorque] == 0 && !ops.armed.count(21));
    CHECK(vb.servo(20)->r[kRegTorque] == 1 && vb.servo(22)->r[kRegTorque] == 1);
    wire.lost = 0;
    wire.times = 99;
    const std::vector<kern::u8> open = ops.free(kern::Span<const kern::u8>(ids, 1));
    CHECK(open.size() == 1 && open[0] == 20 && ops.armed.count(20) == 1);
  }
}
// A joint stays where it is when it is made to hold (on Chris' duck, 26.12.2026, the left leg pushed forward at every "Make it
// fast", and the head turned a whole turn). The HD-1910 reports whole turns and takes goals of one turn only.
TEST(robot_a_joint_that_takes_hold_does_not_move) {
  using namespace kern::robot;
  const kern::u8 ids[] = {20, 21, 32};
  VirtualBus vb{kern::Span<const kern::u8>(kJointIds), true};
  Bus bus(vb);
  ServoOps ops(bus);
  const auto turn = [&](kern::u8 id) { const kern::f64 p = vb.servo(id)->phys; return p - 4096 * std::floor(p / 4096); };
  const auto put = [&](kern::f64 leg, kern::f64 roll, kern::f64 head) { vb.servo(20)->phys = leg; vb.servo(21)->phys = roll; vb.servo(32)->phys = head; };
  // what was sent before: the present reading as the goal. A turn too far, and the servo runs back a turn
  put(2048, -300, 2048 + 4096);
  CHECK(ops.torque_on_aligned(kern::Span<const kern::u8>(ids)).bad.empty());
  bus.read(32, kRegPresent, 2);
  bus.read(21, kRegPresent, 2);
  CHECK(std::abs(vb.servo(32)->phys - 4095) < 2 && std::abs(vb.servo(21)->phys) < 2);   // (2049 steps: half a turn; 300 steps: 26 degrees)
  ops.torque_off(kern::Span<const kern::u8>(ids));
  // the turns forgotten first: it holds where it is
  put(2048, -300, 2048 + 4096);
  TorqueResult t = ops.hold(kern::Span<const kern::u8>(ids));
  CHECK(t.bad.empty() && t.on.size() == 3);
  CHECK(std::abs(turn(20) - 2048) < 2 && std::abs(turn(21) - 3796) < 2 && std::abs(turn(32) - 2048) < 2);
  CHECK(ops.free(kern::Span<const kern::u8>(ids)).empty());
  // outside also within one turn (its middle is far off): not switched on, and said where it stands
  vb.servo(21)->off = 300;
  put(2048, 4000, 2048);
  t = ops.hold(kern::Span<const kern::u8>(ids));
  CHECK(t.on.size() == 2 && t.bad.size() == 1 && t.bad.at(21).find("it stands at 4300, outside the turn it can hold (0 to 4095)") == 0);
  CHECK(vb.servo(21)->r[kRegTorque] == 0 && std::abs(vb.servo(21)->phys - 4000) < 1);
  CHECK(ops.free(kern::Span<const kern::u8>(ids)).empty());
  // and whatever else makes one run off: let go at once, with those that were switched on with it
  vb.servo(21)->off = 0;
  put(2048, 2048, 2048);
  vb.servo(32)->runs = true;
  vb.latency_ms = 1;
  t = ops.hold(kern::Span<const kern::u8>(ids));
  CHECK(t.on.empty() && t.bad.size() == 1 && t.bad.at(32).find("it moved by itself by ") == 0);
  for (kern::u8 id : ids) CHECK(vb.servo(id)->r[kRegTorque] == 0);
  CHECK(std::abs(vb.servo(32)->phys - 2048) < 400);
}
// A servo that says its encoder is at fault has no angle; its other faults are passed on, the voltage's is not one.
TEST(robot_reads_what_a_servo_says_of_itself) {
  using namespace kern::robot;
  VirtualBus vb{kern::Span<const kern::u8>(kJointIds), true};
  Bus bus(vb);
  Robot robot(bus, Calibration::factory());
  Sensors s;
  robot.read(s);
  auto at12 = [&](kern::u8 bits) {
    vb.servo(12)->r[kRegStatus] = bits;
    robot.read(s);
    for (kern::i32 i = 0; i < kJoints; ++i) if (kJointIds[i] == 12) return i;
    return 0;
  };
  kern::i32 i = at12(0);
  CHECK(s.joint_ok[i] && s.faults[i] == 0);
  i = at12(1);
  CHECK(s.joint_ok[i] && s.faults[i] == 0);
  i = at12(kFaultLoad | kFaultHot | 1);
  CHECK(s.joint_ok[i] && fault_names(s.faults[i]) == "too hot, overloaded");
  i = at12(kFaultEncoder);
  CHECK(!s.joint_ok[i]);
}
TEST(robot_arms_all_or_none_with_the_goal_read_back) {
  using namespace kern::robot;
  const std::vector<kern::u8> ids(std::begin(kJointIds), std::end(kJointIds));
  for (const kern::u8 reg : {kern::u8(kRegGoal), kern::u8(kRegTorque)})
    for (const int times : {1, 99}) {
      VirtualBus vb{kern::Span<const kern::u8>(kJointIds), true};
      for (kern::u8 id : ids) vb.servo(id)->phys = 2300;
      Dropping wire(vb);
      wire.reg = reg;
      wire.times = times;
      Bus bus(wire);
      Robot robot(bus, Calibration::factory());
      const std::vector<kern::u8> bad = robot.arm(kern::Span<const kern::u8>(ids), Gains{});
      CHECK(wire.lost > 0);
      CHECK(bad == (times == 1 ? std::vector<kern::u8>{} : std::vector<kern::u8>{23}));
      for (kern::u8 id : ids) {
        const VirtualServo& v = *vb.servo(id);
        if (bad.empty()) CHECK(v.r[kRegTorque] == 1 && (v.r[kRegGoal] | v.r[kRegGoal + 1] << 8) == 2300);
        else if (reg == kRegGoal) CHECK(v.r[kRegTorque] == 0);   // (one that has no goal: none is switched on)
      }
    }
  // each servo's speed in its own unit (phase, bit 2): fifty times apart
  VirtualBus vb{kern::Span<const kern::u8>(kJointIds), true};
  const kern::f64 gyro[3] = {0, 0, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
  vb.imu()->set(gyro, q, 7);
  vb.servo(20)->r[kRegPhase] = static_cast<kern::u8>(vb.servo(20)->r[kRegPhase] | 0x04);
  vb.servo(21)->r[kRegPhase] = static_cast<kern::u8>(vb.servo(21)->r[kRegPhase] & ~0x04);
  Bus bus(vb);
  Robot robot(bus, Calibration::factory());
  Sensors s;
  vb.silent = {22};   // (its unit cannot be read: it has no speed, and the tick is none)
  CHECK(!robot.read(s) && s.joint_ok[0] && s.joint_ok[1] && !s.joint_ok[2]);
  vb.silent.clear();
  for (int k = 0; k < 3; ++k) CHECK(robot.read(s));
  for (int i = 0; i < 2; ++i) {   // both turning at speed count 10
    VirtualServo& v = *vb.servo(kJointIds[i]);
    v.r[kRegPresent + 2] = 10;
    v.r[kRegPresent + 3] = 0;
  }
  CHECK(robot.read(s));
  std::printf("  speed count 10: %.4f and %.4f rad/s\n", s.velocities[0], s.velocities[1]);
}

namespace robot_cases {
std::string ids_text(const std::vector<kern::u8>& v) {
  std::string s;
  for (std::size_t k = 0; k < v.size(); ++k) s += (k ? "," : "") + std::to_string(v[k]);
  return s;
}
template <class M> std::string keys_text(const M& m) {
  std::string s;
  for (auto& [k, v] : m) s += (s.empty() ? "" : ",") + std::to_string(k);
  return s;
}
kern::robot::Goals goals_of(const std::vector<int>& a, std::size_t n) {
  kern::robot::Goals g;
  for (std::size_t k = 0; k + 1 < n; k += 2) g.push_back({static_cast<kern::u8>(a[k]), a[k + 1]});
  return g;
}
std::string run_page(kern::robot::ServoOps& ops, kern::robot::VirtualBus& vb, const PageOp& op,
                     kern::robot::ServoOps::Calibrated& last_calibration) {
  using namespace kern::robot;
  const std::string kind = op.kind;
  const std::vector<int>& a = op.args;
  std::vector<kern::u8> ids;
  for (int x : a) ids.push_back(static_cast<kern::u8>(x));
  const kern::Span<const kern::u8> span(ids.data(), ids.size());
  if (kind == "phys") { for (std::size_t k = 0; k + 1 < a.size(); k += 2) vb.servo(static_cast<kern::u8>(a[k]))->phys = a[k + 1]; return "-"; }
  if (kind == "torque_on") {
    TorqueResult r = ops.torque_on_aligned(span);
    return "on=" + ids_text(r.on) + " bad=" + keys_text(r.bad) + " differ=" + keys_text(r.differ);
  }
  if (kind == "torque_off") { ops.torque_off(span); return "-"; }
  if (kind == "goal") { ops.goal(ids[0], a[1]); return "-"; }
  if (kind == "goals_verify") {
    kern::i32 attempts = 0;
    std::vector<kern::u8> missing = ops.goals_verify(goals_of(a, a.size()), &attempts);
    return "missing=" + ids_text(missing) + " attempts=" + std::to_string(attempts);
  }
  if (kind == "profile") {
    Goals g = goals_of(a, a.size() - 2);
    ops.profile(g, a[a.size() - 2] / 1000.0, a.back());
    ops.finish_move(g);
    return "-";
  }
  if (kind == "stream") { ops.stream(goals_of(a, a.size() - 1), a.back() / 1000.0); return "-"; }
  if (kind == "stop") { ops.stop(span); return "-"; }
  if (kind == "official") {
    Goals g = ops.official_goals(op.text, Calibration::factory());
    ops.profile(g, a[0] / 1000.0, a[1]);
    ops.finish_move(g);
    std::string s;
    for (auto& [id, p] : g) s += (s.empty() ? "" : " ") + std::to_string(id) + "=" + std::to_string(p);
    return s;
  }
  if (kind == "calibrate") {
    last_calibration = ops.calibrate(span);
    std::string big;   // in the order they were calibrated
    for (kern::u8 id : last_calibration.ok) if (last_calibration.big_deg.count(id)) big += (big.empty() ? "" : ",") + std::to_string(id);
    return "ok=" + ids_text(last_calibration.ok) + " bad=" + keys_text(last_calibration.bad) + " big=" + big +
           " hold=" + ids_text(last_calibration.hold.on);
  }
  if (kind == "undo") {
    std::vector<kern::u8> ok, bad;
    // the backup's servos in the order they were backed up (the Studio's file keeps the order of the ids)
    for (kern::u8 id : last_calibration.order) {
      std::string why;
      (ops.undo_one(id, last_calibration.backups[id].offset, &why) ? ok : bad).push_back(id);
    }
    return "ok=" + ids_text(ok) + " bad=" + ids_text(bad);
  }
  if (kind == "find") {
    std::string s;
    for (const Found& f : ops.find()) {
      s += (s.empty() ? "" : " ") + std::to_string(f.id) + ":";
      s += f.versions ? std::to_string(f.fw[0]) + "." + std::to_string(f.fw[1]) + ":" + std::to_string(f.model[0]) + "." + std::to_string(f.model[1]) : std::string("-:-");
      s += f.imu ? ":imu" : ":servo";
    }
    return s;
  }
  if (kind == "dump") return hex(ops.dump(ids[0]));
  if (kind == "write_reg") {
    kern::i32 o = 0, n = 0;
    std::string why;
    const bool same = ops.write_reg(ids[0], ids[1], a[2], a[3], a[4] != 0, &o, &n, &why);
    if (!why.empty()) return "refused";
    return std::to_string(o) + "," + std::to_string(n) + "," + (same ? "True" : "False");
  }
  if (kind == "reboot") { ops.reboot(ids[0]); return "-"; }
  if (kind == "set_id") {
    std::string why;
    const bool ok = ops.set_id(ids[0], ids[1], &why);
    return ok ? "ok" : (why == "the new id does not answer a ping" ? "failed" : "refused");
  }
  if (kind == "scan") return ids_text(ops.scan(span));
  return "?";
}
}  // namespace robot_cases

// The IMU board's place in the sync read is found on the bus: the replica's firmware answers when it is last, the FT6
// board (firmware 6.0) only when it is first - each silent at the other place, though both answer a ping. On a real
// duck with the FT6 board the daemon read "last" and had no IMU (24.12.2026).
TEST(robot_finds_where_its_imu_board_answers) {
  using namespace kern::robot;
  kern::u8 ids[kJoints];
  for (int i = 0; i < kJoints; ++i) ids[i] = kJointIds[i];
  const kern::f64 gyro[3] = {0, 0, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
  struct Case { VirtualImu::Answers answers; ImuPlace place; int last_ok, first_ok; };
  for (const Case c : {Case{VirtualImu::Answers::not_first, ImuPlace::last, 10, 0}, Case{VirtualImu::Answers::first, ImuPlace::first, 0, 10},
                       Case{VirtualImu::Answers::anywhere, ImuPlace::last, 10, 10}}) {
    VirtualBus vb{kern::Span<const kern::u8>(ids), true};
    vb.imu()->set(gyro, q, 1);
    vb.imu()->answers = c.answers;
    if (c.answers == VirtualImu::Answers::first) vb.imu()->be_ft6();   // (the board that answers first is the FT6 one, as its source has it)
    Bus bus(vb);
    CHECK(bus.ping(kImuId) >= 0);   // (a ping says nothing about the place)
    const ImuFound found = find_imu_place(bus, kern::Span<const kern::u8>(ids));
    CHECK(found.answers() && found.place == c.place && found.last_ok == c.last_ok && found.first_ok == c.first_ok && found.rounds == 10);
    // the ids as asked: the servos in their order, the board at its place
    const std::vector<kern::u8> asked = state_ids(kern::Span<const kern::u8>(ids), found.place);
    CHECK(asked.size() == kJoints + 1 && asked[found.place == ImuPlace::first ? 0 : kJoints] == kImuId && asked[found.place == ImuPlace::first ? 1 : 0] == kJointIds[0]);
    // read at that place: the board and every joint, each joint's angle its own
    Calibration cal = Calibration::factory();
    cal.joints[3].zero_raw = 2000;
    Robot robot(bus, cal);
    robot.set_imu_place(found.place);
    Sensors s;
    CHECK(robot.read(s) && s.imu_ok);
    CHECK_NEAR(s.positions[0], 0.0, 1e-12);
    CHECK_NEAR(s.positions[3], -48 * 6.283185307179586 / 4096, 1e-12);
    CHECK_NEAR(s.imu.gravity[2], -1.0, 1e-3);
    // at the other place the board is silent - and the joints are still read, each in its own slot
    if (c.answers != VirtualImu::Answers::anywhere) {
      robot.set_imu_place(found.place == ImuPlace::first ? ImuPlace::last : ImuPlace::first);
      Sensors other;
      CHECK(!robot.read(other) && !other.imu_ok);
      bool joints = true;
      for (int i = 0; i < kJoints; ++i) joints = joints && other.joint_ok[i];
      CHECK(joints);
      CHECK_NEAR(other.positions[3], -48 * 6.283185307179586 / 4096, 1e-12);
    }
  }
  // no board at all: nothing answers at either place, and the place stays the usual one
  VirtualBus bare{kern::Span<const kern::u8>(ids)};
  Bus bus(bare);
  const ImuFound none = find_imu_place(bus, kern::Span<const kern::u8>(ids), 3);
  CHECK(!none.answers() && none.place == ImuPlace::last && none.rounds == 3);
}

// What the IMU board answers is checked before anything of it is used (ImuDecoder::decode_reply), with either kind
// of board: its status, its reserved byte, a quaternion that is one, a read in time, a sample that is new. An answer
// that fails is no IMU - Robot::read says so, hands nothing of it on, and takes the next good one again.
TEST(robot_takes_no_imu_data_that_is_not_valid_and_new) {
  using namespace kern::robot;
  kern::u8 ids[kJoints];
  for (int i = 0; i < kJoints; ++i) ids[i] = kJointIds[i];
  const kern::f64 gyro[3] = {0.1, 0, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
  for (const bool ft6 : {false, true}) {
    VirtualBus vb{kern::Span<const kern::u8>(ids), true};
    VirtualImu& board = *vb.imu();
    board.set(gyro, q, 200);
    if (ft6) board.be_ft6();
    else board.answers = VirtualImu::Answers::not_first;
    Bus bus(vb);
    Robot robot(bus, Calibration::factory());
    robot.set_imu_place(find_imu_place(bus, kern::Span<const kern::u8>(ids)).place);
    CHECK(robot.imu_place() == (ft6 ? ImuPlace::first : ImuPlace::last));
    Sensors s;
    CHECK(robot.read(s) && s.imu_ok && robot.imu().refused().empty());
    CHECK_NEAR(s.imu.gravity[2], -1.0, 1e-3);
    // every fault of the block, one at a time: refused with its reason, nothing of it in the sensors; healed: taken
    auto refused = [&](const char* why) {
      Sensors bad;
      bad.imu.gravity[2] = 123;   // (what the caller had stays what it was)
      const bool read = robot.read(bad);
      bool joints = true;
      for (int i = 0; i < kJoints; ++i) joints = joints && bad.joint_ok[i];
      const bool as_said = robot.imu().refused().find(why) != std::string::npos;
      if (!as_said) std::printf("  %s board: expected '%s', the reason is '%s'\n", ft6 ? "FT6" : "replica", why, robot.imu().refused().c_str());
      return !read && !bad.imu_ok && bad.imu.gravity[2] == 123 && joints && as_said;
    };
    auto healed = [&] {
      Sensors good;
      const bool ok = robot.read(good) && good.imu_ok && robot.imu().refused().empty();
      if (!ok) std::printf("  %s board: not taken again: '%s'\n", ft6 ? "FT6" : "replica", robot.imu().refused().c_str());
      return ok;
    };
    for (const auto& [bit, why] : std::initializer_list<std::pair<int, const char*>>{{0x01, "status bit 0"}, {0x02, "its sample is old"}, {0x04, "status bit 2"}, {0x10, "does not have"}, {0x80, "does not have"}}) {
      board.r[69] = static_cast<kern::u8>(bit);
      CHECK(refused(why));
      board.r[69] = 0;
      CHECK(healed());
    }
    board.r[69] = 0x08;   // (five or more samples since the read before: the reader's pace, nothing against the data)
    CHECK(healed());
    board.r[69] = 0;
    board.r[70] = 1;
    CHECK(refused("reserved byte"));
    board.r[70] = 0;
    CHECK(healed());
    // no orientation; a quaternion longer than a unit's; one that is not a number
    const kern::u8 kept[6] = {board.r[62], board.r[63], board.r[64], board.r[65], board.r[66], board.r[67]};
    for (int at = 62; at < 68; ++at) board.r[at] = 0;
    CHECK(refused(ft6 ? "status bit 0" : "all zero"));   // (the FT6 firmware says it itself: not ready)
    for (int at = 62; at < 68; at += 2) { board.r[at] = 0x00; board.r[at + 1] = 0x3C; }   // binary16 1.0 three times: 3 squared
    CHECK(refused("longer than a unit"));
    board.r[62] = 0x00; board.r[63] = 0x7E;   // binary16 NaN
    CHECK(refused("not a number"));
    for (int at = 62; at < 68; ++at) board.r[at] = kept[at - 62];
    CHECK(healed());
    // a read that took too long brings data that may be too old by now (20 ms with the board's own 30: 50)
    vb.latency_ms = 20;
    CHECK(healed());
    vb.latency_ms = 20.5;
    CHECK(refused("its read took 20.5 ms"));
    vb.latency_ms = 0;
    CHECK(healed());
    // a sensor that has stopped. The same sample at reads a few milliseconds apart is still new (samples come
    // 120 a second, reads may come closer); the same one for over 30 ms is not - the FT6 board says so itself, of
    // the replica's this side's clock says it.
    vb.sleep_ms(10);
    CHECK(healed());
    board.counting = false;
    CHECK(healed());
    vb.sleep_ms(5);
    CHECK(healed());
    vb.sleep_ms(15);
    CHECK(healed());            // 20 ms (the FT6 board's newest sample may itself be up to 8.3 ms old by then: under 30)
    vb.sleep_ms(20);
    CHECK(refused(ft6 ? "its sample is old" : "the sensor has stopped"));   // 40 ms
    CHECK(refused(ft6 ? "its sample is old" : "the sensor has stopped"));
    board.counting = true;
    Sensors first_again;
    robot.read(first_again);    // (it runs again from here: this read still finds the old sample)
    vb.sleep_ms(10);
    CHECK(healed());
  }
  // The rule of new by this side's clock, at the decoder: one sample read again and again is new for 30 ms from
  // when its count was first seen, and never longer; ready() counts samples, not reads of the same one.
  VirtualImu block;
  block.set(gyro, q, 254);
  Reply one;
  one.status = Status::ok; one.id = kImuId;
  one.params.assign(block.r.begin() + 56, block.r.begin() + 71);
  ImuDecoder fresh;
  ImuData d;
  CHECK(fresh.decode_reply(one, d, 1000));
  CHECK(fresh.decode_reply(one, d, 1002) && fresh.decode_reply(one, d, 1030));
  CHECK(!fresh.decode_reply(one, d, 1030.5) && fresh.refused() == "the same sample for 30.5 ms (counter 254): the sensor has stopped");
  for (int k = 0; k < 40; ++k) CHECK(!fresh.decode_reply(one, d, 1040 + k));
  CHECK(!fresh.ready());
  for (int k = 0; k < 24; ++k) { ++one.params[12]; CHECK(fresh.decode_reply(one, d, 1100 + 20 * k)); }   // (255, then 0: the count wraps)
  CHECK(fresh.ready() && one.params[12] == 22);   // (25 samples)
  // an answer that is not the block: another id, another length, an error with it, none
  Reply wrong = one;
  wrong.id = 20;
  CHECK(!fresh.decode_reply(wrong, d, 2000) && fresh.refused().find("not the board's") != std::string::npos);
  wrong = one; wrong.params.pop_back();
  CHECK(!fresh.decode_reply(wrong, d, 2000) && fresh.refused().find("not the block's 15") != std::string::npos);
  wrong = one; wrong.error = 0x20;
  CHECK(!fresh.decode_reply(wrong, d, 2000) && fresh.refused().find("reports an error") != std::string::npos);
  CHECK(!fresh.decode_reply(Reply{}, d, 2000) && fresh.refused() == "no answer");
}

// The virtual FT6 board is the firmware on Chris's duck as its source has it (kissqy/microduck-kissqy,
// microduck-hd1910/firmware/firmware/imu-source: ft_imu.c, ft_fast_sync.c, ft_imu.h; the host's side:
// duck-control/src/feetech.rs) - what Kern's checks are tested against is that board, not a likeness of the
// replica's.
TEST(robot_virtual_ft6_board_is_the_firmwares_source) {
  using namespace kern::robot;
  kern::u8 ids[kJoints];
  for (int i = 0; i < kJoints; ++i) ids[i] = kJointIds[i];
  const kern::f64 gyro[3] = {0, 0.2, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
  VirtualBus vb{kern::Span<const kern::u8>(ids), true};
  VirtualImu& board = *vb.imu();
  board.set(gyro, q, 0);
  board.be_ft6();
  Bus bus(vb);
  // its identity (ft_imu_handle: {6, 0, 0, 0, 0xf2, 200, 0}) - what the daemon's search shows as firmware 6.0, model 0.242
  CHECK(bus.ping(kImuId) >= 0);
  const Reply identity = bus.read(kImuId, 0, 7);
  CHECK(identity.ok() && identity.error == 0 && identity.params == (std::vector<kern::u8>{6, 0, 0, 0, 0xf2, 200, 0}));
  // a sync read: answered with id 200 as the first id only
  const std::vector<kern::u8> first = state_ids(kern::Span<const kern::u8>(ids), ImuPlace::first), last = state_ids(kern::Span<const kern::u8>(ids), ImuPlace::last);
  CHECK(bus.sync_read(kern::Span<const kern::u8>(first), 56, 15)[0].ok());
  CHECK(!bus.sync_read(kern::Span<const kern::u8>(last), 56, 15)[kJoints].ok());
  // what it serves: the identity, the block at 56-70, the diagnostic at 124-143; another range: error 8, no data
  const Reply other = bus.read(kImuId, 40, 2);
  CHECK(other.error == 8 && other.params.empty());
  CHECK(bus.read(kImuId, 56, 16).error == 8 && bus.read(kImuId, 6, 2).error == 8);
  auto block_now = [&] { return bus.read(kImuId, 56, 15).params; };
  auto diagnostic = [&] { return bus.read(kImuId, 124, 20).params; };
  auto sequence = [&] { const std::vector<kern::u8> g = diagnostic(); return static_cast<kern::u32>(g[12] | g[13] << 8 | g[14] << 16 | static_cast<kern::u32>(g[15]) << 24); };
  // the block: the 12 bytes of data, the counter (the sequence's low byte), the status, a reserved 0
  std::vector<kern::u8> b = block_now();
  CHECK(b.size() == 15 && std::equal(b.begin(), b.begin() + 12, board.r.begin() + 56) && b[13] == 0 && b[14] == 0);
  const std::vector<kern::u8> g = diagnostic();
  CHECK(g.size() == 20 && std::equal(g.begin(), g.begin() + 12, board.r.begin() + 56) && g[18] == 1 && g[19] == 1 && g[12] == b[12]);
  // a new quaternion 120 times a second: the sequence after a second, the counter its low byte through 255 -> 0
  const kern::u32 before = sequence();
  vb.sleep_ms(1000);
  CHECK(sequence() - before == 120);
  vb.sleep_ms(1500);
  b = block_now();
  CHECK(b[12] == static_cast<kern::u8>(sequence()) && sequence() > 255);
  // the status, worked out as the answer goes out (ft_imu_compact_status): bit 3 when five or more samples came
  // since the read before - not with four
  vb.sleep_ms(4 * 1000.0 / 120 + 1);
  CHECK(block_now()[13] == 0);
  vb.sleep_ms(5 * 1000.0 / 120 + 1);
  CHECK(block_now()[13] == 0x08);
  CHECK(block_now()[13] == 0);
  // its sensor stops: the counter stands, and once its newest sample is older than 30 ms it says so (bit 1)
  board.counting = false;
  const kern::u8 stood = block_now()[12];
  vb.sleep_ms(22);   // (the newest sample may itself be up to 8.3 ms old)
  b = block_now();
  CHECK(b[12] == stood && b[13] == 0);
  vb.sleep_ms(9);
  b = block_now();
  CHECK(b[12] == stood && b[13] == 0x02);
  const std::vector<kern::u8> late = diagnostic();
  CHECK((late[16] | late[17] << 8) > 30);
  // and runs again: the next sample, new
  board.counting = true;
  CHECK(block_now()[13] == 0x02);   // (it runs again from here: the next sample is still to come)
  vb.sleep_ms(10);
  b = block_now();
  CHECK(b[12] != stood && static_cast<kern::u8>(b[12] - stood) <= 2 && b[13] == 0);   // (10 ms: one sample or two)
  // no quaternion yet: not ready (bit 0), in the block and in the diagnostic
  for (int at = 62; at < 68; ++at) board.r[at] = 0;
  CHECK(block_now()[13] == 0x01 && diagnostic()[18] == 0);
  // nothing is written to it (ft_imu_handle: error 0x40)
  const kern::u8 one_byte[1] = {1};
  CHECK(bus.write(kImuId, 40, kern::Span<const kern::u8>(one_byte)) == 0x40);
}

TEST(robot_servo_page_is_byte_identical_to_the_studio) {
  using namespace robot_cases;
  using namespace kern::robot;
  const kern::u8 ids[] = {20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14};
  VirtualBus vb{kern::Span<const kern::u8>(ids)};
  Recording rec(vb);
  Bus bus(rec);
  ServoOps ops(bus);
  ServoOps::Calibrated last;
  for (const PageOp& op : kPageOps) {
    const std::size_t start = rec.log.size();
    const std::string got = run_page(ops, vb, op, last);
    const bool same_result = got == op.result;
    if (!same_result) std::printf("  %s: '%s', the Studio '%s'\n", op.kind, got.c_str(), op.result);
    CHECK(same_result);
    std::vector<std::pair<char, std::vector<unsigned char>>> wire(rec.log.begin() + static_cast<std::ptrdiff_t>(start), rec.log.end());
    std::size_t first = 0;
    while (first < wire.size() && first < op.wire.size() && wire[first] == op.wire[first]) ++first;
    if (wire != op.wire) std::printf("  %s: %zu wire records, the Studio %zu, first difference at %zu\n", op.kind, wire.size(), op.wire.size(), first);
    CHECK(wire == op.wire);
  }
}

TEST(robot_imu_mount_is_the_studios) {
  // studio/imu_calib.py solve() and Kern's on the same readings (tools/robot_vectors.py imu())
  using namespace kern;
  json::Value cases;
  std::string err;
  CHECK(json::parse(kImuCases, cases, &err));
  for (const json::Value& c : cases.items()) {
    std::map<std::string, std::vector<robot::ImuSample>> samples;
    for (const auto& [step, list] : c["samples"].members())
      for (const json::Value& g : list.items()) {
        robot::ImuSample s;
        for (int i = 0; i < 3; ++i) s.g[i] = g[static_cast<std::size_t>(i)].as_number();
        samples[step].push_back(s);
      }
    robot::ImuSolveOptions o;
    const json::Value& op = c["options"];
    o.mode = op["mode"].as_string();
    o.old_verified = op["old_verified"].as_bool();
    o.old_source = op["old_source"].is_string() ? op["old_source"].as_string() : "";
    o.has_old_mount = true;
    for (int i = 0; i < 4; ++i) o.old_mount[i] = op["old_mount"][static_cast<std::size_t>(i)].as_number();
    const json::Value got = robot::solve_imu_mount(samples, o);
    const json::Value& want = c["expected"];
    const std::string name = c["name"].as_string();
    bool same = got["ok"].as_bool() == want["ok"].as_bool() && json::stringify(got["redo"]) == json::stringify(want["redo"]);
    auto near = [&](const json::Value& a, const json::Value& b, f64 tol) {
      if (a.is_number() != b.is_number()) return a.is_null() && b.is_null();
      return !a.is_number() || std::fabs(a.as_number() - b.as_number()) <= tol;
    };
    for (const auto& [step, ws] : want["steps"].members()) {
      const json::Value& gs = got["steps"][step];
      same = same && gs["ok"].as_bool() == ws["ok"].as_bool() && near(gs["n"], ws["n"], 0) && near(gs["n_used"], ws["n_used"], 0) &&
             near(gs["tilt_deg"], ws["tilt_deg"], 0.011) && near(gs["skew_deg"], ws["skew_deg"], 0.011) && near(gs["spread_deg"], ws["spread_deg"], 0.011);
    }
    if (want["ok"].as_bool()) {
      for (std::size_t i = 0; i < 4; ++i)
        same = same && near(got["correction"][i], want["correction"][i], 2e-9) && near(got["mount"][i], want["mount"][i], 2e-9) &&
               near(got["standard"]["quat"][i], want["standard"]["quat"][i], 1e-9);
      for (const auto& [k, v] : want["parts"].members()) same = same && near(got["parts"][k], v, 0.011);
      for (const auto& [k, v] : want["quality"].members()) same = same && (v.is_string() ? got["quality"][k].as_string() == v.as_string() : near(got["quality"][k], v, 0.011));
      same = same && near(got["standard"]["off_deg"], want["standard"]["off_deg"], 0.011) && got["confirm"].size() == want["confirm"].size() &&
             got["notes"].size() == want["notes"].size();
    }
    if (!same) std::printf("  %s:\n    kern   %s\n    studio %s\n", name.c_str(), json::stringify(got).substr(0, 600).c_str(), json::stringify(want).substr(0, 600).c_str());
    CHECK(same);
  }
}

TEST(robot_bam_trajectories_are_bams) {
  // bam/trajectory.py @ 62bd8ce, evaluated by BAM itself (numpy) at these times.
  using namespace kern::robot;
  const kern::f64 ts[] = {0.0, 0.37, 1.0, 1.99, 2.0, 2.5, 3.0, 4.21, 5.5, 6.0, 6.5};
  struct Want { const char* name; kern::f64 angle[11]; bool torque[11]; };
  static const Want want[] = {
      {"lift_and_drop", {0, -0.14139012626838052, -0.78539816339744828, -1.5706789097694682, -1.5707963267948966, -1.5707963267948966, -1.5707963267948966, -1.5707963267948966, -1.5707963267948966, -1.5707963267948966, -1.5707963267948966}, {true, true, true, true, false, false, false, false, false, false, false}},
      {"sin_time_square", {0, 0.1364727794684335, 0.8414709848078965, -0.73012669566925237, -0.7568024953079282, -0.033179216547556817, 0.41211848524175659, -0.90246408297862379, -0.91915369420357729, -0.99177885344311578, -0.98698706311271112}, {true, true, true, true, true, true, true, true, true, true, true}},
      {"up_and_down", {0, 0.065786928205989192, 0.40724349213201017, 1.1565541807176727, 1.1635528346628863, 1.4544410433286079, 1.570796326794897, 1.4587022297907672, 1.2799081181291747, 1.2566370614359172, 1.2566370614359172}, {true, true, true, true, true, true, true, true, true, true, true}},
      {"sin_sin", {0, 0.89211231679998027, 0.88580584430479048, 1.6212035495770416, 1.634179325132465, 0.97187668430345253, 0.1308205398826035, -1.0356079346012188, -1.4578767436532978, -0.17382933241233095, 0.5235962955084823}, {true, true, true, true, true, true, true, true, true, true, true}},
      {"nothing", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {false, false, false, false, false, false, false, false, false, false, false}}};
  CHECK(bam_trajectories().size() == 6);
  for (const Want& w : want)
    for (int k = 0; k < 11; ++k) {
      kern::f64 angle = 9;
      bool torque = !w.torque[k];
      CHECK(bam_trajectory(w.name, ts[k], angle, torque));
      CHECK_NEAR(angle, w.angle[k], 1e-12);
      CHECK(torque == w.torque[k]);
    }
  kern::f64 a = 0;
  bool on = false;
  // BAM's Brutal (bam/trajectory.py at 2ba5ca7; all_record.py names it): pi/2 strictly between 1.5 s and 4 s
  CHECK(bam_trajectory("brutal", 1.5, a, on) && a == 0.0 && on);
  CHECK(bam_trajectory("brutal", 1.501, a, on) && std::fabs(a - 1.5707963267948966) < 1e-15 && on);
  CHECK(bam_trajectory("brutal", 3.999, a, on) && std::fabs(a - 1.5707963267948966) < 1e-15 && on);
  CHECK(bam_trajectory("brutal", 4.0, a, on) && a == 0.0 && on);
  CHECK(!bam_trajectory("steps", 0, a, on));   // (not one of the drives)
}

TEST(robot_bam_drive_writes_bams_log_on_the_virtual_servo) {
  // record.py on the virtual HD-1910: the log BAM reads (bam/logs.py, bam/process.py), the servo in
  // position mode with P as asked and D 0, the torque off after lift_and_drop's two seconds and at the end.
  using namespace kern::robot;
  const kern::u8 ids[] = {7};
  VirtualBus vb{kern::Span<const kern::u8>(ids, 1)};
  vb.latency_ms = 1.5;
  Bus bus(vb);
  BamRecording r;
  r.id = 7;
  r.mass = 0.2;
  r.length = 0.1;
  r.kp = 16;
  std::string why;
  CHECK(bam_record(bus, BamRecording{}, &why).is_null() && why.find("mass") != std::string::npos);
  BamRecording bad = r;
  bad.trajectory = "steps";
  CHECK(bam_record(bus, bad, &why).is_null() && why.find("unknown trajectory") != std::string::npos);
  // (a servo left slowed down - by a tool, an aborted run: the drive measures it as the walking
  // controller runs it, ServoOps::release_speed - no acceleration ramp, the running speed free)
  vb.servo(7)->r[kRegAcc] = 50;
  vb.servo(7)->r[kRegSpeed] = 0xf4;
  vb.servo(7)->r[kRegSpeed + 1] = 0x01;
  const kern::json::Value log = bam_record(bus, r, &why);
  CHECK(!log.is_null());
  {
    const kern::u8 phase = vb.servo(7)->r[kRegPhase];
    const int free_speed = (phase & 0x08) ? 0 : ((phase & 0x04) ? 3000 : 60);
    CHECK(vb.servo(7)->r[kRegAcc] == 0);
    CHECK((vb.servo(7)->r[kRegSpeed] | (vb.servo(7)->r[kRegSpeed + 1] << 8)) == free_speed);
  }
  CHECK(log["mass"].as_number() == 0.2 && log["length"].as_number() == 0.1 && log["kp"].as_number() == 16);
  CHECK(log["motor"].as_string() == "hd1910" && log["trajectory"].as_string() == "lift_and_drop" && log["vin"].as_number() == 7.4);
  const kern::json::Value& e = log["entries"];
  CHECK(e.size() > 300);   // one reading every few milliseconds over 6 s
  CHECK(e[0]["timestamp"].as_number() < 0.02 && e[e.size() - 1]["timestamp"].as_number() < 6.0 && e[e.size() - 1]["timestamp"].as_number() > 5.9);
  int on = 0, off = 0;
  kern::f64 worst = 0;
  for (const kern::json::Value& x : e.items()) {
    for (const char* key : {"position", "speed", "load", "input_volts", "temp", "timestamp", "goal_position", "torque_enable"}) CHECK(x.has(key));
    if (x["torque_enable"].as_bool()) {
      ++on;
      CHECK(x["timestamp"].as_number() < 2.0 + 0.01);
      // with its torque on the virtual servo stands at its goal: the position is the goal, to a step
      worst = kern::max_of(worst, std::fabs(x["position"].as_number() - x["goal_position"].as_number()));
    } else {
      ++off;
    }
  }
  CHECK(on > 100 && off > 100);
  CHECK(worst <= 6.283185307179586 / 4096);
  VirtualServo* v = vb.servo(7);
  CHECK(v->r[kRegPRun] == 16 && v->r[kRegDRun] == 0 && v->r[kRegMode] == 0 && v->r[kRegTorque] == 0);
}
