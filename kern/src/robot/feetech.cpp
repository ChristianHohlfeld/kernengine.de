// The Feetech bus master and the virtual bus (kern/robot/robot.h, docs/roboter.md).
// Behaviour for behaviour the replica's Studio: feetech.py (FeetechBus) and sim_bus.py (SimServo,
// SimSerial), fanhao375/microduck-replica software/studio/studio/bus/.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "kern/robot/robot.h"

namespace kern::robot {

std::vector<u8> packet(u8 id, u8 instr, Span<const u8> params) {
  const u8 length = static_cast<u8>(params.size + 2);
  u32 sum = id + length + instr;
  for (u8 b : params) sum += b;
  std::vector<u8> out = {0xFF, 0xFF, id, length, instr};
  out.insert(out.end(), params.begin(), params.end());
  out.push_back(static_cast<u8>(~sum & 0xFF));
  return out;
}

ServoState decode_state(u8 err, Span<const u8> p) {
  ServoState s;
  auto u16le = [&](i32 at) { return static_cast<u32>(p[at] | p[at + 1] << 8); };
  s.err = err;
  s.pos = sign15(u16le(0));
  s.speed = sign15(u16le(2));
  s.load = sign10(u16le(4));
  s.volt = p[6] / 10.0;
  s.temp = p[7];
  s.status = p[9];
  s.moving = p[10];
  s.goal = sign15(u16le(11));
  s.current_ma = sign15(u16le(13)) * 6.5;
  return s;
}

std::string fault_names(u8 faults) {
  std::string s;
  auto add = [&](u8 bit, const char* name) { if (faults & bit) s += (s.empty() ? "" : ", ") + std::string(name); };
  add(kFaultEncoder, "encoder");
  add(kFaultHot, "too hot");
  add(kFaultCurrent, "too much current");
  add(kFaultLoad, "overloaded");
  return s;
}

// ---- Bus ------------------------------------------------------------------------------------------
void Bus::send(u8 id, u8 instr, Span<const u8> params) {
  wire_.reset_input();
  const std::vector<u8> pkt = packet(id, instr, params);
  wire_.write(Span<const u8>(pkt));
  ++stats_.tx;
}

void Bus::note(u8 id, bool ok, u8 err) {
  IdStats& c = per_id_[id];
  ++c.asked;
  if (ok) {
    ++c.ok;
    c.streak = 0;
    if (err) ++c.alarm;
  } else {
    ++c.missed;
    ++c.streak;
    c.max_streak = max_of(c.max_streak, c.streak);
  }
}

Reply Bus::read_status(i32 expect_id) {
  Reply r;
  // FF FF within three timeouts, one byte at a time
  u8 hdr[2] = {0, 0};
  i32 got = 0;
  bool found = false;
  for (i32 tries = 0; tries < 4096; ++tries) {
    u8 b = 0;
    if (wire_.read(&b, 1, timeout_us_ * 3) != 1) break;
    hdr[0] = got ? hdr[1] : 0;
    hdr[1] = b;
    ++got;
    if (got >= 2 && hdr[0] == 0xFF && hdr[1] == 0xFF) { found = true; break; }
  }
  if (!found) {
    ++stats_.timeout;
    r.status = Status::timeout;
    r.why = "no answer";
    return r;
  }
  u8 rest[2];
  if (wire_.read(rest, 2, timeout_us_) < 2) { ++stats_.timeout; r.status = Status::timeout; r.why = "answer cut at id/length"; return r; }
  const u8 id = rest[0], length = rest[1];
  std::vector<u8> body(length);
  if (length == 0 || wire_.read(body.data(), length, timeout_us_) < length) { ++stats_.timeout; r.status = Status::timeout; r.why = "answer incomplete"; return r; }
  u32 sum = id + length;
  for (i32 i = 0; i + 1 < length; ++i) sum += body[i];
  if ((~sum & 0xFF) != body[length - 1]) { ++stats_.bad_checksum; r.status = Status::error; r.why = "bad checksum"; return r; }
  if (expect_id >= 0 && id != expect_id) { ++stats_.bad_id; r.status = Status::error; r.why = "answer from another id"; r.id = id; return r; }
  ++stats_.rx_ok;
  r.status = Status::ok;
  r.id = id;
  r.error = body[0];
  r.params.assign(body.begin() + 1, body.end() - 1);
  return r;
}

i32 Bus::ping(u8 id) {
  send(id, kPing, {});
  Reply r = read_status(id);
  return r.ok() ? r.error : -1;
}

Reply Bus::read(u8 id, u8 addr, u8 n) {
  const u8 p[2] = {addr, n};
  send(id, kRead, Span<const u8>(p));
  Reply r = read_status(id);
  if (!r.ok()) { note(id, false); return r; }
  note(id, true, r.error);
  if (static_cast<i32>(r.params.size()) != n) { r.status = Status::error; r.why = "short read"; }
  return r;
}

i32 Bus::write(u8 id, u8 addr, Span<const u8> data, bool wait) {
  std::vector<u8> p = {addr};
  p.insert(p.end(), data.begin(), data.end());
  send(id, kWrite, Span<const u8>(p));
  if (!wait || id == kBroadcast) return -1;
  Reply r = read_status(id);
  return r.ok() ? r.error : -1;   // status level 0 does not answer writes: not an error
}
i32 Bus::write_u8(u8 id, u8 addr, u8 v) { const u8 d[1] = {v}; return write(id, addr, Span<const u8>(d)); }
i32 Bus::write_u16(u8 id, u8 addr, u16 v) { const u8 d[2] = {static_cast<u8>(v & 0xFF), static_cast<u8>(v >> 8)}; return write(id, addr, Span<const u8>(d)); }

void Bus::sync_write(u8 addr, u8 length, Span<const std::pair<u8, std::vector<u8>>> id_values) {
  std::vector<u8> p = {addr, length};
  for (const auto& [id, data] : id_values) {
    p.push_back(id);
    p.insert(p.end(), data.begin(), data.end());
  }
  send(kBroadcast, kSyncWrite, Span<const u8>(p));
}

std::vector<Reply> Bus::sync_read(Span<const u8> ids, u8 addr, u8 n) {
  std::vector<Reply> out(ids.size);
  std::vector<u8> p = {addr, n};
  p.insert(p.end(), ids.begin(), ids.end());
  send(kBroadcast, kSyncRead, Span<const u8>(p));
  for (std::size_t k = 0; k < ids.size; ++k) {
    Reply r = read_status(-1);
    if (r.status == Status::timeout) break;
    if (r.status == Status::error) continue;
    std::size_t at = ids.size;
    for (std::size_t i = 0; i < ids.size; ++i) if (ids[i] == r.id) { at = i; break; }
    if (at == ids.size) { ++stats_.bad_id; continue; }
    if (static_cast<i32>(r.params.size()) == n && !out[at].ok()) out[at] = r;
  }
  for (std::size_t i = 0; i < ids.size; ++i) note(ids[i], out[i].ok(), out[i].ok() ? out[i].error : 0);
  return out;
}

void Bus::reboot(u8 id) { send(id, kReboot, {}); }

i32 Bus::reset_turns(u8 id) {
  send(id, kResetTurns, {});
  Reply r = read_status(id);
  return r.ok() ? r.error : -1;
}

i32 Bus::calibrate_to(u8 id, i32 value) {
  const u16 v = static_cast<u16>(value & 0xFFFF);
  const u8 p[2] = {static_cast<u8>(v & 0xFF), static_cast<u8>(v >> 8)};
  send(id, kCalibrate, value < 0 ? Span<const u8>() : Span<const u8>(p));
  Reply r = read_status(id);
  return r.ok() ? r.error : -1;
}

bool Bus::set_id(u8 old_id, u8 new_id) {
  unlock(old_id);
  const u8 d[1] = {new_id};
  write(old_id, kRegId, Span<const u8>(d), false);   // it may answer with either id: the next send clears it
  wire_.sleep_ms(20);
  lock(new_id);
  return ping(new_id) >= 0;
}

std::vector<std::pair<u8, bool>> Bus::states(Span<const u8> ids, std::vector<ServoState>& out) {
  std::vector<Reply> raw = sync_read(ids, kRegPresent, kStateLen);
  out.assign(ids.size, ServoState{});
  std::vector<std::pair<u8, bool>> got;
  for (std::size_t i = 0; i < ids.size; ++i) {
    got.push_back({ids[i], raw[i].ok()});
    if (raw[i].ok()) out[i] = decode_state(raw[i].error, Span<const u8>(raw[i].params));
  }
  return got;
}

// ---- the virtual bus (sim_bus.py) -------------------------------------------------------------------
namespace {
void put16(u8* r, i32 at, u16 v) { r[at] = static_cast<u8>(v & 0xFF); r[at + 1] = static_cast<u8>(v >> 8); }
u16 get16(const u8* r, i32 at) { return static_cast<u16>(r[at] | r[at + 1] << 8); }
/// Python's round(): to the nearest, ties to even (the default rounding mode).
i32 pyround(f64 v) { return static_cast<i32>(std::nearbyint(v)); }
}  // namespace

VirtualServo::VirtualServo(u8 sid, f64 p) : phys(p) {
  u8* q = r.data();
  q[0] = 3; q[1] = 46; q[2] = 0; q[3] = 3; q[4] = 10;   // firmware 3.46, END 0 (little endian)
  q[5] = sid; q[6] = 0; q[8] = 1;                       // id, 1 Mbps, status level 1
  put16(q, 9, 0); put16(q, 11, 4095);
  q[13] = 70; q[15] = 40;
  put16(q, 16, 1000);
  q[18] = 52; q[21] = 32; q[22] = 40; q[33] = 4;        // phase 52, factory P32 / D40 / I0, mode 4
  q[50] = q[21]; q[51] = q[22]; q[52] = q[23];          // the running P / D / I: copied from the EEPROM at power-up
  put16(q, 48, 1000);
  q[55] = 1;                                            // locked from the factory
  q[62] = 74; q[63] = 30;
}

void VirtualServo::tick(f64 clock_ms) {
  const f64 dt = clock_ms - t_ms;
  t_ms = clock_ms;
  // (its goal is taken between its angle limits, though it reads and reports whole turns: phase 52 has bit 4; both limits 0:
  // over turns - Feetech's manual, registers 9, 11, 18)
  const i32 low = get16(r.data(), kRegMinAngle), high = get16(r.data(), kRegMaxAngle);
  if (r[kRegTorque] == 1 && runs) phys += 2 * dt;
  else if (r[kRegTorque] == 1 && has_goal) phys = (!angle_limits || (low == 0 && high == 0) ? goal : clamp(goal, low, high)) - off;
  else if (droop != 0) phys -= droop * dt;
  phys = clamp(phys, stop_low, stop_high);
  const i32 p = pyround(pos());
  put16(r.data(), 56, enc15(p));
  put16(r.data(), 67, enc15(has_goal ? goal : p));
  put16(r.data(), 31, enc15(off));
}

void VirtualServo::write(u8 addr, Span<const u8> data) {
  for (std::size_t k = 0; k < data.size; ++k) {
    const i32 a = addr + static_cast<i32>(k);
    if (a >= kTableEnd) break;
    if (a == kRegTorque && (data[k] == 128 || stuck)) continue;   // (128: the HD-1910 says yes and does nothing)
    r[a] = data[k];
  }
  const i32 end = addr + static_cast<i32>(data.size);
  if (addr <= kRegGoal && kRegGoal < end) {
    goal = sign15(get16(r.data(), kRegGoal));
    has_goal = true;
    if (!fault_stays) r[kRegStatus] &= static_cast<u8>(~(kFaultCurrent | kFaultLoad));
  }
  if (addr <= kRegOffset && kRegOffset < end) off = sign15(get16(r.data(), kRegOffset));
  if (addr <= kRegTorque && kRegTorque < end && r[kRegTorque] == 1 && !has_goal) { goal = pyround(pos()); has_goal = true; }
}

void VirtualServo::recalibrate(i32 value) {
  off = pyround(value - phys);
  ++calibrations;
}

std::vector<u8> VirtualServo::read(u8 addr, u8 n, f64 clock_ms) {
  tick(clock_ms);
  const i32 end = min_of<i32>(addr + n, kTableEnd);
  return std::vector<u8>(r.begin() + min_of<i32>(addr, kTableEnd), r.begin() + end);
}

VirtualImu::VirtualImu() {
  r[0] = 0; r[1] = 2; r[2] = 0;   // END 0
  r[5] = kImuId;
}

void VirtualImu::set(const f64 g[3], const f64 q[4], u8 counter) {
  const f64 lsb = 0.0175 * 3.14159265358979323846 / 180.0;
  for (i32 i = 0; i < 3; ++i) {
    const i32 c = clamp<i32>(static_cast<i32>(std::lround(g[i] / lsb)), -32768, 32767);
    put16(r.data(), 56 + 2 * i, static_cast<u16>(static_cast<i16>(c)));
  }
  const f64 s = q[0] < 0 ? -1 : 1;   // w is the master's to compute: the board sends x y z with w >= 0
  for (i32 i = 0; i < 3; ++i) put16(r.data(), 62 + 2 * i, f64_to_half(s * q[i + 1]));
  r[68] = counter;
  r[69] = 0;
  r[70] = 0;
}

void VirtualImu::be_ft6() {
  ft6 = true;
  answers = Answers::first;
  const u8 identity[7] = {6, 0, 0, 0, 0xf2, kImuId, 0};   // (ft_imu.c ft_imu_handle)
  for (i32 i = 0; i < 7; ++i) r[static_cast<std::size_t>(i)] = identity[i];
}

void VirtualImu::sensor(bool runs, f64 clock_ms) {
  counting = runs;
  if (!runs && stopped_at_ms_ < 0) stopped_at_ms_ = clock_ms;
  if (runs && stopped_at_ms_ >= 0) { lost_ms_ += clock_ms - stopped_at_ms_; stopped_at_ms_ = -1; }
}

bool VirtualImu::read(u8 addr, u8 n, f64 clock_ms, std::vector<u8>& out) {
  const i32 end = addr + n;
  if (!ft6) {
    // the replica's board: its table as it stands, and every read of the block finds the next sample
    const i32 to = min_of<i32>(end, kTableEnd);
    out.assign(r.begin() + min_of<i32>(addr, kTableEnd), r.begin() + to);
    if (counting && addr <= 68 && to > 68) ++r[68];
    return true;
  }
  // The FT6 firmware. Its sensor: a new quaternion 120 times a second while it runs (ft_imu_set: the sequence goes
  // on, the time of the newest is kept) - the time it stood is not sampled.
  sensor(counting, clock_ms);
  // (whole microseconds, whole samples: 120 in every second, none lost to a rounded quotient)
  const f64 ran_ms = (stopped_at_ms_ >= 0 ? stopped_at_ms_ : clock_ms) - lost_ms_;
  const u64 ran_us = static_cast<u64>(std::llround(std::fmax(ran_ms, 0.0) * 1000.0));
  const u32 seq = static_cast<u32>(ran_us * 120 / 1000000);
  if (seq != sequence_) { sequence_ = seq; sample_ms_ = lost_ms_ + static_cast<f64>(seq) * 1000.0 / 120.0; }
  if (n == 0) return false;
  if (end <= 7) { out.assign(r.begin() + addr, r.begin() + end); return true; }   // identity
  bool no_quat = true;
  for (i32 at = 62; at < 68; ++at) no_quat = no_quat && r[static_cast<std::size_t>(at)] == 0;
  const bool ready = !no_quat;   // (compact_snapshot: ready and a quaternion that is not all zero)
  const f64 age_ms = clock_ms - sample_ms_;
  if (addr >= 56 && end <= 71) {
    // the compact block (compact_snapshot, ft_imu_compact_status), its status as of now
    u8 block[15];
    for (i32 i = 0; i < 12; ++i) block[i] = r[static_cast<std::size_t>(56 + i)];
    block[12] = static_cast<u8>(sequence_);
    u8 status = ready ? 0 : 0x01;
    if (ready && age_ms > kFt6FreshMs) status |= 0x02;
    if (read_before_ && sequence_ - last_read_sequence_ >= 5) status |= 0x08;
    block[13] = static_cast<u8>(status | r[69]);
    block[14] = r[70];
    out.assign(block + (addr - 56), block + (end - 56));
    last_read_sequence_ = sequence_;   // (ft_imu_note_read)
    read_before_ = true;
    return true;
  }
  if (addr >= 124 && end <= 144) {
    // the diagnostic (snapshot): the 12 bytes, the sequence, the age in ms, ready, schema 1
    u8 d[20];
    for (i32 i = 0; i < 12; ++i) d[i] = r[static_cast<std::size_t>(56 + i)];
    for (i32 i = 0; i < 4; ++i) d[12 + i] = static_cast<u8>(sequence_ >> (8 * i));
    const u32 age = ready ? static_cast<u32>(min_of<f64>(age_ms, 65535.0)) : 65535u;
    d[16] = static_cast<u8>(age);
    d[17] = static_cast<u8>(age >> 8);
    d[18] = ready ? 1 : 0;
    d[19] = 1;
    out.assign(d + (addr - 124), d + (end - 124));
    return true;
  }
  return false;
}

VirtualBus::VirtualBus(Span<const u8> ids, bool with_imu) : has_imu_(with_imu) {
  for (u8 id : ids) servos_.emplace_back(id);
}

VirtualServo* VirtualBus::servo(u8 id) {
  for (VirtualServo& s : servos_) if (s.id() == id) return &s;
  return nullptr;
}

i32 VirtualBus::read(u8* out, i32 n, i32) {
  const i32 k = min_of<i32>(n, static_cast<i32>(rx_.size()));
  for (i32 i = 0; i < k; ++i) out[i] = rx_[i];
  rx_.erase(rx_.begin(), rx_.begin() + k);
  return k;
}

void VirtualBus::write(Span<const u8> bytes) {
  std::vector<u8> data(bytes.begin(), bytes.end());
  std::size_t at = 0;
  while (data.size() - at >= 6) {
    if (data[at] != 0xFF || data[at + 1] != 0xFF) { ++at; continue; }
    const u8 id = data[at + 2], length = data[at + 3];
    if (at + 4 + length > data.size()) break;
    const u8* pkt = data.data() + at;
    u32 sum = 0;
    for (i32 i = 2; i < 4 + length - 1; ++i) sum += pkt[i];
    const bool good = (~sum & 0xFF) == pkt[4 + length - 1];
    const u8 instr = pkt[4];
    std::vector<u8> params(pkt + 5, pkt + 4 + length - 1);
    at += 4 + length;
    if (good) handle(id, instr, Span<const u8>(params));
  }
}

void VirtualBus::reply(u8 id, u8 err, Span<const u8> params) {
  const u8 length = static_cast<u8>(params.size + 2);
  std::vector<u8> body = {id, length, err};
  body.insert(body.end(), params.begin(), params.end());
  u32 sum = 0;
  for (u8 b : body) sum += b;
  rx_.push_back(0xFF);
  rx_.push_back(0xFF);
  rx_.insert(rx_.end(), body.begin(), body.end());
  rx_.push_back(static_cast<u8>(~sum & 0xFF));
}

void VirtualBus::handle(u8 id, u8 instr, Span<const u8> p) {
  auto on_wire = [&](u8 of) { return std::find(silent.begin(), silent.end(), of) == silent.end() ? servo(of) : nullptr; };
  clock_ms += latency_ms;
  auto answer = [&](VirtualServo& s, Span<const u8> params) { s.tick(clock_ms); reply(s.id(), s.r[kRegStatus], params); };
  if (instr == kSyncWrite) {
    if (p.size < 2) return;
    const u8 addr = p[0], ln = p[1];
    for (std::size_t k = 2; k + ln < p.size + 1 && k < p.size; k += ln + 1u) {
      if (VirtualServo* s = on_wire(p[k])) s->write(addr, Span<const u8>(p.data + k + 1, min_of<std::size_t>(ln, p.size - k - 1)));
    }
    return;
  }
  if (instr == kSyncRead) {
    if (p.size < 2) return;
    const u8 addr = p[0], ln = p[1];
    for (std::size_t k = 2; k < p.size; ++k) {
      if (has_imu_ && p[k] == kImuId) {
        // (a board answers at its place only - VirtualImu::Answers: asked elsewhere it is silent, as on the wire)
        const bool first = k == 2;
        if (imu_.answers == VirtualImu::Answers::first && !first) continue;
        if (imu_.answers == VirtualImu::Answers::not_first && first) continue;
        std::vector<u8> d;
        if (imu_.read(addr, ln, clock_ms, d)) reply(kImuId, 0, Span<const u8>(d));   // (a range it does not serve: silence)
        continue;
      }
      if (VirtualServo* s = on_wire(p[k])) { std::vector<u8> d = s->read(addr, ln, clock_ms); answer(*s, Span<const u8>(d)); }
    }
    return;
  }
  if (has_imu_ && id == kImuId) {
    std::vector<u8> d;
    if (instr == kPing) reply(kImuId, 0, {});
    else if (instr == kRead && p.size >= 2) {
      const bool served = imu_.read(p[0], p[1], clock_ms, d);   // (first: the reply's bytes are what this filled)
      reply(kImuId, served ? 0 : 8, Span<const u8>(d));
    }
    else if (imu_.ft6) reply(kImuId, 0x40, {});   // (ft_imu_handle: no writes, no reset, no change of id or baud rate)
    return;
  }
  VirtualServo* s = on_wire(id);
  if (!s) return;
  switch (instr) {
    case kPing:
      if (id != kBroadcast) answer(*s, {});
      break;
    case kRead:
      if (p.size >= 2) { std::vector<u8> d = s->read(p[0], p[1], clock_ms); answer(*s, Span<const u8>(d)); }
      break;
    case kWrite:
      if (p.size >= 1) s->write(p[0], Span<const u8>(p.data + 1, p.size - 1));
      answer(*s, {});   // a new id answers with the new id
      break;
    case kCalibrate:
      s->recalibrate(p.size < 2 ? 2048 : sign15(static_cast<u32>(p[0] | p[1] << 8)));
      answer(*s, {});
      break;
    case kResetTurns:
      s->phys = s->phys - 4096 * std::floor(s->phys / 4096);
      answer(*s, {});
      break;
    case kReboot:   // no answer; back with the torque off, the RAM P/D/I and limit as at power-up
      s->r[kRegTorque] = 0;
      s->phys = s->phys - 4096 * std::floor(s->phys / 4096);   // (the turns are not kept without power)
      s->r[50] = s->r[21]; s->r[51] = s->r[22]; s->r[52] = s->r[23];
      s->r[48] = s->r[16]; s->r[49] = s->r[17];
      break;
    default:
      break;
  }
}

}  // namespace kern::robot
