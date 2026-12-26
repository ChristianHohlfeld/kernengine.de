// The real Micro Duck: Feetech HD-1910 servos and the IMU board (ID 200) on one half-duplex bus,
// read and driven from Kern (docs/roboter.md).
//
// Everything here is the original made over: the bus protocol is byte for byte the one of the
// replica's Studio (fanhao375/microduck-replica software/studio/studio/bus/feetech.py, used on the
// real robot), the virtual bus is its protocol-level HD-1910 simulator (sim_bus.py), the IMU block
// is decoded as Pollen's runtime decodes it (pollen-robotics/microduck duck-control/src/imu.rs),
// and the calibration file is the one the replica's runtime reads
// (/etc/robot/feetech-ft5/hd1910-calibration.toml). The tests prove each against recorded bytes of
// the originals (kern/tests/robot_vectors.inc, tools/robot_vectors.py).
//
// Portable C++ only: the serial port of a Linux board is the daemon's (tools/kern_robotd.cpp).
#pragma once

#include <array>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kern/core/base.h"
#include "kern/core/json.h"

namespace kern::robot {

// ---- protocol ---------------------------------------------------------------------------------
enum : u8 {
  kPing = 0x01, kRead = 0x02, kWrite = 0x03, kRegWrite = 0x04, kAction = 0x05, kRecovery = 0x06,
  kReboot = 0x08, kBackup = 0x09, kResetTurns = 0x0A, kCalibrate = 0x0B, kSyncRead = 0x82, kSyncWrite = 0x83,
};
constexpr u8 kBroadcast = 0xFE;
/// The HD-1910's memory table (Feetech magnetic STS manual v1.1, the replica's REGISTERS).
enum Reg : u8 {
  kRegId = 5, kRegBaud = 6, kRegMinAngle = 9, kRegMaxAngle = 11, kRegPhase = 18, kRegUnload = 19,
  kRegPEeprom = 21, kRegDEeprom = 22, kRegOffset = 31, kRegMode = 33, kRegTorque = 40, kRegAcc = 41,
  kRegGoal = 42, kRegSpeed = 46, kRegTorqueLimit = 48, kRegPRun = 50, kRegDRun = 51, kRegLock = 55,
  kRegPresent = 56, kRegVoltage = 62, kRegTemperature = 63, kRegStatus = 65, kRegCurrent = 69,
};
constexpr i32 kTableEnd = 87;   // the table ends at 86: a read past it answers only what is left
constexpr i32 kStateLen = 15;   // 56..70: position speed load voltage temperature async status moving goal current

/// A 16-bit quantity whose bit 15 is its sign (position, speed, current, offset).
constexpr i32 sign15(u32 v) { return (v & 0x8000) ? -static_cast<i32>(v & 0x7FFF) : static_cast<i32>(v & 0x7FFF); }
/// Bit 10 is the sign (load).
constexpr i32 sign10(u32 v) { return (v & 0x400) ? -static_cast<i32>(v & 0x3FF) : static_cast<i32>(v & 0x3FF); }
/// The reverse of sign15 (the offset register, a goal below zero).
constexpr u16 enc15(i32 v) { return v < 0 ? static_cast<u16>(0x8000 | (-v & 0x7FFF)) : static_cast<u16>(v & 0x7FFF); }

/// An instruction packet: FF FF id length instr params... checksum.
std::vector<u8> packet(u8 id, u8 instr, Span<const u8> params = {});

/// The wire, as a serial port behaves (pyserial's semantics: read waits up to the timeout).
struct Transport {
  virtual ~Transport() = default;
  virtual void reset_input() = 0;
  virtual void write(Span<const u8> bytes) = 0;
  /// Up to `n` bytes, waiting at most `timeout_us` for all of them; returns how many came.
  virtual i32 read(u8* out, i32 n, i32 timeout_us) = 0;
  /// Waits `ms` milliseconds (a real port sleeps; the virtual bus advances its clock).
  virtual void sleep_ms(f64 ms) = 0;
  /// A monotonic clock in milliseconds (the virtual bus: its own clock).
  virtual f64 now_ms() = 0;
};

enum class Status { ok, timeout, error };
struct Reply {
  Status status = Status::timeout;
  u8 id = 0, error = 0;
  std::vector<u8> params;
  std::string why;   // what went wrong, as the original says it
  bool ok() const { return status == Status::ok; }
};
/// One servo's decoded state block (56..70).
struct ServoState {
  i32 pos = 0, speed = 0, load = 0, goal = 0;
  f64 volt = 0, current_ma = 0;
  u8 err = 0, temp = 0, status = 0, moving = 0;
};
ServoState decode_state(u8 err, Span<const u8> p15);
/// The faults a servo reports with every answer and in its register 65 (Feetech's ST memory table): 1 voltage, 2 magnetic
/// encoder, 4 temperature, 8 current, 32 load. The voltage's is left out: it is set by the servo's own limits, the
/// battery is judged by what is measured (robotd_system::kBatteryFloorV).
inline constexpr u8 kFaultEncoder = 2, kFaultHot = 4, kFaultCurrent = 8, kFaultLoad = 32;
inline constexpr u8 kFaults = kFaultEncoder | kFaultHot | kFaultCurrent | kFaultLoad;
inline u8 servo_faults(const ServoState& s) { return static_cast<u8>((s.err | s.status) & kFaults); }
std::string fault_names(u8 faults);
struct BusStats { u64 tx = 0, rx_ok = 0, timeout = 0, bad_checksum = 0, bad_id = 0; };
struct IdStats { u64 asked = 0, ok = 0, missed = 0, alarm = 0, streak = 0, max_streak = 0; };

/// The bus master (feetech.py FeetechBus): one request, its answer. Not thread-safe: one owner.
class Bus {
 public:
  explicit Bus(Transport& wire, i32 timeout_us = 20000) : wire_(wire), timeout_us_(timeout_us) {}
  /// The status byte, or -1 when nobody answered.
  i32 ping(u8 id);
  Reply read(u8 id, u8 addr, u8 n);
  /// The status byte; -1 when no answer came (status level 0 does not answer writes) or `wait` is false.
  i32 write(u8 id, u8 addr, Span<const u8> data, bool wait = true);
  i32 write_u8(u8 id, u8 addr, u8 v);
  i32 write_u16(u8 id, u8 addr, u16 v);
  /// Each id's answer in `ids`' order (status timeout for those that did not answer).
  std::vector<Reply> sync_read(Span<const u8> ids, u8 addr, u8 n);
  /// id_values: per id `length` bytes.
  void sync_write(u8 addr, u8 length, Span<const std::pair<u8, std::vector<u8>>> id_values);
  /// 0x08: no answer; the servo is back after about 800 ms with its torque off.
  void reboot(u8 id);
  /// 0x0B: the servo's present reading becomes `value` (2048 without one). The status byte, -1 without answer.
  i32 calibrate_to(u8 id, i32 value = -1);
  /// 0x0A: the turns the servo has counted are forgotten, its reading is within one turn again. The status byte, -1 without answer.
  i32 reset_turns(u8 id);
  i32 unlock(u8 id) { return write_u8(id, kRegLock, 0); }
  i32 lock(u8 id) { return write_u8(id, kRegLock, 1); }
  /// unlock, write the id (no wait: it may answer with either id), 20 ms, lock, ping the new id.
  bool set_id(u8 old_id, u8 new_id);
  /// Every servo's state in one sync read (feetech.py states()).
  std::vector<std::pair<u8, bool>> states(Span<const u8> ids, std::vector<ServoState>& out);

  const BusStats& stats() const { return stats_; }
  const std::map<u8, IdStats>& per_id() const { return per_id_; }
  Transport& wire() { return wire_; }

 private:
  void send(u8 id, u8 instr, Span<const u8> params);
  Reply read_status(i32 expect_id);
  void note(u8 id, bool ok, u8 err = 0);
  Transport& wire_;
  i32 timeout_us_;
  BusStats stats_;
  std::map<u8, IdStats> per_id_;
};

// ---- the virtual bus ---------------------------------------------------------------------------
/// One HD-1910 as the replica's protocol-level simulator holds it (sim_bus.py SimServo): its table,
/// its encoder, its offset; with its torque on it stands at its goal, without it droops.
struct VirtualServo {
  explicit VirtualServo(u8 id, f64 phys = 2048);
  std::array<u8, kTableEnd> r{};
  f64 phys = 2048;     // the encoder's own reading (without the offset)
  i32 off = 0;         // reported position = phys + off
  bool has_goal = false;
  i32 goal = 0;
  i32 calibrations = 0;
  f64 droop = 0;       // steps per millisecond with the torque off (measured at the neck: 0.62)
  f64 t_ms = 0;
  bool angle_limits = true;   // a goal is taken between registers 9 and 11 only (the replica's simulator has no such limits)
  bool fault_stays = false;   // too much current / overloaded stay reported also after a new goal (Feetech: a new goal clears them)
  bool runs = false;   // it runs off as soon as its torque is on, whatever its goal is (a fault nobody has foreseen)
  bool stuck = false;  // it hears everything but its torque switch (a switch that got lost, a servo that does not do it)
  f64 stop_low = -1e9, stop_high = 1e9;   // the ends of its travel (the encoder's own reading, as phys)
  u8 id() const { return r[kRegId]; }
  f64 pos() const { return phys + off; }
  void tick(f64 clock_ms);
  void write(u8 addr, Span<const u8> data);
  void recalibrate(i32 value);
  std::vector<u8> read(u8 addr, u8 n, f64 clock_ms);
  /// Something outside (the simulation, a test) moves the joint: its present reading becomes `raw`.
  void set_present(f64 raw) { phys = raw - off; }
};
/// The IMU board (imu_to_dxl, ID 200): answers 56..70 with its 15-byte block (hardware/imu_to_dxl/总线协议.md).
struct VirtualImu {
  std::array<u8, kTableEnd> r{};
  /// At which place among a sync read's ids this board answers (ImuPlace below, how real boards differ): anywhere,
  /// only as the first id (the FT6 board), or anywhere but first (the replica's firmware).
  enum class Answers : u8 { anywhere, first, not_first } answers = Answers::anywhere;
  /// Every read of the block is a new sample, as on a board whose sensor runs (its sample counter, byte 12, goes
  /// on); false: the counter stands - a sensor that has stopped.
  bool counting = true;
  /// The board as the FT6 firmware has it (be_ft6): everything below is that firmware's source, not a likeness.
  bool ft6 = false;
  VirtualImu();
  /// Gyro in rad/s and the orientation quaternion [w x y z] in the sensor's frame.
  void set(const f64 gyro_rad_s[3], const f64 quat_wxyz[4], u8 counter);
  /// This board runs the FT6 firmware (kissqy/microduck-kissqy, microduck-hd1910/firmware/firmware/imu-source:
  /// src/ft_imu.c, src/ft_fast_sync.c, include/ft_imu.h - "IMU RevA", STM32G031 + LSM6DSV16X,
  /// imu_to_feetech_ReVA_FT6_SYNC15_UART_IRQ_v1), as that source has it:
  ///   - identity at 0-6: {6, 0, 0, 0, 0xf2, 200, 0} - firmware 6.0, model 0.242;
  ///   - a sync read is answered only with id 200 as its first id (ft_imu_handle: parameters[2] == FT_IMU_ID);
  ///   - readable: the identity, the block at 56-70, the diagnostic at 124-143; any other range: error 8 to the
  ///     board's own id, silence in a sync read; no writes (error 0x40);
  ///   - the block: 12 bytes of data, then the sample counter - the low byte of a sequence that goes on with each
  ///     new quaternion, 120 a second (SFLP) -, the status (ft_imu_compact_status, worked out as the answer is
  ///     sent: bit 0 no quaternion yet, bit 1 the newest older than 30 ms, bit 3 five or more new samples since the
  ///     read before) and a reserved 0.
  /// `counting` false is its sensor stopped: the sequence stands, and 30 ms later the board says so itself (bit 1).
  /// sensor() stops or restarts it at a time; set `counting` alone and the board learns of it at its next read.
  /// Bits a test sets in r[69] are added to the status, r[70] is the reserved byte it sends.
  void be_ft6();
  /// The board's sensor runs, or stands, from `clock_ms` on (the bus's time).
  void sensor(bool runs, f64 clock_ms);
  /// A read of `n` registers from `addr` at the bus's time; false: not a range this board serves.
  bool read(u8 addr, u8 n, f64 clock_ms, std::vector<u8>& out);

 private:
  static constexpr f64 kFt6SampleMs = 1000.0 / 120.0, kFt6FreshMs = 30.0;
  u32 sequence_ = 0, last_read_sequence_ = 0;
  f64 sample_ms_ = 0, stopped_at_ms_ = -1, lost_ms_ = 0;
  bool read_before_ = false;
};
/// A serial port with servos (and the IMU board) behind it (sim_bus.py SimSerial): deterministic,
/// its clock advances by `latency_ms` per packet and by every sleep.
class VirtualBus : public Transport {
 public:
  explicit VirtualBus(Span<const u8> ids, bool with_imu = false);
  void reset_input() override { rx_.clear(); }
  void write(Span<const u8> bytes) override;
  i32 read(u8* out, i32 n, i32 timeout_us) override;
  void sleep_ms(f64 ms) override { clock_ms += ms; }
  f64 now_ms() override { return clock_ms; }
  VirtualServo* servo(u8 id);
  VirtualImu* imu() { return has_imu_ ? &imu_ : nullptr; }
  std::vector<VirtualServo>& servos() { return servos_; }
  f64 latency_ms = 0, clock_ms = 0;
  std::vector<u8> silent;   // servos off the wire (a cable, a servo without power): they hear and answer nothing

 private:
  void handle(u8 id, u8 instr, Span<const u8> p);
  void reply(u8 id, u8 err, Span<const u8> params);
  std::vector<VirtualServo> servos_;
  VirtualImu imu_;
  bool has_imu_ = false;
  std::vector<u8> rx_;
};

// ---- the IMU block ------------------------------------------------------------------------------
constexpr u8 kImuId = 200;
constexpr i32 kImuBlockLen = 12;
struct ImuData {
  f64 gyro[3] = {0, 0, 0};          // rad/s, trunk frame
  f64 gravity[3] = {0, 0, -1};      // unit vector in the trunk frame, upright [0, 0, -1]
  f64 quat[4] = {1, 0, 0, 0};       // trunk -> world, [w x y z]
};
f64 half_to_f64(u16 bits);
u16 f64_to_half(f64 v);
/// Pollen's SflpDecoder: mount rotation, the last good quaternion held, median of three.
class ImuDecoder {
 public:
  static constexpr f64 kDefaultMount[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
  explicit ImuDecoder(const f64 mount[4] = kDefaultMount);
  bool ready() const { return quat_samples_ >= 25; }
  /// The block's 12 bytes of data, decoded as they are - nothing checked (decode_reply checks).
  ImuData decode(const u8 raw[kImuBlockLen]);
  /// The board's answer to the sync read, checked before anything of it is used - by the block's own rules, as the
  /// two firmwares that serve it and the FT6 runtime that reads it have them (the replica's hardware/imu_to_dxl
  /// README; kissqy/microduck-kissqy: imu-source/src/ft_imu.c, README_FT6_SYNC15, duck-control/src/feetech.rs
  /// ImuSample::decode, is_fresh). The block at 56: 12 bytes of data, byte 12 the sample counter, 13 the status,
  /// 14 reserved.
  ///   - 15 bytes from the board, no error in its status packet, the reserved byte 0, status bits 4-7 0;
  ///   - none of the status bits 0 (no orientation yet), 1 (the board's sample is old - FT6: its newest quaternion
  ///     older than 30 ms as the answer was sent; the replica's: its sensor lost, SPI, reset, FIFO), 2 (an error:
  ///     the replica's self-test; the FT6 firmware never sets it, its host refuses it) - bit 3 (five or more
  ///     samples since the read before) is the reader's pace and says nothing against the data;
  ///   - a quaternion: not all zero, finite, its x y z no longer than a unit's (norm squared <= 1.02);
  ///   - read in time: the read that brought it took no longer than kReadBudgetMs - with the board's own 30 ms the
  ///     data is then at most 50 ms old (the FT6 host's budget);
  ///   - new by this side's clock too: the sample counter has not stood for longer than kFreshMs. The same count
  ///     at two reads a few milliseconds apart is the same sample, still new (samples come 120 a second); the
  ///     same count for over 30 ms is a sensor that has stopped, whatever the status says.
  /// `now_ms` is the clock of the bus the reply came over, `took_ms` how long its read took. False: `out` is left
  /// as it was, and refused() says which rule; nothing of the reply reaches a controller.
  bool decode_reply(const Reply& reply, ImuData& out, f64 now_ms, f64 took_ms = 0);
  const std::string& refused() const { return refused_; }
  static constexpr f64 kFreshMs = 30.0, kReadBudgetMs = 20.0;

 private:
  ImuData decode_checked(const u8 raw[kImuBlockLen], bool counts);
  std::string refused_;
  bool has_counter_ = false;
  u8 last_counter_ = 0;
  f64 counted_at_ms_ = 0;   // when this side last saw the counter move
  f64 mount_[4];
  f64 last_quat_[4] = {1, 0, 0, 0};
  u32 quat_samples_ = 0;
  f64 gyro_hist_[2][3] = {{0, 0, 0}, {0, 0, 0}};
  f64 grav_hist_[2][3] = {{0, 0, -1}, {0, 0, -1}};
};

// ---- the IMU board's mounting (the replica Studio's imu_calib.py) ----------------------------------------
/// One reading: gravity in the frame of the readings (the body frame as the present mount gives it).
struct ImuSample { f64 g[3] = {0, 0, -1}; };
/// The rules of the Studio (imu_calib.py RULES; its page applies the same, a little stricter).
struct ImuRules {
  i32 still_min_n = 15, ref_min_n = 5, hold_min_n = 5;
  f64 still_max_spread_deg = 1.5, level_deg = 5.0, ref_spread_deg = 1.5, hold_band_deg = 1.8;
  f64 tilt_min_deg = 10.0, tilt_max_deg = 35.0, pair_max_deg = 60.0, skew_max_deg = 20.0, cross_max_deg = 12.0;
  f64 good_skew_deg = 10.0, good_cross_deg = 6.0, big_change_deg = 8.0, stand_confirm_deg = 5.0, flip_deg = 90.0;
};
struct ImuSolveOptions {
  std::string frame = "body", mode = "full", old_source;   // mode "full" (5 steps standing) or "coarse"
  bool has_old_mount = false, old_verified = true;
  f64 old_mount[4] = {1, 0, 0, 0};
  f64 home_gravity[3] = {0, 0, -1};
  ImuRules rules;
};
/// imu_calib.py solve(): samples per step ("still", "fwd", "back", "left", "right"), each in the order
/// read. The result as the Studio's dict: ok, reason, redo, steps, correction, mount, parts, quality,
/// standard, notes, confirm.
json::Value solve_imu_mount(const std::map<std::string, std::vector<ImuSample>>& samples, const ImuSolveOptions& options);

// ---- calibration and the joints -----------------------------------------------------------------
constexpr i32 kJoints = 15;
/// Pollen's JOINT_IDS: left leg, neck and head, right leg.
constexpr u8 kJointIds[kJoints] = {20, 21, 22, 23, 24, 30, 31, 32, 33, 34, 10, 11, 12, 13, 14};
extern const char* const kJointNames[kJoints];
struct JointCalibration {
  std::string name;
  u8 id = 0;
  i32 zero_raw = 2048;
  i32 direction = -1;
  bool calibrated = false;
  bool has_limits = false;
  f64 min_rad = 0, max_rad = 0;
};
/// /etc/robot/feetech-ft5/hd1910-calibration.toml.
struct Calibration {
  bool motion_enabled = false, imu_mount_verified = false, units_verified = false;
  f64 imu_mount_quat[4] = {0.7071067811865476, 0.0, 0.7071067811865476, 0.0};
  f64 current_ma_per_count = 0;
  std::vector<JointCalibration> joints;
  /// The factory file of the replica's image (option A: every joint 2048 / -1 / not calibrated).
  static Calibration factory();
  const JointCalibration* joint(u8 id) const;
};
bool parse_calibration(std::string_view text, Calibration& out, std::string* error = nullptr);
std::string format_calibration(const Calibration& c);
/// raw = zero_raw + rad * direction * 4096 / tau (commit.py _raw_position), and back.
f64 raw_to_rad(const JointCalibration& j, f64 raw);
f64 rad_to_raw(const JointCalibration& j, f64 rad);

// ---- the robot ------------------------------------------------------------------------------------
/// The P / D / torque limit the runtime arms the servos with (servo_ops.py MainGains: P from the walking
/// model's contract, else 5; D 0; limit 1000), written as RAM 48..51 [limit lo, limit hi, P, D].
struct Gains { u8 kp = 5, kd = 0; u16 limit = 1000; };
struct Sensors {
  ServoState raw[kJoints]{};  // cached for Studio, no extra UART read
  int load[kJoints]{},temp[kJoints]{},moving[kJoints]{},error[kJoints]{};
  f64 positions[kJoints] = {};   // rad, in kJointIds' order
  f64 velocities[kJoints] = {};  // rad/s
  f64 currents_ma[kJoints] = {};
  f64 volts[kJoints] = {};       // each servo's supply as it reads it (0.1 V steps)
  bool joint_ok[kJoints] = {};   // it answered, and its encoder reports no fault: the angle is one
  u8 faults[kJoints] = {};       // servo_faults but the encoder's
  ImuData imu;
  bool imu_ok = false;
};
/// Where the IMU board stands among the ids of the state's sync read (56, 15 bytes). Boards differ, and at the
/// wrong place a board is silent though it answers a ping:
///   last  - the replica's imu_to_dxl firmware (model 0x4D44, firmware 0.2 / 1.0): placed first it answered 3 of 30
///           times - the servos after it start talking on their own timing and cover its checksum byte -, in the
///           middle or last 30 of 30 (hardware/imu_to_dxl README);
///   first - the FT6 board (firmware 6.0, model 0.242; ft_fast_sync.c): it takes a sync read for its own only when the
///           first id asked is 200. Measured on a duck with HD-1910 servos: first 30 of 30, last none.
/// So the place is found on the bus (find_imu_place), not assumed.
enum class ImuPlace : u8 { last, first };
/// The ids of the state's sync read: `servo_ids` in their order, the IMU board at `place`.
std::vector<u8> state_ids(Span<const u8> servo_ids, ImuPlace place);
/// What asking found: how often the board answered its 15 bytes in `rounds` sync reads at each place.
struct ImuFound {
  ImuPlace place = ImuPlace::last;
  i32 last_ok = 0, first_ok = 0, rounds = 0;
  bool answers() const { return last_ok > 0 || first_ok > 0; }
};
/// Asks the board at both places, `rounds` sync reads of the state each (with `servo_ids` beside it, as the
/// runtime reads), and takes the place it answered more often at. Answers at neither: last, answers() false.
ImuFound find_imu_place(Bus& bus, Span<const u8> servo_ids, i32 rounds = 10);

/// The duck on its bus (duck-control's RobotIo, Feetech): one sync read of the 15 servos and the IMU
/// board per tick, one sync write of the 15 goals.
class Robot {
 public:
  Robot(Bus& bus, Calibration calibration);
  /// The IMU board's place in the sync read (find_imu_place): last unless set.
  void set_imu_place(ImuPlace place) { imu_place_ = place; }
  ImuPlace imu_place() const { return imu_place_; }
  /// Which of the 15 (and the IMU board) answer a ping.
  std::vector<u8> scan(bool imu = true);
  bool read(Sensors& out);
  /// Goals in rad (kJointIds' order), clamped to each joint's limits when it has them.
  void write(const f64 targets[kJoints]);
  /// Arms `ids`: gains written as one RAM block, read back, then the torque on - only for those whose
  /// gains read back right (servo_ops.py apply_gains). Returns the ids that could not be armed.
  std::vector<u8> arm(Span<const u8> ids, Gains g);
  void torque_off(Span<const u8> ids);
  const Calibration& calibration() const { return cal_; }
  Calibration& calibration() { return cal_; }
  ImuDecoder& imu() { return imu_; }
  Bus& bus() { return bus_; }

 private:
  Bus& bus_;
  Calibration cal_;
  ImuDecoder imu_;
  ImuPlace imu_place_ = ImuPlace::last;
  f64 speed_unit_[kJoints] = {};   // each servo's steps per second per speed count: phase 18 bit 2 (1, else 50); 0: not read yet
  bool units_known_ = false;
};

// ---- the servo page (the replica Studio's servo_ops.py ServoOps) --------------------------------------
/// The Studio's tolerances: a calibrated reading within 2 steps of its target, a droop of up to 3
/// steps left alone, |offset| <= 2047 (every reading of the encoding agrees there), 30 degrees asked twice.
constexpr i32 kCalibTolerance = 2, kDroopTolerance = 3, kOffsetLimit = 2047;
constexpr f64 kCalibBigDeg = 30;
/// The official poses (microduck_rl scene.xml keyframes, the Studio's OFFICIAL): "zero", "stand",
/// "sit", "fold". Model radians in kJointIds' order; `has` says which joints the pose sets (the mouth
/// only in "zero"). For sending, "fold" bends the knees to 88 degrees only (at 90 the ankle presses
/// on the thigh's servo).
bool official_pose(std::string_view key, f64 rad[kJoints], bool has[kJoints], bool for_send = true);
/// What a servo held before a calibration (backup_calibration): its offset register as read, its
/// reading, torque, lock flag, firmware.
struct ServoBackup {
  bool ok = false;
  u16 offset = 0;
  i32 pos = 0;
  u8 torque = 0, lock = 0;
  std::string firmware, error;
};
struct CalibResult {
  bool ok = false, has_pre = false, has_pos = false;
  i32 pre = 0, pos = 0, target = 2048, droop = 0;
  std::string method = "0x0B", why;
  std::vector<std::string> trail;
};
/// Goals per servo in the order they are sent (the Studio's dicts keep their order: the packets do too).
using Goals = std::vector<std::pair<u8, i32>>;
struct TorqueResult {
  std::vector<u8> on;
  std::map<u8, std::string> bad, differ;
};
/// One found device on a full scan (find): its id, firmware and model, servo or the IMU board.
struct Found { u8 id = 0; bool imu = false, versions = false; u8 fw[2] = {0, 0}, model[2] = {0, 0}; };
/// infer_offset_sign: from one calibration (reading `before` -> `after` while the offset moved by
/// `d_off`), whether reading = raw + offset (1) or raw - offset (-1); 0 when it cannot be told.
i32 infer_offset_sign(i32 before, i32 after, i32 d_off, i32 slack = 8);

/// Every operation of the Studio's servo page on the bus, with the Studio's order of packets (the test
/// robot_servo_page_is_byte_identical_to_the_studio): torque on aligned with the main program's gains,
/// goals read back, the profile and streamed moves, the zero calibration (0x0B, the offset fallback,
/// the droop made good), undo, find, dump, register writes, reboot, new ids. No threads, no files: the
/// daemon (tools/kern_robotd.cpp) keeps the backups and runs the moves' clocks.
class ServoOps {
 public:
  explicit ServoOps(Bus& bus) : bus_(bus) {}
  Gains gains;                    // the main program's (MainGains): P from the walking model, D 0, limit 1000
  std::set<u8> armed;             // switched on here and not off since
  bool halted = false;            // everything released (estop): nothing is armed again until a person says so
  i32 offset_sign = 0;            // +1 reading = raw + offset, -1 reading = raw - offset, 0 not known yet
  f64 speed_unit = 1.0;           // steps per second per count of register 46 (phase 18 bit 2)
  i32 max_speed_reg = 3000;       // "no limit" (phase bit 3: 0 is fastest)
  std::map<u8, i32> stream_last;  // the last streamed goal per servo

  /// read_phase: the speed unit from phase 18 of `id` (the simulator skips it: 1 step/s, 3000).
  bool read_phase(u8 id);
  void release_speed(Span<const u8> ids);
  /// RAM 48..51 [limit lo, hi, P, D] for servos with their torque off: written where they differ, read
  /// back, once more for those still wrong. Returns why per id that must not be armed.
  std::map<u8, std::string> apply_gains(Span<const u8> ids);
  /// Servos already holding: their gains only compared (changing P under load drops the joint).
  std::map<u8, std::string> check_gains(Span<const u8> ids);
  /// Torque on, each goal first set to the present reading and read back (no jump).
  TorqueResult torque_on_aligned(Span<const u8> ids);
  void torque_off(Span<const u8> ids);
  /// The two as the duck's daemon needs them: read back from each servo's register 40 and said again to one that missed
  /// it (the bus drops a packet now and then), three times. hold: a servo that does not confirm is in `bad`, not `on`.
  /// free: the ids that do not confirm that they let go.
  /// Nor does a joint move by it: one that stands outside the turn it can hold (one_turn) is not switched on, and when
  /// one runs off as its torque comes on (kRanOff) all of `ids` that were just switched on are let go again, at once.
  TorqueResult hold(Span<const u8> ids);
  /// The HD-1910 reports its position over whole turns (phase 18 bit 4), but takes a goal only between its angle limits
  /// (9, 11: 0 to 4095) - a joint turned by hand past them would run there the moment its torque comes on, a whole turn if
  /// need be. Limp servos outside forget their turns (0x0A); the ones still outside, and why.
  std::map<u8, std::string> one_turn(Span<const u8> ids);
  static constexpr i32 kRanOff = 100;   // steps (8.8 degrees) in the first tenth of a second: nobody's hand, and no sag
  std::vector<u8> free(Span<const u8> ids);
  /// One goal, 0..4095.
  void goal(u8 id, i32 pos);
  /// Goals written and read back, up to 4 rounds; the ids still missing.
  std::vector<u8> goals_verify(Goals want, i32* attempts = nullptr);
  /// The servos' own trapezoid: 41..47 = acceleration, goal, time 0, speed (reaching in `seconds`).
  void profile(const Goals& want, f64 seconds, i32 acc);
  /// One frame of a streamed move: goal and the speed that reaches it in `dt` (x1.2), acceleration max.
  void stream(const Goals& want, f64 dt);
  /// The end of a move: goals read back, speed and acceleration released.
  void finish_move(const Goals& goals);
  /// Stop: every goal onto the present reading (read back).
  void stop(Span<const u8> present);
  /// The official pose as goals: each joint's angle through `cal` (rad_to_raw: its zero and its direction),
  /// as the controller commands it.
  Goals official_goals(std::string_view key, const Calibration& cal);

  ServoBackup backup(u8 id);
  i32 probe_offset_sign(u8 id);
  /// A servo whose probed offset did not read back as it was before (empty: none): nothing is calibrated then.
  std::string probe_open;
  /// The zero calibration of one servo: its present reading becomes `target`.
  CalibResult calibrate_one(u8 id, const ServoBackup& before, i32 target = 2048);
  /// The Studio's "calibrate": backups, the offset sign probed once, every servo, then the good ones held.
  struct Calibrated { std::vector<u8> ok, order; std::map<u8, std::string> bad; std::map<u8, ServoBackup> backups; std::map<u8, f64> big_deg; TorqueResult hold; };
  Calibrated calibrate(Span<const u8> ids, i32 target = 2048);
  /// Undo for one servo: its backed-up offset register written back.
  bool undo_one(u8 id, u16 offset, std::string* why);

  std::vector<u8> scan(Span<const u8> ids);
  std::vector<Found> find(i32 from = 0, i32 to = 253);
  /// Registers 0..86 (read 10 at a time, four tries each). Empty when it could not.
  std::vector<u8> dump(u8 id, std::string* why = nullptr);
  /// A register (1 or 2 bytes), optionally unlocked around the write; old and new value read back.
  bool write_reg(u8 id, u8 addr, i32 size, i32 value, bool unlock, i32* old_value, i32* new_value, std::string* why);
  void reboot(u8 id);
  bool set_id(u8 old_id, u8 new_id, std::string* why);

 private:
  TorqueResult hold_confirmed(Span<const u8> ids);
  bool read_u8(u8 id, u8 addr, u8& v);
  bool read_u16(u8 id, u8 addr, u16& v);
  bool read_pos(u8 id, i32& v);
  bool read_off(u8 id, i32& v);
  i32 write_off(u8 id, i32 v);
  /// Polls the offset until it differs from `was` or 20 ms passed.
  bool wait_off_change(u8 id, i32 was, i32& off, bool& changed, f64 ms = 20);
  std::map<u8, std::vector<u8>> read_gains(Span<const u8> ids);
  /// 1 done, 0 not, -1 the bus failed (the Studio's exception).
  i32 calibrate_by_offset(u8 id, i32 target, std::vector<std::string>& trail, i32& pos, i32& off);
  bool gains_then_torque(u8 id, std::vector<std::string>& trail, const char* label);
  Bus& bus_;
};


// ---- BAM's identification drive (a servo on a pendulum, docs/roboter.md "Messfahrt") -----------
//
// What Rhoban's BAM (github.com/Rhoban/bam @ 62bd8ce, the one Pollen and Kern use) fits a servo's model
// from: one servo with an arm and a known mass, driven along a trajectory while its position, speed and
// supply voltage are logged. Ported from bam/trajectory.py and bam/feetech/record.py; the log is BAM's
// own JSON (bam/logs.py reads it, bam.fit fits it). Angle 0 is the arm hanging straight down
// (bam/testbench.py Pendulum: gravity torque m g l sin q).

/// The trajectories of bam/trajectory.py, by name: lift_and_drop, sin_time_square, up_and_down, sin_sin, nothing.
const std::vector<std::string>& bam_trajectories();
/// One trajectory at `t` seconds: the angle (rad) and whether the torque is on. False for an unknown name.
bool bam_trajectory(std::string_view name, f64 t, f64& angle, bool& torque);
/// Every trajectory of BAM lasts this long (s).
constexpr f64 kBamTrajectorySeconds = 6.0;

struct BamRecording {
  u8 id = 1;
  f64 mass = 0, length = 0;   // the mass at the arm's end (kg) and its distance from the axis (m)
  f64 arm_mass = 0;           // the arm's own mass (kg; bam/logs.py takes 0 when it is not given)
  i32 kp = 32;                // the servo's P (written to its running P, register 50; D 0)
  f64 vin = 7.4;              // the supply as BAM is told it (V); the log also holds what the servo measures
  std::string motor = "hd1910", trajectory = "lift_and_drop";
  i32 zero_raw = 2048;        // the raw position at which the arm hangs straight down
};
/// record.py, on Kern's bus: one second at the start pose (position mode, P, D 0, torque as the trajectory
/// says), the trajectory with one position, speed and voltage reading per goal written, the way back to 0
/// at 1 rad/s, a second there, torque off. The log as BAM writes it; null and `why` on failure.
json::Value bam_record(Bus& bus, const BamRecording& r, std::string* why = nullptr);
/// all_record.py: every trajectory at every P of [4, 8, 16, 32]; one log each, in that order.
std::vector<json::Value> bam_record_all(Bus& bus, BamRecording r, std::string* why = nullptr);

}  // namespace kern::robot
