#pragma once
#include <cstddef>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <chrono>
#include <thread>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include "kern/robot/robot.h"
namespace interlock {
constexpr int N = kern::robot::kJoints;
inline bool leg(int index) {
  std::string joint = kern::robot::kJointNames[index];
  return joint.starts_with("left_") || joint.starts_with("right_");
}
inline bool settings(std::istream& in, std::string& path, std::string& uart) {
  path.clear();
  uart.clear();
  for (std::string row; std::getline(in, row);) {
    auto i = row.find_first_not_of(" \t");
    if (i == row.npos || row[i] == '#')
      continue;
    if (!row.substr(i).starts_with("KERN_INTERLOCK_"))
      continue;
    auto eq = row.find('=');
    if (i || eq == row.npos)
      return false;
    auto key = row.substr(0, eq), value = row.substr(eq + 1);
    if (value.empty() || value[0] != '/' || value.find_first_of(" \t\r") != row.npos || value.find("..") != row.npos)
      return false;
    if (key == "KERN_INTERLOCK_PROFILE" && path.empty())
      path = value;
    else if (key == "KERN_INTERLOCK_UART" && uart.empty())
      uart = value;
    else
      return false;
  }
  return !in.bad() && path.empty() == uart.empty() && (uart.empty() || uart.starts_with("/dev/"));
}
struct Config {
  double lo[N]{}, hi[N]{};
  bool bounded[N]{};
  std::string permit, pose, prefix, fmt, console;
};
inline Config cfg;
inline int ids[N]{};
inline bool load_profile(const char* path) {
  cfg = {};
  std::ifstream f(path);
  std::string magic, tail;
  Config z;
  if (!(f >> magic >> z.permit >> z.pose >> z.prefix >> z.fmt >> z.console) || magic != "INTERLOCK-3")
    return false;
  for (auto v : {z.permit, z.pose, z.console})
    if (v.empty() || v[0] != '/' || v.find("..") != v.npos)
      return false;
  if (z.prefix.empty() || z.prefix.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != z.prefix.npos)
    return false;
  for (int i = 0; i < N; i++) {
    if (!(f >> ids[i]) || ids[i] != kern::robot::kJointIds[i] || ids[i] < 1 || ids[i] > 253 ||
        std::find(ids, ids + i, ids[i]) != ids + i)
      return false;
  }
  int count;
  if (!(f >> tail >> count) || tail != "LIMITS-DEG" || count != 5)
    return false;
  for (int u = 0; u < count; u++) {
    int id;
    double a, b;
    if (!(f >> id >> a >> b) || !std::isfinite(a) || !std::isfinite(b) || a >= b || a < -180 || b > 180)
      return false;
    int j = std::find(ids, ids + N, id) - ids;
    if (j == N || leg(j) || z.bounded[j])
      return false;
    z.bounded[j] = true;
    z.lo[j] = a * 0.017453292519943295;
    z.hi[j] = b * 0.017453292519943295;
  }
  if ((f >> tail) || f.bad())
    return false;
  cfg = z;
  return true;
}
template <class T> inline bool limit(T* x) {
  for (int i = 0; i < N; i++) {
    if (!std::isfinite(x[i]))
      return false;
    if (cfg.bounded[i])
      x[i] = std::clamp(x[i], T(cfg.lo[i]), T(cfg.hi[i]));
  }
  return true;
}
inline double now() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
enum Mode { stop, run, depart, sit };
struct Permit {
  Mode m = stop;
  std::string tag{};
};
inline Permit parse(std::istream& in, double t) {
  std::string m, extra, s;
  double expiry, x;
  if (!(in >> m >> expiry) || !(expiry > t && expiry - t <= .751))
    return {};
  if (m == "RUN" && !(in >> extra) && !in.bad())
    return {run};
  if (m == "EXIT" && (in >> x) && x - t <= 14.001 && x - t >= -.751 && !(in >> extra) && !in.bad())
    return {x > t ? depart : sit};
  if (m == "SIT" && (in >> s) && s.size() == 16 && s.find_first_not_of("0123456789abcdef") == s.npos &&
      !(in >> extra) && !in.bad())
    return {sit, s};
  return {};
}
inline Permit read_gate() {
  std::ifstream f(cfg.permit);
  return parse(f, now());
}
inline bool notify(std::string msg) {
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  auto p = std::getenv("NOTIFY_SOCKET");
  if (!p || !*p || std::strlen(p) >= sizeof a.sun_path)
    return false;
  std::strcpy(a.sun_path, p);
  bool abs = *p == '@';
  if (abs)
    a.sun_path[0] = 0;
  int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return false;
  auto r = sendto(fd, msg.data(), msg.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a),
                  offsetof(sockaddr_un, sun_path) + std::strlen(p) + !abs);
  close(fd);
  return r == ssize_t(msg.size());
}

constexpr double deg = .017453292519943295;
struct Controller {
  double seat[N]{}, q[4]{}, start[N]{}, scale = 1023, cut = .15, delta = 0;
  int strikes[N]{}, fault = 0;
  double hold[N]{}, pos[N]{}, hi[N]{}, lo[N]{}, began = 0, last = 0, beat = 0;
  bool sitting = false, issued = false, ready = false, seated = false;
  std::string tag, reported;
  Mode before = stop;
  double x = 0, y = 0;
  bool profile(std::istream& f) {
    std::string header, extra;
    double n = 0;
    if (!(f >> header >> scale >> cut >> delta) || header != cfg.fmt ||
        !(scale > 0 && scale <= 1023 && cut > 0 && cut <= .20 && delta > 0 && delta <= .8))
      return false;
    for (double& a : q) {
      if (!(f >> a))
        return false;
      n += a * a;
    }
    if (!(n > .9999 && n < 1.0001))
      return false;
    for (int i = 0; i < N; i++) {
      int id;
      if (!(f >> id >> start[i] >> seat[i]) || id != ids[i] || !(std::abs(start[i]) < 6.29 && std::abs(seat[i]) < 6.29))
        return false;
    }
    return !(f >> extra) && !f.bad();
  }
  bool init() {
    std::ifstream f(cfg.pose);
    auto p = read_gate();
    return profile(f) && p.m == run;
  }
  template <class S> bool arm(const S& s) const {
    for (int i = 0; i < N; i++)
      if (!s.joint_ok[i] || s.error[i] ||
          !(std::abs(s.positions[i] - start[i]) <= 5 * deg && s.volts[i] >= 5.5 && s.volts[i] <= 8.3 && s.temp[i] > 0 &&
            s.temp[i] < 70))
        return false;
    auto p = read_gate();
    return s.imu_ok && p.m == run;
  }
  template <class S> Mode tick(const S& s, Permit p, double t) {
    if (p.m == stop || !s.imu_ok || (last && (t <= last || t - last > .05)))
      return stop;
    last = t;
    double dot = 0, g2 = 0, n = 0;
    for (int i = 0; i < 4; i++) {
      dot += s.imu.quat[i] * q[i];
      n += s.imu.quat[i] * s.imu.quat[i];
    }
    for (auto a : s.imu.gyro)
      g2 += a * a;
    if (!(n > .98 && n < 1.02 && std::isfinite(g2)))
      return stop;
    bool still = std::abs(dot) / std::sqrt(n) >= std::cos(1.5 * deg) && g2 < 25 * deg * deg;
    for (int i = 0; i < N; i++) {
      double a = s.positions[i], v = s.volts[i], l = std::abs(double(s.load[i])) / scale;
      if (!s.joint_ok[i] || s.error[i] || !std::isfinite(a + v + s.velocities[i]) || l > 1 || s.temp[i] >= 70 ||
          s.temp[i] <= 0)
        return stop;
      int side = (v > 8.3) - (v < 5.5);
      strikes[i] = side == 0 ? 0 : side * std::min(3, 1 + std::max(0, side * strikes[i]));
      if (v > 8.4 || v < 5.3 || std::abs(strikes[i]) == 3) {
        fault = ids[i];
        sitting = true;
      }
      if (l <= .8)
        hold[i] = 0;
      else if (!hold[i] || std::abs(pos[i] - a) > deg) {
        pos[i] = a;
        hold[i] = t;
      } else if (t - hold[i] >= 1.5)
        return stop;
      if (s.moving[i] || std::abs(a - seat[i]) > 3 * deg || (leg(i) && l >= cut))
        still = false;
      hi[i] = std::max(hi[i], a);
      lo[i] = std::min(lo[i], a);
      if (hi[i] - lo[i] >= .30 * deg)
        still = false;
    }
    if (p.m == sit)
      sitting = true;
    if (!still || tag != p.tag || p.tag.empty() || !began) {
      began = still && !p.tag.empty() ? t : 0;
      tag = p.tag;
      for (int i = 0; i < N; i++)
        hi[i] = lo[i] = s.positions[i];
    }
    seated = began && t - began >= .35;
    return sitting ? sit : p.m;
  }
  double expires = 0, axis[3]{}, yaw = 0;
  bool direct = false;
  void neutral() {
    expires = x = y = yaw = 0;
    direct = false;
    for (double& a : axis)
      a = 0;
  }
  bool accept(Mode m, double t, bool twist, double a, double b, double c) {
    neutral();
    if (m != run || fault || sitting || !(std::isfinite(a) && std::isfinite(b) && std::isfinite(c)))
      return false;
    auto cap = [](double v) { return std::max(-.30, std::min(.30, v)); };
    axis[0] = cap(a);
    axis[1] = cap(b);
    axis[2] = cap(c);
    direct = twist;
    expires = t + .20;
    return true;
  }
  bool command(Mode m) {
    if (m != run || fault || sitting || now() >= expires)
      neutral();
    return m == sit || m == run;
  }
  bool live(Mode m) const {
    auto p = read_gate();
    return now() - last < .05 && (m == sit ? p.m != stop : p.m == m);
  }
  bool done(Mode m) {
    auto p = read_gate();
    std::string msg;
    if (!live(m))
      return false;
    if (seated && p.m == sit && tag == p.tag)
      msg = "SEATED_" + tag;
    else if (fault == 2000)
      msg = "FAULT_NAV";
    else if (fault)
      msg = "FAULT_" + std::to_string(fault);
    else if (m == run || m == depart)
      msg = m == run ? "RUN" : "EXIT_READY";
    else
      msg = "SIT";
    if (msg != reported) {
      if (!notify("STATUS=" + cfg.prefix + msg + (ready ? "" : "\nREADY=1")))
        return false;
      reported = msg;
      ready = true;
    }
    if (now() - beat >= .18) {
      if (!notify("WATCHDOG=1"))
        return false;
      beat = now();
    }
    return true;
  }
};
} // namespace interlock
