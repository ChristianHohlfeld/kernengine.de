// The replica Studio's servo page (software/studio/studio/servo_ops.py ServoOps) on Kern's bus: the same
// packets in the same order (the test robot_servo_page_is_byte_identical_to_the_studio runs both on the
// HD-1910 simulator). The Studio's exceptions are the early returns here: a read without an answer ends
// the step it is in, and the "finally" of each operation runs all the same.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "kern/robot/robot.h"

namespace kern::robot {

namespace {
constexpr f64 kTau = 6.283185307179586476925;
std::vector<u8> le16(i32 v) { return {static_cast<u8>(v & 0xFF), static_cast<u8>((v >> 8) & 0xFF)}; }
std::vector<u8> gains_bytes(Gains g) { return {static_cast<u8>(g.limit & 0xFF), static_cast<u8>(g.limit >> 8), g.kp, g.kd}; }
std::string ack(i32 err) {
  if (err == 0) return " ok";
  if (err < 0) return " (no answer)";
  char t[24];
  std::snprintf(t, sizeof t, " (status 0x%02X)", err);
  return t;
}
std::string gains_text(const std::vector<u8>& b) {
  if (b.size() != 4) return "unreadable";
  return "P" + std::to_string(b[2]) + " D" + std::to_string(b[3]) + " limit " + std::to_string(b[0] | b[1] << 8);
}
/// Python's int(round(x)): ties to even.
i32 pyround(f64 x) { return static_cast<i32>(std::nearbyint(x)); }
i32 clampi(i32 v, i32 lo, i32 hi) { return v < lo ? lo : v > hi ? hi : v; }

struct Official { const char* key; f64 rad[kJoints]; bool has[kJoints]; };
// microduck_rl scene.xml keyframes (servo_ops.py OFFICIAL), in kJointIds' order:
// 20 21 22 23 24 | 30 31 32 33 34 | 10 11 12 13 14
const Official kOfficial[] = {
    {"zero", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}},
    {"stand", {0, -0.0873, -0.4579, -0.0049, 0.453, 0.3491, 0.3491, 0, 0, 0, 0, 0.0873, 0.4579, 0.0049, -0.453},
     {1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1}},
    {"sit", {0, 0, -0.5236, 1.0472, 0, 0.5, 1.6, 0, 0, 0, 0, 0, 0.5236, -1.0472, 0},
     {1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1}},
    {"fold", {0, 0, 1.57, 1.57, 0, 1, 1, 0, 0, 0, 0, 0, -1.57, -1.57, 0},
     {1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1}},
};
constexpr f64 kFoldKneeSend = 88 * 3.14159265358979323846 / 180;
}  // namespace

bool official_pose(std::string_view key, f64 rad[kJoints], bool has[kJoints], bool for_send) {
  for (const Official& o : kOfficial) {
    if (key != o.key) continue;
    for (i32 i = 0; i < kJoints; ++i) { rad[i] = o.rad[i]; has[i] = o.has[i]; }
    if (key == "fold" && for_send) { rad[3] = kFoldKneeSend; rad[13] = -kFoldKneeSend; }
    return true;
  }
  return false;
}

/// A difference of two readings within half a turn.
static i32 wrap_turn(i32 d) { d = (d % 4096 + 4096) % 4096; return d >= 2048 ? d - 4096 : d; }

i32 infer_offset_sign(i32 before, i32 after, i32 d_off, i32 slack) {
  if (std::abs(d_off) < 4) return 0;
  const i32 moved = after - before;
  const i32 miss_p = std::abs(moved - d_off), miss_n = std::abs(moved + d_off);
  const i32 s = miss_p <= miss_n ? 1 : -1;   // min() keeps the first of equals: +1
  const i32 mine = s > 0 ? miss_p : miss_n, other = s > 0 ? miss_n : miss_p;
  if (mine > std::max(slack, std::abs(d_off) / 2) || other - mine < std::abs(d_off)) return 0;
  return s;
}

// ---- small reads (the Studio's read_u8 / read_u16 raise when nothing comes) --------------------------
bool ServoOps::read_u8(u8 id, u8 addr, u8& v) {
  Reply r = bus_.read(id, addr, 1);
  if (!r.ok()) return false;
  v = r.params[0];
  return true;
}
bool ServoOps::read_u16(u8 id, u8 addr, u16& v) {
  Reply r = bus_.read(id, addr, 2);
  if (!r.ok()) return false;
  v = static_cast<u16>(r.params[0] | r.params[1] << 8);
  return true;
}
bool ServoOps::read_pos(u8 id, i32& v) {
  u16 raw;
  if (!read_u16(id, kRegPresent, raw)) return false;
  v = sign15(raw);
  return true;
}
bool ServoOps::read_off(u8 id, i32& v) {
  u16 raw;
  if (!read_u16(id, kRegOffset, raw)) return false;
  v = sign15(raw);
  return true;
}
i32 ServoOps::write_off(u8 id, i32 v) { return bus_.write_u16(id, kRegOffset, enc15(v)); }

bool ServoOps::wait_off_change(u8 id, i32 was, i32& off, bool& changed, f64 ms) {
  const f64 end = bus_.wire().now_ms() + ms;
  // (A virtual bus without latency has no time passing: the polls are bounded as well.)
  for (i32 polls = 0;; ++polls) {
    if (!read_off(id, off)) return false;
    if (off != was || bus_.wire().now_ms() >= end || polls >= 64) {
      changed = off != was;
      return true;
    }
  }
}

bool ServoOps::read_phase(u8 id) {
  u8 ph;
  if (!read_u8(id, kRegPhase, ph)) return false;
  speed_unit = (ph & 0x04) ? 1.0 : 50.0;
  max_speed_reg = (ph & 0x08) ? 0 : static_cast<i32>(3000 / speed_unit);
  return true;
}

void ServoOps::release_speed(Span<const u8> ids) {
  if (ids.empty()) return;
  std::vector<std::pair<u8, std::vector<u8>>> acc, spd;
  for (u8 id : ids) {
    acc.push_back({id, {0}});
    spd.push_back({id, le16(enc15(max_speed_reg))});
  }
  bus_.sync_write(kRegAcc, 1, Span<const std::pair<u8, std::vector<u8>>>(acc));
  bus_.sync_write(kRegSpeed, 2, Span<const std::pair<u8, std::vector<u8>>>(spd));
}

// ---- gains and torque -------------------------------------------------------------------------------
std::map<u8, std::vector<u8>> ServoOps::read_gains(Span<const u8> ids) {
  std::vector<Reply> got = bus_.sync_read(ids, kRegTorqueLimit, 4);
  std::map<u8, std::vector<u8>> out;
  for (std::size_t k = 0; k < ids.size; ++k) {
    if (got[k].ok()) { out[ids[k]] = got[k].params; continue; }
    Reply one = bus_.read(ids[k], kRegTorqueLimit, 4);   // the bus drops a packet now and then
    out[ids[k]] = one.ok() ? one.params : std::vector<u8>{};
  }
  return out;
}

std::map<u8, std::string> ServoOps::apply_gains(Span<const u8> ids) {
  std::map<u8, std::string> bad;
  if (ids.empty()) return bad;
  const std::vector<u8> want = gains_bytes(gains);
  std::map<u8, std::vector<u8>> cur = read_gains(ids);
  std::vector<u8> todo;
  for (u8 id : ids) if (cur[id] != want) todo.push_back(id);
  for (i32 round = 0; round < 2 && !todo.empty(); ++round) {
    std::vector<std::pair<u8, std::vector<u8>>> v;
    for (u8 id : todo) v.push_back({id, want});
    bus_.sync_write(kRegTorqueLimit, 4, Span<const std::pair<u8, std::vector<u8>>>(v));
    for (auto& [id, b] : read_gains(Span<const u8>(todo))) cur[id] = b;
    std::vector<u8> still;
    for (u8 id : todo) if (cur[id] != want) still.push_back(id);
    todo = still;
  }
  for (u8 id : ids) {
    if (cur[id] == want) continue;
    bad[id] = cur[id].empty() ? "P/D/limit unreadable (registers 48-51 did not answer)"
                              : "P/D/limit do not take: wrote " + gains_text(want) + ", read back " + gains_text(cur[id]);
  }
  return bad;
}

std::map<u8, std::string> ServoOps::check_gains(Span<const u8> ids) {
  std::map<u8, std::string> differ;
  if (ids.empty()) return differ;
  const std::vector<u8> want = gains_bytes(gains);
  for (auto& [id, b] : read_gains(ids))
    if (!b.empty() && b != want)
      differ[id] = "already holding with " + gains_text(b) + ", the main program's are " + gains_text(want) +
                   ": left as it is (changing P under load drops the joint); release and hold again to change it";
  return differ;
}

TorqueResult ServoOps::torque_on_aligned(Span<const u8> ids) {
  TorqueResult res;
  if (halted) {
    for (u8 id : ids) res.bad[id] = "everything was released: hold again by hand first";
    return res;
  }
  std::vector<Reply> tq = bus_.sync_read(ids, kRegTorque, 1);
  std::vector<u8> already, need;
  for (std::size_t k = 0; k < ids.size; ++k) (tq[k].ok() && tq[k].params[0] == 1 ? already : need).push_back(ids[k]);
  for (auto& [id, why] : apply_gains(Span<const u8>(need))) res.bad[id] = why + ", torque not switched on";
  res.differ = check_gains(Span<const u8>(already));
  std::vector<u8> left;
  for (u8 id : need) if (!res.bad.count(id)) left.push_back(id);
  std::vector<ServoState> st;
  std::vector<std::pair<u8, bool>> got;
  if (!left.empty()) got = bus_.states(Span<const u8>(left), st);
  std::vector<u8> aligned;
  for (std::size_t k = 0; k < left.size(); ++k) {
    const u8 id = left[k];
    if (!got[k].second) { res.bad[id] = "position unreadable, torque not switched on (it might run to an old goal)"; continue; }
    const i32 p = st[k].pos;
    i32 back = 0;
    bool done = false, failed = false;
    for (i32 attempt = 0; attempt < 2; ++attempt) {
      bus_.write_u16(id, kRegGoal, enc15(p));
      u16 g;
      if (!read_u16(id, kRegGoal, g)) { failed = true; break; }
      back = sign15(g);
      if (back == p) { done = true; break; }
    }
    if (done) aligned.push_back(id);
    else res.bad[id] = failed ? "goal write failed, torque not switched on"
                              : "goal written " + std::to_string(p) + " read back " + std::to_string(back) + ", torque not switched on";
  }
  res.on = already;
  for (u8 id : aligned) res.on.push_back(id);
  if (!res.on.empty() && !halted) {
    std::vector<std::pair<u8, std::vector<u8>>> v;
    for (u8 id : res.on) v.push_back({id, {1}});
    bus_.sync_write(kRegTorque, 1, Span<const std::pair<u8, std::vector<u8>>>(v));
    armed.insert(res.on.begin(), res.on.end());
  }
  return res;
}

void ServoOps::torque_off(Span<const u8> ids) {
  std::vector<std::pair<u8, std::vector<u8>>> v;
  for (u8 id : ids) { v.push_back({id, {0}}); armed.erase(id); }
  bus_.sync_write(kRegTorque, 1, Span<const std::pair<u8, std::vector<u8>>>(v));
}

std::map<u8, std::string> ServoOps::one_turn(Span<const u8> ids) {
  std::map<u8, std::string> bad;
  std::vector<u8> limp;
  const std::vector<Reply> on = bus_.sync_read(ids, kRegTorque, 1);
  // (one that holds stands where its goal is; one that does not say is left to torque_on_aligned, which reads it before it writes)
  for (std::size_t k = 0; k < ids.size; ++k) if (!on[k].ok() || on[k].params.empty() || on[k].params[0] != 1) limp.push_back(ids[k]);
  for (u8 id : limp) {
    for (i32 attempt = 0;; ++attempt) {
      i32 pos = 0;
      const Reply lim = bus_.read(id, kRegMinAngle, 4);
      if (!read_pos(id, pos) || !lim.ok() || lim.params.size() < 4) {
        if (attempt < 2) continue;
        bad[id] = "position unreadable, torque not switched on (it might run to an old goal)";
        break;
      }
      const i32 low = lim.params[0] | lim.params[1] << 8, high = lim.params[2] | lim.params[3] << 8;
      if ((low == 0 && high == 0) || (pos >= low && pos <= high)) break;
      if (attempt >= 2) {
        bad[id] = "it stands at " + std::to_string(pos) + ", outside the turn it can hold (" + std::to_string(low) + " to " + std::to_string(high) + "): turn it back by hand";
        break;
      }
      bus_.reset_turns(id);
      bus_.wire().sleep_ms(20);
    }
  }
  return bad;
}

TorqueResult ServoOps::hold(Span<const u8> ids) {
  const std::map<u8, std::string> outside = one_turn(ids);
  std::vector<u8> can;
  for (u8 id : ids) if (!outside.count(id)) can.push_back(id);
  // where the limp ones stand: they have to be there still when they hold
  std::map<u8, i32> stood;
  {
    const std::vector<Reply> on = bus_.sync_read(Span<const u8>(can), kRegTorque, 1);
    std::vector<ServoState> st;
    const std::vector<std::pair<u8, bool>> got = bus_.states(Span<const u8>(can), st);
    for (std::size_t k = 0; k < can.size(); ++k)
      if (got[k].second && !(on[k].ok() && !on[k].params.empty() && on[k].params[0] == 1)) stood[can[k]] = st[k].pos;
  }
  TorqueResult res = hold_confirmed(Span<const u8>(can));
  for (const auto& [id, why] : outside) res.bad[id] = why;
  std::vector<u8> fresh;
  for (u8 id : res.on) if (stood.count(id)) fresh.push_back(id);
  for (i32 look = 0; look < 5 && !fresh.empty(); ++look) {
    bus_.wire().sleep_ms(20);
    std::vector<ServoState> st;
    const std::vector<std::pair<u8, bool>> got = bus_.states(Span<const u8>(fresh), st);
    std::map<u8, i32> ran;
    for (std::size_t k = 0; k < fresh.size(); ++k)
      if (got[k].second && std::abs(st[k].pos - stood[fresh[k]]) > kRanOff) ran[fresh[k]] = st[k].pos - stood[fresh[k]];
    if (ran.empty()) continue;
    free(Span<const u8>(fresh));
    for (u8 id : fresh) {
      res.on.erase(std::remove(res.on.begin(), res.on.end(), id), res.on.end());
      if (ran.count(id)) res.bad[id] = "it moved by itself by " + std::to_string(static_cast<i32>(std::lround(std::abs(ran[id]) * 360.0 / 4096))) + " degrees when it was switched on, and was let go";
    }
    break;
  }
  return res;
}

TorqueResult ServoOps::hold_confirmed(Span<const u8> ids) {
  TorqueResult res = torque_on_aligned(ids);
  for (i32 attempt = 0; attempt < 3 && !res.on.empty(); ++attempt) {
    std::vector<u8> open;
    const std::vector<Reply> on = bus_.sync_read(Span<const u8>(res.on), kRegTorque, 1);
    for (std::size_t k = 0; k < on.size(); ++k)
      if (!on[k].ok() || on[k].params.empty() || on[k].params[0] != 1) open.push_back(res.on[k]);
    if (open.empty()) return res;
    auto drop = [&](u8 id) { res.on.erase(std::remove(res.on.begin(), res.on.end(), id), res.on.end()); };
    if (attempt == 2) {
      for (u8 id : open) { res.bad[id] = "it does not say that its torque is on"; drop(id); }
      return res;
    }
    // (once more from where it is now: a joint that stayed limp has sunk since its goal was set)
    const TorqueResult again = torque_on_aligned(Span<const u8>(open));
    for (const auto& [id, why] : again.bad) { res.bad[id] = why; drop(id); }
  }
  return res;
}

std::vector<u8> ServoOps::free(Span<const u8> ids) {
  std::vector<u8> open(ids.begin(), ids.end());
  for (i32 attempt = 0; attempt < 3 && !open.empty(); ++attempt) {
    torque_off(Span<const u8>(open));
    std::vector<u8> still;
    const std::vector<Reply> on = bus_.sync_read(Span<const u8>(open), kRegTorque, 1);
    for (std::size_t k = 0; k < on.size(); ++k)
      if (!on[k].ok() || on[k].params.empty() || on[k].params[0] != 0) still.push_back(open[k]);
    open = still;
  }
  armed.insert(open.begin(), open.end());   // (what does not confirm counts as holding: the guard goes on watching it)
  return open;
}

bool ServoOps::gains_then_torque(u8 id, std::vector<std::string>& trail, const char* label) {
  const u8 one[] = {id};
  std::map<u8, std::string> bad = apply_gains(Span<const u8>(one));
  if (!bad.empty()) {
    trail.push_back("x " + bad[id] + ", torque not restored");
    return false;
  }
  trail.push_back(std::string(label) + ack(bus_.write_u8(id, kRegTorque, 1)));
  return true;
}

// ---- moves --------------------------------------------------------------------------------------------
void ServoOps::goal(u8 id, i32 pos) { bus_.write_u16(id, kRegGoal, enc15(clampi(pos, 0, 4095))); }

std::vector<u8> ServoOps::goals_verify(Goals want, i32* attempts) {
  for (auto& [id, p] : want) p = clampi(p, 0, 4095);
  i32 attempt = 0;
  for (attempt = 0; attempt < 4; ++attempt) {
    std::vector<std::pair<u8, std::vector<u8>>> v;
    std::vector<u8> ids;
    for (auto& [id, p] : want) { v.push_back({id, le16(p)}); ids.push_back(id); }
    bus_.sync_write(kRegGoal, 2, Span<const std::pair<u8, std::vector<u8>>>(v));
    bus_.wire().sleep_ms(20);
    std::vector<ServoState> st;
    std::vector<std::pair<u8, bool>> got = bus_.states(Span<const u8>(ids), st);
    Goals still;
    for (std::size_t k = 0; k < ids.size(); ++k)
      if (!got[k].second || (st[k].goal & 0xFFFF) != want[k].second) still.push_back(want[k]);
    want = still;
    if (want.empty()) break;
  }
  if (attempts) *attempts = attempt < 4 ? attempt + 1 : 4;
  std::vector<u8> missing;
  for (auto& [id, p] : want) missing.push_back(id);
  return missing;
}

void ServoOps::profile(const Goals& want, f64 seconds, i32 acc) {
  acc = clampi(acc, 1, 254);
  std::vector<u8> ids;
  for (auto& [id, p] : want) ids.push_back(id);
  std::vector<ServoState> st;
  std::vector<std::pair<u8, bool>> got = bus_.states(Span<const u8>(ids), st);
  std::vector<std::pair<u8, std::vector<u8>>> items;
  for (std::size_t k = 0; k < ids.size(); ++k) {
    const i32 p = want[k].second;
    const i32 cur = got[k].second ? st[k].pos : p;
    const f64 sps = std::abs(p - cur) / std::max(0.2, seconds);
    const i32 reg = sps > 0 ? clampi(pyround(sps / speed_unit), 1, 32767) : 1;
    std::vector<u8> b = {static_cast<u8>(acc)};
    for (u8 x : le16(enc15(p))) b.push_back(x);
    b.push_back(0); b.push_back(0);
    for (u8 x : le16(enc15(reg))) b.push_back(x);
    items.push_back({ids[k], b});
  }
  bus_.sync_write(kRegAcc, 7, Span<const std::pair<u8, std::vector<u8>>>(items));
  for (u8 id : ids) stream_last.erase(id);
}

void ServoOps::stream(const Goals& want, f64 dt) {
  std::vector<u8> fresh;
  for (auto& [id, p] : want) if (!stream_last.count(id)) fresh.push_back(id);
  if (!fresh.empty()) {
    std::vector<ServoState> st;
    std::vector<std::pair<u8, bool>> got = bus_.states(Span<const u8>(fresh), st);
    for (std::size_t k = 0; k < fresh.size(); ++k) {
      i32 w = 0;
      for (auto& [id, p] : want) if (id == fresh[k]) w = p;
      stream_last[fresh[k]] = got[k].second ? st[k].pos : w;
    }
  }
  std::vector<std::pair<u8, std::vector<u8>>> items;
  for (auto& [id, p] : want) {
    const f64 sps = std::abs(p - stream_last[id]) / dt * 1.2;
    const i32 reg = clampi(pyround(sps / speed_unit), 3, 32767);
    std::vector<u8> b = {0};
    for (u8 x : le16(enc15(p))) b.push_back(x);
    b.push_back(0); b.push_back(0);
    for (u8 x : le16(enc15(reg))) b.push_back(x);
    items.push_back({id, b});
    stream_last[id] = p;
  }
  bus_.sync_write(kRegAcc, 7, Span<const std::pair<u8, std::vector<u8>>>(items));
}

void ServoOps::finish_move(const Goals& goals) {
  if (halted) return;
  goals_verify(goals);
  std::vector<u8> ids;
  for (auto& [id, p] : goals) ids.push_back(id);
  release_speed(Span<const u8>(ids));
  for (u8 id : ids) stream_last.erase(id);
}

void ServoOps::stop(Span<const u8> present) {
  std::vector<ServoState> st;
  std::vector<std::pair<u8, bool>> got = bus_.states(present, st);
  Goals g;
  for (std::size_t k = 0; k < got.size(); ++k) if (got[k].second) g.push_back({got[k].first, st[k].pos});
  if (!g.empty() && !halted) goals_verify(g);
}

Goals ServoOps::official_goals(std::string_view key, const Calibration& cal) {
  Goals out;
  f64 rad[kJoints];
  bool has[kJoints];
  if (!official_pose(key, rad, has, true)) return out;
  for (i32 i = 0; i < kJoints; ++i) {
    if (!has[i]) continue;
    // the calibration's zero, as the controller reads and commands the joint (rad_to_raw): a pose and the
    // controller mean the same angle, also for a joint whose zero is not at 2048
    const JointCalibration* j = cal.joint(kJointIds[i]);
    out.push_back({kJointIds[i], pyround(j ? rad_to_raw(*j, rad[i]) : 2048 - rad[i] * 4096 / kTau)});
  }
  return out;
}

// ---- the zero calibration --------------------------------------------------------------------------
ServoBackup ServoOps::backup(u8 id) {
  ServoBackup b;
  Reply ver = bus_.read(id, 0, 5);
  u16 off;
  if (!ver.ok() || !read_u16(id, kRegOffset, off) || !read_pos(id, b.pos) || !read_u8(id, kRegTorque, b.torque) ||
      !read_u8(id, kRegLock, b.lock)) {
    b.error = "unreadable";
    return b;
  }
  b.offset = off;
  b.firmware = std::to_string(ver.params[0]) + "." + std::to_string(ver.params[1]);
  b.ok = true;
  return b;
}

i32 ServoOps::probe_offset_sign(u8 id) {
  if (offset_sign != 0) return offset_sign;
  i32 o0, r0, r1, off;
  bool changed;
  if (!read_off(id, o0) || !read_pos(id, r0)) return 0;
  if (std::abs(o0 + 1) > kOffsetLimit) return 0;
  bus_.unlock(id);
  write_off(id, o0 + 1);
  const bool read = wait_off_change(id, o0, off, changed) && read_pos(id, r1);
  // Whatever came of it: the offset as it was, read back, and the EEPROM locked again.
  bool back = false;
  for (i32 n = 0; n < 3 && !back; ++n) {
    write_off(id, o0);
    back = wait_off_change(id, o0 + 1, off, changed) && off == o0;
  }
  bus_.lock(id);
  probe_open = back ? "" : "servo " + std::to_string(id) + " did not take back its offset (" + std::to_string(o0) + ") after the direction was tried";
  if (!read || !back || r1 == r0) return 0;
  offset_sign = r1 > r0 ? 1 : -1;
  return offset_sign;
}

i32 ServoOps::calibrate_by_offset(u8 id, i32 target, std::vector<std::string>& trail, i32& pos, i32& off) {
  i32 o0, r0;
  if (!read_off(id, o0) || !read_pos(id, r0)) return -1;
  pos = r0;
  off = o0;
  i32 result = 0;
  const i32 signs[2] = {offset_sign ? offset_sign : 1, -1};
  for (i32 k = 0; k < (offset_sign ? 1 : 2); ++k) {
    const i32 cand = o0 + signs[k] * (target - r0);
    if (std::abs(cand) > kOffsetLimit) { trail.push_back("offset " + std::to_string(cand) + " out of range, skipped"); continue; }
    write_off(id, cand);
    bool changed;
    if (!wait_off_change(id, off, off, changed) || !read_pos(id, pos)) { result = -1; break; }
    trail.push_back("offset " + std::to_string(cand) + " -> reading " + std::to_string(pos));
    if (std::abs(pos - target) <= kCalibTolerance) { result = 1; break; }
  }
  if (result != 1 && off != o0) {   // the Studio's finally: the old offset back
    write_off(id, o0);
    bool changed;
    if (wait_off_change(id, off, off, changed)) trail.push_back("no luck, offset restored to " + std::to_string(o0));
  }
  return result;
}

CalibResult ServoOps::calibrate_one(u8 id, const ServoBackup& before, i32 target) {
  CalibResult r;
  r.target = target;
  std::vector<std::string>& trail = r.trail;
  const bool was_on = before.torque == 1;
  std::string step = "speed limit";
  bool gains_bad = false;
  i32 off = 0, o_before = 0, post = 0;
  auto fail = [&](const std::string& why) {
    r.ok = false;
    r.why = "stuck at \"" + step + "\": " + why;
    trail.push_back("x " + r.why);
  };
  [&] {
    bus_.write_u8(id, kRegAcc, 10);   // if anything is judged wrong, the joint moves slowly
    bus_.write_u16(id, kRegSpeed, enc15(200));
    step = "unlock";
    trail.push_back("unlock" + ack(bus_.unlock(id)));
    step = "read the present position";
    if (!read_pos(id, r.pre)) return fail("no answer");
    r.has_pre = true;
    if (!read_off(id, o_before)) return fail("no answer");
    if (was_on) {
      step = "torque off";
      bus_.write_u8(id, kRegTorque, 0);
      u8 t;
      if (!read_u8(id, kRegTorque, t)) return fail("no answer");
      if (t != 0) {
        bus_.write_u8(id, kRegTorque, 0);
        if (!read_u8(id, kRegTorque, t)) return fail("no answer");
        if (t != 0) return fail("the torque does not switch off (reads back not 0), not going on");
      }
      trail.push_back("torque off ok");
    }
    post = r.pre;
    if (was_on && !read_pos(id, post)) return fail("no answer");
    step = "0x0B position calibration";
    trail.push_back("0x0B->" + std::to_string(target) + ack(bus_.calibrate_to(id, target)));
    step = "offset changed?";
    bool changed = false;
    if (!wait_off_change(id, o_before, off, changed)) return fail("no answer");
    if (!read_pos(id, r.pos)) return fail("no answer");
    r.has_pos = true;
    r.ok = changed || std::abs(r.pre - target) <= kCalibTolerance;
    if (!r.ok) {
      step = "fallback: offset register 31";
      trail.push_back("0x0B left the offset as it was, writing the offset");
      const i32 by = calibrate_by_offset(id, target, trail, r.pos, off);
      r.method = "offset 31";
      if (by < 0) return fail("no answer");
      r.ok = by == 1;
    }
    if (r.ok) {
      step = "droop made good";
      i32 sign = offset_sign;
      if (sign == 0) {
        sign = infer_offset_sign(post, r.pos, off - o_before);
        if (sign != 0) {
          offset_sign = sign;
          trail.push_back(std::string("offset direction from this calibration: reading = raw ") + (sign > 0 ? "+" : "-") + " offset");
        }
      }
      if (sign == 0) {
        r.droop = 0;   // a wrong guess would double the error
        if (std::abs(r.pre - r.pos) > kDroopTolerance) trail.push_back("offset direction unknown, droop not made good");
      } else {
        r.droop = r.pre - target + sign * (off - o_before);
      }
      if (std::abs(r.droop) > kDroopTolerance && std::abs(off - sign * r.droop) <= kOffsetLimit) {
        write_off(id, off - sign * r.droop);
        if (!wait_off_change(id, off, off, changed)) return fail("no answer");
        if (!read_pos(id, r.pos)) return fail("no answer");
        trail.push_back("drooped " + std::to_string(r.droop) + " steps with the torque off, offset " + std::to_string(-sign * r.droop) + " more");
      } else if (std::abs(r.droop) > kDroopTolerance) {
        trail.push_back("drooped " + std::to_string(r.droop) + " steps, out of range: not made good");
      }
      // That the offset changed is not yet that it is right: from where the joint stood before the torque went, the offset
      // now read back has to make `target` (one turn is 4096). Without that it is not calibrated, and gets its offset back.
      // (which way it counts can stay unknown only where it hardly changed: then the joint stood right before)
      const i32 left = offset_sign ? wrap_turn(r.pre + offset_sign * (off - o_before) - target)
                       : std::abs(off - o_before) < 4 ? wrap_turn(r.pre - target) : wrap_turn(off - o_before);
      if (std::abs(left) > kDroopTolerance + kCalibTolerance) {
        write_off(id, o_before);
        const bool back = wait_off_change(id, off, off, changed) && off == o_before;
        read_pos(id, r.pos);
        return fail("its offset leaves " + std::to_string(left) + " steps" + (offset_sign ? "" : " (which way it counts is not known)") +
                    (back ? ", the old one is back" : ", and the old one did not read back"));
      }
    }
    step = "goal";
    trail.push_back("goal " + std::to_string(r.pos) + ack(bus_.write_u16(id, kRegGoal, enc15(r.pos))));
    if (was_on && !halted) {
      step = "P/D/limit and torque on";
      gains_bad = !gains_then_torque(id, trail, "torque on");
    }
    if (!r.ok) r.why = "neither 0x0B nor the offset moved the offset (still " + std::to_string(o_before) + "), reading " +
                       std::to_string(r.pos) + " is not " + std::to_string(target);
  }();
  // finally: the goal onto the reading, the torque as it was (unless released), locked, speed released
  {
    i32 p;
    u8 t = 0;
    if (read_pos(id, p)) {
      bus_.write_u16(id, kRegGoal, enc15(p));
      if (was_on && !halted && !gains_bad) {
        if (read_u8(id, kRegTorque, t)) { if (t != 1) gains_then_torque(id, trail, "torque restored"); }
        else trail.push_back("x finishing: no answer");
      }
    } else {
      trail.push_back("x finishing (goal / torque): no answer");
    }
    bus_.lock(id);
    u8 locked;
    if (read_u8(id, kRegLock, locked)) trail.push_back(locked == 1 ? "locked ok" : "lock reads back " + std::to_string(locked));
    else trail.push_back("x lock: no answer");
    const u8 one[] = {id};
    release_speed(Span<const u8>(one));
  }
  return r;
}

ServoOps::Calibrated ServoOps::calibrate(Span<const u8> ids, i32 target) {
  Calibrated res;
  for (u8 id : ids) { res.backups[id] = backup(id); res.order.push_back(id); }
  u8 probe = ids.size ? ids[0] : 0;
  for (u8 id : ids) if (res.backups[id].ok) { probe = id; break; }
  if (ids.size) probe_offset_sign(probe);
  for (u8 id : ids) {
    if (!probe_open.empty()) { res.bad[id] = probe_open; continue; }
    if (halted) { res.bad[id] = "everything was released: the rest were not calibrated"; continue; }
    if (!res.backups[id].ok) { res.bad[id] = "unreadable for the backup, not touched"; continue; }
    CalibResult c = calibrate_one(id, res.backups[id], target);
    if (!c.ok) { res.bad[id] = c.why; continue; }
    res.ok.push_back(id);
    const f64 deg = (target - c.pre) * 360.0 / 4096;
    if (std::fabs(deg) > kCalibBigDeg) res.big_deg[id] = deg;
  }
  if (!res.ok.empty() && !halted) res.hold = torque_on_aligned(Span<const u8>(res.ok));
  return res;
}

bool ServoOps::undo_one(u8 id, u16 offset, std::string* why) {
  std::vector<std::string> trail;
  std::string step = "read the state";
  bool on = false, gains_bad = false, good = false;
  auto fail = [&](const std::string& w) { if (why) *why = "stuck at \"" + step + "\": " + w; };
  [&] {
    u8 t;
    u16 off0, off1;
    i32 p0, p1;
    if (!read_u8(id, kRegTorque, t)) return fail("no answer");
    on = t == 1;
    if (!read_u16(id, kRegOffset, off0) || !read_pos(id, p0)) return fail("no answer");
    if (on) {
      step = "torque off";
      bus_.write_u8(id, kRegTorque, 0);
      if (!read_u8(id, kRegTorque, t)) return fail("no answer");
      if (t != 0) {
        bus_.write_u8(id, kRegTorque, 0);
        if (!read_u8(id, kRegTorque, t)) return fail("no answer");
        if (t != 0) return fail("the torque does not switch off, the offset is not written");
      }
    }
    step = "unlock";
    bus_.unlock(id);
    step = "write the offset";
    bus_.write_u16(id, kRegOffset, offset);
    step = "read back";
    i32 off;
    bool changed;
    if (!wait_off_change(id, sign15(off0), off, changed)) return fail("no answer");
    if (!read_u16(id, kRegOffset, off1) || !read_pos(id, p1)) return fail("no answer");
    step = "goal";
    bus_.write_u16(id, kRegGoal, enc15(p1));
    if (on && !halted) {
      step = "P/D/limit and torque on";
      gains_bad = !gains_then_torque(id, trail, "torque on");
    }
    good = off1 == offset;
    if (!good && why) *why = "offset written " + std::to_string(offset) + ", read back " + std::to_string(off1);
  }();
  i32 p;
  if (read_pos(id, p)) {
    bus_.write_u16(id, kRegGoal, enc15(p));
    u8 t;
    if (on && !halted && !gains_bad && read_u8(id, kRegTorque, t) && t != 1) gains_then_torque(id, trail, "torque restored");
  }
  bus_.lock(id);
  return good;
}

// ---- the bus ----------------------------------------------------------------------------------------
std::vector<u8> ServoOps::scan(Span<const u8> ids) {
  std::vector<u8> found;
  for (u8 id : ids) if (bus_.ping(id) >= 0) found.push_back(id);
  return found;
}

std::vector<Found> ServoOps::find(i32 from, i32 to) {
  std::vector<Found> out;
  for (i32 i = from; i <= to; ++i) {
    const u8 id = static_cast<u8>(i);
    if (bus_.ping(id) < 0) continue;
    Found f;
    f.id = id;
    f.imu = id == kImuId;
    Reply r = bus_.read(id, 0, 5);
    if (r.ok()) {
      f.versions = true;
      f.fw[0] = r.params[0]; f.fw[1] = r.params[1];
      f.model[0] = r.params[3]; f.model[1] = r.params[4];
    }
    out.push_back(f);
  }
  return out;
}

std::vector<u8> ServoOps::dump(u8 id, std::string* why) {
  std::vector<u8> raw;
  for (i32 start = 0; start < kTableEnd; start += 10) {
    const i32 n = std::min(10, kTableEnd - start);
    for (i32 attempt = 0; attempt < 4; ++attempt) {
      Reply r = bus_.read(id, static_cast<u8>(start), static_cast<u8>(n));
      if (r.ok()) { raw.insert(raw.end(), r.params.begin(), r.params.end()); break; }
      if (attempt == 3) {
        if (why) *why = "dump at address " + std::to_string(start) + ": " + (r.why.empty() ? "no answer" : r.why);
        return {};
      }
      bus_.wire().sleep_ms(10);
    }
  }
  return raw;
}

bool ServoOps::write_reg(u8 id, u8 addr, i32 size, i32 value, bool unlock, i32* old_value, i32* new_value, std::string* why) {
  if (halted) { if (why) *why = "everything was released: hold again by hand first"; return false; }
  if (addr == kRegTorque) { if (why) *why = "the torque has its own switch"; return false; }
  if ((size != 1 && size != 2) || addr > 86) { if (why) *why = "address 0-86, 1 or 2 bytes"; return false; }
  auto rd = [&](i32& v) {
    if (size == 1) { u8 b; if (!read_u8(id, addr, b)) return false; v = b; return true; }
    u16 w; if (!read_u16(id, addr, w)) return false; v = w; return true;
  };
  i32 old_v, new_v;
  if (!rd(old_v)) { if (why) *why = "no answer"; return false; }
  if (unlock) bus_.unlock(id);
  if (size == 1) bus_.write_u8(id, addr, static_cast<u8>(value & 0xFF));
  else bus_.write_u16(id, addr, static_cast<u16>(value & 0xFFFF));
  if (unlock) bus_.lock(id);
  if (!rd(new_v)) { if (why) *why = "no answer"; return false; }
  if (old_value) *old_value = old_v;
  if (new_value) *new_value = new_v;
  return new_v == (value & (size == 1 ? 0xFF : 0xFFFF));
}

void ServoOps::reboot(u8 id) {
  bus_.write_u8(id, kRegTorque, 0);
  bus_.reboot(id);
}

bool ServoOps::set_id(u8 old_id, u8 new_id, std::string* why) {
  if (halted) { if (why) *why = "everything was released: hold again by hand first"; return false; }
  if (new_id > 253) { if (why) *why = "the new id is 0-253"; return false; }
  if (old_id == kImuId || new_id == kImuId) { if (why) *why = "200 is the IMU board's id on the bus: not changed, and no servo gets it"; return false; }
  if (bus_.ping(old_id) < 0) { if (why) *why = "no " + std::to_string(old_id) + " on the bus: find the servos to see its id"; return false; }
  if (new_id != old_id && bus_.ping(new_id) >= 0) { if (why) *why = "id " + std::to_string(new_id) + " is taken: two servos would share it"; return false; }
  const bool ok = bus_.set_id(old_id, new_id);
  if (!ok && why) *why = "the new id does not answer a ping";
  return ok;
}

}  // namespace kern::robot
