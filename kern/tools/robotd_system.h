// kern_robotd's system pages (docs/roboter.md "System"): what the replica Studio does on the duck's Linux
// besides the servos - the overview with its start-up checklist (onboard.py), the battery estimate
// (battery.py), Wi-Fi and the hotspot (net.py, through NetworkManager's nmcli), SSH keys (sshkeys.py),
// updates (Kern's: the CI's build from kernengine.de), the camera (a still for the page and for the AI),
// speaker and microphone (the duck's own voice from kern/audio/duck_voice, ALSA), speech (espeak-ng), the
// AI chat (any OpenAI-compatible endpoint, e.g. mag) with the robot as its tools, shutdown and reboot.
// Included by kern_robotd.cpp; every outside program runs without a shell (argv), with a time limit.
#pragma once
#include <fcntl.h>
#include <openssl/evp.h>
#include <poll.h>
#include <signal.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "kern/audio/duck_voice.h"
#include "kern/core/json.h"

namespace robotd_system {
using kern::f32;
using kern::f64;
using kern::i32;
using kern::u8;
using kern::u32;
using kern::json::Value;

/// The lock this thread holds and gives back while an outside program runs (Daemon::outside); null in the control loop.
inline thread_local std::mutex* given_back = nullptr;
struct GiveBack {
  std::mutex* m = given_back;
  GiveBack() { if (m) m->unlock(); }
  ~GiveBack() { if (m) m->lock(); }
};

/// Runs argv[0] with its arguments (no shell), stdin from `input`, stdout (and stderr) into `out`; the
/// exit status, or -1 when it could not start or ran past `seconds` (then it is killed).
inline i32 run(const std::vector<std::string>& argv, std::string& out, f64 seconds = 10, const std::string& input = std::string(), bool merge_err = true) {
  out.clear();
  const GiveBack others_go_on;
  // (made before the fork: the child of a program with several threads must not allocate)
  std::vector<char*> args;
  for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);
  int in_pipe[2], out_pipe[2];
  if (pipe2(in_pipe, O_CLOEXEC) != 0) return -1;
  if (pipe2(out_pipe, O_CLOEXEC) != 0) { close(in_pipe[0]); close(in_pipe[1]); return -1; }
  const pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    dup2(in_pipe[0], 0);
    dup2(out_pipe[1], 1);
    if (merge_err) dup2(out_pipe[1], 2);
    else { int nul = open("/dev/null", O_WRONLY); dup2(nul, 2); }
    close(in_pipe[1]); close(out_pipe[0]);
    execvp(args[0], args.data());
    _exit(127);
  }
  close(in_pipe[0]);
  close(out_pipe[1]);
  if (!input.empty()) { ssize_t w = write(in_pipe[1], input.data(), input.size()); (void)w; }
  close(in_pipe[1]);
  fcntl(out_pipe[0], F_SETFL, O_NONBLOCK);
  timespec t0;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  for (;;) {
    pollfd p{out_pipe[0], POLLIN, 0};
    poll(&p, 1, 50);
    char buf[65536];
    ssize_t k;
    while ((k = read(out_pipe[0], buf, sizeof buf)) > 0) out.append(buf, static_cast<std::size_t>(k));
    int status = 0;
    if (waitpid(pid, &status, WNOHANG) == pid) {
      while ((k = read(out_pipe[0], buf, sizeof buf)) > 0) out.append(buf, static_cast<std::size_t>(k));
      close(out_pipe[0]);
      return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if ((t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9 > seconds) {
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      close(out_pipe[0]);
      return -1;
    }
  }
}
inline bool have(const std::string& program) {
  std::string out;
  return run({"sh", "-c", "command -v \"$0\"", program}, out, 3) == 0;
}
inline std::string slurp(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return "";
  std::string s;
  char buf[4096];
  std::size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  std::fclose(f);
  return s;
}
inline std::string trim(std::string s) {
  while (!s.empty() && std::strchr(" \t\r\n", s.back())) s.pop_back();
  while (!s.empty() && std::strchr(" \t\r\n", s.front())) s.erase(0, 1);
  return s;
}
inline std::vector<std::string> split(const std::string& s, char c) {
  std::vector<std::string> out;
  std::string cur;
  for (char ch : s) { if (ch == c) { out.push_back(cur); cur.clear(); } else cur += ch; }
  out.push_back(cur);
  return out;
}

/// One line of `nmcli -t`: its fields, ':' separated; a ':' or '\\' inside a field comes escaped with '\\'.
inline std::vector<std::string> nm_fields(const std::string& line) {
  std::vector<std::string> f;
  std::string cur;
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\\' && i + 1 < line.size()) { cur += line[++i]; continue; }
    if (line[i] == ':') { f.push_back(cur); cur.clear(); continue; }
    cur += line[i];
  }
  f.push_back(cur);
  return f;
}

// ---- the battery (battery.py): the servos' supply, trimmed, looked up in the 2S Li-ion table ----
/// Rest-voltage table of a 2S 18650 pack per cell (battery.py OCV_TABLE: a conservative compromise, about +-15 %).
inline f64 soc_from_cell(f64 vc) {
  static const f64 t[][2] = {{4.20, 100}, {4.15, 95}, {4.10, 89}, {4.05, 83}, {4.00, 77}, {3.95, 70}, {3.90, 63}, {3.85, 55}, {3.80, 46},
                             {3.75, 37}, {3.70, 28}, {3.65, 19}, {3.60, 12}, {3.55, 8}, {3.50, 5}, {3.40, 2}, {3.30, 1}, {3.00, 0}};
  if (!std::isfinite(vc)) return -1;
  if (vc >= t[0][0]) return 100;
  for (std::size_t i = 0; i + 1 < sizeof t / sizeof t[0]; ++i)
    if (t[i + 1][0] <= vc && vc <= t[i][0]) return t[i + 1][1] + (vc - t[i + 1][0]) / (t[i][0] - t[i + 1][0]) * (t[i][1] - t[i + 1][1]);
  return 0;
}
/// battery.py trimmed(): readings of 3.0-9.5 V; 9 or more: the 3 highest and lowest dropped, the rest
/// averaged; 5-8: the median; fewer: no reading this second.
inline bool trimmed_volts(std::vector<f64> v, f64& out) {
  v.erase(std::remove_if(v.begin(), v.end(), [](f64 x) { return !(std::isfinite(x) && x >= 3.0 && x <= 9.5); }), v.end());
  if (v.size() < 5) return false;
  std::sort(v.begin(), v.end());
  if (v.size() >= 9) { f64 s = 0; for (std::size_t i = 3; i + 3 < v.size(); ++i) s += v[i]; out = s / static_cast<f64>(v.size() - 6); return true; }
  const std::size_t n = v.size();
  out = n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
  return true;
}
/// The battery the duck is trained for. kBatteryEmptyV: the pack at rest that the replica's runtime calls
/// empty (servo.py battery_percent, duck-control model.rs: 6.6 V = 0 %). kBatteryFloorV: the least the servo
/// model's battery gives under load (ServoMotor::vin_min of the Micro Duck, servo.cpp: 6 V) - below it the
/// servos push less than any duck in training had, and a pack without a protection board discharges too deep.
constexpr f64 kBatteryEmptyV = 6.6, kBatteryFloorV = 6.0;
/// The supply of the bus from a controller tick's read (Sensors::volts): trimmed_volts of the servos that answered.
inline bool supply_volts(const f64* volts, const bool* ok, int n, f64& out) {
  std::vector<f64> v;
  for (int i = 0; i < n; ++i) if (ok[i]) v.push_back(volts[i]);
  return trimmed_volts(std::move(v), out);
}
struct Battery {
  // one reading a second; "calm" (torque off, or holding without walking) readings for 30 s give the rest
  // estimate, the median of the last 30 s; while it works hard the estimate is rough (battery.py)
  std::deque<std::pair<f64, f64>> calm, all;   // (seconds, volts)
  f64 started = -1, last = -1;
  void add(f64 now_s, const std::vector<f64>& volts, bool heavy) {
    if (now_s - last < 1.0) return;
    f64 v;
    if (!trimmed_volts(volts, v)) return;
    if (last >= 0 && now_s - last > 10) { calm.clear(); all.clear(); started = -1; }   // a gap: start again
    last = now_s;
    if (started < 0) started = now_s;
    all.push_back({now_s, v});
    while (!all.empty() && now_s - all.front().first > 360) all.pop_front();
    if (heavy) calm.clear();
    else calm.push_back({now_s, v});
    while (!calm.empty() && now_s - calm.front().first > 300) calm.pop_front();
  }
  static f64 median(std::vector<f64> x) { std::sort(x.begin(), x.end()); const std::size_t n = x.size(); return n % 2 ? x[n / 2] : (x[n / 2 - 1] + x[n / 2]) / 2; }
  Value view(f64 now_s) const {
    Value o = Value::object();
    if (all.empty()) { o.set("state", "no reading"); return o; }
    o.set("volts", std::round(all.back().second * 100) / 100);
    if (now_s - started < 30) { o.set("state", "estimating"); return o; }
    std::vector<f64> last30;
    bool calm_run = !calm.empty() && calm.back().first - calm.front().first >= 30;
    for (const auto& [t, v] : (calm_run ? calm : all)) if (now_s - t <= 30) last30.push_back(v);
    if (last30.empty()) for (const auto& [t, v] : all) last30.push_back(v);
    const f64 v = median(last30);
    o.set("pack_volts", std::round(v * 100) / 100);
    o.set("percent", std::round(soc_from_cell(v / 2)));
    o.set("state", calm_run ? "at rest" : "under load (rough)");
    o.set("advice", "Under 6.6 V at rest the controller does not start, under 6.0 V under load it stops: charge then. Store it half full (about 7.4-7.6 V)");
    return o;
  }
};

// ---- SSH keys (sshkeys.py): one whole public key per line, no options; SHA256 fingerprints as ssh-keygen -l ----
inline bool b64decode(const std::string& in, std::string& out) {
  out.assign(in.size() * 3 / 4 + 3, '\0');
  const int n = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()), reinterpret_cast<const unsigned char*>(in.data()), static_cast<int>(in.size()));
  if (n < 0) return false;
  std::size_t pad = 0;
  for (std::size_t i = in.size(); i > 0 && in[i - 1] == '='; --i) ++pad;
  out.resize(static_cast<std::size_t>(n) - pad);
  return true;
}
inline std::string fingerprint(const std::string& blob) {
  unsigned char md[32];
  unsigned int len = 0;
  EVP_Digest(blob.data(), blob.size(), md, &len, EVP_sha256(), nullptr);
  unsigned char b64[64];
  const int n = EVP_EncodeBlock(b64, md, 32);
  std::string s(reinterpret_cast<char*>(b64), static_cast<std::size_t>(n));
  while (!s.empty() && s.back() == '=') s.pop_back();
  return "SHA256:" + s;
}
/// A key line: type, base64 blob (whose own first field is the type), optional comment. Empty on error.
inline bool parse_key(const std::string& line_in, std::string& type, std::string& blob64, std::string& comment, std::string& why) {
  const std::string line = trim(line_in);
  static const char* types[] = {"ssh-ed25519", "ssh-rsa", "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521",
                                "sk-ssh-ed25519@openssh.com", "sk-ecdsa-sha2-nistp256@openssh.com"};
  const std::size_t s1 = line.find(' ');
  if (s1 == std::string::npos) { why = "a public key: type, key, optional comment"; return false; }
  type = line.substr(0, s1);
  if (std::find_if(std::begin(types), std::end(types), [&](const char* t) { return type == t; }) == std::end(types)) {
    why = "not a public key type ssh knows (options such as command= are not taken)";
    return false;
  }
  std::string rest = trim(line.substr(s1 + 1));
  const std::size_t s2 = rest.find(' ');
  blob64 = s2 == std::string::npos ? rest : rest.substr(0, s2);
  comment = s2 == std::string::npos ? "" : trim(rest.substr(s2 + 1));
  std::string blob;
  if (!b64decode(blob64, blob) || blob.size() < 8) { why = "the key is not base64"; return false; }
  const u32 n = static_cast<u32>(static_cast<u8>(blob[0])) << 24 | static_cast<u32>(static_cast<u8>(blob[1])) << 16 | static_cast<u32>(static_cast<u8>(blob[2])) << 8 | static_cast<u8>(blob[3]);
  if (n + 4 > blob.size() || blob.substr(4, n) != type) { why = "the key's own type is not " + type; return false; }
  if (comment.find('\n') != std::string::npos) { why = "one line"; return false; }
  return true;
}

}  // namespace robotd_system
