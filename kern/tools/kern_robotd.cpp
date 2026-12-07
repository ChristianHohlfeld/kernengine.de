// kern_robotd: the real Micro Duck in Kern Studio (docs/roboter.md). Runs on the duck's Radxa, owns its
// servo bus (the URT-2 / the board's UART at 1 Mbit/s), and serves Kern Studio and a WebSocket on the
// same origin: the Studio's "Roboter" panel (kern/web/studio/robot.mjs) speaks to it.
//
//   kern_robotd [--port /dev/ttyUSB0] [--virtual] [--http 8080] [--web <dir>] [--state <dir>]
//               [--calibration /etc/robot/feetech-ft5/hd1910-calibration.toml]
//
// What it does on the bus is kern::robot's (src/robot): the replica Studio's servo page, packet for packet
// (ServoOps), the runtime's tick (one sync read of the IMU board and the servos). --virtual puts the
// replica's HD-1910 simulator (VirtualBus) behind it instead of a port: the Studio works the same.
//
// The WebSocket (/robot/ws) carries JSON: {"seq": n, "op": "...", ...} -> {"seq": n, "ok": true, ...}
// or {"seq": n, "ok": false, "error": "..."}; and, while a page asked for it, {"t": "state", ...} at
// 20 Hz. The operations are the Studio's (servo_ops.py handle) plus Kern's: hello, telemetry,
// calibration, save_calibration, estop, joints (goals in model radians, the Lehrer's puppet).
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "kern/core/json.h"
#include "kern/game/walker_policy.h"
#include "kern/robot/robot.h"

using namespace kern;
using namespace kern::robot;
using json::Value;

namespace {

f64 mono_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

// ---- the serial port ------------------------------------------------------------------------------
class SerialPort : public Transport {
 public:
  bool open_port(const std::string& path, std::string& why) {
    fd_ = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) { why = path + ": " + std::strerror(errno); return false; }
    termios t{};
    if (tcgetattr(fd_, &t) != 0) { why = path + ": not a serial port"; return false; }
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~(CSTOPB | PARENB | CRTSCTS);
    cfsetispeed(&t, B1000000);
    cfsetospeed(&t, B1000000);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(fd_, TCSANOW, &t) != 0) { why = path + ": 1 Mbit/s not accepted"; return false; }
    tcflush(fd_, TCIOFLUSH);
    return true;
  }
  void reset_input() override { tcflush(fd_, TCIFLUSH); }
  void write(Span<const u8> bytes) override {
    std::size_t at = 0;
    while (at < bytes.size) {
      const ssize_t k = ::write(fd_, bytes.data + at, bytes.size - at);
      if (k > 0) { at += static_cast<std::size_t>(k); continue; }
      if (k < 0 && errno != EAGAIN && errno != EINTR) return;
      pollfd p{fd_, POLLOUT, 0};
      poll(&p, 1, 5);
    }
    tcdrain(fd_);
  }
  i32 read(u8* out, i32 n, i32 timeout_us) override {
    i32 got = 0;
    const f64 end = mono_ms() + timeout_us / 1000.0;
    while (got < n) {
      const ssize_t k = ::read(fd_, out + got, static_cast<std::size_t>(n - got));
      if (k > 0) { got += static_cast<i32>(k); continue; }
      const f64 left = end - mono_ms();
      if (left <= 0) break;
      pollfd p{fd_, POLLIN, 0};
      poll(&p, 1, static_cast<int>(std::ceil(left)));
    }
    return got;
  }
  void sleep_ms(f64 ms) override {
    timespec t{static_cast<time_t>(ms / 1000), static_cast<long>(std::fmod(ms, 1000.0) * 1e6)};
    nanosleep(&t, nullptr);
  }
  f64 now_ms() override { return mono_ms(); }

 private:
  int fd_ = -1;
};

// ---- SHA-1 and base64 (the WebSocket handshake) --------------------------------------------------------
std::string sha1(const std::string& msg) {
  u32 h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::string m = msg;
  const u64 bits = static_cast<u64>(msg.size()) * 8;
  m += static_cast<char>(0x80);
  while (m.size() % 64 != 56) m += '\0';
  for (int i = 7; i >= 0; --i) m += static_cast<char>((bits >> (i * 8)) & 0xFF);
  auto rol = [](u32 v, int s) { return (v << s) | (v >> (32 - s)); };
  for (std::size_t c = 0; c < m.size(); c += 64) {
    u32 w[80];
    for (int i = 0; i < 16; ++i)
      w[i] = static_cast<u32>(static_cast<u8>(m[c + i * 4])) << 24 | static_cast<u32>(static_cast<u8>(m[c + i * 4 + 1])) << 16 |
             static_cast<u32>(static_cast<u8>(m[c + i * 4 + 2])) << 8 | static_cast<u8>(m[c + i * 4 + 3]);
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    u32 a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      u32 f, k;
      if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999; }
      else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDC; }
      else { f = b ^ cc ^ d; k = 0xCA62C1D6; }
      const u32 t = rol(a, 5) + f + e + k + w[i];
      e = d; d = cc; cc = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e;
  }
  std::string out;
  for (u32 v : h) for (int i = 3; i >= 0; --i) out += static_cast<char>((v >> (i * 8)) & 0xFF);
  return out;
}
std::string base64(const std::string& in) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  std::size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const u32 v = static_cast<u8>(in[i]) << 16 | static_cast<u8>(in[i + 1]) << 8 | static_cast<u8>(in[i + 2]);
    out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
  }
  if (i + 1 == in.size()) {
    const u32 v = static_cast<u8>(in[i]) << 16;
    out += t[v >> 18]; out += t[(v >> 12) & 63]; out += "==";
  } else if (i + 2 == in.size()) {
    const u32 v = static_cast<u8>(in[i]) << 16 | static_cast<u8>(in[i + 1]) << 8;
    out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += '=';
  }
  return out;
}

bool read_file(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::stringstream s;
  s << f.rdbuf();
  out = s.str();
  return true;
}
bool write_file_atomic(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << text;
    if (!f) return false;
  }
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}
void mkdirs(const std::string& path) {
  for (std::size_t i = 1; i <= path.size(); ++i)
    if (i == path.size() || path[i] == '/') ::mkdir(path.substr(0, i).c_str(), 0755);
}

// ---- clients ------------------------------------------------------------------------------------------
struct Client {
  int fd = -1;
  std::string in, out;
  bool ws = false, closing = false, telemetry = false;
};

const char* mime(const std::string& path) {
  auto ends = [&](const char* e) { const std::size_t n = std::strlen(e); return path.size() >= n && path.compare(path.size() - n, n, e) == 0; };
  if (ends(".html")) return "text/html; charset=utf-8";
  if (ends(".mjs") || ends(".js")) return "text/javascript; charset=utf-8";
  if (ends(".css")) return "text/css; charset=utf-8";
  if (ends(".wasm")) return "application/wasm";
  if (ends(".json")) return "application/json";
  if (ends(".svg")) return "image/svg+xml";
  if (ends(".png")) return "image/png";
  if (ends(".onnx")) return "application/octet-stream";
  return "application/octet-stream";
}

std::string ws_frame(const std::string& text, u8 opcode = 1) {
  std::string f;
  f += static_cast<char>(0x80 | opcode);
  if (text.size() < 126) f += static_cast<char>(text.size());
  else if (text.size() < 65536) { f += static_cast<char>(126); f += static_cast<char>(text.size() >> 8); f += static_cast<char>(text.size() & 0xFF); }
  else { f += static_cast<char>(127); for (int i = 7; i >= 0; --i) f += static_cast<char>((static_cast<u64>(text.size()) >> (i * 8)) & 0xFF); }
  return f + text;
}

// ---- the daemon ---------------------------------------------------------------------------------------
class Daemon {
 public:
  Transport* wire = nullptr;
  std::unique_ptr<VirtualBus> virt;
  SerialPort serial;
  std::unique_ptr<Bus> bus;
  std::unique_ptr<ServoOps> ops;
  Calibration cal = Calibration::factory();
  std::string cal_path = "/etc/robot/feetech-ft5/hd1910-calibration.toml", cal_note;
  std::string web = ".", state_dir = "/var/lib/kern-robot", port_name;
  bool is_virtual = false;
  std::vector<u8> present = std::vector<u8>(std::begin(kJointIds), std::end(kJointIds));
  ImuDecoder imu{Calibration::factory().imu_mount_quat};
  std::vector<Client> clients;

  // a move under way (the Studio's thread: here ticks of the loop)
  struct Move { bool on = false, stream = false; Goals goals, start; f64 t0 = 0, seconds = 0; };
  Move move;

  void load_calibration() {
    std::string text, why;
    if (!read_file(cal_path, text)) { cal_note = "no calibration file at " + cal_path + ": the factory one (2048, -1, not calibrated)"; return; }
    Calibration c;
    if (!parse_calibration(text, c, &why)) { cal_note = cal_path + ": " + why + " - the factory one is used"; return; }
    cal = c;
    imu = ImuDecoder(cal.imu_mount_quat);
    cal_note = cal_path;
  }

  Value joint_rows(const std::vector<std::pair<u8, bool>>& got, const std::vector<ServoState>& st, const std::vector<Reply>& tq) {
    Value rows = Value::array();
    for (std::size_t k = 0; k < got.size(); ++k) {
      Value r = Value::object();
      const u8 id = got[k].first;
      r.set("id", static_cast<i32>(id));
      const JointCalibration* j = cal.joint(id);
      if (j) r.set("joint", j->name);
      if (!got[k].second) { r.set("at", false); rows.push(std::move(r)); continue; }
      const ServoState& s = st[k];
      r.set("at", true);
      r.set("pos", s.pos); r.set("goal", s.goal); r.set("speed", s.speed); r.set("load", s.load);
      r.set("current_ma", s.current_ma); r.set("volt", s.volt); r.set("temp", static_cast<i32>(s.temp));
      r.set("status", static_cast<i32>(s.status)); r.set("err", static_cast<i32>(s.err));
      if (k < tq.size() && tq[k].ok()) r.set("torque", static_cast<i32>(tq[k].params[0]));
      if (j) r.set("rad", raw_to_rad(*j, s.pos));
      rows.push(std::move(r));
    }
    return rows;
  }

  /// The state of everything the page shows: one sync read of the IMU board and the servos (56, 15 bytes),
  /// one of the torque switches.
  Value state() {
    std::vector<u8> ids = {kImuId};
    ids.insert(ids.end(), present.begin(), present.end());
    std::vector<Reply> r = bus->sync_read(Span<const u8>(ids), kRegPresent, kStateLen);
    std::vector<Reply> tq = bus->sync_read(Span<const u8>(present), kRegTorque, 1);
    std::vector<std::pair<u8, bool>> got;
    std::vector<ServoState> st;
    for (std::size_t k = 1; k < ids.size(); ++k) {
      got.push_back({ids[k], r[k].ok()});
      st.push_back(r[k].ok() ? decode_state(r[k].error, Span<const u8>(r[k].params)) : ServoState{});
    }
    Value s = Value::object();
    s.set("t", "state");
    s.set("rows", joint_rows(got, st, tq));
    if (r[0].ok()) {
      ImuData d = imu.decode(r[0].params.data());
      Value im = Value::object();
      Value g = Value::array(), gr = Value::array(), q = Value::array();
      for (int i = 0; i < 3; ++i) { g.push(d.gyro[i]); gr.push(d.gravity[i]); }
      for (int i = 0; i < 4; ++i) q.push(d.quat[i]);
      im.set("gyro", std::move(g)); im.set("gravity", std::move(gr)); im.set("quat", std::move(q));
      im.set("ready", imu.ready());
      s.set("imu", std::move(im));
    }
    s.set("halted", ops->halted);
    s.set("moving", move.on);
    s.set("walking", walk.on);
    if (walk.on) s.set("walk_ticks", static_cast<f64>(walk.ticks));
    if (!walk.ended.empty()) s.set("walk_ended", walk.ended);
    return s;
  }

  static std::vector<u8> ids_of(const Value& v, const std::vector<u8>& fallback) {
    std::vector<u8> out;
    if (v.is_array()) for (const Value& x : v.items()) if (x.is_number() && x.as_number() >= 0 && x.as_number() <= 253) out.push_back(static_cast<u8>(x.as_number()));
    return out.empty() ? fallback : out;
  }
  static Value ids_value(const std::vector<u8>& ids) {
    Value a = Value::array();
    for (u8 id : ids) a.push(static_cast<i32>(id));
    return a;
  }
  template <class M> static Value why_value(const M& m) {
    Value o = Value::object();
    for (auto& [id, w] : m) o.set(std::to_string(id), w);
    return o;
  }

  void start_move(Goals goals, f64 seconds, bool stream, i32 acc) {
    for (auto& [id, p] : goals) p = p < 0 ? 0 : p > 4095 ? 4095 : p;
    move = Move{};
    move.on = true;
    move.stream = stream || seconds <= 0;
    move.goals = goals;
    move.seconds = seconds;
    move.t0 = mono_ms();
    if (!move.stream) {
      ops->profile(goals, seconds, acc);
      return;
    }
    std::vector<u8> ids;
    for (auto& [id, p] : goals) ids.push_back(id);
    std::vector<ServoState> st;
    std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(ids), st);
    for (std::size_t k = 0; k < ids.size(); ++k) move.start.push_back({ids[k], got[k].second ? st[k].pos : goals[k].second});
  }
  void tick_move() {
    if (!move.on) return;
    if (ops->halted) { move.on = false; return; }
    const f64 t = (mono_ms() - move.t0) / 1000.0;
    if (!move.stream) {
      if (t < move.seconds + 0.4) return;
    } else {
      const f64 tt = move.seconds <= 0 ? 1.0 : std::min(1.0, t / move.seconds);
      if (tt < 1) {
        Goals g;
        for (std::size_t k = 0; k < move.goals.size(); ++k)
          g.push_back({move.goals[k].first, static_cast<i32>(std::nearbyint(move.start[k].second + (move.goals[k].second - move.start[k].second) * tt))});
        ops->stream(g, 0.05);
        return;
      }
    }
    move.on = false;
    ops->finish_move(move.goals);
  }
  void stop_move() { move.on = false; }


  // ---- walking on Kern's network (the runtime's control loop, docs/roboter.md "Laufen") ----
  // robotd-params: action scale 0.9 walking, first-order low-pass on the targets (head 0.5, legs 0.7),
  // goals inside one turn (safety.rs ACTUATOR_MIN / MAX). The observation is the one velstand was trained
  // on (walker.cpp, docs/walker.md): gyro, gravity, joints - default, joint speeds, last action, twist.
  static constexpr f32 kWalkScale = 0.9f, kHeadLowpass = 0.5f, kLegsLowpass = 0.7f, kTravel = 3.14159265f;
  static constexpr f32 kFallGravityZ = -0.90f;   // 26 degrees of tilt (robotd's limp threshold)
  static constexpr i32 kStandTicks = 50;         // 1 s from where it is to the network's default pose
  std::string policy_path = "/opt/robot/policies/current/velstand.onnx";
  struct Walk {
    bool on = false, has_prev = false;
    std::shared_ptr<game::WalkerPolicy> net;
    f32 def[14] = {}, action[14] = {}, prev[14] = {}, start[14] = {};
    f64 twist[3] = {0, 0, 0};
    i64 ticks = 0;
    i32 tilted = 0;
    std::string ended;
  };
  Walk walk;
  std::unique_ptr<Robot> robot;

  static i32 model_joint(i32 j) { return j < 9 ? j : j + 1; }   // the model's 14 joints: the 15 without the mouth

  std::string start_walk() {
    if (!cal.motion_enabled || !cal.imu_mount_verified)
      return "the calibration file does not allow motion yet (motion_enabled and imu_mount_verified must be true, as for the replica's runtime)";
    std::string bytes, why;
    if (!read_file(policy_path, bytes)) return "no network at " + policy_path;
    auto net = std::make_shared<game::WalkerPolicy>();
    if (!game::parse_onnx_policy(Span<const u8>(reinterpret_cast<const u8*>(bytes.data()), bytes.size()), *net, &why)) return policy_path + ": " + why;
    if (net->dims.front() != 61 || net->dims.back() != 14) return policy_path + ": not a walking network (61 observations, 14 actions)";
    Walk w;
    w.net = net;
    // the network's own default pose (its metadata, as the runtime reads it)
    const std::string d = net->meta("default_joint_pos");
    std::size_t at = 0;
    for (i32 j = 0; j < 14; ++j) {
      const std::size_t comma = d.find(',', at);
      w.def[j] = static_cast<f32>(std::atof(d.substr(at, comma == std::string::npos ? std::string::npos : comma - at).c_str()));
      if (comma == std::string::npos && j < 13) return policy_path + ": default_joint_pos has fewer than 14 joints";
      at = comma + 1;
    }
    stop_move();
    robot = std::make_unique<Robot>(*bus, cal);
    Sensors s;
    if (!robot->read(s)) return "not every servo and the IMU board answer";
    for (i32 j = 0; j < 14; ++j) w.start[j] = static_cast<f32>(s.positions[model_joint(j)]);
    std::vector<u8> bad = robot->arm(Span<const u8>(present), Gains{ops->gains.kp, ops->gains.kd, ops->gains.limit});
    if (!bad.empty()) { robot->torque_off(Span<const u8>(present)); return "could not arm servo " + std::to_string(bad[0]); }
    ops->halted = false;
    w.on = true;
    walk = w;
    return "";
  }
  void end_walk(const std::string& why, bool release) {
    walk.on = false;
    walk.ended = why;
    if (release) { ops->halted = true; ops->torque_off(Span<const u8>(present)); }
  }
  /// One tick of the control loop (50 Hz).
  void tick_walk() {
    Sensors s;
    if (!robot->read(s)) { if (++walk.tilted > 25) end_walk("the bus stopped answering", true); return; }
    f32 target[14];
    if (walk.ticks < kStandTicks || !robot->imu().ready()) {
      const f32 a = std::min(1.0f, static_cast<f32>(walk.ticks + 1) / kStandTicks);
      for (i32 j = 0; j < 14; ++j) target[j] = walk.start[j] + (walk.def[j] - walk.start[j]) * a;
    } else {
      if (s.imu.gravity[2] > kFallGravityZ) {
        if (++walk.tilted >= 3) { end_walk("tilted more than 26 degrees: released", true); return; }
      } else {
        walk.tilted = 0;
      }
      f32 obs[61] = {};
      for (i32 i = 0; i < 3; ++i) { obs[i] = static_cast<f32>(s.imu.gyro[i]); obs[3 + i] = static_cast<f32>(s.imu.gravity[i]); }
      for (i32 j = 0; j < 14; ++j) {
        obs[6 + j] = static_cast<f32>(s.positions[model_joint(j)]) - walk.def[j];
        obs[20 + j] = static_cast<f32>(s.velocities[model_joint(j)]);
        obs[34 + j] = walk.action[j];
      }
      for (i32 i = 0; i < 3; ++i) obs[48 + i] = static_cast<f32>(walk.twist[i]);
      walk.net->run(obs, walk.action);
      for (i32 j = 0; j < 14; ++j) {
        const f32 a = std::isfinite(walk.action[j]) ? walk.action[j] : 0.0f;
        walk.action[j] = a;
        f32 t = clamp(walk.def[j] + kWalkScale * a, -kTravel, kTravel);
        if (walk.has_prev) {
          const f32 alpha = j >= 5 && j < 9 ? kHeadLowpass : kLegsLowpass;
          t = alpha * t + (1 - alpha) * walk.prev[j];
        }
        target[j] = t;
      }
    }
    for (i32 j = 0; j < 14; ++j) walk.prev[j] = target[j];
    walk.has_prev = true;
    f64 goals[kJoints];
    for (i32 j = 0; j < 14; ++j) goals[model_joint(j)] = target[j];
    goals[9] = s.positions[9];   // the beak stays where it is
    robot->write(goals);
    ++walk.ticks;
  }

  std::string backup_dir() { return state_dir + (is_virtual ? "/virtual-calib" : "/servo-calib"); }

  Value handle(const Value& m) {
    const std::string op = m["op"].as_string();
    Value r = Value::object();
    r.set("ok", true);
    auto refuse = [&](const std::string& why) { Value e = Value::object(); e.set("ok", false); e.set("error", why); return e; };
    const f64 seconds = m["seconds"].as_number(2);
    const bool stream = m["mode"].as_string() == "stream";
    const i32 acc = static_cast<i32>(m["acc"].as_number(30));
    if (op == "hello") {
      r.set("virtual", is_virtual);
      r.set("port", port_name);
      r.set("calibration", cal_note);
      r.set("ids", ids_value(std::vector<u8>(std::begin(kJointIds), std::end(kJointIds))));
      Value names = Value::array();
      for (const JointCalibration& j : cal.joints) names.push(j.name);
      r.set("joints", std::move(names));
      Value g = Value::object();
      g.set("kp", static_cast<i32>(ops->gains.kp)); g.set("kd", static_cast<i32>(ops->gains.kd)); g.set("limit", static_cast<i32>(ops->gains.limit));
      r.set("gains", std::move(g));
      r.set("halted", ops->halted);
      return r;
    }
    if (op == "telemetry") return r;   // (the connection's flag is set by the caller)
    if (op == "state") return state();
    if (op == "calibration") {
      r.set("text", format_calibration(cal));
      r.set("source", cal_note);
      return r;
    }
    if (op == "save_calibration") {
      Calibration c;
      std::string why;
      if (!parse_calibration(m["text"].as_string(), c, &why)) return refuse(why);
      const std::string text = format_calibration(c);
      if (!is_virtual) {
        std::string dir = cal_path.substr(0, cal_path.rfind('/'));
        mkdirs(dir);
        if (!write_file_atomic(cal_path, text)) return refuse("cannot write " + cal_path + ": " + std::strerror(errno));
      }
      cal = c;
      imu = ImuDecoder(cal.imu_mount_quat);
      cal_note = is_virtual ? "virtual (not written)" : cal_path;
      r.set("text", text);
      return r;
    }
    if (op == "estop") {
      stop_move();
      if (walk.on) end_walk("released", false);
      ops->halted = true;
      ops->torque_off(Span<const u8>(present));
      return r;
    }
    if (op == "unlatch") { ops->halted = false; return r; }
    if (op == "walk") {
      if (m["on"].truthy()) {
        if (!walk.on) {
          const std::string why = start_walk();
          if (!why.empty()) return refuse(why);
        }
        const Value& t = m["twist"];
        for (i32 i = 0; i < 3; ++i) walk.twist[i] = t.is_array() && i < static_cast<i32>(t.size()) ? clamp(t[static_cast<std::size_t>(i)].as_number(), -1.0, 1.0) : 0.0;
      } else if (walk.on) {
        end_walk("stopped", false);   // it keeps standing where the last goals put it
      }
      r.set("walking", walk.on);
      return r;
    }
    if (op == "torque") {
      if (walk.on) end_walk(m["on"].truthy() ? "held by hand" : "released", false);
      std::vector<u8> ids = ids_of(m["ids"], present);
      if (m["on"].truthy()) {
        ops->halted = false;   // a person holding by hand ends the latch (the Studio's rule)
        TorqueResult t = ops->torque_on_aligned(Span<const u8>(ids));
        r.set("on", ids_value(t.on));
        r.set("bad", why_value(t.bad));
        r.set("differ", why_value(t.differ));
      } else {
        stop_move();
        ops->torque_off(Span<const u8>(ids));
        r.set("off", ids_value(ids));
      }
      return r;
    }
    if (walk.on && op != "state" && op != "calibration") return refuse("the duck is walking: stop it first (walk off, or release all)");
    if (ops->halted && (op == "goal" || op == "move" || op == "official" || op == "joints" || op == "calibrate" || op == "undo"))
      return refuse("everything was released: hold again (torque on) first");
    if (op == "goal") {
      stop_move();
      ops->goal(static_cast<u8>(m["id"].as_number()), static_cast<i32>(m["pos"].as_number()));
      return r;
    }
    if (op == "move" || op == "official" || op == "joints") {
      Goals g;
      if (op == "official") {
        g = ops->official_goals(m["key"].as_string(), cal);
        if (g.empty()) return refuse("no such official pose: " + m["key"].as_string());
      } else if (op == "joints") {
        // model radians of the 15 joints (kJointIds' order; null leaves a joint): the Lehrer's puppet
        const Value& rad = m["rad"];
        if (!rad.is_array()) return refuse("rad: the joints' radians");
        for (std::size_t i = 0; i < rad.size() && i < static_cast<std::size_t>(kJoints); ++i) {
          if (!rad[i].is_number()) continue;
          const JointCalibration* j = cal.joint(kJointIds[i]);
          f64 a = rad[i].as_number();
          if (j->has_limits) a = clamp(a, j->min_rad, j->max_rad);
          g.push_back({kJointIds[i], static_cast<i32>(std::nearbyint(rad_to_raw(*j, a)))});
        }
      } else {
        for (const auto& [k, v] : m["goals"].members()) g.push_back({static_cast<u8>(std::atoi(k.c_str())), static_cast<i32>(v.as_number())});
      }
      if (g.empty()) return refuse("no servo to move");
      stop_move();
      start_move(g, seconds, stream, acc);
      Value goals = Value::object();
      for (auto& [id, p] : g) goals.set(std::to_string(id), p);
      r.set("goals", std::move(goals));
      return r;
    }
    if (op == "stop") {
      stop_move();
      ops->stop(Span<const u8>(present));
      return r;
    }
    if (op == "calib_plan") {
      std::vector<u8> ids = ids_of(m["ids"], present);
      std::vector<ServoState> st;
      std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(ids), st);
      Value rows = Value::array();
      for (std::size_t k = 0; k < ids.size(); ++k) {
        Value row = Value::object();
        row.set("id", static_cast<i32>(ids[k]));
        row.set("target", 2048);
        if (got[k].second) { row.set("pos", st[k].pos); row.set("diff_deg", std::round((2048 - st[k].pos) * 3600.0 / 4096) / 10); }
        rows.push(std::move(row));
      }
      r.set("rows", std::move(rows));
      r.set("big_deg", kCalibBigDeg);
      return r;
    }
    if (op == "calibrate") {
      stop_move();
      std::vector<u8> ids = ids_of(m["ids"], present);
      ServoOps::Calibrated c = ops->calibrate(Span<const u8>(ids));
      // the backup, as the Studio keeps it (servo-calib/eeprom-*.json): what undo writes back
      Value servos = Value::object();
      for (u8 id : c.order) {
        const ServoBackup& b = c.backups[id];
        Value row = Value::object();
        if (b.ok) { row.set("offset", static_cast<i32>(b.offset)); row.set("pos", b.pos); row.set("torque", static_cast<i32>(b.torque)); row.set("lock", static_cast<i32>(b.lock)); row.set("firmware", b.firmware); }
        else row.set("error", b.error);
        servos.set(std::to_string(id), std::move(row));
      }
      Value rec = Value::object();
      rec.set("servos", std::move(servos));
      rec.set("virtual", is_virtual);
      mkdirs(backup_dir());
      char name[64];
      std::snprintf(name, sizeof name, "eeprom-%013.0f.json", std::floor(mono_ms() + 1e12));
      const bool kept = write_file_atomic(backup_dir() + "/" + name, json::stringify(rec, 1));
      r.set("calibrated", ids_value(c.ok));
      r.set("bad", why_value(c.bad));
      Value big = Value::object();
      for (auto& [id, d] : c.big_deg) big.set(std::to_string(id), std::round(d * 10) / 10);
      r.set("big", std::move(big));
      r.set("hold", ids_value(c.hold.on));
      r.set("backup", kept ? std::string(name) : std::string());
      return r;
    }
    if (op == "undo") {
      stop_move();
      std::vector<std::string> files;
      const std::string dir = backup_dir();
      if (FILE* p = popen(("ls -1 '" + dir + "' 2>/dev/null").c_str(), "r")) {
        char line[512];
        while (std::fgets(line, sizeof line, p)) {
          std::string f(line);
          while (!f.empty() && (f.back() == '\n' || f.back() == '\r')) f.pop_back();
          if (f.rfind("eeprom-", 0) == 0) files.push_back(f);
        }
        pclose(p);
      }
      if (files.empty()) return refuse("no zero calibration to undo");
      std::sort(files.begin(), files.end());
      std::string text;
      Value rec;
      if (!read_file(dir + "/" + files.back(), text) || !json::parse(text, rec)) return refuse("the backup " + files.back() + " is unreadable");
      std::vector<u8> ok;
      std::map<u8, std::string> bad;
      for (const auto& [k, row] : rec["servos"].members()) {
        if (!row.has("offset")) continue;
        const u8 id = static_cast<u8>(std::atoi(k.c_str()));
        std::string why;
        if (ops->undo_one(id, static_cast<u16>(row["offset"].as_number()), &why)) ok.push_back(id);
        else bad[id] = why;
      }
      std::rename((dir + "/" + files.back()).c_str(), (dir + "/undone-" + files.back()).c_str());
      r.set("undone", ids_value(ok));
      r.set("bad", why_value(bad));
      r.set("backup", files.back());
      return r;
    }
    if (op == "scan" || op == "scan_all") {
      std::vector<u8> ids;
      if (op == "scan_all") for (i32 i = 0; i <= 253; ++i) ids.push_back(static_cast<u8>(i));
      else ids = ids_of(m["ids"], std::vector<u8>(std::begin(kJointIds), std::end(kJointIds)));
      std::vector<u8> found = ops->scan(Span<const u8>(ids));
      std::vector<u8> lost;
      if (ids.size() <= 32) for (u8 id : ids) if (std::find(found.begin(), found.end(), id) == found.end()) lost.push_back(id);
      if (op == "scan") {
        present.clear();
        for (u8 id : kJointIds) if (std::find(found.begin(), found.end(), id) != found.end()) present.push_back(id);
        if (present.empty()) present.assign(std::begin(kJointIds), std::end(kJointIds));
      }
      r.set("found", ids_value(found));
      r.set("lost", ids_value(lost));
      return r;
    }
    if (op == "find") {
      Value found = Value::array();
      std::vector<u8> have;
      for (const Found& f : ops->find()) {
        Value row = Value::object();
        row.set("id", static_cast<i32>(f.id));
        row.set("kind", f.imu ? "imu" : "servo");
        const JointCalibration* j = cal.joint(f.id);
        row.set("known", j != nullptr);
        if (j) row.set("joint", j->name);
        if (f.versions) {
          row.set("firmware", std::to_string(f.fw[0]) + "." + std::to_string(f.fw[1]));
          row.set("model", std::to_string(f.model[0]) + "." + std::to_string(f.model[1]));
        }
        have.push_back(f.id);
        found.push(std::move(row));
      }
      std::vector<u8> missing;
      for (u8 id : kJointIds) if (std::find(have.begin(), have.end(), id) == have.end()) missing.push_back(id);
      r.set("found", std::move(found));
      r.set("missing", ids_value(missing));
      return r;
    }
    if (op == "dump") {
      std::string why;
      std::vector<u8> raw = ops->dump(static_cast<u8>(m["id"].as_number()), &why);
      if (raw.empty()) return refuse(why);
      Value a = Value::array();
      for (u8 b : raw) a.push(static_cast<i32>(b));
      r.set("raw", std::move(a));
      return r;
    }
    if (op == "write_reg") {
      i32 o = 0, n = 0;
      std::string why;
      const bool same = ops->write_reg(static_cast<u8>(m["id"].as_number()), static_cast<u8>(m["addr"].as_number()), static_cast<i32>(m["size"].as_number(1)),
                                       static_cast<i32>(m["value"].as_number()), m["unlock"].truthy(), &o, &n, &why);
      if (!why.empty()) return refuse(why);
      r.set("old", o); r.set("new", n); r.set("same", same);
      return r;
    }
    if (op == "reboot") { ops->reboot(static_cast<u8>(m["id"].as_number())); return r; }
    if (op == "set_id") {
      std::string why;
      const i32 o = static_cast<i32>(m["old"].as_number(-1)), n = static_cast<i32>(m["new"].as_number(-1));
      if (o < 0 || o > 253 || n < 0 || n > 253) return refuse("ids are 0-253");
      if (!ops->set_id(static_cast<u8>(o), static_cast<u8>(n), &why)) return refuse(why);
      return r;
    }
    if (op == "timing") {
      const i32 n = std::max(1, std::min(2000, static_cast<i32>(m["n"].as_number(200))));
      std::vector<f64> times;
      i32 fails = 0;
      for (i32 i = 0; i < n; ++i) {
        const f64 t = mono_ms();
        for (const Reply& x : bus->sync_read(Span<const u8>(present), kRegPresent, kStateLen)) if (!x.ok()) ++fails;
        times.push_back(mono_ms() - t);
      }
      std::sort(times.begin(), times.end());
      f64 sum = 0;
      for (f64 t : times) sum += t;
      r.set("n", n); r.set("min_ms", times.front()); r.set("avg_ms", sum / n);
      r.set("p99_ms", times[static_cast<std::size_t>(std::max(0, static_cast<i32>(n * 0.99) - 1))]); r.set("max_ms", times.back());
      r.set("fails", fails);
      return r;
    }
    return refuse("unknown operation: " + op);
  }

  // ---- HTTP and the WebSocket ----
  void http(Client& c) {
    const std::size_t end = c.in.find("\r\n\r\n");
    if (end == std::string::npos) { if (c.in.size() > 65536) c.closing = true; return; }
    const std::string head = c.in.substr(0, end);
    c.in.erase(0, end + 4);
    const std::size_t sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
    std::string path = head.substr(sp1 + 1, sp2 - sp1 - 1);
    if (const std::size_t q = path.find('?'); q != std::string::npos) path.resize(q);
    auto header = [&](const char* name) {
      std::string lower = head;
      for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      const std::string key = std::string("\r\n") + name + ":";
      const std::size_t at = lower.find(key);
      if (at == std::string::npos) return std::string();
      std::size_t a = at + key.size(), b = head.find("\r\n", a);
      std::string v = head.substr(a, b - a);
      while (!v.empty() && v.front() == ' ') v.erase(0, 1);
      return v;
    };
    if (path == "/robot/ws") {
      const std::string key = header("sec-websocket-key");
      if (key.empty()) { c.out += "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n"; c.closing = true; return; }
      c.out += "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
               base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")) + "\r\n\r\n";
      c.ws = true;
      return;
    }
    if (path == "/" ) path = "/studio/index.html";
    if (path.back() == '/') path += "index.html";
    std::string body;
    const bool bad_path = path.find("..") != std::string::npos;
    if (bad_path || !read_file(web + path, body)) {
      c.out += "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\nContent-Length: 9\r\n\r\nnot found";
      return;
    }
    c.out += "HTTP/1.1 200 OK\r\nContent-Type: " + std::string(mime(path)) + "\r\nContent-Length: " + std::to_string(body.size()) +
             "\r\nCache-Control: no-cache\r\nCross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: require-corp\r\n\r\n" + body;
  }

  void websocket(Client& c) {
    for (;;) {
      if (c.in.size() < 2) return;
      const u8 b0 = static_cast<u8>(c.in[0]), b1 = static_cast<u8>(c.in[1]);
      std::size_t at = 2;
      u64 len = b1 & 0x7F;
      if (len == 126) { if (c.in.size() < 4) return; len = static_cast<u8>(c.in[2]) << 8 | static_cast<u8>(c.in[3]); at = 4; }
      else if (len == 127) { if (c.in.size() < 10) return; len = 0; for (int i = 0; i < 8; ++i) len = len << 8 | static_cast<u8>(c.in[2 + i]); at = 10; }
      const bool masked = b1 & 0x80;
      if (len > (1u << 20)) { c.closing = true; return; }
      if (c.in.size() < at + (masked ? 4 : 0) + len) return;
      u8 mask[4] = {0, 0, 0, 0};
      if (masked) { for (int i = 0; i < 4; ++i) mask[i] = static_cast<u8>(c.in[at + i]); at += 4; }
      std::string payload = c.in.substr(at, len);
      for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(payload[i] ^ mask[i % 4]);
      c.in.erase(0, at + len);
      const u8 opcode = b0 & 0x0F;
      if (opcode == 8) { c.out += ws_frame("", 8); c.closing = true; return; }
      if (opcode == 9) { c.out += ws_frame(payload, 10); continue; }
      if (opcode != 1) continue;
      Value m;
      Value reply;
      std::string err;
      if (!json::parse(payload, m, &err) || !m.is_object()) {
        reply = Value::object();
        reply.set("ok", false);
        reply.set("error", "not JSON: " + err);
      } else {
        if (m["op"].as_string() == "telemetry") c.telemetry = m["on"].truthy();
        reply = handle(m);
      }
      if (m.is_object() && m.has("seq")) reply.set("seq", m["seq"]);
      c.out += ws_frame(json::stringify(reply));
    }
  }

  int run(int http_port) {
    signal(SIGPIPE, SIG_IGN);
    const int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<u16>(http_port));
    if (bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(lfd, 16) != 0) {
      std::fprintf(stderr, "kern_robotd: port %d: %s\n", http_port, std::strerror(errno));
      return 1;
    }
    socklen_t len = sizeof addr;
    getsockname(lfd, reinterpret_cast<sockaddr*>(&addr), &len);
    std::printf("kern_robotd: http://0.0.0.0:%d/studio/ (%s)\n", ntohs(addr.sin_port), is_virtual ? "virtual duck" : port_name.c_str());
    std::fflush(stdout);
    f64 next_tick = mono_ms(), next_walk = mono_ms();
    for (;;) {
      std::vector<pollfd> fds = {{lfd, POLLIN, 0}};
      for (Client& c : clients) fds.push_back({c.fd, static_cast<short>(POLLIN | (c.out.empty() ? 0 : POLLOUT)), 0});
      if (!walk.on) next_walk = mono_ms();
      const int wait = static_cast<int>(std::max(0.0, std::min(next_tick, walk.on ? next_walk : next_tick) - mono_ms()));
      poll(fds.data(), fds.size(), wait);
      if (fds[0].revents & POLLIN) {
        const int cfd = accept(lfd, nullptr, nullptr);
        if (cfd >= 0) {
          fcntl(cfd, F_SETFL, O_NONBLOCK);
          setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
          Client c;
          c.fd = cfd;
          clients.push_back(c);
        }
      }
      for (std::size_t i = 0; i < clients.size() && i + 1 < fds.size(); ++i) {
        Client& c = clients[i];
        if (fds[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) {
          char buf[16384];
          const ssize_t k = ::read(c.fd, buf, sizeof buf);
          if (k <= 0) { c.closing = true; c.out.clear(); }
          else c.in.append(buf, static_cast<std::size_t>(k));
          if (!c.closing) { if (c.ws) websocket(c); else http(c); }
        }
      }
      if (walk.on && mono_ms() >= next_walk) {
        next_walk += 20;   // 50 Hz, as trained
        if (mono_ms() > next_walk + 100) next_walk = mono_ms() + 20;   // fell behind: no burst to catch up
        tick_walk();
      }
      if (mono_ms() >= next_tick) {
        next_tick = mono_ms() + 50;   // 20 Hz: the Studio's page polls at 10, the puppet wants more
        tick_move();
        bool want = false;
        for (Client& c : clients) want |= c.ws && c.telemetry && !c.closing;
        if (want) {
          const std::string s = ws_frame(json::stringify(state()));
          for (Client& c : clients) if (c.ws && c.telemetry && !c.closing && c.out.size() < (1u << 20)) c.out += s;
        }
      }
      for (Client& c : clients) {
        while (!c.out.empty()) {
          const ssize_t k = ::write(c.fd, c.out.data(), c.out.size());
          if (k <= 0) { if (errno != EAGAIN) { c.closing = true; c.out.clear(); } break; }
          c.out.erase(0, static_cast<std::size_t>(k));
        }
      }
      for (std::size_t i = clients.size(); i-- > 0;)
        if (clients[i].closing && clients[i].out.empty()) { ::close(clients[i].fd); clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i)); }
    }
  }
};

}  // namespace

int main(int argc, char** argv) {
  Daemon d;
  int http_port = 8080;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--port") d.port_name = next();
    else if (a == "--virtual") d.is_virtual = true;
    else if (a == "--http") http_port = std::atoi(next().c_str());
    else if (a == "--web") d.web = next();
    else if (a == "--state") d.state_dir = next();
    else if (a == "--calibration") d.cal_path = next();
    else if (a == "--policy") d.policy_path = next();
    else {
      std::fprintf(stderr, "usage: kern_robotd [--port /dev/ttyUSB0 | --virtual] [--http 8080] [--web dir] [--state dir] [--calibration file] [--policy velstand.onnx]\n");
      return 2;
    }
  }
  if (d.is_virtual) {
    d.virt = std::make_unique<VirtualBus>(Span<const u8>(kJointIds), true);
    d.virt->latency_ms = 1.5;   // a round trip on the real bus (URT-2): 1-2 ms
    const f64 gyro[3] = {0, 0, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
    d.virt->imu()->set(gyro, q, 1);
    d.wire = d.virt.get();
    d.port_name = "virtual";
  } else {
    if (d.port_name.empty()) d.port_name = "/dev/ttyUSB0";
    std::string why;
    if (!d.serial.open_port(d.port_name, why)) { std::fprintf(stderr, "kern_robotd: %s\n", why.c_str()); return 1; }
    d.wire = &d.serial;
  }
  d.bus = std::make_unique<Bus>(*d.wire);
  d.ops = std::make_unique<ServoOps>(*d.bus);
  d.load_calibration();
  if (!d.is_virtual) d.ops->read_phase(kJointIds[0]);
  return d.run(http_port);
}
