// kern_robotd: the real Micro Duck in Kern Studio (docs/roboter.md). Runs on the duck's Radxa, owns its
// servo bus (the URT-2 / the board's UART at 1 Mbit/s), and serves Kern Studio and a WebSocket on the
// same origin: the Studio's "Roboter" panel (kern/web/studio/robot.mjs) speaks to it.
//
//   kern_robotd [--port /dev/ttyUSB0] [--virtual] [--http 8080] [--web <dir>] [--state <dir>]
//               [--calibration /etc/robot/feetech-ft5/hd1910-calibration.toml]
//   kern_robotd --messfahrt --id N --masse KG --laenge M --logs DIR [--trajektorie NAME | alle] ...
//               BAM's identification drive of one servo on a pendulum (see messfahrt below)
//   kern_robotd --messfahrt-pruefen DIR [--profil hd1910]
//               the drives in DIR against the servo's model: is this servo the one Kern trains for?
//
// What it does on the bus is kern::robot's (src/robot): the replica Studio's servo page, packet for packet
// (ServoOps), the runtime's tick (one sync read of the IMU board and the servos). --virtual puts the
// replica's HD-1910 simulator (VirtualBus) behind it instead of a port: the Studio works the same.
//
// The WebSocket (/robot/ws) carries JSON: {"seq": n, "op": "...", ...} -> {"seq": n, "ok": true, ...}
// or {"seq": n, "ok": false, "error": "..."}; and, while a page asked for it, {"t": "state", ...} at
// 20 Hz. The operations are the Studio's (servo_ops.py handle) plus Kern's: hello, telemetry,
// calibration, save_calibration, estop, joints (goals in model radians, the Lehrer's puppet).
#include <deque>
#include <csignal>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <linux/joystick.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "kern/core/json.h"
#include "kern/game/demos.h"
#include "kern/game/level.h"
#include "kern/game/walker_policy.h"
#include "kern/game/runtime.h"
#include "kern/game/walker.h"
#include "kern/gfx/renderer.h"
#include "kern/lehrer/kalibrierung.h"
#include "kern/robot/robot.h"
#include "motion_interlock.h"
#include "robotd_system.h"

// (tools/robotd_build.cpp: which build this program is)
extern const char* const kBuildSha;
extern const char* const kBuildDate;
extern const int kBuildVersion;

using namespace kern;
using namespace kern::robot;
using json::Value;

// The two networks the daemon carries itself (kern_robotd_networks.S: the repository's files, byte for byte).
extern "C" {
extern const u8 kern_robotd_walking[], kern_robotd_stand[], kern_robotd_velstand[];
extern const u32 kern_robotd_walking_size, kern_robotd_stand_size, kern_robotd_velstand_size;
}

namespace {

f64 mono_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

// ---- the serial port ------------------------------------------------------------------------------
static const char* const kBusHeld = ": another program has the servo bus - one daemon has the duck (sudo systemctl status kern-robotd)";

class SerialPort : public Transport {
 public:
  bool open_port(const std::string& path, std::string& why) {
    // (close-on-exec: a program the daemon runs - nmcli, bluetoothctl, the installer - must not carry the bus and its lock along)
    fd_ = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    // (EBUSY: another program holds it for itself - TIOCEXCL below, which refuses the open of everyone but root)
    if (fd_ < 0) { why = errno == EBUSY ? path + kBusHeld : path + ": " + std::strerror(errno); return false; }
    // One program speaks on the servo bus. Two that do read each other's answers: goals to the wrong servo,
    // positions that are another servo's. The lock is the kernel's and ends with the process, however it ends.
    if (flock(fd_, LOCK_EX | LOCK_NB) != 0) {
      why = path + kBusHeld;
      ::close(fd_);
      fd_ = -1;
      return false;
    }
    ioctl(fd_, TIOCEXCL);   // (and nobody but root opens it while it is held)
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
    // (a deadline for the whole of it: the packet's own time on the wire - 10 us a byte at 1 Mbit/s - and 20 ms. A line
    // that does not take it is given up, what waits is dropped, and the servos' silence is what the guard acts on: the
    // daemon goes on, its emergency stop with it. No tcdrain, which waits without an end.)
    const f64 end = mono_ms() + 20.0 + static_cast<f64>(bytes.size) * 0.01;
    std::size_t at = 0;
    while (at < bytes.size) {
      const ssize_t k = ::write(fd_, bytes.data + at, bytes.size - at);
      if (k > 0) { at += static_cast<std::size_t>(k); continue; }
      if ((k < 0 && errno != EAGAIN && errno != EINTR) || mono_ms() >= end) { tcflush(fd_, TCOFLUSH); return; }
      pollfd p{fd_, POLLOUT, 0};
      poll(&p, 1, 2);
    }
    for (int left = 1; left > 0;) {
      if (ioctl(fd_, TIOCOUTQ, &left) != 0) return;
      if (left <= 0) break;
      if (mono_ms() >= end) { tcflush(fd_, TCOFLUSH); return; }
      timespec t{0, static_cast<long>(std::min(left * 10, 1000)) * 1000};
      nanosleep(&t, nullptr);
    }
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

bool base64_decode(const std::string& in, std::string& out) {
  auto v = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out.clear();
  u32 acc = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=' || c == '\n' || c == '\r') continue;
    const int x = v(c);
    if (x < 0) return false;
    acc = acc << 6 | static_cast<u32>(x);
    bits += 6;
    if (bits >= 8) { bits -= 8; out += static_cast<char>((acc >> bits) & 0xFF); }
  }
  return true;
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
    // (onto the card before it takes the old one's place, and the place itself too: after a power cut there is the old
    // file or the new one, whole)
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    std::size_t at = 0;
    while (at < text.size()) {
      const ssize_t k = ::write(fd, text.data() + at, text.size() - at);
      if (k < 0 && errno == EINTR) continue;
      if (k <= 0) { ::close(fd); return false; }
      at += static_cast<std::size_t>(k);
    }
    const bool kept = ::fsync(fd) == 0;
    if (::close(fd) != 0 || !kept) return false;
  }
  if (std::rename(tmp.c_str(), path.c_str()) != 0) return false;
  const std::size_t slash = path.rfind('/');
  if (const int dir = ::open(slash == std::string::npos ? "." : path.substr(0, slash + 1).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); dir >= 0) { ::fsync(dir); ::close(dir); }
  return true;
}
void mkdirs(const std::string& path) {
  for (std::size_t i = 1; i <= path.size(); ++i)
    if (i == path.size() || path[i] == '/') ::mkdir(path.substr(0, i).c_str(), 0755);
}

// ---- clients ------------------------------------------------------------------------------------------
struct Client {
  int fd = -1;
  SSL* tls = nullptr;          // the https port (8443): Kern Studio on https://kernengine.de reaches the duck by wss://
  bool handshaken = false;
  std::string in, out;
  bool ws = false, closing = false, telemetry = false;
  bool twin = false;           // it takes every control tick as it happens (op "twin": the Studio's digital twin)
  // Who may drive the duck (docs/roboter.md "Zugang"): a connection from the board itself - that is where Tailscale
  // Serve hands the tailnet's devices on -, or one that said the duck's key.
  bool local = false, keyed = false;
  u32 id = 0;   // which connection this is (Daemon::driver: the one that has the duck's controls)
  f64 heard_ms = 0;   // when it last said something
};

/// What a connection may ask of the duck without having its controls (Daemon::driver): what only reads, and what stops.
/// Everything else moves the duck or changes it.
bool reads_or_stops(const std::string& op, const Value& m) {
  for (const char* reads : {"hello", "state", "telemetry", "twin", "system", "calibration", "info", "poses", "pad_state", "motions", "ssh_keys",
                            "wifi_status", "wifi_scan", "bt_scan", "audio", "update_check", "update_state", "mic_level", "calib_plan", "timing", "dump", "find", "take"})
    if (op == reads) return true;
  if (op == "estop" || op == "stop") return true;
  if (op.compare(0, 8, "virtual_") == 0) return true;   // (the world around the virtual duck - how it lies, its battery -, not a command to it; a real duck refuses them)
  if (op == "walk" || op == "torque" || op == "idle") return !m["on"].truthy();
  if (op == "log") return !m["clear"].truthy() && !m.has("on");   // (its rows as a file: read; recording on, off or cleared: changed)
  if (op == "access") return !m["tailscale"].truthy();            // (how a set-up stands: read; starting one: changed)
  if (op == "weight") return !m.has("kg") && !m.has("toes_kg");
  if (op == "ai_config") return !m["set"].is_object();
  if (op == "guide") { const std::string what = m["do"].as_string(); return what.empty() || what == "stop"; }   // (how it stands: read; its steps: changed)
  return false;
}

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

// ---- TLS (the https port) ------------------------------------------------------------------------------
// A page on https (Kern Studio on kernengine.de) may only open wss://. The duck has no public name, so it
// makes its own certificate on its first start (state dir: tls.key, tls.crt; EC P-256, ten years, its host
// name, name.local and its addresses). The browser asks once to trust it (the panel opens
// https://<duck>:8443/robot/trust for that); from then on the page speaks to the duck directly.
std::vector<std::string> local_addresses() {
  std::vector<std::string> out;
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
    char t[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, t, sizeof t);
    out.push_back(t);
  }
  freeifaddrs(list);
  return out;
}

bool make_certificate(const std::string& key_path, const std::string& crt_path, std::string& why) {
  EVP_PKEY* key = EVP_EC_gen("P-256");
  X509* x = X509_new();
  if (!key || !x) { why = "no key"; return false; }
  X509_set_version(x, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(x), static_cast<long>(time(nullptr)));
  X509_gmtime_adj(X509_getm_notBefore(x), -86400);
  X509_gmtime_adj(X509_getm_notAfter(x), 3650L * 86400);
  X509_set_pubkey(x, key);
  char host[256] = "duck";
  gethostname(host, sizeof host - 1);
  X509_NAME* name = X509_get_subject_name(x);
  X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Kern Micro Duck"), -1, -1, 0);
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(host), -1, -1, 0);
  X509_set_issuer_name(x, name);
  std::string san = std::string("DNS:") + host + ",DNS:" + host + ".local,DNS:localhost";
  for (const std::string& a : local_addresses()) san += ",IP:" + a;
  X509V3_CTX ctx;
  X509V3_set_ctx_nodb(&ctx);
  X509V3_set_ctx(&ctx, x, x, nullptr, nullptr, 0);
  if (X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, NID_subject_alt_name, san.c_str())) { X509_add_ext(x, ext, -1); X509_EXTENSION_free(ext); }
  if (X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, NID_basic_constraints, "critical,CA:TRUE")) { X509_add_ext(x, ext, -1); X509_EXTENSION_free(ext); }
  if (!X509_sign(x, key, EVP_sha256())) { why = "cannot sign"; return false; }
  FILE* f = std::fopen(key_path.c_str(), "w");
  if (!f) { why = key_path + ": " + std::strerror(errno); return false; }
  chmod(key_path.c_str(), 0600);
  PEM_write_PrivateKey(f, key, nullptr, nullptr, 0, nullptr, nullptr);
  std::fclose(f);
  f = std::fopen(crt_path.c_str(), "w");
  if (!f) { why = crt_path + ": " + std::strerror(errno); return false; }
  PEM_write_X509(f, x);
  std::fclose(f);
  X509_free(x);
  EVP_PKEY_free(key);
  return true;
}

SSL_CTX* tls_context(const std::string& dir, std::string& why) {
  mkdirs(dir);
  const std::string key = dir + "/tls.key", crt = dir + "/tls.crt";
  std::string have;
  if (!read_file(crt, have) && !make_certificate(key, crt, why)) return nullptr;
  SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
  SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
  if (SSL_CTX_use_certificate_file(ctx, crt.c_str(), SSL_FILETYPE_PEM) != 1 || SSL_CTX_use_PrivateKey_file(ctx, key.c_str(), SSL_FILETYPE_PEM) != 1) {
    why = "the certificate in " + dir + " does not load";
    SSL_CTX_free(ctx);
    return nullptr;
  }
  return ctx;
}

/// Reads what came (-1: closed, 0: nothing yet).
ssize_t client_read(Client& c, char* buf, std::size_t n) {
  if (!c.tls) { const ssize_t k = ::read(c.fd, buf, n); return k > 0 ? k : (k < 0 && errno == EAGAIN ? 0 : -1); }
  if (!c.handshaken) {
    const int r = SSL_accept(c.tls);
    if (r == 1) c.handshaken = true;
    else { const int e = SSL_get_error(c.tls, r); return e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE ? 0 : -1; }
  }
  const int k = SSL_read(c.tls, buf, static_cast<int>(n));
  if (k > 0) return k;
  const int e = SSL_get_error(c.tls, k);
  return e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE ? 0 : -1;
}
/// Writes what it can (-1: closed).
ssize_t client_write(Client& c, const char* buf, std::size_t n) {
  if (!c.tls) { const ssize_t k = ::write(c.fd, buf, n); return k >= 0 ? k : (errno == EAGAIN ? 0 : -1); }
  if (!c.handshaken) return 0;
  const int k = SSL_write(c.tls, buf, static_cast<int>(n));
  if (k > 0) return k;
  const int e = SSL_get_error(c.tls, k);
  return e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE ? 0 : -1;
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
  std::string cal_path = "/etc/robot/feetech-ft5/hd1910-calibration.toml", cal_note, cal_unread;
  std::string web = ".", state_dir = "/var/lib/kern-robot", port_name;
  bool is_virtual = false;
  // The duck's key (KERN_ROBOT_KEY in its settings, made when its owner secures it - the panel's "Secure it", or
  // kern-duck key): what a device in the same network says once to drive the duck. Empty: none is asked for - a
  // duck as it is installed, reachable for the first device that sets it up.
  std::string key;
  std::string conf_path;   // the duck's settings (/etc/kern-robot.conf): where a key made here is kept
  /// Twelve characters nobody guesses, in three groups to read and type: xxxx-xxxx-xxxx.
  static std::string new_key() {
    unsigned char raw[12] = {};
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    const bool got = fd >= 0 && ::read(fd, raw, sizeof raw) == static_cast<ssize_t>(sizeof raw);
    if (fd >= 0) ::close(fd);
    if (!got) return "";
    std::string k;
    for (int i = 0; i < 12; ++i) {
      if (i && i % 4 == 0) k += '-';
      k += "abcdefghijklmnopqrstuvwxyz234567"[raw[i] & 31];
    }
    return k;
  }
  /// One line NAME=value of the duck's settings, the others as they are; the file for root only (the key is in it).
  bool save_setting(const std::string& name, const std::string& value) {
    std::string text, out;
    read_file(conf_path, text);
    bool found = false;
    for (std::size_t at = 0; at < text.size();) {
      const std::size_t end = std::min(text.find('\n', at), text.size());
      const std::string line = text.substr(at, end - at);
      if (line.rfind(name + "=", 0) == 0) { out += name + "=" + value + "\n"; found = true; }
      else if (!line.empty() || end < text.size()) out += line + "\n";
      at = end + 1;
    }
    if (!found) out += name + "=" + value + "\n";
    if (!write_file_atomic(conf_path, out)) return false;
    chmod(conf_path.c_str(), 0600);
    return true;
  }
  /// op "access" {tailscale}: how the duck is reached, and - with tailscale - the set-up that makes it reachable for
  /// the devices of its owner's tailnet, started from the panel: kern-duck access-set --tailscale beside the daemon
  /// (it installs Tailscale when the board has none, logs the board in, starts Serve), what it says kept in
  /// <state>/access.log. Tailscale's login is a link its owner opens: the panel shows it as soon as Tailscale says it.
  Value access(const Value& m) {
    Value r = Value::object();
    r.set("ok", true);
    const std::string log_path = state_dir + "/access.log";
    const char* tool = getenv("KERN_DUCK");
    if (m["tailscale"].truthy()) {
      if (access_busy()) { r.set("ok", false); r.set("error", "the set-up is running already"); return r; }
      std::string out;
      const std::string script = "KERN_ROBOT_CONF=" + shell_quote(conf_path) + " " + shell_quote(tool ? tool : "/usr/local/bin/kern-duck") + " access-set --tailscale > " +
                                 shell_quote(log_path) + " 2>&1; echo \"KERN-ACCESS-DONE $?\" >> " + shell_quote(log_path);
      write_file_atomic(log_path, "");
      if (robotd_system::run({"sh", "-c", "( " + script + " ) > /dev/null 2>&1 &"}, out, 10) != 0) { r.set("ok", false); r.set("error", "the set-up did not start: " + robotd_system::trim(out)); return r; }
      log("access", "info", "Tailscale: the set-up started");
    }
    const std::string said = robotd_system::slurp(log_path);
    const std::size_t done = said.rfind("KERN-ACCESS-DONE ");
    const bool started = !said.empty() || m["tailscale"].truthy();
    r.set("busy", started && done == std::string::npos);
    if (done != std::string::npos) {
      // (finished: the duck's name in the tailnet, if it has one now, is in its settings)
      std::string text;
      read_file(conf_path, text);
      for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        if (text.compare(at, 19, "KERN_ROBOT_ADDRESS=") == 0) address = text.substr(at + 19, end - at - 19);
        at = end + 1;
      }
      r.set("done", true);
      r.set("failed", address.empty());
    }
    // Tailscale's login link, while it waits for it to be opened
    if (const std::size_t at = said.rfind("https://login.tailscale.com/"); at != std::string::npos && done == std::string::npos) {
      std::size_t end = at;
      while (end < said.size() && !std::isspace(static_cast<unsigned char>(said[end]))) ++end;
      r.set("login", said.substr(at, end - at));
    }
    // (its last words, for the panel: what it is doing, or why it did not work)
    std::string tail = done == std::string::npos ? said : said.substr(0, done);
    while (!tail.empty() && (tail.back() == '\n' || tail.back() == ' ')) tail.pop_back();
    if (tail.size() > 600) tail = tail.substr(tail.size() - 600);
    r.set("said", tail);
    r.set("address", address);
    r.set("key", !key.empty());
    return r;
  }
  bool access_busy() const {
    const std::string said = robotd_system::slurp(state_dir + "/access.log");
    return !said.empty() && said.find("KERN-ACCESS-DONE ") == std::string::npos;
  }
  static std::string shell_quote(const std::string& s) {
    std::string q = "'";
    for (char ch : s) { if (ch == '\'') q += "'\\''"; else q += ch; }
    return q + "'";
  }

  /// op "secure" {on, renew}: the duck asks the devices of its network for its key from now on (or no more). The
  /// device that says so gets the key - it is the one that hands it on (the panel's link for another device).
  Value secure(const Value& m, Client& c) {
    Value r = Value::object();
    auto refuse = [&](const std::string& why) { r.set("ok", false); r.set("error", why); return r; };
    const bool on = m["on"].truthy();
    const std::string next = !on ? "" : key.empty() || m["renew"].truthy() ? new_key() : key;
    if (on && next.empty()) return refuse("the duck could not make a key");
    if (next != key) {
      if (!save_setting("KERN_ROBOT_KEY", next)) return refuse("the duck's settings cannot be written: " + conf_path);
      key = next;
      for (Client& other : clients) other.keyed = false;   // (who had the old key says the new one)
      log("access", "info", on ? "the duck asks the devices of its network for its key now" : "the duck asks for no key any more");
    }
    c.keyed = on;
    r.set("ok", true);
    r.set("key", key);
    return r;
  }
  // One device has the duck's controls (docs/roboter.md "Ein Gerät steuert"): the connection that first asked for
  // something that moves or changes the duck, until it closes or another one takes over. Every other connection
  // reads and may stop - nothing else. 0: nobody has them.
  u32 driver = 0, next_client = 0;
  bool connected(u32 id) const {
    for (const Client& c : clients) if (c.id == id && c.ws && !c.closing) return true;
    return false;
  }
  /// The controls go to `c` (0: to nobody). What the one before commanded ends with it: the duck stands - it stays
  /// on its controller - and no stick of a page is held any more.
  void hand_controls(u32 to, const char* why) {
    if (to == driver) return;
    if(interlocked)gate_ctl.neutral();
    if (driver && brain.on) {
      drive(0, 0, 0);
      brain.pad_until = 0;
    }
    driver = to;
    log("access", "info", why);
  }
  std::string address;   // the name the tailnet's devices reach it by (KERN_ROBOT_ADDRESS), "" without Tailscale
  bool trusted(const Client& c) const { return key.empty() || c.local || c.keyed; }
  bool key_is(const std::string& said) const {
    if (key.empty() || said.size() != key.size()) return false;
    unsigned char diff = 0;   // (every character compared: the time says nothing about where it differs)
    for (std::size_t i = 0; i < key.size(); ++i) diff |= static_cast<unsigned char>(key[i] ^ said[i]);
    return diff == 0;
  }
  // ---- the system pages (robotd_system.h) ----
  robotd_system::Battery battery;
  std::string ssh_home, ssh_user = "radxa", camera_cmd, audio_device = "default", site = "https://kernengine.de";
  std::string camera_jpeg;
  f64 camera_at = -1e9;
  f64 power_at = -1;
  std::string power_action;
  // What it is told to go, and until when: a page drives by saying it again and again (kTwistMs). One that hangs, a
  // tab in the background or a connection that broke says nothing, and the duck stands.
  static constexpr f64 kTwistMs = 500;
  static constexpr f64 kSteppingRad = 3;   // rad/s, all ten leg joints together (simulated: standing 0.04 at most, turning 11, walking 18)
  f64 twist_mag = 0, twist_until = 0;
  void drive(f32 forward, f32 strafe, f32 turn) {
    twist_mag = std::fabs(forward) + std::fabs(strafe) + std::fabs(turn);
    twist_until = mono_ms() + kTwistMs;
    if (brain.world) brain.world->walker_command(brain.duck, forward, strafe, turn, twist_mag > 0 ? static_cast<f32>(kTwistMs / 1000) : -1.0f);
  }
  /// Somebody drives it now: the sliders' command, or a stick off its middle.
  bool told_to_go() const {
    return twist_mag > 0.02 || (mono_ms() < brain.pad_until && (std::fabs(brain.pad.move_x) > 0.05f || std::fabs(brain.pad.move_y) > 0.05f));
  }
  // the gamepad on the duck itself (padd: a Bluetooth pad paired with the board, read as /dev/input/js*)
  // Which one (KERN_ROBOT_PAD): "" the first of /dev/input/js0..3, a device's path that one, "none" none. A computer
  // can have something that reports as a joystick without being a pad, at rest off its middle - and whatever is read
  // here drives the duck.
  std::string js_device;
  int js_fd = -1;
  std::string js_name;
  f64 js_retry = 0;
  f32 js_axis[8] = {};
  u32 js_buttons = 0;
  // The gait this duck walks on unless another is chosen: velstand - the one network Kern's Lehrer trained
  // for its HD-1910 servos: it walks, stands, falls and gets up (load_policies, docs/walker.md). The other,
  // alpha, is the Lehrer's pair: one walks, the other stands and gets it up after a fall.
  std::string gait = "velstand";
  std::string pickup = "auto";   // the pause while a hand lifts it: ControllerComponent::pickup (auto, on, off)
  u32 virtual_counter = 1;
  std::vector<u8> present = std::vector<u8>(std::begin(kJointIds), std::end(kJointIds));
  ImuDecoder imu{Calibration::factory().imu_mount_quat};
  // The IMU board's place in the state's sync read (robot.h ImuPlace): found on the bus when the daemon starts, and
  // asked for again when the board has been silent at the place it had - a duck switched on later, another board.
  ImuFound imu_found;
  ImuPlace imu_place = ImuPlace::last;
  i32 imu_silent = 0;
  bool imu_asked = false;
  void find_imu() {
    const ImuFound was = imu_found;
    imu_found = find_imu_place(*bus, Span<const u8>(present));
    imu_place = imu_found.place;
    imu_silent = 0;
    if (imu_asked && was.place == imu_found.place && was.answers() == imu_found.answers()) return;   // (said already)
    imu_asked = true;
    char text[200];
    if (imu_found.answers())
      std::snprintf(text, sizeof text, "the IMU board answers %s in the sync read (%d of %d there, %d of %d %s)", imu_place == ImuPlace::first ? "first" : "last",
                    imu_place == ImuPlace::first ? imu_found.first_ok : imu_found.last_ok, imu_found.rounds,
                    imu_place == ImuPlace::first ? imu_found.last_ok : imu_found.first_ok, imu_found.rounds, imu_place == ImuPlace::first ? "last" : "first");
    else
      std::snprintf(text, sizeof text, "the IMU board (id 200) answers the sync read neither last nor first (0 of %d each): the controller does not start without it", imu_found.rounds);
    log("imu", imu_found.answers() ? "info" : "warn", text);
    std::fprintf(stderr, "kern_robotd: %s\n", text);   // (the journal has it too: the page's log is gone with the page)
  }
  std::vector<Client> clients;
  // What waits for the board or the network - Wi-Fi, updates, Bluetooth, sound, the camera, the AI - does not wait in the
  // control loop. One lock guards all of the daemon's state: the loop has it but while it polls; such an operation runs in
  // a thread of its own that has it too, but gives it back for as long as an outside program runs (robotd_system::run).
  // So there is one thing at a time as ever, and the 50 Hz, the guard and the emergency stop never wait for a program.
  std::mutex whole;
  i32 outside_now = 0;
  static constexpr i32 kOutsideMost = 8;
  static bool goes_outside(const std::string& op) {
    for (const char* o : {"system", "wifi_status", "wifi_scan", "wifi_connect", "wifi_forget", "hotspot", "ssh_keys", "ssh_add", "ssh_remove", "update_state", "update_check", "update_apply",
                          "voice", "speak", "audio", "mic_level", "ai_chat", "bt_scan", "bt_pair", "bt_forget", "access"})
      if (op == o) return true;
    return false;
  }
  /// `work` in a thread of its own; what it returns goes to the client, should that still be there.
  bool outside(u32 to, std::function<std::string()> work) {
    if (outside_now >= kOutsideMost) return false;
    ++outside_now;
    std::thread([this, to, work = std::move(work)] {
      std::lock_guard<std::mutex> lock(whole);
      robotd_system::given_back = &whole;
      const std::string said = work();
      robotd_system::given_back = nullptr;
      for (Client& c : clients) if (c.id == to && !c.closing) c.out += said;
      --outside_now;
    }).detach();
    return true;
  }
  f64 stall_ms = 0;        // op virtual_stall: the control loop held up (the virtual duck's tests)
  i32 stall_ticks = 0;
  bool virtual_file = false;   // the virtual duck with a calibration file of its own (--calibration: the tests)

  // ---- the Studio's log (what each operation did; the page's log pane) ----
  std::vector<std::string> log_lines;
  void log(const std::string& cat, const std::string& level, const std::string& text) {
    Value m = Value::object();
    m.set("t", "log"); m.set("cat", cat); m.set("level", level); m.set("text", text);
    m.set("ms", std::floor(mono_ms()));
    const std::string j = json::stringify(m);
    log_lines.push_back(j);
    if (log_lines.size() > 300) log_lines.erase(log_lines.begin());
    const std::string f = ws_frame(j);
    for (Client& c : clients) if (c.ws && !c.closing && trusted(c) && c.out.size() < (1u << 20)) c.out += f;
  }

  // ---- Lebendigkeit (servo_ops.py idle / GESTURES): the head's small random moves -------------------
  struct Gesture { std::vector<std::pair<std::map<u8, f64>, f64>> parts; };
  struct Idle { bool on = false; std::vector<std::pair<std::map<u8, f64>, f64>> queue; f64 next = 0; std::map<u8, i32> center; i32 last = -1; u64 rng = 0x2545F4914F6CDD1DULL; };
  Idle idle;
  f64 urand(f64 a, f64 b) { idle.rng ^= idle.rng << 13; idle.rng ^= idle.rng >> 7; idle.rng ^= idle.rng << 17; return a + (b - a) * static_cast<f64>(idle.rng % 1000000) / 1e6; }
  /// One gesture of the Studio's table, s = +1 or -1 (which side). {} = hold for that long.
  std::vector<std::pair<std::map<u8, f64>, f64>> gesture(i32 k, f64 s) {
    switch (k) {
      case 0: return {{{{33, 14 * s}, {32, 8 * s}}, 0.5}, {{}, urand(0.6, 1.4)}, {{{33, 0}, {32, 0}}, 0.6}};                        // head tilt
      case 1: return {{{{32, 30 * s}, {33, -5 * s}, {31, 4}}, 0.6}, {{}, urand(0.8, 1.8)}, {{{32, 0}, {33, 0}, {31, 0}}, 0.7}};     // look aside
      case 2: return {{{{32, -20}}, 0.3}, {{{32, 20}}, 0.38}, {{{32, -12}}, 0.32}, {{{32, 0}}, 0.35}};                             // shake
      case 3: return {{{{31, 12}}, 0.3}, {{{31, -7}}, 0.34}, {{{31, 6}}, 0.3}, {{{31, 0}}, 0.35}};                                 // nod
      case 4: return {{{{34, 16}}, 0.22}, {{{34, 0}}, 0.26}, {{{34, 13}}, 0.22}, {{{34, 0}}, 0.28}};                               // quack twice
      case 5: return {{{{33, 12 * s}, {31, -8}, {34, 9}}, 0.55}, {{}, urand(0.5, 1.0)}, {{{34, 0}}, 0.25}, {{{33, 0}, {31, 0}}, 0.6}};  // curious
      case 6: return {{{{32, 18 * s}, {31, 6}}, 0.45}, {{{32, -18 * s}, {31, 6}}, 0.7}, {{{32, 0}, {31, 0}}, 0.5}};                // scan
      default: return {{{{33, 7}, {32, 6}}, 0.18}, {{{33, -7}, {32, -6}}, 0.2}, {{{33, 0}, {32, 0}}, 0.25}};                         // shiver
    }
  }
  void tick_idle() {
    if (!idle.on || ops->halted) { idle.on = false; return; }
    if (mono_ms() < idle.next) return;
    if (idle.queue.empty()) {
      // the Studio's bag: weights 3 3 2 2 2 2 2 1; the same one twice is drawn again once
      static const i32 bag[] = {0, 0, 0, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7};
      i32 g = bag[static_cast<i32>(urand(0, 17)) % 17];
      if (g == idle.last) g = bag[static_cast<i32>(urand(0, 17)) % 17];
      idle.last = g;
      idle.queue = gesture(g, urand(0, 1) < 0.5 ? -1 : 1);
      idle.queue.push_back({{}, urand(0.3, 1.5)});
    }
    auto [delta, sec] = idle.queue.front();
    idle.queue.erase(idle.queue.begin());
    if (!delta.empty()) {
      Goals g;
      for (auto& [id, d] : delta) {
        if (!idle.center.count(id)) continue;
        const JointCalibration* j = cal.joint(id);
        g.push_back({id, std::max(0, std::min(4095, static_cast<i32>(std::nearbyint(idle.center[id] + d * 4096.0 / 360 * (j ? j->direction : -1)))))});
      }
      if (!g.empty()) ops->profile(g, sec, 35);
      idle.next = mono_ms() + (sec + 0.06) * 1000;
    } else {
      idle.next = mono_ms() + sec * 1000;
    }
  }

  // ---- the IMU board's mounting, recorded on the duck (imu_calib.py's samples at 10 Hz) ----
  std::map<std::string, std::vector<ImuSample>> imu_samples;
  std::string imu_recording;
  u64 telemetry_ticks = 0;
  ImuData last_imu;
  bool last_imu_ok = false;

  // ---- the Studio's saved poses (servo-poses/*.json: {name, time, rows [{id, joint, pos, deg}]}) ----
  std::string poses_dir() { return state_dir + "/servo-poses"; }
  std::vector<std::string> list_dir(const std::string& dir) {
    std::vector<std::string> out;
    if (FILE* p = popen(("ls -1 '" + dir + "' 2>/dev/null").c_str(), "r")) {
      char line[512];
      while (std::fgets(line, sizeof line, p)) {
        std::string f(line);
        while (!f.empty() && (f.back() == '\n' || f.back() == '\r')) f.pop_back();
        out.push_back(f);
      }
      pclose(p);
    }
    std::sort(out.begin(), out.end());
    return out;
  }
  Value list_poses() {
    Value a = Value::array();
    for (const std::string& fn : list_dir(poses_dir())) {
      if (fn.size() < 6 || fn.compare(fn.size() - 5, 5, ".json") != 0) continue;
      std::string text;
      Value p;
      if (!read_file(poses_dir() + "/" + fn, text) || !json::parse(text, p)) continue;
      Value o = Value::object();
      o.set("file", fn);
      o.set("name", p["name"].is_string() ? p["name"].as_string() : fn.substr(0, fn.size() - 5));
      o.set("time", p["time"].is_string() ? p["time"].as_string() : std::string());
      Value goals = Value::object();
      for (const Value& row : p["rows"].items()) goals.set(std::to_string(static_cast<i32>(row["id"].as_number())), row["pos"]);
      o.set("goals", std::move(goals));
      a.push(std::move(o));
    }
    return a;
  }
  /// After a zero calibration the same physical pose reads `delta` steps otherwise: the saved poses move along.
  std::vector<std::string> shift_saved_poses(const std::map<u8, i32>& deltas, i32 sign) {
    std::vector<std::string> changed;
    for (const std::string& fn : list_dir(poses_dir())) {
      if (fn.size() < 6 || fn.compare(fn.size() - 5, 5, ".json") != 0) continue;
      std::string text;
      Value p;
      if (!read_file(poses_dir() + "/" + fn, text) || !json::parse(text, p)) continue;
      bool hit = false;
      Value* rows = p.find("rows");
      if (!rows) continue;
      for (Value& row : rows->items()) {
        auto it = deltas.find(static_cast<u8>(row["id"].as_number()));
        if (it == deltas.end() || !it->second) continue;
        const i32 pos = static_cast<i32>(row["pos"].as_number()) + sign * it->second;
        row.set("pos", pos);
        row.set("deg", std::round((pos - 2048) * 3600.0 / 4096) / 10);
        hit = true;
      }
      if (hit && write_file_atomic(poses_dir() + "/" + fn, json::stringify(p, 1))) changed.push_back(fn);
    }
    return changed;
  }
  bool save_calibration_file(std::string* why) {
    if (!cal_unread.empty()) { if (why) *why = unread(); return false; }
    if (is_virtual && !virtual_file) return true;
    mkdirs(cal_path.substr(0, cal_path.rfind('/')));
    if (!write_file_atomic(cal_path, format_calibration(cal))) { if (why) *why = "cannot write " + cal_path; return false; }
    return true;
  }

  // a move under way (the Studio's thread: here ticks of the loop)
  struct Move { bool on = false, stream = false; Goals goals, start; f64 t0 = 0, seconds = 0; };
  Move move;

  /// The robot's policy set (micro_duck_manifest). Three of its networks the daemon carries itself, so a
  /// duck without a single file walks, stands and gets up - the three Kern's Lehrer trained for the HD-1910
  /// duck (tools/kern_robotd_networks.S): velstand (kern/policies/velstand_hd1910.onnx: walks, stands and
  /// gets up), and the alpha gait's pair, alpha_walking (velocity_hd1910.onnx) and alpha_stand
  /// (standup_hd1910.onnx). The others come from --policies: Pollen's microduck-policies files and Kern's,
  /// as kern/third_party/microduck holds them.
  std::string policies_dir = "/opt/kern-robot/policies";
  /// Where each of the three is from: "file" (--policies: the one put there, a network the Lehrer trained
  /// for this duck) or "builtin" - the hello says so.
  std::string velstand_from = "builtin";
  std::string alpha_walking_from = "builtin", alpha_stand_from = "builtin";
  /// Whether `pol` may be one of the three on this duck: one Kern's Lehrer trained (its metadata says so).
  /// Pollen's velstand.onnx, alpha_walking.onnx and alpha_stand.onnx belong to Pollen's set and lie in
  /// --policies with it, but they were trained for XL330 servos - they do not take the place of the
  /// networks built in.
  static bool lehrers(const game::WalkerPolicy& pol) { return !pol.meta("lehrer").empty(); }
  static bool register_builtin(const char* file, const u8* bytes, u32 size) {
    auto pol = std::make_shared<game::WalkerPolicy>();
    if (!game::parse_onnx_policy(Span<const u8>(bytes, size), *pol)) return false;
    pol->file = file;
    game::register_walker_policy(pol);
    return true;
  }
  i32 load_policies() {
    Value m;
    if (!json::parse(game::micro_duck_manifest(), m)) return 0;
    if (!register_builtin("alpha_walking.onnx", kern_robotd_walking, kern_robotd_walking_size) || !register_builtin("alpha_stand.onnx", kern_robotd_stand, kern_robotd_stand_size) ||
        !register_builtin("velstand.onnx", kern_robotd_velstand, kern_robotd_velstand_size))
      std::fprintf(stderr, "kern_robotd: a network built in does not parse (kern_robotd_networks.S)\n");
    i32 n = 0;
    for (const Value& p : m["policies"].items()) {
      const std::string file = p["file"].as_string();
      // The file in --policies comes first: the network copied or sent to the duck, when the Lehrer
      // trained it (lehrers); only without it the built-in one runs.
      std::string bytes, why;
      if (read_file(policies_dir + "/" + file, bytes)) {
        auto pol = std::make_shared<game::WalkerPolicy>();
        if (!game::parse_onnx_policy(Span<const u8>(reinterpret_cast<const u8*>(bytes.data()), bytes.size()), *pol, &why)) {
          log("policy", "warn", file + ": " + why);
          std::fprintf(stderr, "kern_robotd: %s/%s is not a network the duck runs: %s\n", policies_dir.c_str(), file.c_str(), why.c_str());
        } else if (file == "velstand.onnx" && !lehrers(*pol)) {
          log("policy", "info", "velstand.onnx in " + policies_dir + " is not one Kern's Lehrer trained (Pollen's is for XL330 servos): the duck walks on the network built in for its HD-1910 servos");
        } else if (file == "alpha_walking.onnx" && !lehrers(*pol)) {
          log("policy", "info", "alpha_walking.onnx in " + policies_dir + " is not one Kern's Lehrer trained (Pollen's is for XL330 servos): the duck walks on the network built in for its HD-1910 servos");
        } else if (file == "alpha_stand.onnx" && !lehrers(*pol)) {
          log("policy", "info", "alpha_stand.onnx in " + policies_dir + " is not one Kern's Lehrer trained (Pollen's is for XL330 servos): the duck stands and gets up on the network built in for its HD-1910 servos");
        } else if (const std::string wrong = network_wrong(file, *pol); !wrong.empty()) {
          log("policy", "warn", wrong + " (the file in " + policies_dir + ") - not used");
          std::fprintf(stderr, "kern_robotd: %s - not used\n", wrong.c_str());
        } else {
          pol->file = file;
          game::register_walker_policy(pol);
          if (file == "velstand.onnx") velstand_from = "file";
          if (file == "alpha_walking.onnx") alpha_walking_from = "file";
          if (file == "alpha_stand.onnx") alpha_stand_from = "file";
          ++n;
          continue;
        }
      }
      if (game::walker_policy(file)) ++n;
    }
    return n;
  }

  /// The Lehrer's networks sent to the duck before (state dir motions/<name>.onnx and .json).
  void load_motions() {
    if (FILE* p = popen(("ls -1 '" + state_dir + "/motions' 2>/dev/null").c_str(), "r")) {
      char line[512];
      while (std::fgets(line, sizeof line, p)) {
        std::string f(line);
        while (!f.empty() && (f.back() == '\n' || f.back() == '\r')) f.pop_back();
        if (f.size() < 6 || f.compare(f.size() - 5, 5, ".onnx") != 0) continue;
        game::MotionAsset mo;
        mo.name = f.substr(0, f.size() - 5);
        std::string bytes, meta;
        if (!game::motion_name_ok(mo.name) || !read_file(state_dir + "/motions/" + f, bytes)) continue;
        Value v;
        if (read_file(state_dir + "/motions/" + mo.name + ".json", meta) && json::parse(meta, v)) mo.duration = static_cast<f32>(v["duration"].as_number(1.2));
        mo.onnx = std::make_shared<const std::string>(std::move(bytes));
        brain.motions.push_back(mo);
      }
      pclose(p);
    }
  }

  /// The calibration of this duck, from its file. Three outcomes, and the daemon says which (hello `calibration`,
  /// `calibration_unread`): the file read - it is the calibration; no file - a new duck, the factory one (2048, -1,
  /// nothing calibrated), which the first calibration writes; a file that is there and cannot be read (not opened,
  /// not TOML, not 15 joints) - `cal_unread` says why. Then the factory values stand in for a calibration that
  /// exists: nothing is moved by them (poses, the controller) and nothing is written over the file (unread()).
  void load_calibration() {
    cal_unread.clear();
    std::string text, why;
    errno = 0;
    if (!read_file(cal_path, text)) {
      struct stat st{};
      if (::lstat(cal_path.c_str(), &st) != 0) { cal_note = "no calibration file at " + cal_path + ": the factory one (2048, -1, not calibrated)"; return; }
      std::ifstream probe(cal_path, std::ios::binary);
      cal_unread = std::string("it cannot be opened (") + std::strerror(probe ? EIO : errno ? errno : EACCES) + ")";
      cal_note = cal_path + ": " + cal_unread;
      return;
    }
    Calibration c;
    if (!parse_calibration(text, c, &why)) { cal_unread = why; cal_note = cal_path + ": " + why; return; }
    cal = c;
    imu = ImuDecoder(cal.imu_mount_quat);
    cal_note = cal_path;
  }
  /// What an operation that needs this duck's calibration answers while its file is not read.
  std::string unread() const {
    return "the calibration file " + cal_path + " is there and could not be read (" + cal_unread + "): the duck is not moved with factory values, and the file is not written over - repair it under Calibration file";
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
    if(interlocked){
      Value s=Value::object(), im=Value::object(), q=Value::array(), gyro=Value::array(), gravity=Value::array();
      s.set("t","state");s.set("walking",brain.on);s.set("walk_ticks",double(brain.ticks));
      s.set("driving",brain.driving);s.set("interlock",gate_ctl.reported);
      s.set("walk_ended",brain.ended);s.set("sample_age_ms",sample_ms?mono_ms()-sample_ms:-1.);
      s.set("battery_source","regulated rail, SOC unavailable");
      std::vector<std::pair<u8,bool>> got;
      std::vector<ServoState> st;
      for(int i=0;i<kJoints;i++){
        got.emplace_back(kJointIds[i],snapshot.joint_ok[i]);
        st.push_back(snapshot.raw[i]);
      }
      s.set("rows",joint_rows(got,st,{}));
      for(auto f:snapshot.imu.quat)q.push(f);
      for(auto f:snapshot.imu.gyro)gyro.push(f);
      for(auto f:snapshot.imu.gravity)gravity.push(f);
      im.set("quat",std::move(q));im.set("gyro",std::move(gyro));im.set("gravity",std::move(gravity));
      im.set("ready",snapshot.imu_ok&&robot&&robot->imu().ready());
      s.set("imu",std::move(im));return s;
    }
    // (the board at the place it answers at - Robot::read; silent there for three seconds of states while nothing
    // drives: asked for again at both places)
    if (imu_silent >= 30 && !brain.on && !move.on && !guide.active()) find_imu();
    const std::vector<u8> ids = state_ids(Span<const u8>(present), imu_place);
    const std::size_t board_at = imu_place == ImuPlace::first ? 0 : ids.size() - 1, servos_at = imu_place == ImuPlace::first ? 1 : 0;
    const f64 asked_ms = bus->wire().now_ms();
    std::vector<Reply> r = bus->sync_read(Span<const u8>(ids), kRegPresent, kStateLen);
    const f64 answered_ms = bus->wire().now_ms();
    std::vector<Reply> tq = bus->sync_read(Span<const u8>(present), kRegTorque, 1);
    const Reply board = r[board_at];
    imu_silent = board.ok() ? 0 : imu_silent + 1;
    std::vector<std::pair<u8, bool>> got;
    std::vector<ServoState> st;
    for (std::size_t k = 0; k < present.size(); ++k) {
      const Reply& one = r[servos_at + k];
      got.push_back({present[k], one.ok()});
      st.push_back(one.ok() ? decode_state(one.error, Span<const u8>(one.params)) : ServoState{});
    }
    Value s = Value::object();
    s.set("t", "state");
    s.set("rows", joint_rows(got, st, tq));
    if (update_started && can_update()) s.set("updating", true);   // (every device's page follows it, whoever started it)
    // (the board's answer checked before anything of it is shown, recorded or solved with - ImuDecoder::decode_reply;
    // an answer that is not valid is said with its reason, not shown as data)
    ImuData d;
    if (board.ok() && !imu.decode_reply(board, d, answered_ms, answered_ms - asked_ms)) s.set("imu_refused", imu.refused());
    else if (board.ok()) {
      Value im = Value::object();
      Value g = Value::array(), gr = Value::array(), q = Value::array();
      for (int i = 0; i < 3; ++i) { g.push(d.gyro[i]); gr.push(d.gravity[i]); }
      for (int i = 0; i < 4; ++i) q.push(d.quat[i]);
      im.set("gyro", std::move(g)); im.set("gravity", std::move(gr)); im.set("quat", std::move(q));
      im.set("ready", imu.ready());
      s.set("imu", std::move(im));
      if (!imu_recording.empty() && telemetry_ticks % 2 == 0) {   // 10 Hz, as the Studio's page samples
        ImuSample sm;
        for (int i = 0; i < 3; ++i) sm.g[i] = d.gravity[i];
        imu_samples[imu_recording].push_back(sm);
      }
    }
    // the battery from the servos' supply (servo.py battery_percent: 6.6 V empty, 8.2 V full, duck-control model.rs)
    f64 vsum = 0;
    i32 vn = 0;
    for (std::size_t k = 0; k < got.size(); ++k) if (got[k].second && st[k].volt > 0) { vsum += st[k].volt; ++vn; }
    if (vn) {
      const f64 v = vsum / vn;
      s.set("battery_v", std::round(v * 100) / 100);
      s.set("battery_pct", std::round(std::max(0.0, std::min(1.0, (v - 6.6) / (8.2 - 6.6))) * 1000) / 10);
    }
    {
      // battery.py: one trimmed reading a second; calm = released, holding, standing, sitting, walking (its CALM_LABELS)
      std::vector<f64> volts;
      for (std::size_t k = 0; k < got.size(); ++k) if (got[k].second) volts.push_back(st[k].volt);
      const std::string d = brain.driving;
      const bool heavy = move.on || (brain.on && d != "held" && d != "walk" && d != "stand" && d != "rise" && d != "sit");
      battery.add(mono_ms() / 1000, volts, heavy);
      s.set("battery", battery.view(mono_ms() / 1000));
    }
    if (!imu_recording.empty()) { s.set("imu_recording", imu_recording); s.set("imu_samples", static_cast<i32>(imu_samples[imu_recording].size())); }
    s.set("idle", idle.on);
    s.set("halted", ops->halted);
    if (ops->halted && !guard.why.empty()) s.set("released_why", guard.why);
    if (ops->halted && !guard.open.empty()) s.set("release_open", ids_value(guard.open));
    s.set("moving", move.on);
    if (!held.key.empty() && !ops->halted) s.set("held_pose", held_state(got, st));
    s.set("walking", brain.on);
    if (!brain.on && !guide.active()) if (const std::string why = motion_open(true); !why.empty()) s.set("start_open", why);
    s.set("driver", static_cast<f64>(driver));
    s.set("guide", guide_state());
    if (brain.on) {
      s.set("walk_ticks", static_cast<f64>(brain.ticks));
      s.set("driving", brain.driving);
      // (told to go somewhere - by the panel's twist or a pad's stick: under velstand one network walks and stands, "walk" both times)
      // (a stick counts from where the walker's controller takes it as touched: game/walker.cpp)
      s.set("commanded", told_to_go());
      if (brain.pace.hz > 0) {
        s.set("tick_hz", brain.pace.hz);   // (the first second is the rise: no network yet)
        s.set("tick_ms", std::round(brain.pace.mean_ms * 10) / 10);
        s.set("tick_worst_ms", std::round(brain.pace.last_worst_ms * 10) / 10);
        s.set("slow_seconds", static_cast<f64>(brain.pace.slow_seconds));
      }
    }
    if (!brain.ended.empty()) s.set("walk_ended", brain.ended);
    s.set("logging", brain.logging);
    s.set("log_ticks", static_cast<f64>(brain.log.size()));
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

  /// A move from where every joint is to its goal. One whose place cannot be read is not started at all: its way and so
  /// its speed would not be known, it would jump. Empty: under way; else why not.
  std::string start_move(Goals goals, f64 seconds, bool stream, i32 acc) {
    std::map<u8, i32> at;
    for (i32 tries = 0; tries < 3 && at.size() < goals.size(); ++tries) {
      std::vector<u8> ids;
      for (const auto& [id, p] : goals) if (!at.count(id)) ids.push_back(id);
      std::vector<ServoState> st;
      const std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(ids), st);
      for (std::size_t k = 0; k < ids.size(); ++k) if (got[k].second) at[ids[k]] = st[k].pos;
    }
    std::string missing;
    for (const auto& [id, p] : goals) if (!at.count(id)) missing += (missing.empty() ? "" : ", ") + std::to_string(id);
    if (!missing.empty()) { move = Move{}; return "nothing moves, not every servo answers: " + missing; }
    for (auto& [id, p] : goals) p = p < 0 ? 0 : p > 4095 ? 4095 : p;
    move = Move{};
    move.on = true;
    move.stream = stream || seconds <= 0;
    move.goals = goals;
    move.seconds = seconds;
    move.t0 = mono_ms();
    if (!move.stream) {
      ops->profile(goals, seconds, acc);
      return "";
    }
    for (const auto& [id, p] : goals) move.start.push_back({id, at[id]});
    return "";
  }

  // ---- the guard over every servo that holds (docs/roboter.md "Schutz") ----------------------------------------
  // Whatever put the torque on - the calibration, a stiff pose, a move, the servo table, the idle play -: a second under
  // kBatteryFloorV, or a second in which a holding servo does not answer, and everything is released. On its controller
  // the duck has the same two limits in tick_brain, at its own 50 Hz.
  struct Guard {
    std::map<u8, bool> on;            // which servos hold, as last answered
    std::map<u8, std::pair<f64, i32>> silent;   // a holding servo without an answer: since when, how often asked
    std::map<u8, f64> fault;          // a holding servo that reports a fault: since when
    f64 low_from = -1, next = 0;
    std::map<u8, std::pair<f64, i32>> eased;    // a servo that gave way: since when, how often
    std::string why;                  // what it released for, until a person holds again
    std::vector<u8> open;             // released, and not confirmed by these: told again and again (one off the wire has not heard it)
  };
  Guard guard;
  static constexpr f64 kGuardEveryMs = 200, kGuardMs = 1000;
  /// Lets every servo go: all 15 the duck has, whatever the last search found, said three times at most and read back.
  /// What did not confirm it stays on the list, and the guard says it to them again until they do or a person holds.
  void release_all() {
    std::vector<u8> ids(std::begin(kJointIds), std::end(kJointIds));
    for (u8 id : present) if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    ops->halted = true;
    for (i32 n = 0; n < 3 && !ids.empty(); ++n) {
      ops->torque_off(Span<const u8>(ids));
      const std::vector<Reply> on = bus->sync_read(Span<const u8>(ids), kRegTorque, 1);
      std::vector<u8> open;
      for (std::size_t k = 0; k < ids.size(); ++k) if (!on[k].ok() || on[k].params.empty() || on[k].params[0] != 0) open.push_back(ids[k]);
      ids = open;
    }
    guard.open = ids;
  }
  void guard_release(const std::string& why) {
    if (guide.active()) guide_end(why);
    stop_move();
    idle.on = false;
    guard = Guard{};
    release_all();
    guard.why = why;
    log("safety", "warn", why + " - everything released");
  }
  /// A servo that has reported too much current or load for a second presses against something: the HD-1910 says it only after
  /// about two seconds on end, and has switched its own output off by then. It gives way - its goal becomes where it stands,
  /// which clears the report -, and every other joint holds on: letting the whole duck drop for one joint (Chris, 26.12.2026:
  /// "zu restriktiv") ended a calibration and helped nothing. The third time in half a minute it is a fault. False: that, or
  /// it cannot be told.
  static constexpr f64 kEaseMs = 30000;
  static constexpr i32 kEaseMost = 2;
  bool ease(u8 id, i32 pos, const std::string& what) {
    const f64 now = mono_ms();
    auto& [since, times] = guard.eased.try_emplace(id, now, 0).first->second;
    if (now - since > kEaseMs) { since = now; times = 0; }
    if (++times > kEaseMost || pos < 0 || pos > 4095) return false;
    for (auto& [j, to] : move.goals) if (j == id) to = pos;   // (on its way into a pose: it goes no further)
    for (auto& [j, from] : move.start) if (j == id) from = pos;
    if (guide.phase == Guide::Phase::held && kGuideOrder[guide.at] == id) guide.goal = pos;
    if (!ops->goals_verify({{id, pos}}).empty()) return false;
    log("safety", "warn", "servo " + std::to_string(id) + " pressed against something (" + what + "): it gives way at " + std::to_string(pos) + ", the others hold");
    return true;
  }
  void tick_guard() {
    const f64 now = mono_ms();
    if (now < guard.next) return;
    guard.next = now + kGuardEveryMs;
    if (!ops->halted) { guard.why.clear(); guard.open.clear(); }   // (a person holds again)
    else if (!guard.open.empty()) release_all();
    if (brain.on) { guard.on.clear(); guard.silent.clear(); guard.fault.clear(); guard.low_from = -1; return; }
    if (present.empty()) return;
    const std::vector<Reply> torque = bus->sync_read(Span<const u8>(present), kRegTorque, 1);
    std::vector<ServoState> st;
    const std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(present), st);
    std::vector<f64> volts;
    bool holds = false, answered = false, over = false;
    std::string gone;
    for (std::size_t k = 0; k < present.size(); ++k) {
      const u8 id = present[k];
      // (what was switched on counts as holding also when it has not answered since)
      if (torque[k].ok() && !torque[k].params.empty()) guard.on[id] = torque[k].params[0] == 1;
      else if (ops->armed.count(id)) guard.on[id] = true;
      const bool here = torque[k].ok() && got[k].second;
      if (here) {
        answered = true;
        over |= st[k].volt > 9.5;
        if (st[k].volt >= 3.0 && st[k].volt <= 9.5) volts.push_back(st[k].volt);
      }
      if (!guard.on[id] || here) { guard.silent.erase(id); holds |= guard.on[id]; continue; }
      holds = true;
      auto& [since, asked] = guard.silent.try_emplace(id, now, 0).first->second;
      if (++asked >= 4 && now - since >= kGuardMs) gone += (gone.empty() ? "" : ", ") + std::to_string(id);
    }
    for (auto it = guard.on.begin(); it != guard.on.end();)   // (a servo that is no longer among those found)
      it = std::find(present.begin(), present.end(), it->first) == present.end() ? (guard.silent.erase(it->first), guard.on.erase(it)) : std::next(it);
    // (a fault a holding servo reports for a second - it answers, and does not do what it is told)
    std::string faulty;
    for (std::size_t k = 0; k < present.size(); ++k) {
      const u8 bits = guard.on[present[k]] && got[k].second ? servo_faults(st[k]) : 0;
      if (!bits) { guard.fault.erase(present[k]); continue; }
      const f64 since = guard.fault.try_emplace(present[k], now).first->second;
      if (now - since < kGuardMs) continue;
      if (!(bits & ~(kFaultCurrent | kFaultLoad)) && ease(present[k], st[k].pos, fault_names(bits))) { guard.fault.erase(present[k]); continue; }
      faulty += (faulty.empty() ? "" : ", ") + std::to_string(present[k]) + " (" + fault_names(bits) + ")";
    }
    if (!faulty.empty()) { guard_release("a servo reports a fault: " + faulty); return; }
    if (!holds) { guard.low_from = -1; return; }
    if (!gone.empty()) { guard_release("not every servo answers any more: " + gone); return; }
    // (the median: also with the one or two servos of a bench; answers without any voltage at all count as none left)
    f64 supply = 0;
    if (!volts.empty()) { std::sort(volts.begin(), volts.end()); supply = volts[volts.size() / 2]; }
    if (!answered || over || supply >= robotd_system::kBatteryFloorV) { guard.low_from = -1; return; }
    if (guard.low_from < 0) { guard.low_from = now; return; }
    if (now - guard.low_from < kGuardMs) return;
    char text[160];
    std::snprintf(text, sizeof text, "the battery fell to %.1f V under load (under %.1f V for a second): charge it", supply, robotd_system::kBatteryFloorV);
    guard_release(text);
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
  void stop_move() { move.on = false; held = Held{}; weighed.on = false; }

  /// Why this daemon may not be replaced now: a servo has its torque on (read back, all 15), or one that was switched on
  /// does not answer. The new daemon would find a stiff duck nobody watches meanwhile. (No servo at all: no power on them.)
  std::string still_holds() {
    const std::vector<Reply> on = bus->sync_read(Span<const u8>(kJointIds), kRegTorque, 1);
    bool holds = false, answered = false, unsure = false;
    for (std::size_t k = 0; k < on.size(); ++k) {
      const bool here = on[k].ok() && !on[k].params.empty();
      answered |= here;
      holds |= here && on[k].params[0] != 0;
      unsure |= !here && ops->armed.count(kJointIds[k]);
    }
    return holds || move.on || idle.on || (answered && unsure) ? "the duck is stiff: lay it down and press Release all, then update" : "";
  }

  // ---- stiff in a pose, before it walks (docs/roboter.md "Steif prüfen") ---------------------------------------
  // The duck goes slowly into the zero or the standing pose and stays there, held by its servos alone: no controller,
  // no network. Whether its zeros are right is seen there, by eye, before anything balances on them.
  struct Held { std::string key; Goals goals; };
  Held held;
  /// Why no pose of the model may be driven yet: the zeros it would be driven by. (Empty: it may.)
  /// `look`: only looked at, for the page - a try to give the servos their middles back belongs to a start.
  std::string zeros_open(bool look = false) {
    if (const std::string why = middles_back(look); !why.empty()) return why;
    if (guide.active()) return "the duck is being calibrated: finish it, or stop it";
    if (updating()) return "an update is being installed";
    // (which it is, said: a file that is not read is not a file that forbids)
    if (!cal_unread.empty()) return unread();
    // (by the factory's zeros every joint would go somewhere else)
    if (!is_virtual || std::getenv("KERN_VIRTUAL_LOCKED")) {
      i32 open = 0;
      for (const JointCalibration& j : cal.joints) open += !j.calibrated;
      if (open) return "the duck is not calibrated yet (" + std::to_string(open) + " of 15 joints): press Calibrate first";
    }
    return "";
  }
  /// Why the duck may not move by its calibration yet - the one condition for a stiff pose and for its controller.
  std::string motion_open(bool look = false) {
    if (const std::string why = zeros_open(look); !why.empty()) return why;
    if (cal.motion_enabled && cal.imu_mount_verified) return "";
    const std::string which = !cal.motion_enabled && !cal.imu_mount_verified ? "motion_enabled and imu_mount_verified are" : !cal.motion_enabled ? "motion_enabled is" : "imu_mount_verified is";
    return "the calibration does not allow motion yet: " + which + " false in " + cal_note + " (both must be true, as for the replica's runtime)";
  }
  /// The calibration with a range for every joint: its file's, else the model's (the MJCF's - the range the networks were
  /// trained in). A goal past it presses a joint into its stop in the simulation; on the duck the head's turn has none,
  /// only its cable.
  Calibration with_ranges() const {
    Calibration c = cal;
    for (i32 i = 0; i < kJoints; ++i)
      for (JointCalibration& j : c.joints) {
        if (j.id != kJointIds[i] || j.has_limits) continue;
        const game::MicroDuckJoint of = game::micro_duck_joint(i == 9 ? 14 : i < 9 ? i : i - 1);
        j.has_limits = true;
        j.min_rad = of.lower;
        j.max_rad = of.upper;
      }
    return c;
  }
  std::string hold_pose(const std::string& key) {
    if (key != "zero" && key != "stand") return "key: zero or stand";
    if (brain.on) return "the duck is on its controller: stop it first";
    if (const std::string why = motion_open(); !why.empty()) return why;
    const Goals goals = ops->official_goals(key, cal);
    std::vector<u8> ids;
    for (const auto& [id, to] : goals) {
      if (to < 0 || to > 4095) return "#" + std::to_string(id) + ": the pose lies outside its servo's turn - calibrate again";
      ids.push_back(id);
    }
    std::vector<ServoState> st;
    const std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(ids), st);
    f64 volts[kJoints] = {};
    bool ok[kJoints] = {};
    i32 far = 0;
    for (std::size_t k = 0; k < ids.size(); ++k) {
      if (!got[k].second) return "not every servo answers: " + std::to_string(ids[k]);
      ok[k] = true;
      volts[k] = st[k].volt;
      far = max_of(far, std::abs(goals[k].second - st[k].pos));
    }
    f64 supply = 0;
    if (robotd_system::supply_volts(volts, ok, static_cast<i32>(ids.size()), supply) && supply < robotd_system::kBatteryEmptyV) return "the battery is empty: charge it first";
    stop_move();
    idle.on = false;
    ops->halted = false;
    // (stiff where it is first, then on its way: at most 40 degrees a second, two seconds at least)
    const TorqueResult t = ops->hold(Span<const u8>(present));
    if (!t.bad.empty()) { release_all(); return "servo " + std::to_string(t.bad.begin()->first) + " does not take hold: " + t.bad.begin()->second; }
    if (const std::string why = start_move(goals, max_of(2.0, far * 360.0 / 4096 / 40), true, 30); !why.empty()) {
      release_all();
      return why;
    }
    held.key = key;
    held.goals = goals;
    log("move", "info", "stiff in the " + key + " pose, no controller");
    return "";
  }
  /// How it stands in the pose: on its way, or there - and which joint is furthest from where it should be.
  Value held_state(const std::vector<std::pair<u8, bool>>& got, const std::vector<ServoState>& st) {
    Value r = Value::object();
    r.set("key", held.key);
    r.set("moving", move.on);
    i32 worst = -1;
    u8 which = 0;
    Value missing = Value::array();   // (a joint without a reading is not one that stands right)
    for (const auto& [id, to] : held.goals) {
      bool read = false;
      for (std::size_t k = 0; k < got.size(); ++k) {
        if (got[k].first != id || !got[k].second) continue;
        read = true;
        if (std::abs(st[k].pos - to) > worst) { worst = std::abs(st[k].pos - to); which = id; }
      }
      if (!read) missing.push(static_cast<i32>(id));
    }
    r.set("missing", std::move(missing));
    if (worst >= 0) { r.set("worst_id", static_cast<i32>(which)); r.set("worst_deg", std::round(worst * 3600.0 / 4096) / 10); }
    return r;
  }

  // ---- the duck on Kern's controller (docs/roboter.md "Laufen") ------------------------------------
  // The real robot runs the controller Kern's simulation runs - robotd's, ported in walker.cpp: the
  // networks of the policy set (velstand / alpha walk and stand, sit / rise, ground pick, the kicks,
  // the roulade, the jump, the Lehrer's motions), the pick-up watch with its pause pose, the answer to
  // a fall (limp, landing, posing back, the stand-up watch, parked), the head and body commands, the
  // pad's buttons, autonomy. A headless world holds a Micro Duck whose controller is fed the real
  // sensors (GameWorld::set_walker_feed) each 50 Hz tick; its targets and its firmware gain go to the
  // servos. The simulated body beside it is a shadow nobody reads.
  static constexpr i32 kStandTicks = 50;   // 1 s from where it is to the home pose before the controller takes it
  struct Brain {
    bool on = false;
    Renderer renderer;
    std::unique_ptr<game::GameWorld> world;
    game::Level level;
    game::ActorId duck = 0;
    f32 start[14] = {}, home[14] = {};
    i64 ticks = 0;
    bool rise = true;     // it began upright: the first second takes it into its home pose
    f64 last_tick = 0;    // when the last tick began (0: none yet)
    i32 slow_row = 0;     // seconds in a row far under its pace
    i32 misses = 0;
    f64 fault_from[kJoints] = {};   // ms: since when a servo reports a fault (0: it does not)
    f64 low_from = -1;   // ms: since when the supply is under kBatteryFloorV (-1: it is not)
    game::PlayInput pad;
    f64 pad_until = 0;
    u8 last_p = 0;
    std::string ended, driving;
    std::vector<game::MotionAsset> motions;   // the Lehrer's networks sent to the duck
    // The checklist's last steps are proved, not timed: three seconds on end under its network, upright - and five
    // seconds on end of being driven, upright, with legs that step (what the servos measure, not what they were told).
    struct Proof {
      f64 stood_s = 0, walked_s = 0;
      bool stood = false, walked = false;   // recorded, this time on its controller
      f64 leg[10] = {};      // the legs as last measured
      f64 travel = 0;        // rad/s all ten together, smoothed over half a second
      f64 told_at = -1e18;   // when it was last told to go
      bool known = false;
    } proof;
    bool network = false, parked = false;   // of the last tick: a network gave the goals; its stand-ups are used up
    // the robot log (lehrer::RobotLog, docs/kalibrierung.md "Abgleich"): per tick the 61 observations and 14 actions
    bool logging = false;
    struct Row { f32 obs[61], act[14]; };
    static constexpr std::size_t kLogMost = 30000;   // 10 minutes at 50 Hz, 9 MB
    std::deque<Row> log;
    i64 log_dropped = 0;
    // The digital twin, live: while a connection asks for it (op "twin"), every control tick as one message -
    // what the duck measured, what its controller saw and what it commanded. The same numbers the robot log keeps,
    // as they happen: Kern Studio sets them against the simulation tick by tick (docs/roboter.md, "Zwilling").
    bool twin_wanted = false;
    std::string twin;   // this tick's message (JSON), empty when there is none
    // The pace it keeps: the networks are trained at 50 Hz, one tick each 20 ms. Each second the ticks it ran
    // and how long the slowest took (the sensors read, the network and its world stepped, the goals written) -
    // on the duck's own computer, where nobody else measures it (state: tick_hz, tick_ms, tick_worst_ms).
    struct Pace {
      f64 second_from = 0, sum_ms = 0, worst_ms = 0;
      i32 ticks = 0;
      i32 hz = 0;                 // ticks a second, over the last full second
      f64 mean_ms = 0, last_worst_ms = 0;
      i64 slow_seconds = 0;       // seconds below 48 ticks or with a tick over 20 ms, since the controller began
      f64 warned_at = -1e18;
    } pace;
  };
  Brain brain;
  std::unique_ptr<Robot> robot;


  static i32 model_joint(i32 j) { return j < 9 ? j : j + 1; }   // the model's 14 joints among the 15 servos: all but the beak
  interlock::Controller gate_ctl;
  bool interlocked=false;
  Sensors snapshot{};
  double sample_ms=0;
  /// The servos a network of Kern's Lehrer was trained for ("hd1910", "xl330"); "" for one that does not say.
  static std::string servos_of(const game::WalkerPolicy& net) {
    if (const std::string device = net.meta("servo_device"); !device.empty()) return device;   // (one's own fit names it itself)
    game::ServoProfile trained;
    const game::ServoMotor* motor = game::servo_profile_named(net.meta("servo"), trained) ? game::servo_motor(trained.motor) : nullptr;
    return motor ? std::string(motor->device) : "";
  }
  /// Why `net` does not take the place of `file` on this duck. Empty: it does.
  static std::string network_wrong(const std::string& file, const game::WalkerPolicy& net) {
    const bool play = file == "play.onnx";
    const i32 in = play ? 23 : 61, out = play ? 9 : 14;
    if (net.dims.empty() || net.dims.front() != in || net.dims.back() != out)
      return file + ": " + std::to_string(net.dims.empty() ? 0 : net.dims.front()) + " numbers in and " + std::to_string(net.dims.empty() ? 0 : net.dims.back()) + " out, not " + std::to_string(in) + " and " + std::to_string(out);
    const char* task = file == "velstand.onnx" ? "velstand" : file == "alpha_walking.onnx" ? "velocity" : file == "alpha_stand.onnx" ? "standup" : nullptr;
    if (!task) return "";
    if (net.meta("lehrer").empty()) return file + ": not a network Kern's Lehrer trained (Pollen's is for XL330 servos)";
    if (servos_of(net) != "hd1910") return file + ": trained for " + (servos_of(net).empty() ? std::string("other") : servos_of(net)) + " servos, this duck has HD-1910";
    if (!net.meta("task").empty() && net.meta("task") != task) return file + ": trained for the task " + net.meta("task") + ", not " + task;
    return "";
  }
  /// Before a servo is switched on: the networks the gait runs on are there and are this duck's.
  std::string network_open() const {
    for (const char* file : {"velstand.onnx", "alpha_walking.onnx", "alpha_stand.onnx"}) {
      if ((gait == "alpha") == (std::string_view(file) == "velstand.onnx")) continue;
      const auto net = game::walker_policy(file);
      if (!net) return std::string(file) + " is not loaded";
      if (const std::string why = network_wrong(file, *net); !why.empty()) return why;
    }
    return "";
  }
  std::string start_brain() {
    if(interlocked){
      gait="alpha";
      if(!gate_ctl.init()||!cal.units_verified||alpha_stand_from!="file"||alpha_walking_from!="file")return "interlock profile or calibration";
      for(auto id:kJointIds){
        auto c=cal.joint(id);
        if(!c||!c->calibrated||!c->has_limits)return "joint limits";
      }
    }
    if (const std::string why = motion_open(); !why.empty()) return why;
    // (one thing moves the duck at a time: the idle play would write goals of its own into the controller's head)
    stop_move();
    idle.on = false;
    idle.queue.clear();
    drive(0, 0, 0);
    brain.proof = Brain::Proof{};
    robot = std::make_unique<Robot>(*bus, with_ranges());
    robot->set_imu_place(imu_place);
    // (a joint turned by hand past its turn reads a whole turn off, and would run back when it is switched on)
    if (const std::map<u8, std::string> outside = ops->one_turn(Span<const u8>(present)); !outside.empty())
      return "servo " + std::to_string(outside.begin()->first) + " does not take hold: " + outside.begin()->second;
    Sensors s;
    if (!robot->read(s)) {
      // (the board silent at its place: asked for once more at both - a duck switched on after the daemon)
      if (!s.imu_ok) { find_imu(); robot->set_imu_place(imu_place); }
      if (!robot->read(s)) {
        std::string missing;
        for (i32 i = 0; i < kJoints; ++i) if (!s.joint_ok[i]) missing += (missing.empty() ? "" : ", ") + std::to_string(kJointIds[i]);
        return std::string("not every servo and the IMU board answer (") + (s.imu_ok ? "" : "the IMU board, id 200: " + robot->imu().refused()) +
               (!s.imu_ok && !missing.empty() ? "; " : "") + (missing.empty() ? "" : "servos " + missing) + ")";
      }
    }
    // (one good answer is not a running sensor: three more, a tick apart, each a new sample - before the duck moves)
    for (i32 k = 0; k < 3; ++k) {
      bus->wire().sleep_ms(20);
      if (!robot->read(s) && (interlocked || !s.imu_ok)) return "the IMU board's data is not usable (" + robot->imu().refused() + ")";
    }
    for (i32 i = 0; i < kJoints; ++i)
      if (s.faults[i]) return "servo " + std::to_string(kJointIds[i]) + " reports a fault: " + fault_names(s.faults[i]) + " - take the battery out for a moment, then look at it";
    f64 supply = 0;
    if (robotd_system::supply_volts(s.volts, s.joint_ok, kJoints, supply) && supply < robotd_system::kBatteryEmptyV) {
      char text[160];
      std::snprintf(text, sizeof text, "the battery is empty: %.1f V at rest (%.1f V is empty, 8.4 V full) - charge it first", supply, robotd_system::kBatteryEmptyV);
      log("battery", "warn", text);
      return text;
    }
    if (const std::string why = network_open(); !why.empty()) return why;
    brain.world.reset();
    brain.renderer.set_headless();
    brain.world = std::make_unique<game::GameWorld>(brain.renderer);
    game::Level l = game::empty_level();
    l.name = "Micro Duck";
    l.world.step_hz = game::kWalkerStepHz;
    l.world.ground = true;
    l.world.ground_friction = 1.0f;
    brain.duck = game::add_micro_duck(l, {0, 0, 0});
    game::Actor* a = l.find(brain.duck);
    a->controller->autonomous = false;   // (it would walk by the distances of this world, which is empty: the real walls are not in it)
    a->controller->actions = "robot";
    a->controller->gait = gait;   // robotd's action scale and low-pass (walker.cpp kRobotActionScaleWalk ...)
    a->controller->pickup = pickup;
    l.motions = brain.motions;
    l.world.player = 0;
    if (!brain.world->start(l, game::SimMode::simulate)) return std::string("the controller's world did not start: ") + kern::last_error();
    // Its duck is fed the real one's sensors each tick (tick_brain): its body here need not move. Box3D was
    // nine tenths of a tick (callgrind, 19.12.2026) - on the Radxa the difference to the 20 ms of a tick.
    brain.world->set_controllers_only(true);
    for (i32 j = 0; j < 14; ++j) {
      brain.start[j] = static_cast<f32>(s.positions[model_joint(j)]);
      brain.home[j] = game::micro_duck_joint(j).home;
    }
    // The servos as the motor model has them: no ramp of the firmware's own on the way to a goal. A pose
    // move that was cut short (stop_move above) leaves its acceleration and running speed in the servos,
    // and the controller writes goals only - the legs would follow the network at that speed.
    // M18 has no departure controller. Require a fresh sample and RUN before enabling torque.
    if (interlocked && (!robot->read(s) || !gate_ctl.arm(s))) return "guarded pre-arm";
    ops->release_speed(Span<const u8>(present));
    if(interlocked&&!gate_ctl.arm(s))return "guarded inhibited";
    std::vector<u8> bad = robot->arm(Span<const u8>(present), Gains{ops->gains.kp, ops->gains.kd, ops->gains.limit});
    if (!bad.empty()) { release_all(); return "servo " + std::to_string(bad[0]) + " did not take its goal or its torque: nothing holds, once more"; }
    // Which network walks, and for which robot it was trained. One of Kern's Lehrer says so in its file
    // and runs as it was trained (walker.cpp); this duck has HD-1910 servos (docs/roboter.md).
    if (const auto net = game::walker_policy(gait == "alpha" ? "alpha_walking.onnx" : "velstand.onnx"); net && !net->meta("lehrer").empty()) {
      const std::string servo = net->meta("servo");
      game::ServoProfile trained;
      const game::ServoMotor* motor = game::servo_profile_named(servo, trained) ? game::servo_motor(trained.motor) : nullptr;
      // (a network trained on a fit of one's own servos names the device itself: servo_device)
      const std::string device = motor ? std::string(motor->device) : net->meta("servo_device");
      const std::string& from_where = gait == "alpha" ? alpha_walking_from : velstand_from;
      const std::string from = from_where == "file" ? " (the file in " + policies_dir + ")" : std::string(" (built in)");
      if (device == "hd1910") log("policy", "info", net->file + from + ": trained by Kern for this duck's HD-1910 servos (" + servo + ", robot " + net->meta("robot_mass_kg") + " kg); it runs as trained");
      else log("policy", "warn", net->file + from + ": trained by Kern for " + (servo.empty() ? std::string("XL330") : servo) + " servos, this duck has HD-1910 - train it with --profil hd1910");
      // (the alpha gait's other network: it has the duck without a command, and after a fall)
      if (gait == "alpha") log("policy", "info", std::string("alpha_stand.onnx (") + (alpha_stand_from == "file" ? "the file in " + policies_dir : std::string("built in")) + "): trained by Kern for this duck's HD-1910 servos; it stands and gets the duck up after a fall");
      // The pick-up pause with a network the detector was not trained on (docs/walker.md, "In der Hand").
      if (pickup == "auto" && gait == "alpha") log("policy", "info", "the pause when lifted: on while the duck stands (alpha_stand), off while " + net->file + " walks - the pick-up detector knows Pollen's walking networks, not this one (pickup: on or off sets it for both)");
      else if (pickup == "auto") log("policy", "info", "the pause when lifted: on - measured with " + net->file + ", it pauses no walking duck and stills a lifted one");
      else if (pickup == "on" && gait == "alpha") log("policy", "warn", "the pause when lifted is on with " + net->file + ": the detector was trained on Pollen's gaits and may pause the walking duck (it falls then)");
    } else if (gait != "alpha") {
      log("policy", "warn", std::string("velstand.onnx: Pollen's network for XL330 servos (") + (velstand_from == "file" ? "the file in " + policies_dir : std::string("built in: no velstand.onnx in ") + policies_dir) +
          "), this duck has HD-1910 - put a network trained with --profil hd1910 there");
    }
    ops->halted = false;
    for (u8 id : present) ops->armed.insert(id);
    brain.on = true;
    // Upright it takes a second into its home pose, then the controller has it. Lying, that move would press legs and
    // head against the ground with all they have: the controller takes it as it lies - its networks learnt to get up
    // from there (docs/walker.md, "Start im Liegen").
    brain.rise = s.imu.gravity[2] < -0.8;   // (37 degrees)
    brain.ticks = brain.rise ? 0 : kStandTicks;
    brain.last_tick = 0;
    brain.slow_row = 0;
    brain.pace = Brain::Pace{};
    brain.misses = 0;
    std::fill(std::begin(brain.fault_from), std::end(brain.fault_from), 0.0);
    brain.low_from = -1;
    brain.ended.clear();
    brain.last_p = ops->gains.kp;
    return "";
  }
  void end_brain(const std::string& why, bool release) {
    if (!brain.on) return;
    brain.on = false;
    brain.ended = why;
    // (under the interlock nothing holds without its controller: the daemon ends with it)
    if (release || interlocked) release_all();
    else if (brain.last_p != ops->gains.kp) {   // the running P back (a limp tick may have softened it)
      std::vector<std::pair<u8, std::vector<u8>>> v;
      for (u8 id : present) v.push_back({id, {ops->gains.kp}});
      bus->sync_write(kRegPRun, 1, Span<const std::pair<u8, std::vector<u8>>>(v));
    }
  }
  /// The controller let the duck go for its safety: said as the guard says it, and the release repeated as it does.
  void brain_released(const std::string& why) {
    end_brain(why, true);
    guard.why = why;
  }
  /// The pace of the controller (Brain::Pace): one tick from `began` to `ended` (ms). Each full second its
  /// count and its slowest tick; a second below 48 ticks or with a tick over 20 ms is said in the log (at most
  /// every 10 s) - the networks were trained at 50 Hz, and a duck controlled more slowly walks worse.
  void keep_pace(f64 began, f64 ended) {
    Brain::Pace& p = brain.pace;
    if (p.second_from <= 0) p.second_from = began;
    const f64 took = ended - began;
    p.sum_ms += took;
    p.worst_ms = std::max(p.worst_ms, took);
    ++p.ticks;
    if (ended - p.second_from < 1000) return;
    p.hz = static_cast<i32>(std::lround(p.ticks * 1000.0 / (ended - p.second_from)));   // (a window is a little over 1 s)
    p.mean_ms = p.sum_ms / p.ticks;
    p.last_worst_ms = p.worst_ms;
    // (three seconds in a row under 40 ticks: that is no duck that walks a little worse, it is one nobody controls)
    brain.slow_row = p.hz < 40 && brain.ticks > kStandTicks + 50 ? brain.slow_row + 1 : 0;
    if (brain.slow_row >= 3 && (!is_virtual || stall_ms > 0)) {
      const std::string text = "the controller kept only " + std::to_string(p.hz) + " of 50 ticks a second for three seconds: stopped, the duck holds";
      log("policy", "warn", text);
      stall_ms = 0;
      end_brain(text, false);
    }
    if (brain.ticks > kStandTicks + 50 && (p.hz < 48 || p.worst_ms > 20)) {   // (the rise and the first second start the clock)
      ++p.slow_seconds;
      if (ended - p.warned_at >= 10000) {
        p.warned_at = ended;
        char text[256];
        std::snprintf(text, sizeof text, "the controller kept %d ticks in the last second, the slowest took %.1f ms (trained at 50, 20 ms each): the duck walks worse than trained",
                      p.hz, p.worst_ms);
        log("policy", "warn", text);
      }
    }
    p.second_from = ended;
    p.sum_ms = p.worst_ms = 0;
    p.ticks = 0;
  }
  /// What the start-up checklist records of standing and walking (Brain::Proof).
  void prove(const Sensors& s) {
    Brain::Proof& p = brain.proof;
    f64 went = 0;
    for (i32 j = 0; j < 10; ++j) {   // (the joints left and right of the head: 0-4 and 10-14 of kJointIds)
      const f64 at = s.positions[j < 5 ? j : j + 5];
      went += std::fabs(at - p.leg[j]);
      p.leg[j] = at;
    }
    if (p.known) p.travel += (went * 50 - p.travel) * 0.04;
    p.known = true;
    const bool up = brain.network && s.imu.gravity[2] < -0.8 && (brain.driving == "stand" || brain.driving == "walk");
    p.stood_s = up ? p.stood_s + 0.02 : 0;
    // (driven: told so within the last second - a page that says it late now and then makes no duck that did not walk)
    if (told_to_go()) p.told_at = mono_ms();
    p.walked_s = up && brain.driving == "walk" && mono_ms() - p.told_at < 1000 && p.travel >= kSteppingRad ? p.walked_s + 0.02 : 0;
    if (p.stood_s >= 3 && !p.stood) { p.stood = true; record("stood"); }
    if (p.walked_s >= 5 && !p.walked) { p.walked = true; record("walked"); }
  }
  /// One 50 Hz tick: the real sensors into the controller, its targets and gain out to the servos.
  void tick_brain() {
    Sensors s;
    interlock::Mode mode=interlock::run;
    if(interlocked){
      if(!robot->read(s)){end_brain("guarded sync",true);return;}
      snapshot=s;sample_ms=mono_ms();
      mode=gate_ctl.tick(s,interlock::read_gate(),interlock::now());
      if(mode==interlock::stop){end_brain("guarded interlock",true);return;}
      if(!gate_ctl.command(mode)){gate_ctl.fault=2000;gate_ctl.sitting=true;mode=interlock::sit;}
    } else {
    // (a tick without every servo and a valid, new IMU sample is no tick: the controller is not asked, the servos keep
    // their goals - and half a second of that ends it, with what was missing)
    if (!robot->read(s)) {
      if (++brain.misses > 25)
        brain_released(s.imu_ok ? "the bus stopped answering: released" : "the IMU board's data stopped being usable (" + robot->imu().refused() + "): released");
      return;
    }
    brain.misses = 0;
    // a fault a servo reports for a second (hot, too much current, overloaded): it no longer does what the network counts on
    std::string faulty;
    for (i32 i = 0; i < kJoints; ++i) {
      if (!s.faults[i]) { brain.fault_from[i] = 0; continue; }
      if (brain.fault_from[i] == 0) brain.fault_from[i] = mono_ms();
      else if (mono_ms() - brain.fault_from[i] >= 1000) faulty += (faulty.empty() ? "" : ", ") + std::to_string(kJointIds[i]) + " (" + fault_names(s.faults[i]) + ")";
    }
    if (!faulty.empty()) {
      const std::string text = "a servo reports a fault: " + faulty;
      log("safety", "warn", text + " - everything released");
      brain_released(text);
      return;
    }
    // the battery under load: a second under the floor the servo model knows ends the walk and releases everything
    // (holding on would drain a pack without a protection board; the person sees why) - a shorter dip is the rise's peak current
    f64 supply = 0;
    if (robotd_system::supply_volts(s.volts, s.joint_ok, kJoints, supply) && supply < robotd_system::kBatteryFloorV) {
      if (brain.low_from < 0) brain.low_from = mono_ms();
      else if (mono_ms() - brain.low_from >= 1000) {
        char text[160];
        std::snprintf(text, sizeof text, "the battery fell to %.1f V under load (under %.1f V for a second): charge it", supply, robotd_system::kBatteryFloorV);
        log("battery", "warn", text);
        brain_released(text);
        return;
      }
    } else {
      brain.low_from = -1;
    }
    }
    f64 goals[kJoints];
    f32 gain = 0;
    f32 twin_obs[61] = {}, twin_act[14] = {};
    bool ran = false;
    if (mode==interlock::sit&&!robot->imu().ready()){
      for(int i=0;i<kJoints;i++)goals[i]=s.positions[i];
    } else if (mode!=interlock::sit&&(brain.ticks < kStandTicks || !robot->imu().ready())) {
      const f32 a = brain.rise ? std::min(1.0f, static_cast<f32>(brain.ticks + 1) / kStandTicks) : 0.0f;
      for (i32 j = 0; j < 14; ++j) goals[model_joint(j)] = brain.start[j] + (brain.home[j] - brain.start[j]) * a;
      goals[9] = s.positions[9];
      brain.network = brain.parked = false;
      brain.driving = brain.rise ? "rise" : "lying";   // (lying it holds still until the IMU has enough samples - half a second)
    } else {
      game::GameWorld& w = *brain.world;
      game::GameWorld::WalkerFeed feed;
      // the IMU board's attitude (trunk -> world, [w x y z]) and gyro (trunk frame)
      feed.attitude = Quat{static_cast<f32>(s.imu.quat[1]), static_cast<f32>(s.imu.quat[2]), static_cast<f32>(s.imu.quat[3]), static_cast<f32>(s.imu.quat[0])};
      feed.gyro = Vec3{static_cast<f32>(s.imu.gyro[0]), static_cast<f32>(s.imu.gyro[1]), static_cast<f32>(s.imu.gyro[2])};
      for (i32 j = 0; j < 14; ++j) {
        feed.joint[j] = static_cast<f32>(s.positions[model_joint(j)]);
        feed.joint_speed[j] = static_cast<f32>(s.velocities[model_joint(j)]);
      }
      w.set_walker_feed(brain.duck, feed);
      game::PlayInput in{};
      if(!interlocked)in=mono_ms()<brain.pad_until?brain.pad:game::PlayInput{};
      else if(mode==interlock::sit){
        if(!gate_ctl.issued&&!w.walker_skill(brain.duck,"sit").empty()){end_brain("guarded sit unavailable",true);return;}
        gate_ctl.issued=true;
      }else{
        if(!gate_ctl.command(mode)){end_brain("mode inhibited",true);return;}
        const auto *v=gate_ctl.axis;
        if(gate_ctl.direct)w.walker_command(brain.duck,v[0],v[1],v[2],.025f);
        else{w.walker_command(brain.duck,0,0,0,0);in.gamepad=true;in.move_x=v[0];in.move_y=v[1];}
      }
      // the control tick runs in the first fixed step; the rest of the tick's steps only count (set_controllers_only)
      i32 guard = 0;
      do { w.step_once(in); } while (!w.walker_tick_due(brain.duck) && ++guard < 64);
      game::GameWorld::WalkerOutput out;
      w.walker_output(brain.duck, out);
      for (i32 j = 0; j < 14; ++j) goals[model_joint(j)] = out.target[j];
      goals[9] = out.mouth;
      gain = out.gain;
      brain.driving = out.driving;
      brain.network = out.network;
      brain.parked = out.parked;
      // (limp, posed or held no network ran: the action it last gave is not what the servos are told now)
      if (out.network && (brain.logging || brain.twin_wanted)) {
        w.walker_last_observation(brain.duck, twin_obs);
        game::GameWorld::WalkerProbe probe;
        w.walker_probe(brain.duck, probe);
        for (i32 j = 0; j < 14; ++j) twin_act[j] = probe.action[j];
        ran = true;
        if (brain.logging) {
          // (the last ten minutes: a recording left on would fill the board's memory)
          if (brain.log.size() >= Brain::kLogMost) { brain.log.pop_front(); ++brain.log_dropped; }
          Brain::Row row;
          std::memcpy(row.obs, twin_obs, sizeof row.obs);
          std::memcpy(row.act, twin_act, sizeof row.act);
          brain.log.push_back(row);
        }
      }
    }
    if(interlocked&&!interlock::limit(&goals[0])){end_brain("invalid joint target",true);return;}
    if (brain.twin_wanted) {
      // (numbers as the controller has them, f32: written with the digits that give the same f32 back)
      auto list = [](const f32* v, i32 n) { Value a = Value::array(); for (i32 i = 0; i < n; ++i) a.push(static_cast<f64>(v[i])); return a; };
      Value m = Value::object();
      m.set("t", "twin");
      m.set("tick", static_cast<f64>(brain.ticks));
      m.set("ms", mono_ms());
      m.set("driving", brain.driving);
      f32 joint[14], speed[14], target[14];
      for (i32 j = 0; j < 14; ++j) {
        joint[j] = static_cast<f32>(s.positions[model_joint(j)]);
        speed[j] = static_cast<f32>(s.velocities[model_joint(j)]);
        target[j] = static_cast<f32>(goals[model_joint(j)]);
      }
      m.set("joint", list(joint, 14));     // rad, the model's 14 joints (the puppet's order)
      m.set("speed", list(speed, 14));     // rad/s
      m.set("target", list(target, 14));   // rad: what the servos were told
      m.set("gain", static_cast<f64>(gain > 0 ? gain : 200.0f) / 200.0);  // ... and their P, as a share of the running one (softer while it falls or is posed)
      if (s.imu_ok) {
        const f32 q[4] = {static_cast<f32>(s.imu.quat[0]), static_cast<f32>(s.imu.quat[1]), static_cast<f32>(s.imu.quat[2]), static_cast<f32>(s.imu.quat[3])};
        const f32 g[3] = {static_cast<f32>(s.imu.gyro[0]), static_cast<f32>(s.imu.gyro[1]), static_cast<f32>(s.imu.gyro[2])};
        m.set("quat", list(q, 4));         // trunk -> world, [w x y z]
        m.set("gyro", list(g, 3));         // rad/s, trunk frame
      }
      f64 volts = 0;
      if (robotd_system::supply_volts(s.volts, s.joint_ok, kJoints, volts)) m.set("volts", volts);
      if (ran) {                           // (the network ran: not in the first second's rise into the home pose)
        m.set("obs", list(twin_obs, 61));
        m.set("act", list(twin_act, 14));
      }
      brain.twin = json::stringify(m);
    }
    // the firmware gain (robotd's XL330 scale: 200 the policy's, 160 posing, 50 limp) as the HD-1910's P:
    // the running P is the main program's (Gains, servo_ops.py MainGains), the others in proportion
    // (the fork's bus_feetech.rs: P = kp x p_scale, running 200 = the running P)
    const u8 p = static_cast<u8>(clamp(std::lround(ops->gains.kp * (gain > 0 ? gain : 200.0f) / 200.0f), 1L, 254L));
    if(interlocked&&!gate_ctl.live(mode)){end_brain("guarded expired",true);return;}
    if(interlocked)for(int i=0;i<kJoints;i++){
      auto c=cal.joint(kJointIds[i]);
      if(!(std::abs(goals[i]-s.positions[i])<=gate_ctl.delta&&goals[i]>=c->min_rad&&goals[i]<=c->max_rad)){
        end_brain("guarded goal envelope",true);return;
      }
    }
    if (p != brain.last_p) {
      std::vector<std::pair<u8, std::vector<u8>>> v;
      for (u8 id : present) v.push_back({id, {p}});
      bus->sync_write(kRegPRun, 1, Span<const std::pair<u8, std::vector<u8>>>(v));
      brain.last_p = p;
    }
    if(interlocked&&!gate_ctl.live(mode)){end_brain("guarded revoked",true);return;}
    robot->write(goals);
    if(interlocked&&!gate_ctl.done(mode)){end_brain("guarded notify",true);return;}
    ++brain.ticks;
    prove(s);
    // It has used up its attempts to get up and is stiff in its standing pose. By itself it would start again when somebody
    // sets it upright - in that person's hands. Here a person starts it: Start.
    if (brain.parked) {
      const char* text = "it did not get up: it holds still where it is - put it on its feet and press Start";
      log("policy", "warn", text);
      end_brain(text, false);
    }
  }
  // ---- the guided calibration (docs/kalibrieren.md) ----------------------------------------------------------
  // A person sets the zeros, one joint after the other: the duck held by its head in the air, everything is frozen
  // where it hangs after a countdown; then one joint at a time is free, is put as its picture shows, made fast, set
  // finely by quarter degrees and confirmed. Every other joint is stiff meanwhile - that is what makes it possible with
  // two hands. The order goes from the trunk outward: each joint is set against a part that is right already. At the
  // end the duck stands on the table, both soles flat; then its IMU's mounting from standing still and four tilts.
  // Nothing moves by itself but what is asked for by a quarter degree, no angle of the calibration is used, and
  // nothing is written before the very end: only then does the calibration allow motion.
  struct Guide {
    enum class Phase { idle, lift, joint, closing, held, table, still, tilt, ask, writing, done, failed } phase = Phase::idle;
    i32 at = 0;                     // which joint of kGuideOrder
    i32 tilt = 0;                   // which of kGuideTilts
    f64 until = 0;                  // a countdown's end
    f64 seen_ms = 0, touched_ms = 0, look_ms = 0;
    std::map<u8, i32> misses;       // how often in a row a servo has not answered
    std::map<u8, i32> zero;         // where each confirmed joint's zero is on its servo
    bool fix = false;               // single joints of a calibrated duck set once more: only they are written
    std::map<u8, bool> again;       // ... which ones have been
    i32 frozen = 0, goal = 0;       // the joint in hand: where it was made fast, and where it is held now
    std::string text, note;         // why it ended; what to do differently in this step
    Value mount;                    // what the four tilts gave
    std::map<u8, u16> offsets;      // while it is written: the servos' offsets before,
    std::map<u8, i32> moved;        // ... by how much their readings change,
    std::string before;             // ... and the calibration before
    bool active() const { return phase != Phase::idle && phase != Phase::done && phase != Phase::failed; }
  };
  Guide guide;
  // left leg, right leg, neck and head, the beak
  static constexpr u8 kGuideOrder[kJoints] = {20, 21, 22, 23, 24, 10, 11, 12, 13, 14, 30, 31, 32, 33, 34};
  static constexpr const char* kGuideTilts[4] = {"fwd", "back", "left", "right"};
  static constexpr f64 kGuideLiftMs = 10000, kGuideCloseMs = 3000, kGuideStillMs = 2500;
  static constexpr f64 kGuideAloneMs = 20000;
  f64 guide_alone_ms = kGuideAloneMs;          // (the virtual duck in a test: a page that draws one frame a second loads for a minute)
  static constexpr i32 kGuideNudge = 3;        // a quarter of a degree (a step is 0.088)
  static constexpr i32 kGuideNudgeMost = 57;   // ... five degrees at most from where the hand left it
  bool guide_fast = false;                     // the virtual duck in a test: countdowns a twentieth as long

  std::string calibration_before() { return state_dir + "/calibration-before.toml"; }
  // The servos' middles from before a calibration that has not been written to its end. (The file's name is from the
  // self-calibration this one replaced: a duck on which that one broke off still gets its middles back.)
  std::string offsets_file() { return state_dir + "/self-calibration-offsets.json"; }
  // `before`: the calibration those middles belong to. The two are one thing: brought back, they are brought back together.
  bool keep_offsets(const std::map<u8, u16>& offsets, const std::map<u8, i32>& moved_by, const std::string& calibration, bool open) {
    Value o = Value::object(), before = Value::object(), moved = Value::object();
    for (const auto& [id, off] : offsets) before.set(std::to_string(id), static_cast<i32>(off));
    for (const auto& [id, by] : moved_by) moved.set(std::to_string(id), by);
    o.set("open", open); o.set("virtual", is_virtual); o.set("offsets", std::move(before)); o.set("moved", std::move(moved));
    o.set("calibration", calibration);
    return write_file_atomic(offsets_file(), json::stringify(o, 1));
  }
  /// The kept state back, whole: the middles into the servos, then the calibration they belong to into its file, and only
  /// then the kept file is gone. Cut off anywhere on the way it is simply done again. False: not whole yet (it stays).
  bool bring_back(const Value& kept) {
    bool all = true;
    for (const auto& [id, off] : kept["offsets"].members()) {
      std::string why;
      if (ops->undo_one(static_cast<u8>(std::atoi(id.c_str())), static_cast<u16>(off.as_number()), &why)) continue;
      all = false;
      log("calibration", "warn", "#" + id + ": the middle before the calibration was not brought back: " + why);
    }
    if (!all) return false;
    if (const std::string text = kept["calibration"].as_string(); !text.empty()) {   // (a file from before 26.12.2026 has none)
      std::string why;
      Calibration before;
      if (!parse_calibration(text, before, &why)) { log("calibration", "warn", "the calibration before cannot be read: " + why); return false; }
      if ((!is_virtual || virtual_file) && !write_file_atomic(cal_path, text)) { log("calibration", "warn", "cannot write " + cal_path); return false; }
      cal = before;
      cal_unread.clear();
      imu = ImuDecoder(cal.imu_mount_quat);
    }
    ::remove(offsets_file().c_str());
    return true;
  }
  /// Every servo counts from the middle the calibration file was written for. A calibration that broke off while it
  /// wrote brings the old ones back, and the file with them; should one servo not have taken it, it is tried again here,
  /// before anything moves by that file - with another middle a joint would go to another place than it says.
  std::string middles_back(bool look = false) {
    std::string text;
    Value kept;
    if (!read_file(offsets_file(), text)) return "";
    if (!json::parse(text, kept)) return "it is not known whether every servo has its middle back: " + offsets_file() + " cannot be read";
    if (!kept["open"].truthy() || kept["virtual"].truthy() != is_virtual) return "";
    if (look) return "";   // (the start tries it again, and says so if one still has not)
    if(interlocked)return "restore servo offsets on the isolated service rig before motion";
    if (!bring_back(kept)) return "not every servo has its middle back from before the calibration";
    log("calibration", "info", "every servo has its middle back from before the calibration");
    return "";
  }
  void middles_recover() {
    std::string text;
    Value kept;
    if (!read_file(offsets_file(), text) || !json::parse(text, kept) || !kept["open"].truthy() || kept["virtual"].truthy() != is_virtual) return;
    std::fprintf(stderr, "kern_robotd: a calibration was cut off: the calibration before it and the servos' middles %s\n", bring_back(kept) ? "are back" : "are NOT all back");
  }

  /// The build this program is: {sha, version, date} - null when it was not built from a commit. (The tests' virtual
  /// duck is the build they say: KERN_VIRTUAL_BUILD="<commit> <version> <date>".)
  Value running_build() const {
    std::string sha = kBuildSha, date = kBuildDate;
    i32 version = kBuildVersion;
    if (const char* said = is_virtual ? std::getenv("KERN_VIRTUAL_BUILD") : nullptr) {
      char s[64] = "", d[32] = "";
      if (std::sscanf(said, "%63s %d %31s", s, &version, d) == 3) { sha = s; date = d; }
    }
    if (sha.empty()) return Value();
    Value b = Value::object();
    b.set("sha", sha);
    if (version > 0) b.set("version", version);
    b.set("date", date);
    return b;
  }

  /// An update is being installed (its systemd unit runs): at its end this daemon ends and the new one starts. True to
  /// begin with: a daemon that starts under an update still under way asks systemd once, and knows.
  bool update_started = true;
  /// This daemon was started while an update was being installed: it is the one the update brought. The installer still
  /// runs for a moment after that - a page that meets this daemon then must not take the end for a failed update.
  bool brought_by_update = false;
  bool can_update() const { return !is_virtual || std::getenv("KERN_VIRTUAL_UPDATE"); }   // (the tests' virtual duck, with a stand-in for systemd)
  bool updating() {
    if (!can_update()) return false;
    std::string out;
    if (update_started && robotd_system::run({"systemctl", "is-active", "--quiet", "kern-robot-update.service"}, out, 5) != 0) update_started = false;
    return update_started;
  }
  void guide_end(const std::string& why) {
    imu_recording.clear();
    const bool writing = guide.phase == Guide::Phase::writing;
    guide.phase = Guide::Phase::failed;
    guide.text = why;
    guide.zero.clear();
    release_all();
    if (writing) middles_back();   // (some servos count from their new middle already: the ones before, and the file)
    log("calibration", "warn", "calibration: " + why + " - everything released, nothing written");
  }
  void guide_wait(Guide::Phase phase, f64 ms) {
    guide.phase = phase;
    guide.until = mono_ms() + (guide_fast && phase != Guide::Phase::still ? ms / 20 : ms);
  }
  std::string guide_start() {
    if (!cal_unread.empty()) return unread();
    if (updating()) return "an update is being installed";
    if (brain.on) return "the duck is on its controller: stop it first";
    if (guide.active()) return "the calibration is running";
    if (const std::string why = middles_back(); !why.empty()) return why;
    stop_move();
    idle.on = false;
    std::string missing;
    std::vector<ServoState> st;
    const std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(kGuideOrder, kJoints), st);
    f64 volts[kJoints] = {};
    bool ok[kJoints] = {};
    for (i32 k = 0; k < kJoints; ++k) {
      if (!got[k].second) missing += (missing.empty() ? "" : ", ") + std::to_string(kGuideOrder[k]);
      else { ok[k] = true; volts[k] = st[k].volt; }
    }
    if (!missing.empty()) return "not every servo answers: " + missing;
    f64 supply = 0;
    if (robotd_system::supply_volts(volts, ok, kJoints, supply) && supply < robotd_system::kBatteryEmptyV) return "the battery is empty: charge it first";
    if (const std::vector<u8> open = ops->free(Span<const u8>(present)); !open.empty())   // (the legs hang)
      return "servo " + std::to_string(open.front()) + " did not let go: once more";
    guide = Guide{};
    guide.seen_ms = guide.touched_ms = mono_ms();
    ops->halted = false;
    guide_wait(Guide::Phase::lift, kGuideLiftMs);
    log("calibration", "info", "calibration: held by its head - everything is frozen after the countdown");
    return "";
  }
  /// Single joints once more, on a duck that is calibrated: from the stiff zero pose, where a joint that does not fit shows
  /// beside its neighbours. The joint is chosen in the list, set like in the whole calibration, and only what was set is
  /// written; the IMU's mount does not depend on a joint and stays.
  std::string guide_fix() {
    if (!cal_unread.empty()) return unread();
    if (updating()) return "an update is being installed";
    if (brain.on) return "the duck is on its controller: stop it first";
    if (guide.active()) return "the calibration is running";
    if (held.key != "zero" || move.on || ops->halted) return "press Hold the zero pose first: there it shows which joint does not fit";
    std::map<u8, i32> zero;
    for (u8 id : kGuideOrder) {
      const JointCalibration* j = cal.joint(id);
      if (!j || !j->calibrated) return "not every joint is calibrated: calibrate the whole duck";
      zero[id] = j->zero_raw;
    }
    stop_move();
    idle.on = false;
    guide = Guide{};
    guide.fix = true;
    guide.zero = zero;
    guide.seen_ms = guide.touched_ms = mono_ms();
    guide.phase = Guide::Phase::table;
    log("calibration", "info", "calibration: single joints set once more, from the zero pose");
    return "";
  }
  /// The joints that carry the walk: hips sideways and forward, knees, ankles (the network loses pace from 2 degrees).
  static bool guide_leg(u8 id) { return id / 10 <= 2 && id % 10 != 0; }
  /// Where the servos `ids` stand: twelve readings over half a second, all of them there and all within a quarter of a
  /// degree (a leg's) or half a one; their mean.
  bool guide_read(const std::vector<u8>& ids, std::map<u8, i32>& at, std::string& why) {
    constexpr i32 kTimes = 12;
    std::vector<i32> lo(ids.size(), 1 << 30), hi(ids.size(), -(1 << 30)), sum(ids.size(), 0);
    for (i32 n = 0; n < kTimes; ++n) {
      std::vector<ServoState> st;
      const std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(ids), st);
      for (std::size_t k = 0; k < ids.size(); ++k) {
        if (!got[k].second) { why = "servo " + std::to_string(ids[k]) + " does not answer: once more"; return false; }
        lo[k] = min_of(lo[k], st[k].pos); hi[k] = max_of(hi[k], st[k].pos); sum[k] += st[k].pos;
      }
      if (n + 1 < kTimes) bus->wire().sleep_ms(45);
    }
    for (std::size_t k = 0; k < ids.size(); ++k) {
      if (hi[k] - lo[k] > (guide_leg(ids[k]) ? 3 : 6)) { why = "it still moves: hold the duck still, then once more"; return false; }
      at[ids[k]] = static_cast<i32>(std::lround(static_cast<f64>(sum[k]) / kTimes));
    }
    return true;
  }
  void guide_free(i32 at) {
    guide.at = at;
    guide.zero.erase(kGuideOrder[at]);
    guide.note.clear();
    guide.phase = Guide::Phase::joint;
    // (read back: a person turns this joint next, and must not turn it against a servo that still holds)
    if (!ops->free(Span<const u8>(&kGuideOrder[at], 1)).empty()) guide_end("servo " + std::to_string(kGuideOrder[at]) + " did not let go: start again");
  }
  /// The first joint not confirmed yet is next; none left: onto the table.
  void guide_next() {
    guide.note.clear();
    for (i32 k = 0; k < kJoints; ++k)
      if (!guide.zero.count(kGuideOrder[k])) { guide_free(k); return; }
    guide.phase = Guide::Phase::table;
  }
  void guide_tilt(i32 k) {
    guide.tilt = k;
    guide.phase = Guide::Phase::tilt;
    imu_samples[kGuideTilts[k]].clear();
    imu_recording = kGuideTilts[k];
  }
  Value guide_solve() {
    ImuSolveOptions o;
    o.mode = "full";
    o.has_old_mount = true;
    for (int i = 0; i < 4; ++i) o.old_mount[i] = cal.imu_mount_quat[i];
    o.old_verified = cal.imu_mount_verified;
    return solve_imu_mount(imu_samples, o);
  }
  /// "OK" of the step it is in. Empty: taken; else what is not right yet (the step stays).
  std::string guide_ok() {
    using Phase = Guide::Phase;
    const u8 id = kGuideOrder[guide.at];
    std::string why;
    if (guide.phase == Phase::joint) { guide_wait(Phase::closing, kGuideCloseMs); return ""; }
    if (guide.phase == Phase::held) {
      i32 pos = 0;
      std::map<u8, i32> at;
      if (!guide_read({id}, at, why)) return why;
      pos = at[id];
      if (std::abs(pos - guide.goal) > (guide_leg(id) ? 17 : 23)) return "the servo does not hold it there: set it again";
      guide.zero[id] = pos;
      guide.again[id] = true;
      log("calibration", "info", "#" + std::to_string(id) + " confirmed at " + std::to_string(pos));
      guide_next();
      return "";
    }
    if (guide.phase == Phase::table) {
      // (every joint still where it was confirmed: one that gave way would be written wrong)
      std::vector<u8> all;
      for (const auto& [j, zero] : guide.zero) if (!guide.fix || guide.again.count(j)) all.push_back(j);
      if (all.empty()) return "tap the joint that does not fit";
      std::map<u8, i32> at;
      if (!guide_read(all, at, why)) return why;
      for (u8 j : all) {
        if (std::abs(at[j] - guide.zero[j]) > 17) return std::string(cal.joint(j)->name) + " has moved since it was confirmed: tap it in the list and set it again";
      }
      if (guide.fix) return guide_write();
      imu_samples.clear();
      imu_recording = "still";
      guide_wait(Phase::still, kGuideStillMs);
      return "";
    }
    if (guide.phase == Phase::tilt) {
      const std::string step = kGuideTilts[guide.tilt];
      const Value res = guide_solve();
      const Value& st = res["steps"][step];
      if (!st["ok"].truthy()) {
        guide_tilt(guide.tilt);
        return st["msg"].as_string();
      }
      imu_recording.clear();
      if (guide.tilt < 3) { guide_tilt(guide.tilt + 1); return ""; }
      if (!res["ok"].truthy()) {
        // (the steps do not fit together: the first that is to be done again, with those after it)
        i32 from = 0;
        for (i32 k = 3; k >= 0; --k) for (const Value& x : res["redo"].items()) if (x.as_string() == kGuideTilts[k]) from = k;
        for (i32 k = from; k < 4; ++k) imu_samples[kGuideTilts[k]].clear();
        guide_tilt(from);
        return res["reason"].as_string();
      }
      guide.mount = res["mount"];
      if (res["confirm"].size()) {
        std::string text;
        for (const Value& c : res["confirm"].items()) text += (text.empty() ? "" : "\n") + (c.is_string() ? c.as_string() : c["msg"].as_string());
        guide.phase = Phase::ask;
        guide.text = text;
        return "";
      }
      return guide_write();
    }
    if (guide.phase == Phase::ask) return guide_write();
    return "nothing to confirm now";
  }
  /// Everything confirmed: the servos count from the zeros set (2048), and the calibration file says so. One servo a tick
  /// (Phase::writing): the emergency stop is heard between two of them.
  std::string guide_write() {
    const std::string before = format_calibration(cal);
    if (!write_file_atomic(calibration_before(), before)) return "cannot keep the calibration before it in " + state_dir;
    guide.offsets.clear();
    guide.moved.clear();
    for (const auto& [id, zero] : guide.zero) {
      if (guide.fix && !guide.again.count(id)) continue;
      const ServoBackup b = ops->backup(id);
      if (!b.ok) return "servo " + std::to_string(id) + " does not answer: once more";
      guide.offsets[id] = static_cast<u16>(b.offset);
      guide.moved[id] = 2048 - zero;
    }
    if (!keep_offsets(guide.offsets, guide.moved, before, true)) return "cannot keep the servos' middles in " + state_dir;
    guide.before = before;
    guide.at = 0;
    guide.phase = Guide::Phase::writing;
    return "";
  }
  void guide_write_next() {
    while (guide.at < kJoints && !guide.moved.count(kGuideOrder[guide.at])) ++guide.at;
    if (guide.at < kJoints) {
      const u8 id = kGuideOrder[guide.at++];
      i32 pos = 0;
      ServoOps::Calibrated c;
      const ServoBackup b = ops->backup(id);
      // (it is held a step or two beside its zero: counted in)
      if (b.ok) { pos = b.pos; c = ops->calibrate(Span<const u8>(&id, 1), 2048 + pos - guide.zero[id]); }
      if (c.ok.empty()) guide_end("servo " + std::to_string(id) + " did not take its zero (" + (b.ok ? c.bad[id] : "no answer") + ")");
      return;
    }
    const Calibration was = cal;
    for (JointCalibration& j : cal.joints) if (guide.moved.count(static_cast<u8>(j.id))) { j.zero_raw = 2048; j.calibrated = true; }
    if (!guide.fix) {
      for (std::size_t i = 0; i < 4; ++i) cal.imu_mount_quat[i] = guide.mount[i].as_number();
      cal.imu_mount_verified = cal.motion_enabled = true;
    }
    std::string why;
    // (written, and only then the way back is closed: cut off between the two, the state before comes back whole)
    if (!save_calibration_file(&why) || !keep_offsets(guide.offsets, guide.moved, guide.before, false)) {
      cal = was;
      guide_end(why.empty() ? "cannot write in " + state_dir : why);
      return;
    }
    shift_saved_poses(guide.moved, 1);
    imu = ImuDecoder(cal.imu_mount_quat);
    guide.phase = Guide::Phase::done;
    log("calibration", "info", guide.fix ? "calibration: " + std::to_string(guide.moved.size()) + " joint(s) set once more, written"
                                         : std::string("calibration: every joint and the IMU confirmed, written - the duck may move"));
  }
  /// The calibration before the last guided one, with the servos' middles it was written for.
  std::string guide_undo() {
    if (guide.active() || brain.on) return "the duck is moving: stop it first";
    std::string text, why;
    Calibration before;
    if (!read_file(calibration_before(), text) || !parse_calibration(text, before, &why)) return "no calibration before this one to bring back";
    stop_move();
    release_all();   // (it stands by the zeros it is about to lose)
    std::string kept_text;
    Value kept;
    if (read_file(offsets_file(), kept_text) && json::parse(kept_text, kept)) {
      std::map<u8, i32> moved;
      for (const auto& [id, by] : kept["moved"].members()) moved[static_cast<u8>(std::atoi(id.c_str()))] = static_cast<i32>(by.as_number());
      // (open again first: cut off on the way back, it is brought back whole at the next start)
      kept.set("open", true);
      kept.set("calibration", text);
      if (!write_file_atomic(offsets_file(), json::stringify(kept, 1))) return "cannot write in " + state_dir;
      if (!bring_back(kept)) return "not every servo took its middle back: see the log";
      shift_saved_poses(moved, -1);
    } else {
      cal = before;
      if (!save_calibration_file(&why)) return why;
      imu = ImuDecoder(cal.imu_mount_quat);
    }
    ::remove(calibration_before().c_str());
    guide = Guide{};
    log("calibration", "info", "the calibration before is back");
    return "";
  }
  void tick_guide() {
    using Phase = Guide::Phase;
    const f64 now = mono_ms();
    if (ops->halted) { guide_end("released"); return; }
    // (the device that guides it, not any that looks on - and that it says something, not that its connection still looks
    // open: a phone out of the Wi-Fi closes nothing. Its page says every two seconds that it is there; 20 s are what a
    // phone needs to load the page anew and go on.)
    for (const Client& c : clients) if (driver && c.id == driver && c.ws && !c.closing) guide.seen_ms = std::max(guide.seen_ms, c.heard_ms);
    if (now - guide.seen_ms > (is_virtual ? guide_alone_ms : kGuideAloneMs)) { guard_release("the device that guides it is gone"); return; }
    if (now - guide.touched_ms > 900000) { guide_end("nothing was pressed for 15 minutes"); return; }
    if (now - guide.look_ms > 250) {
      guide.look_ms = now;
      std::vector<ServoState> st;
      const std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(kGuideOrder, kJoints), st);
      // (every one of the 15, also the free one, which the guard does not watch)
      for (i32 k = 0; k < kJoints; ++k) {
        i32& misses = guide.misses[kGuideOrder[k]];
        misses = got[k].second ? 0 : misses + 1;
        if (misses >= 4) { guard_release("not every servo answers any more: " + std::to_string(kGuideOrder[k])); return; }
      }
      for (i32 k = 0; k < kJoints; ++k)
        if (got[k].second && st[k].temp >= 65) { guard_release("servo " + std::to_string(kGuideOrder[k]) + " is " + std::to_string(st[k].temp) + " C hot: let it cool down, then start again"); return; }
    }
    if (guide.phase == Phase::writing) { guide_write_next(); return; }
    if ((guide.phase != Phase::lift && guide.phase != Phase::closing && guide.phase != Phase::still) || now < guide.until) return;
    if (guide.phase == Phase::still) {
      imu_recording.clear();
      const Value res = guide_solve();
      const Value& st = res["steps"]["still"];
      if (st["ok"].truthy()) { guide.note.clear(); guide_tilt(0); }
      else { guide.phase = Phase::table; guide.note = st["msg"].as_string(); }
      return;
    }
    if (guide.phase == Phase::lift) {
      const TorqueResult t = ops->hold(Span<const u8>(kGuideOrder, kJoints));
      if (!t.bad.empty()) { guide_end("servo " + std::to_string(t.bad.begin()->first) + " did not freeze (" + t.bad.begin()->second + "): start again"); return; }
      log("calibration", "info", "calibration: every joint frozen where it hung");
      guide_next();
      return;
    }
    const u8 id = kGuideOrder[guide.at];
    const TorqueResult t = ops->hold(Span<const u8>(&id, 1));
    std::vector<ServoState> st;
    const bool here = bus->states(Span<const u8>(&id, 1), st)[0].second;
    if (!t.bad.empty() || !here) {
      if (!ops->free(Span<const u8>(&id, 1)).empty()) { guide_end("servo " + std::to_string(id) + " did not let go: start again"); return; }
      guide.phase = Phase::joint;
      guide.note = t.bad.empty() ? std::string("the servo did not take hold: once more") : "servo " + std::to_string(id) + " does not take hold: " + t.bad.begin()->second;
      log("calibration", "warn", "calibration: " + guide.note);
      return;
    }
    guide.frozen = guide.goal = st[0].goal;
    guide.note.clear();
    guide.phase = Phase::held;
  }
  std::string guide_do(const Value& m) {
    using Phase = Guide::Phase;
    const std::string what = m["do"].as_string();
    if (what == "start") { guide_fast = is_virtual && m["fast"].truthy(); return guide_start(); }
    if (what == "fix") { guide_fast = is_virtual && m["fast"].truthy(); return guide_fix(); }
    if (what == "stop") { if (guide.active()) guide_end("stopped"); return ""; }
    if (what == "undo") return guide_undo();
    if (!guide.active()) return "the calibration is not running";
    guide.touched_ms = mono_ms();
    // (what was meant for a step that is over already - two taps, two pages - is not done to the next one)
    if (m.has("step") && m["step"].as_string() != guide_step()) return "";
    if (what == "ok") {
      const std::string why = guide_ok();
      guide.note = why;
      return "";
    }
    if (what == "again") {   // the joint in hand free once more; the tilts from the first
      if (guide.phase == Phase::held || guide.phase == Phase::closing) guide_free(guide.at);
      else if (guide.phase == Phase::ask || guide.phase == Phase::tilt || guide.phase == Phase::still) { imu_recording.clear(); guide.text.clear(); guide.note.clear(); guide.phase = Phase::table; }
      return "";
    }
    if (what == "joint") {   // a joint confirmed before, set once more; the one in hand comes after it
      const bool settled = guide.phase == Phase::joint || guide.phase == Phase::held || guide.phase == Phase::table;
      for (i32 k = 0; k < kJoints; ++k) {
        if (!settled || kGuideOrder[k] != static_cast<i32>(m["id"].as_number()) || !guide.zero.count(kGuideOrder[k])) continue;
        if (guide.phase == Phase::joint) {   // (one joint free at a time, always)
          const TorqueResult t = ops->hold(Span<const u8>(&kGuideOrder[guide.at], 1));
          if (!t.bad.empty()) return "servo " + std::to_string(kGuideOrder[guide.at]) + " does not take hold: " + t.bad.begin()->second;
        }
        guide_free(k);
        return "";
      }
      return "that joint is not confirmed yet";
    }
    if (what == "nudge") {
      if (guide.phase != Phase::held) return "make the joint fast first";
      const i32 to = guide.goal + (m["by"].as_number() < 0 ? -kGuideNudge : kGuideNudge) * cal.joint(kGuideOrder[guide.at])->direction;
      if (std::abs(to - guide.frozen) > kGuideNudgeMost || to < 0 || to > 4095) { guide.note = "further only by hand: set the joint again"; return ""; }
      guide.goal = to;
      guide.note.clear();
      ops->goal(kGuideOrder[guide.at], to);
      return "";
    }
    return "do: start, fix, ok, again, nudge, joint, stop or undo";
  }
  /// The step it is in, by name: what a press on the page was meant for.
  std::string guide_step() const {
    static const char* const phases[] = {"idle", "lift", "joint", "closing", "held", "table", "still", "tilt", "ask", "writing", "done", "failed"};
    std::string s = phases[static_cast<i32>(guide.phase)];
    if (guide.phase == Guide::Phase::joint || guide.phase == Guide::Phase::closing || guide.phase == Guide::Phase::held) s += ":" + std::to_string(kGuideOrder[guide.at]);
    if (guide.phase == Guide::Phase::tilt) s += std::string(":") + kGuideTilts[guide.tilt];
    return s;
  }
  Value guide_state() {
    using Phase = Guide::Phase;
    Value r = Value::object();
    const std::string step = guide_step();
    r.set("step", step);
    r.set("phase", step.substr(0, step.find(':')));
    r.set("active", guide.active());
    if (guide.phase == Phase::joint || guide.phase == Phase::closing || guide.phase == Phase::held) {
      r.set("id", static_cast<i32>(kGuideOrder[guide.at]));
      if (guide.phase == Phase::held) r.set("fine_deg", std::round((guide.goal - guide.frozen) * cal.joint(kGuideOrder[guide.at])->direction * 36000.0 / 4096) / 100);
    }
    if (guide.phase == Phase::tilt) r.set("tilt", kGuideTilts[guide.tilt]);
    if (guide.phase == Phase::lift || guide.phase == Phase::closing || guide.phase == Phase::still) r.set("left_ms", std::round(max_of(0.0, guide.until - mono_ms())));
    if (!guide.text.empty()) r.set("text", guide.text);
    if (!guide.note.empty()) r.set("note", guide.note);
    r.set("fix", guide.fix);
    Value order = Value::array(), done = Value::array(), again = Value::array();
    for (u8 id : kGuideOrder) {
      order.push(static_cast<i32>(id));
      if (guide.zero.count(id)) done.push(static_cast<i32>(id));
      if (guide.fix && guide.zero.count(id) && guide.again.count(id)) again.push(static_cast<i32>(id));
    }
    if (guide.fix) r.set("again", std::move(again));
    r.set("order", std::move(order));
    r.set("confirmed", std::move(done));
    r.set("undo", ::access(calibration_before().c_str(), R_OK) == 0);
    return r;
  }

  Value brain_motions() {
    Value a = Value::array();
    for (const game::MotionAsset& mo : brain.motions) {
      Value o = Value::object();
      o.set("name", mo.name);
      o.set("duration", static_cast<f64>(mo.duration));
      o.set("bytes", static_cast<f64>(mo.onnx ? mo.onnx->size() : 0));
      a.push(std::move(o));
    }
    return a;
  }

  // ---- the start-up checklist (onboard.py: zero, IMU, written for the runtime, pad, emergency stop, stood and walked) ----
  void record(const std::string& what) {
    Value rec;
    if (!json::parse(read_text(state_dir + "/onboarding.json"), rec) || !rec.is_object()) rec = Value::object();
    if (rec.has(what)) return;
    time_t now = time(nullptr);
    char stamp[24];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M", localtime(&now));
    rec.set(what, std::string(stamp));
    mkdirs(state_dir);
    write_file_atomic(state_dir + "/onboarding.json", json::stringify(rec, 1));
  }
  std::string read_text(const std::string& p) { std::string t; read_file(p, t); return t; }
  Value checklist() {
    Value rec;
    if (!json::parse(read_text(state_dir + "/onboarding.json"), rec) || !rec.is_object()) rec = Value::object();
    i32 zeros = 0;
    for (const JointCalibration& j : cal.joints) zeros += j.calibrated;
    Value a = Value::array();
    auto row = [&](const char* key, const char* what, bool done, const std::string& note) {
      Value o = Value::object();
      o.set("key", key); o.set("what", what); o.set("done", done); o.set("note", note);
      a.push(std::move(o));
    };
    // (a calibration file that is there and not read: these three are not open steps, the file is - said in each)
    const std::string not_read = cal_unread.empty() ? "" : "the calibration file is not read: " + cal_unread;
    row("zero", "1 Servo zeros", zeros == kJoints, cal_unread.empty() ? std::to_string(zeros) + " of 15 calibrated" : not_read);
    row("imu", "2 IMU mounting", cal.imu_mount_verified, !cal_unread.empty() ? not_read : cal.imu_mount_verified ? "verified" : "not verified yet");
    row("motion", "3 Motion allowed", cal.motion_enabled, !cal_unread.empty() ? not_read : cal.motion_enabled ? "the duck may move" : "not yet");
    row("pad", "4 Gamepad", rec.has("pad"), rec.has("pad") ? rec["pad"].as_string() : "not used yet");
    row("estop", "5 Emergency stop tried", rec.has("estop"), rec.has("estop") ? rec["estop"].as_string() : "not tried yet");
    // (before it walks: where the weight sits decides whether the network carries it - done with both readings)
    char kg[32] = "";
    if (rec["weight_kg"].is_number()) std::snprintf(kg, sizeof kg, "%.3f kg", rec["weight_kg"].as_number());
    row("weight", "6 Weighed", kg[0] != 0 && rec["toes_kg"].is_number(), kg[0] ? kg : "not yet");
    row("stood", "7 Stood", rec.has("stood"), rec.has("stood") ? rec["stood"].as_string() : "not yet");
    row("walked", "7 Walked a few steps", rec.has("walked"), rec.has("walked") ? rec["walked"].as_string() : "not yet");
    return a;
  }
  /// How far the centre of mass may sit behind or before the model's for the built-in velstand to pass mag's check
  /// (measured at 0.782 kg, kern/docs/walker.md "velstand für die HD-1910"): beyond it the duck is trained for first.
  static constexpr f64 kNetworkBackMm = -2, kNetworkForwardMm = 6;
  /// What a scale shows under the front ends of its soles while it stands stiff in its standing pose, as it would
  /// were it level: its own IMU says how far it leans (a degree is 35 g). "" and `level`, or why it cannot be taken now.
  /// `pose`: "stand", or "neck" - the same with the neck leant forward, for the head's weight (neck_out). `neck`: where the
  /// neck's first joint was then (rad).
  std::string toes_level(f64 mass, f64 shown, f64& level, f64& neck, const char* pose_key = "stand") {
    if (!(mass > 0)) return "the whole duck's weight comes first";
    if (brain.on || held.key != pose_key || move.on || ops->halted)
      return held.key == pose_key && move.on ? "it is still moving: a moment" : std::string_view(pose_key) == "neck" ? "press Lean the head forward first" : "press Hold the standing pose first: it is weighed stiff";
    if (!cal.imu_mount_verified) return "calibrate first: the IMU says how level it stands";
    std::vector<ServoState> st;
    const Value pose = held_state(bus->states(Span<const u8>(present), st), st);
    neck = 0;
    for (std::size_t k = 0; k < present.size(); ++k) if (present[k] == kNeckId && k < st.size()) neck = raw_to_rad(*cal.joint(kNeckId), st[k].pos);
    if (pose["missing"].size() || !pose["worst_deg"].is_number() || pose["worst_deg"].as_number() > (std::string_view(pose_key) == "neck" ? 6 : 3)) return "it does not stand in its standing pose: press Hold the standing pose again";
    Robot looks(*bus, with_ranges());
    f64 g[3] = {};
    i32 read = 0;
    Sensors s;
    for (i32 k = 0; k < 12; ++k) {
      looks.read(s);
      if (s.imu_ok) { for (i32 a = 0; a < 3; ++a) g[a] += s.imu.gravity[a]; ++read; }
      wire->sleep_ms(20);
    }
    if (read < 8) return "the IMU does not answer";
    const f64 lean = std::atan2(g[0], -g[2]);   // forward
    if (std::fabs(lean) > 5 * 3.14159265 / 180) return "it leans " + std::to_string(static_cast<i32>(std::lround(std::fabs(lean) * 180 / 3.14159265))) + " degrees: the scale and what is under its heels must be about as high";
    level = game::duck_toes_level(static_cast<f32>(mass), static_cast<f32>(shown), static_cast<f32>(lean));
    game::ServoProfile mine = game::hd1910_profile();
    mine.robot_mass = static_cast<f32>(mass);
    mine.robot_toes = static_cast<f32>(level);
    std::string why;
    return game::duck_balance_fits(mine, &why) ? "" : why;
  }
  /// The duck's weight (the Roboter panel's first start): what its owner weighed, kept with the checklist,
  /// beside what the walking network was trained for (its file says: robot_mass_kg, one weight or a range)
  /// and what a duck with these servos may weigh (the HD-1910 profile: the model with the heavier servos up
  /// to the build Kern trains for). Nothing is judged here: a weight outside is checked with the Lehrer
  /// (kern_lehrer --eval --masse, docs/roboter.md).
  /// The head's weight without taking it apart (servo.h: duck_head_mass): after the reading at its toes the duck, untouched,
  /// leans its neck forward by up to 25 degrees; the front scale then carries more, by what the head weighs.
  static constexpr u8 kNeckId = 30;
  static constexpr f64 kNeckLean = 25 * 3.14159265358979 / 180;
  struct Weighed { bool on = false; f64 toes = 0, neck = 0; } weighed;   // the reading at the toes, while it stands there since
  std::string neck_out() {
    if (brain.on || held.key != "stand" || move.on || ops->halted || !weighed.on) return "first what the scale shows under its toes, then the head: both without touching the duck in between";
    const Weighed first = weighed;
    Goals goals = held.goals, neck;
    // (never so far that it could tip over its toes: the middle of its weight stays a centimetre behind them)
    game::ServoProfile mine = game::hd1910_profile();
    const Value w = weight_view();
    mine.robot_mass = static_cast<f32>(w["kg"].as_number());
    mine.robot_toes = static_cast<f32>(first.toes);
    const game::DuckBalance b = game::duck_balance(mine);
    const f64 room = b.toe - 0.010 - b.com, way = 0.016 * mine.robot_mass / 0.782;   // (25 degrees of a head of 400 g)
    if (room < 0.4 * way) return "its weight sits too far forward for that: the head cannot be weighed by leaning it out";
    const f64 lean = kNeckLean * std::min(1.0, room / way);
    const JointCalibration* j = cal.joint(kNeckId);
    if (!j) return "the neck is not calibrated";
    for (auto& [id, to] : goals) if (id == kNeckId) { to = static_cast<i32>(std::lround(rad_to_raw(*j, first.neck - lean))); neck.push_back({id, to}); }   // (a negative angle is forward)
    if (neck.empty()) return "the neck does not answer";
    if (const std::string why = start_move(neck, 2.5, true, 30); !why.empty()) return why;
    held.key = "neck";
    held.goals = goals;
    weighed = first;
    log("move", "info", "the neck leans forward, to weigh the head");
    return "";
  }
  Value weight_view(const Value* set = nullptr, const Value* toes = nullptr, const Value* head = nullptr) {
    Value rec;
    if (!json::parse(read_text(state_dir + "/onboarding.json"), rec) || !rec.is_object()) rec = Value::object();
    if (set || toes || head) {
      // (another weight is another duck: where it sat before is not where it sits now)
      if (set && !(rec["weight_kg"].is_number() && rec["weight_kg"].as_number() == set->as_number())) { rec.set("toes_kg", Value()); rec.set("head_kg", Value()); }
      if (set) rec.set("weight_kg", set->as_number());
      if (toes) { rec.set("toes_kg", toes->as_number()); rec.set("head_kg", Value()); }   // (the head follows it, on the same spot)
      if (head) rec.set("head_kg", head->as_number());
      mkdirs(state_dir);
      write_file_atomic(state_dir + "/onboarding.json", json::stringify(rec, 1));
    }
    Value v = Value::object();
    if (rec["weight_kg"].is_number()) v.set("kg", rec["weight_kg"].as_number());
    if (rec["weight_kg"].is_number() && rec["toes_kg"].is_number()) {
      // where that puts its centre of mass, against the model's for this weight (servo.h: duck_balance)
      game::ServoProfile mine = game::hd1910_profile();
      mine.robot_mass = static_cast<f32>(rec["weight_kg"].as_number());
      mine.robot_toes = static_cast<f32>(rec["toes_kg"].as_number());
      const game::DuckBalance b = game::duck_balance(mine);
      v.set("toes_kg", rec["toes_kg"].as_number());
      v.set("head_model_kg", std::round(static_cast<f64>(b.head_model) * 1000) / 1000);
      if (rec["head_kg"].is_number()) v.set("head_kg", rec["head_kg"].as_number());
      v.set("head_ready", weighed.on && !ops->halted && (held.key == "stand" || held.key == "neck"));   // (the duck stands where it was weighed)
      v.set("forward_mm", std::round(static_cast<f64>(b.com - b.model) * 10000) / 10);
      v.set("network_back_mm", kNetworkBackMm);
      v.set("network_forward_mm", kNetworkForwardMm);
    }
    // (the network of the gait the duck walks on: what it was trained for)
    if (const auto net = game::walker_policy(gait == "alpha" ? "alpha_walking.onnx" : "velstand.onnx"); net && !net->meta("robot_mass_kg").empty()) {
      v.set("network", net->file);
      v.set("trained", net->meta("robot_mass_kg"));
    }
    game::ServoProfile hd;
    if (game::servo_profile_named("hd1910", hd) && hd.robot_mass_max > hd.robot_mass_min) {
      v.set("min", std::round(static_cast<f64>(hd.robot_mass_min) * 1000) / 1000);
      v.set("max", std::round(static_cast<f64>(hd.robot_mass_max) * 1000) / 1000);
    }
    return v;
  }
  static std::string wav_bytes(const std::vector<f32>& pcm, u32 rate) {
    std::string w = "RIFF....WAVEfmt ";
    auto u32le = [&](u32 v) { for (int i = 0; i < 4; ++i) w += static_cast<char>((v >> (8 * i)) & 0xFF); };
    auto u16le = [&](u32 v) { for (int i = 0; i < 2; ++i) w += static_cast<char>((v >> (8 * i)) & 0xFF); };
    u32le(16); u16le(1); u16le(1); u32le(rate); u32le(rate * 2); u16le(2); u16le(16);
    w += "data";
    u32le(static_cast<u32>(pcm.size() * 2));
    for (f32 x : pcm) { const i32 v = static_cast<i32>(std::lround(clamp(x, -1.0f, 1.0f) * 32767)); u16le(static_cast<u32>(v & 0xFFFF)); }
    const u32 riff = static_cast<u32>(w.size() - 8);
    for (int i = 0; i < 4; ++i) w[4 + i] = static_cast<char>((riff >> (8 * i)) & 0xFF);
    return w;
  }
  /// The camera's still (camera_capture.py: one current picture): a JPEG, at most every 300 ms.
  bool camera_still(std::string& jpeg, std::string& why) {
    if (mono_ms() - camera_at < 300 && !camera_jpeg.empty()) { jpeg = camera_jpeg; return true; }
    using namespace robotd_system;
    std::vector<std::string> argv;
    if (!camera_cmd.empty()) argv = split(camera_cmd, ' ');
    else if (have("rpicam-still")) argv = {"rpicam-still", "-n", "-t", "1", "--width", "640", "--height", "360", "-e", "jpg", "-o", "-"};
    else argv = {"ffmpeg", "-loglevel", "error", "-f", "v4l2", "-i", "/dev/video0", "-frames:v", "1", "-vf", "scale=640:-2", "-f", "mjpeg", "-"};
    std::string out;
    if (robotd_system::run(argv, out, 8, "", false) != 0 || out.size() < 4 || static_cast<u8>(out[0]) != 0xFF || static_cast<u8>(out[1]) != 0xD8) {
      why = "no picture from the camera (" + argv[0] + ")";
      return false;
    }
    camera_jpeg = jpeg = out;
    camera_at = mono_ms();
    return true;
  }
  // ---- the AI chat (ai_service.py / ai_client.py: chat completions, the robot offered as tools) ----
  Value ai(const std::string& op, const Value& m) {
    using namespace robotd_system;
    Value r = Value::object();
    r.set("ok", true);
    auto refuse = [&](const std::string& why) { Value e = Value::object(); e.set("ok", false); e.set("error", why); return e; };
    const std::string path = state_dir + "/ai.json";
    Value cfg;
    if (!json::parse(read_text(path), cfg) || !cfg.is_object()) cfg = Value::object();
    if (op == "ai_config") {
      if (m["set"].is_object()) {
        for (const char* k : {"url", "model", "key", "system", "speak"}) if (m["set"].has(k)) cfg.set(k, m["set"][k]);
        mkdirs(state_dir);
        if (!write_file_atomic(path, json::stringify(cfg, 1))) return refuse("cannot write " + path);
        chmod(path.c_str(), 0600);
      }
      Value view = cfg;
      if (view.has("key") && !view["key"].as_string().empty()) view.set("key", "set");
      r.set("config", std::move(view));
      return r;
    }
    const std::string url = cfg["url"].as_string();
    if (url.empty()) return refuse("no AI endpoint yet: set its URL (OpenAI-compatible, e.g. mag)");
    // the request: the conversation, the duck's tools, optionally the camera's picture
    Value req = Value::object();
    req.set("model", cfg["model"].is_string() ? cfg["model"].as_string() : std::string("default"));
    req.set("max_tokens", 512);
    Value msgs = Value::array();
    Value sys = Value::object();
    sys.set("role", "system");
    sys.set("content", cfg["system"].is_string() && !cfg["system"].as_string().empty() ? cfg["system"].as_string() :
                       std::string("You are the Micro Duck, a small walking robot duck. Answer briefly and kindly, in the user's language. You can move with the tools."));
    msgs.push(std::move(sys));
    const Value& in = m["messages"];
    if (!in.is_array() || in.size() == 0 || in.size() > 40) return refuse("messages: 1 to 40");
    for (const Value& x : in.items()) {
      const std::string role = x["role"].as_string();
      if (role != "user" && role != "assistant") return refuse("messages: user or assistant");
      if (!x["content"].is_string() || x["content"].as_string().size() > 4000) return refuse("a message: text up to 4000 characters");
      Value mm = Value::object();
      mm.set("role", role);
      mm.set("content", x["content"]);
      msgs.push(std::move(mm));
    }
    if (m["camera"].truthy()) {
      std::string jpeg, why;
      if (camera_still(jpeg, why)) {
        Value& last = msgs.at(msgs.size() - 1);
        Value parts = Value::array();
        Value t = Value::object(); t.set("type", "text"); t.set("text", last["content"]); parts.push(std::move(t));
        Value im = Value::object(); im.set("type", "image_url");
        Value iu = Value::object();
        unsigned char* b = new unsigned char[jpeg.size() * 4 / 3 + 8];
        const int n = EVP_EncodeBlock(b, reinterpret_cast<const unsigned char*>(jpeg.data()), static_cast<int>(jpeg.size()));
        iu.set("url", "data:image/jpeg;base64," + std::string(reinterpret_cast<char*>(b), static_cast<std::size_t>(n)));
        delete[] b;
        im.set("image_url", std::move(iu)); parts.push(std::move(im));
        last.set("content", std::move(parts));
      }
    }
    req.set("messages", std::move(msgs));
    auto tool = [](const char* name, const char* what, Value params) {
      Value f = Value::object(); f.set("name", name); f.set("description", what); f.set("parameters", std::move(params));
      Value t = Value::object(); t.set("type", "function"); t.set("function", std::move(f));
      return t;
    };
    auto props = [](std::initializer_list<std::pair<const char*, const char*>> ps) {
      Value p = Value::object(); p.set("type", "object");
      Value pr = Value::object();
      for (auto& [k, d] : ps) { Value v = Value::object(); v.set("type", std::string(k) == std::string("name") ? "string" : "number"); v.set("description", d); pr.set(k, std::move(v)); }
      p.set("properties", std::move(pr));
      return p;
    };
    Value tools = Value::array();
    tools.push(tool("walk", "Walk: forward speed m/s (-0.3..0.3), turn rad/s (-1..1), for seconds (0..5).", props({{"forward", "m/s"}, {"turn", "rad/s"}, {"seconds", "s"}})));
    tools.push(tool("look", "Turn the head: yaw and pitch in radians.", props({{"yaw", "rad"}, {"pitch", "rad"}})));
    tools.push(tool("move", "One of the duck's moves: sit, pick, kick_left, kick_right, roulade, jump, or a taught motion.", props({{"name", "the move"}})));
    tools.push(tool("quack", "Quack once.", props({})));
    req.set("tools", std::move(tools));
    std::vector<std::string> argv = {"curl", "-sS", "--max-time", "60", "-X", "POST", "-H", "Content-Type: application/json", "--data-binary", "@-"};
    if (!cfg["key"].as_string().empty()) { argv.push_back("-H"); argv.push_back("Authorization: Bearer " + cfg["key"].as_string()); }
    std::string base = url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    argv.push_back(base.size() >= 17 && base.compare(base.size() - 17, 17, "/chat/completions") == 0 ? base : base + "/chat/completions");
    std::string out;
    if (robotd_system::run(argv, out, 70, json::stringify(req), false) != 0) return refuse("the AI did not answer");
    Value resp;
    if (!json::parse(out, resp)) return refuse("the AI's answer is not JSON: " + out.substr(0, 200));
    const Value& msg = resp["choices"][0]["message"];
    std::string text = msg["content"].is_string() ? msg["content"].as_string() : std::string();
    Value done = Value::array();
    for (const Value& call : msg["tool_calls"].items()) {
      const std::string name = call["function"]["name"].as_string();
      Value args;
      json::parse(call["function"]["arguments"].as_string(), args);
      std::string result = "done";
      if (!brain.on && name != "quack") result = "the duck is not on its controller";
      else if (name == "walk") brain.world->walker_command(brain.duck, static_cast<f32>(clamp(args["forward"].as_number(), -0.3, 0.3)), 0, static_cast<f32>(clamp(args["turn"].as_number(), -1.0, 1.0)), static_cast<f32>(clamp(args["seconds"].as_number(2), 0.0, 5.0)));
      else if (name == "look") brain.world->walker_look(brain.duck, static_cast<f32>(args["yaw"].as_number()), static_cast<f32>(args["pitch"].as_number()), 2.0f);
      else if (name == "move") { const std::string why = brain.world->walker_skill(brain.duck, args["name"].as_string()); if (!why.empty()) result = why; }
      else if (name == "quack") { if (brain.on) brain.world->walker_quack(brain.duck); Value v = Value::object(); v.set("op", "voice"); v.set("tag", "chirp"); handle(v); }
      Value d = Value::object(); d.set("tool", name); d.set("args", args); d.set("result", result);
      done.push(std::move(d));
    }
    r.set("reply", text);
    r.set("tools", std::move(done));
    if (cfg["speak"].truthy() && !text.empty()) { Value v = Value::object(); v.set("op", "speak"); v.set("text", text.substr(0, 600)); handle(v); }
    return r;
  }

  /// The pad paired with the board: its stick and buttons into the controller, as robotd's padd hands them on
  /// (the robot's buttons: A sit/stand, B pick, LB / RB kicks, Y roulade, X beak, back jump; LT chirp, RT wheee).
  void tick_joystick() {
    if (js_device == "none") return;
    if (js_fd < 0) {
      if (mono_ms() < js_retry) return;
      js_retry = mono_ms() + 2000;
      for (int k = 0; k < (js_device.empty() ? 4 : 1) && js_fd < 0; ++k) {
        const std::string dev = js_device.empty() ? "/dev/input/js" + std::to_string(k) : js_device;
        js_fd = ::open(dev.c_str(), O_RDONLY | O_NONBLOCK);
        if (js_fd >= 0) {
          char name[128] = "";
          ioctl(js_fd, JSIOCGNAME(sizeof name), name);
          js_name = name;
          log("pad", "info", "gamepad " + js_name + " on " + dev);
        }
      }
      return;
    }
    js_event e;
    bool any = false;
    for (;;) {
      const ssize_t k = ::read(js_fd, &e, sizeof e);
      if (k != static_cast<ssize_t>(sizeof e)) {
        if (k < 0 && errno != EAGAIN) { ::close(js_fd); js_fd = -1; log("pad", "warn", "gamepad gone"); }
        break;
      }
      any = true;
      const u8 type = e.type & ~JS_EVENT_INIT;
      if (type == JS_EVENT_AXIS && e.number < 8) js_axis[e.number] = e.value / 32767.0f;
      if (type == JS_EVENT_BUTTON && e.number < 32) js_buttons = e.value ? (js_buttons | 1u << e.number) : (js_buttons & ~(1u << e.number));
    }
    if (!brain.on || js_fd < 0) return;
    auto dead = [](f32 v) { return std::fabs(v) < 0.12f ? 0.0f : v; };
    auto b = [&](int i) { return (js_buttons >> i) & 1u; };
    game::PlayInput in;
    in.move_x = dead(js_axis[0]);
    in.move_y = -dead(js_axis[1]);
    // (the Linux joystick numbering of the common pads: A 0, B 1, X 2, Y 3, LB 4, RB 5, back 6, start 7; triggers as axes 2 and 5)
    in.robot = (b(0) ? 1u : 0u) | (b(1) ? 2u : 0u) | (b(4) ? 4u : 0u) | (b(5) ? 8u : 0u) | (b(3) ? 16u : 0u) | (b(2) ? 32u : 0u) |
               (js_axis[2] > 0.5f ? 64u : 0u) | (js_axis[5] > 0.5f ? 128u : 0u) | (b(6) ? 256u : 0u);
    in.gamepad = true;
    in.jump = js_axis[2] > 0.5f;
    if (any || in.move_x != 0 || in.move_y != 0 || in.robot) {
      brain.pad = in;
      brain.pad_until = mono_ms() + 500;
      record("pad");
    }
  }

  /// The board user's keys after this daemon wrote them: the folder and the file are that user's again, for it alone
  /// (ssh reads authorized_keys as the user and refuses keys it cannot read or that others may write).
  bool keys_to_their_user(const std::string& dir, const std::string& file) {
    chmod(dir.c_str(), 0700);
    chmod(file.c_str(), 0600);
    if (geteuid() != 0) return true;   // (not root: what it writes is its own user's - the daemon run by the board's user, a test)
    std::string out;
    return robotd_system::run({"chown", "-R", ssh_user + ":", dir}, out, 5) == 0;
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
    if(interlocked&&(op=="pad"||op=="walk")){
      gate_ctl.neutral();
      const bool twist=op=="walk";
      if(twist&&!m["on"].truthy()){end_brain("Studio stop",true);r.set("walking",false);return r;}
      if(!brain.on||!driver)return refuse("no driver or controller stopped");
      if(gate_ctl.sitting||gate_ctl.fault)return refuse("SIT or telemetry fault latched");
      const auto mode=interlock::read_gate().m;
      if(mode!=interlock::run||!gate_ctl.live(mode))return refuse("RUN absent, expired, SIT or EXIT active");
      double a=0,b=0,c=0;
      if(twist){
        const auto &v=m["twist"];
        if(!v.is_null()){
          if(!v.is_array()||v.size()!=3||!v[0].is_number()||!v[1].is_number()||!v[2].is_number())return refuse("twist expects three axes");
          a=v[0].as_number();b=v[1].as_number();c=v[2].as_number();
        }
      }else{
        if(!m["x"].is_number()||!m["y"].is_number())return refuse("two numeric pad axes required");
        a=m["x"].as_number();b=m["y"].as_number();
      }
      if(!gate_ctl.accept(mode,interlock::now(),twist,a,b,c))return refuse("invalid motion command");
      r.set("walking",true);return r;
    }
    if(interlocked&&op!="hello"&&op!="state"&&op!="telemetry"&&op!="twin"&&op!="estop"&&op!="stop"&&op!="calibration")
      return refuse("interlock active, command prohibited");
    if(interlocked&&op=="stop"){end_brain("Studio stop",true);return r;}
    if (op == "hello") {
      r.set("interlocked",interlocked);
      r.set("virtual", is_virtual);
      r.set("velstand", velstand_from);  // "file": the velstand network in --policies; "builtin": Kern's for this duck's HD-1910 servos
      r.set("alpha_walking", alpha_walking_from);  // "file": one of the Lehrer's in --policies; "builtin": Kern's, for HD-1910 servos
      r.set("alpha_stand", alpha_stand_from);      // "file": one of the Lehrer's in --policies; "builtin": the one built in for the HD-1910
      r.set("gait", gait);
      r.set("pickup", pickup);
      r.set("port", port_name);
      r.set("calibration", cal_note);
      if (!cal_unread.empty()) r.set("calibration_unread", cal_unread);
      r.set("ids", ids_value(std::vector<u8>(std::begin(kJointIds), std::end(kJointIds))));
      Value names = Value::array();
      for (const JointCalibration& j : cal.joints) names.push(j.name);
      r.set("joints", std::move(names));
      Value g = Value::object();
      g.set("kp", static_cast<i32>(ops->gains.kp)); g.set("kd", static_cast<i32>(ops->gains.kd)); g.set("limit", static_cast<i32>(ops->gains.limit));
      r.set("gains", std::move(g));
      r.set("halted", ops->halted);
      Value mount = Value::array();
      for (f64 v : cal.imu_mount_quat) mount.push(v);
      r.set("imu_mount", std::move(mount));
      r.set("imu_mount_verified", cal.imu_mount_verified);
      r.set("motion_enabled", cal.motion_enabled);
      Value backlog = Value::array();
      for (const std::string& l : log_lines) { Value v; if (json::parse(l, v)) backlog.push(std::move(v)); }
      r.set("log", std::move(backlog));
      r.set("motions", brain_motions());
      r.set("build", running_build());
      r.set("site", site);
      r.set("can_update", can_update());
      r.set("updating", updating());
      r.set("guide", guide_state());
      return r;
    }
    if (op == "telemetry" || op == "twin") return r;   // (the connection's flag is set by the caller)
    if (op == "state") return state();
    if (op == "calibration") {
      // (a file that could not be read is shown as it is, with why: here it is repaired - what is saved is read first)
      std::string as_it_is;
      if (!cal_unread.empty() && read_file(cal_path, as_it_is)) r.set("text", as_it_is);
      else r.set("text", format_calibration(cal));
      r.set("source", cal_note);
      if (!cal_unread.empty()) r.set("unread", cal_unread);
      return r;
    }
    if (op == "save_calibration") {
      Calibration c;
      std::string why;
      if (!parse_calibration(m["text"].as_string(), c, &why)) return refuse(why);
      const std::string text = format_calibration(c);
      if (!is_virtual || virtual_file) {
        std::string dir = cal_path.substr(0, cal_path.rfind('/'));
        mkdirs(dir);
        if (!write_file_atomic(cal_path, text)) return refuse("cannot write " + cal_path + ": " + std::strerror(errno));
      }
      cal = c;
      cal_unread.clear();
      imu = ImuDecoder(cal.imu_mount_quat);
      cal_note = is_virtual && !virtual_file ? "virtual (not written)" : cal_path;
      r.set("text", text);
      r.set("source", cal_note);
      return r;
    }
    if (op == "estop") {
      record("estop");
      stop_move();
      idle.on = false;
      log("safety", "warn", "everything released (latched until someone holds again)");
      if (brain.on) end_brain("released", false);
      release_all();
      if (!guard.open.empty()) r.set("open", ids_value(guard.open));   // (who has not confirmed it: the page says so)
      return r;
    }
    if (op == "unlatch") { ops->halted = false; return r; }
    if (op == "weight") {
      // {kg}: the duck as weighed (a Micro Duck is 0.5 to 1.5 kg whatever its servos: anything else is a slip of the key)
      if (m.has("kg")) {
        if (!m["kg"].is_number() || !(m["kg"].as_number() >= 0.5 && m["kg"].as_number() <= 1.5)) return refuse("the duck's weight in kg, between 0.5 and 1.5");
        r.set("weight", weight_view(&m["kg"]));
        log("system", "info", "the duck's weight is noted");
        return r;
      }
      // {toes_kg}: what the scale shows under the front ends of its soles (where its weight sits: toes_level)
      if (m.has("toes_kg")) {
        const Value kg = weight_view()["kg"];
        f64 level = 0;
        if (!m["toes_kg"].is_number()) return refuse("what the scale shows under the front ends of its soles, in kg");
        f64 neck = 0;
        if (const std::string why = toes_level(kg.is_number() ? kg.as_number() : 0, m["toes_kg"].as_number(), level, neck); !why.empty()) return refuse(why);
        const Value taken = std::round(level * 10000) / 10000;
        weighed = Weighed{true, level, neck};
        r.set("weight", weight_view(nullptr, &taken));
        log("system", "info", "where the duck's weight sits is noted");
        return r;
      }
      if (m["head"].as_string() == "out") {
        if (const std::string why = neck_out(); !why.empty()) return refuse(why);
        r.set("weight", weight_view());
        return r;
      }
      // {head_toes_kg}: what the scale shows with the neck leant forward (neck_out): what the head weighs
      if (m.has("head_toes_kg")) {
        if (!weighed.on) return refuse("first what the scale shows under its toes, then the head: both without touching the duck in between");
        if (!m["head_toes_kg"].is_number()) return refuse("what the scale shows under the front ends of its soles, in kg");
        const f64 kg = weight_view()["kg"].as_number();
        f64 level = 0, neck = 0;
        if (const std::string why = toes_level(kg, m["head_toes_kg"].as_number(), level, neck, "neck"); !why.empty()) return refuse(why);
        game::ServoProfile mine = game::hd1910_profile();
        mine.robot_mass = static_cast<f32>(kg);
        mine.robot_head = game::duck_head_mass(static_cast<f32>(kg), static_cast<f32>(weighed.toes), static_cast<f32>(weighed.neck), static_cast<f32>(level), static_cast<f32>(neck));
        std::string why;
        if (!game::duck_head_fits(mine, &why)) return refuse(why + " (" + std::to_string(std::lround(mine.robot_head * 1000)) + " g)");
        const Value taken = std::round(static_cast<f64>(mine.robot_head) * 1000) / 1000;
        r.set("weight", weight_view(nullptr, nullptr, &taken));
        log("system", "info", "the head weighs " + std::to_string(std::lround(mine.robot_head * 1000)) + " g, neck and beak included");
        return r;
      }
      r.set("weight", weight_view());
      return r;
    }
    if (op == "walk") {
      // on: the controller takes the duck (rising first); twist [forward m/s, strafe m/s, turn rad/s] while it walks
      if (m["on"].truthy()) {
        if (!brain.on) {
          const std::string why = start_brain();
          if (!why.empty()) return refuse(why);
        }
        const Value& t = m["twist"];
        auto at = [&](std::size_t i) { return t.is_array() && i < t.size() ? static_cast<f32>(t[i].as_number()) : 0.0f; };
        drive(at(0), at(1), at(2));
        r.set("twist_ms", kTwistMs);   // (so long it goes on without being told again)
      } else if (brain.on) {
        end_brain("stopped", false);   // it keeps standing where the last goals put it
      }
      r.set("walking", brain.on);
      return r;
    }
    if (op == "look" || op == "skill" || op == "mouth" || op == "pad" || op == "autonomous" || op == "quack") {
      if (op == "autonomous") {
        if (m["on"].truthy()) return refuse("it does not walk about on its own: its controller has no distance sensor of the real room");
        return r;
      }
      if (!brain.on) { return refuse("the duck is not on its controller: walk first"); }
      game::GameWorld& w = *brain.world;
      if (op == "look") w.walker_look(brain.duck, static_cast<f32>(m["yaw"].as_number()), static_cast<f32>(m["pitch"].as_number()), static_cast<f32>(m["hold"].as_number(-1)), static_cast<f32>(m["neck"].as_number()));
      if (op == "mouth") w.walker_mouth(brain.duck, static_cast<f32>(m["open"].as_number()));
      if (op == "quack") w.walker_quack(brain.duck);
      if (op == "skill") {
        const std::string why = w.walker_skill(brain.duck, m["name"].as_string());
        if (!why.empty()) return refuse(why);
      }
      if (op == "pad") {
        if (!m["buttons"].is_null()) record("pad");
        // a gamepad on the page (the Gamepad API), as the robot's pad drives it: stick, buttons (PlayInput::robot)
        game::PlayInput in;
        in.move_x = static_cast<f32>(clamp(m["x"].as_number(), -1.0, 1.0));
        in.move_y = static_cast<f32>(clamp(m["y"].as_number(), -1.0, 1.0));
        in.robot = static_cast<u32>(m["buttons"].as_number());
        in.gamepad = true;
        in.jump = m["chirp"].truthy();
        brain.pad = in;
        brain.pad_until = mono_ms() + 500;   // a page that stops sending lets go
      }
      return r;
    }
    if (op == "motions") { r.set("motions", brain_motions()); return r; }
    if (op == "motion") {
      // a network the Lehrer taught (Level::motions): its name, length and ONNX bytes (base64)
      const std::string name = m["name"].as_string();
      if (!game::motion_name_ok(name)) return refuse("a motion's name: a-z, 0-9, _ and -, 1 to 38 characters");
      std::string bytes;
      if (!base64_decode(m["onnx"].as_string(), bytes) || bytes.empty()) return refuse("onnx: the network's bytes, base64");
      game::WalkerPolicy check;
      std::string why;
      if (!game::parse_onnx_policy(Span<const u8>(reinterpret_cast<const u8*>(bytes.data()), bytes.size()), check, &why)) return refuse("not a network the duck runs: " + why);
      game::MotionAsset mo;
      mo.name = name;
      mo.duration = static_cast<f32>(clamp(m["duration"].as_number(1.2), static_cast<f64>(game::kMotionMinSeconds), static_cast<f64>(game::kMotionMaxSeconds)));
      mo.onnx = std::make_shared<const std::string>(std::move(bytes));
      for (auto it = brain.motions.begin(); it != brain.motions.end();) it = it->name == name ? brain.motions.erase(it) : it + 1;
      brain.motions.push_back(mo);
      mkdirs(state_dir + "/motions");
      write_file_atomic(state_dir + "/motions/" + name + ".onnx", *mo.onnx);
      write_file_atomic(state_dir + "/motions/" + name + ".json", "{\"duration\":" + json::stringify(Value(static_cast<f64>(mo.duration))) + "}");
      if (brain.on) { end_brain("restarting with the new motion", false); const std::string w2 = start_brain(); if (!w2.empty()) return refuse(w2); }
      r.set("motions", brain_motions());
      return r;
    }
    if (op == "log") {
      // the robot log for the digital twin (kern_lehrer --abgleich, docs/kalibrierung.md)
      if (m["clear"].truthy()) { brain.log.clear(); brain.log_dropped = 0; }
      if (m.has("on")) brain.logging = m["on"].truthy();
      if (m["csv"].truthy()) {
        lehrer::RobotLog lg;
        for (const Brain::Row& row : brain.log) {
          lg.observation.emplace_back(std::begin(row.obs), std::end(row.obs));
          lg.action.emplace_back(std::begin(row.act), std::end(row.act));
        }
        r.set("csv", lehrer::robot_log_csv(lg));
      }
      r.set("ticks", static_cast<f64>(brain.log.size()));
      if (brain.log_dropped) r.set("dropped", static_cast<f64>(brain.log_dropped));   // (older than the ten minutes kept)
      r.set("logging", brain.logging);
      return r;
    }
    if (op == "torque") {
      // (guided, one joint is free and in a person's hand: only the guide switches servos then - or the release of all)
      if (guide.active()) return refuse("the duck is being calibrated: finish it, or stop it");
      if (brain.on) end_brain(m["on"].truthy() ? "held by hand" : "released", false);
      std::vector<u8> ids = ids_of(m["ids"], present);
      if (m["on"].truthy()) {
        ops->halted = false;   // a person holding by hand ends the latch (the Studio's rule)
        TorqueResult t = ops->hold(Span<const u8>(ids));
        r.set("on", ids_value(t.on));
        r.set("bad", why_value(t.bad));
        r.set("differ", why_value(t.differ));
        log("move", t.bad.empty() ? "info" : "warn", "torque on: " + std::to_string(t.on.size()) + " servos" + (t.bad.empty() ? "" : ", " + std::to_string(t.bad.size()) + " refused"));
      } else {
        stop_move();
        idle.on = false;
        const std::vector<u8> open = ops->free(Span<const u8>(ids));
        std::vector<u8> off;
        for (u8 id : ids) if (std::find(open.begin(), open.end(), id) == open.end()) off.push_back(id);
        log("move", open.empty() ? "info" : "warn", "torque off: " + std::to_string(off.size()) + " servos" + (open.empty() ? "" : ", " + std::to_string(open.size()) + " do not confirm it"));
        r.set("off", ids_value(off));
        if (!open.empty()) return refuse("servo " + std::to_string(open.front()) + " does not confirm that it let go: press Release all");
      }
      return r;
    }
    if (op == "guide") {
      // {do: "start" | "fix" | "ok" | "again" | "nudge" (by) | "joint" (id) | "stop" | "undo" | nothing: how it stands}
      if (m["do"].is_string()) {
        const std::string why = guide_do(m);
        if (!why.empty()) return refuse(why);
      }
      r.set("guide", guide_state());
      return r;
    }
    if (guide.active() && (op != "state" && op != "calibration" && op != "virtual_tilt" && op != "virtual_hand" && op != "virtual_silent" && op != "virtual_stuck" && op != "virtual_runs" && op != "virtual_fault" && op != "virtual_stall" && op != "virtual_volts" && op != "virtual_imu" && op != "poses" && op != "info" && op != "motions" &&
        op != "system" && op != "wifi_status" && op != "wifi_scan" && op != "ssh_keys" && op != "update_check" && op != "voice" && op != "speak" &&
        op != "audio" && op != "mic_level" && op != "ai_config" && op != "ai_chat" && op != "power" && op != "estop" &&
        op != "pad_state" && op != "policy" && op != "gait" && op != "pickup")) return refuse("the duck is being calibrated: finish it, or stop it");
    if (brain.on && op != "state" && op != "calibration" && op != "virtual_tilt" && op != "virtual_hand" && op != "virtual_silent" && op != "virtual_stuck" && op != "virtual_runs" && op != "virtual_fault" && op != "virtual_stall" && op != "virtual_volts" && op != "virtual_imu" && op != "poses" && op != "info" && op != "motions" &&
        op != "system" && op != "wifi_status" && op != "wifi_scan" && op != "ssh_keys" && op != "update_check" && op != "voice" && op != "speak" &&
        op != "audio" && op != "mic_level" && op != "ai_config" && op != "ai_chat" && op != "power" && op != "estop" &&
        op != "pad_state" && op != "policy" && op != "gait" && op != "pickup") return refuse("the duck is on its controller: stop it first (walk off, or release all)");
    // (angles of the model go through the calibration, and these write it: not with a file that could not be read)
    if (!cal_unread.empty() && (op == "official" || op == "joints" || op == "calibrate" || op == "undo" || op == "set_dir" || op == "imu_apply")) return refuse(unread());
    if (ops->halted && (op == "goal" || op == "move" || op == "official" || op == "joints" || op == "calibrate" || op == "undo"))
      return refuse("everything was released: hold again (torque on) first");
    if (op == "goal") {
      // One servo by its own steps - the servo table, to see which way a joint turns before anything is calibrated: up to
      // five degrees from where it stands without the calibration's leave, further only with it.
      const u8 id = static_cast<u8>(m["id"].as_number());
      std::vector<ServoState> st;
      if (!bus->states(Span<const u8>(&id, 1), st)[0].second) return refuse("nothing moves, not every servo answers: " + std::to_string(id));
      if (std::abs(st[0].pos - static_cast<i32>(m["pos"].as_number())) > 57)
        if (const std::string why = motion_open(); !why.empty()) return refuse(why);
      stop_move();
      ops->goal(static_cast<u8>(m["id"].as_number()), static_cast<i32>(m["pos"].as_number()));
      return r;
    }
    if (op == "move" || op == "official" || op == "joints") {
      if (const std::string why = motion_open(); !why.empty()) return refuse(why);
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
          const Calibration ranges = with_ranges();
          const JointCalibration* j = ranges.joint(kJointIds[i]);
          f64 a = rad[i].as_number();
          if (j->has_limits) a = clamp(a, j->min_rad, j->max_rad);
          g.push_back({kJointIds[i], static_cast<i32>(std::nearbyint(rad_to_raw(*j, a)))});
        }
      } else {
        for (const auto& [k, v] : m["goals"].members()) g.push_back({static_cast<u8>(std::atoi(k.c_str())), static_cast<i32>(v.as_number())});
      }
      if (g.empty()) return refuse("no servo to move");
      stop_move();
      if (const std::string why = start_move(g, seconds, stream, acc); !why.empty()) return refuse(why);
      Value goals = Value::object();
      for (auto& [id, p] : g) goals.set(std::to_string(id), p);
      r.set("goals", std::move(goals));
      return r;
    }
    if (op == "stop") {
      if (guide.active()) { guide_end("stopped"); return r; }
      stop_move();
      ops->stop(Span<const u8>(present));
      return r;
    }
    if (op == "hold_pose") {
      // {key: "zero" | "stand"}: slowly there and stiff, nothing walks ("stop" holds it where it is)
      const std::string why = hold_pose(m["key"].as_string());
      if (!why.empty()) return refuse(why);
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
      Value rec_deltas = Value::object();
      for (u8 id : c.ok) if (c.backups[id].ok) rec_deltas.set(std::to_string(id), 2048 - c.backups[id].pos);
      rec.set("deltas", rec_deltas);
      rec.set("virtual", is_virtual);
      mkdirs(backup_dir());
      char name[64];
      std::snprintf(name, sizeof name, "eeprom-%013.0f.json", std::floor(mono_ms() + 1e12));
      const bool kept = write_file_atomic(backup_dir() + "/" + name, json::stringify(rec, 1));
      r.set("calibrated", ids_value(c.ok));
      // the joints calibrated at 2048: the calibration file says so (commit.py: zero_raw 2048, calibrated true);
      // the saved poses move along with the new zero (shift_saved_poses)
      std::map<u8, i32> deltas;
      for (u8 id : c.ok) {
        for (JointCalibration& j : cal.joints) if (j.id == id) { j.zero_raw = 2048; j.calibrated = true; }
        const ServoBackup& b = c.backups[id];
        if (b.ok) deltas[id] = 2048 - b.pos;
      }
      std::string why;
      if (!c.ok.empty() && !save_calibration_file(&why)) log("calibration", "warn", why);
      const std::vector<std::string> moved = shift_saved_poses(deltas, 1);
      for (u8 id : c.ok) log("calibration", "info", "#" + std::to_string(id) + " zero at 2048");
      for (auto& [id, w] : c.bad) log("calibration", "warn", "#" + std::to_string(id) + ": " + w);
      if (!moved.empty()) log("pose", "info", std::to_string(moved.size()) + " saved poses moved to the new zeros");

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
      // the saved poses back to the old zeros; the undone joints no longer calibrated (forget_centered)
      std::map<u8, i32> deltas;
      for (const auto& [k, v] : rec["deltas"].members()) deltas[static_cast<u8>(std::atoi(k.c_str()))] = static_cast<i32>(v.as_number());
      shift_saved_poses(deltas, -1);
      for (u8 id : ok) for (JointCalibration& j : cal.joints) if (j.id == id) j.calibrated = false;
      std::string why2;
      if (!ok.empty() && !save_calibration_file(&why2)) log("calibration", "warn", why2);
      log("calibration", bad.empty() ? "info" : "warn", "undone: " + std::to_string(ok.size()) + " offsets written back");
      r.set("undone", ids_value(ok));
      r.set("bad", why_value(bad));
      r.set("backup", files.back());
      return r;
    }
    if (op == "system") {
      // the overview (onboard.py): the board, the network, the build, the battery, the start-up checklist
      using namespace robotd_system;
      char host[256] = "";
      gethostname(host, sizeof host - 1);
      r.set("hostname", std::string(host));
      Value addrs = Value::array();
      for (const std::string& a : local_addresses()) if (a != "127.0.0.1") addrs.push(a);
      r.set("addresses", std::move(addrs));
      struct sysinfo si{};
      if (sysinfo(&si) == 0) {
        r.set("uptime_s", static_cast<f64>(si.uptime));
        r.set("load", std::round(si.loads[0] / 65536.0 * 100) / 100);
        r.set("mem_free_mb", std::round(static_cast<f64>(si.freeram) * si.mem_unit / 1048576));
        r.set("mem_total_mb", std::round(static_cast<f64>(si.totalram) * si.mem_unit / 1048576));
      }
      struct statvfs fs{};
      if (statvfs(state_dir.c_str(), &fs) == 0 || statvfs("/", &fs) == 0) r.set("disk_free_mb", std::round(static_cast<f64>(fs.f_bavail) * fs.f_frsize / 1048576));
      f64 temp = -1;
      for (i32 z = 0; z < 8; ++z) {
        const std::string t = trim(slurp("/sys/class/thermal/thermal_zone" + std::to_string(z) + "/temp"));
        if (!t.empty()) temp = std::max(temp, std::atof(t.c_str()) / 1000);
      }
      if (temp >= 0) r.set("cpu_temp_c", std::round(temp * 10) / 10);
      const std::string mhz = trim(slurp("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"));
      if (!mhz.empty()) r.set("cpu_mhz", std::round(std::atof(mhz.c_str()) / 1000));
      r.set("build", running_build());   // (the program's own, not the files' beside it: an update brings those first)
      r.set("battery", battery.view(mono_ms() / 1000));
      r.set("checklist", checklist());
      r.set("weight", weight_view());
      r.set("virtual", is_virtual);
      return r;
    }
    if (op == "wifi_status" || op == "wifi_scan" || op == "wifi_connect" || op == "wifi_forget" || op == "hotspot") {
      // Wi-Fi through NetworkManager (net.py: configd's net.status / scan / connect / forget, the hotspot)
      using namespace robotd_system;
      std::string out;
      if (!have("nmcli")) return refuse("NetworkManager (nmcli) is not on this board");
      if (op == "wifi_status") {
        robotd_system::run({"nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device"}, out, 8);
        Value devs = Value::array();
        std::string mode = "none";
        for (const std::string& line : split(trim(out), '\n')) {
          std::vector<std::string> f = nm_fields(line);
          if (f.size() < 4) continue;
          Value d = Value::object();
          d.set("device", f[0]); d.set("type", f[1]); d.set("state", f[2]); d.set("connection", f[3]);
          if (f[1] == "wifi" && f[2] == "connected") mode = f[3] == "Kern-Hotspot" || f[3] == "Microduck-Hotspot" ? "hotspot" : "wifi";
          devs.push(std::move(d));
        }
        r.set("devices", std::move(devs));
        r.set("mode", mode);
        return r;
      }
      if (op == "wifi_scan") {
        robotd_system::run({"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list", "--rescan", "yes"}, out, 20);
        Value nets = Value::array();
        for (const std::string& line : split(trim(out), '\n')) {
          std::vector<std::string> f = nm_fields(line);
          if (f.size() < 4 || f[1].empty()) continue;
          Value n = Value::object();
          n.set("in_use", f[0] == "*"); n.set("ssid", f[1]); n.set("signal", std::atoi(f[2].c_str())); n.set("security", f[3]);
          nets.push(std::move(n));
        }
        r.set("networks", std::move(nets));
        return r;
      }
      if (op == "wifi_connect") {
        const std::string ssid = m["ssid"].as_string(), psk = m["psk"].as_string();
        // net.py validate_ssid / validate_psk: 1-32 bytes; WPA: 8-63 characters or 64 hex digits (or none)
        if (ssid.empty() || ssid.size() > 32) return refuse("the network's name: 1 to 32 bytes");
        bool hex = psk.size() == 64 && std::all_of(psk.begin(), psk.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); });
        if (!psk.empty() && !hex && (psk.size() < 8 || psk.size() > 63)) return refuse("the password: 8 to 63 characters (or 64 hex digits)");
        std::vector<std::string> argv = {"nmcli", "device", "wifi", "connect", ssid};
        if (!psk.empty()) { argv.push_back("password"); argv.push_back(psk); }
        const i32 rc = robotd_system::run(argv, out, 45);
        std::string said = trim(out);
        if (!psk.empty()) for (std::size_t at; (at = said.find(psk)) != std::string::npos;) said.replace(at, psk.size(), "***");
        log("wifi", rc == 0 ? "info" : "warn", "connect " + ssid + ": " + said);
        if (rc != 0) return refuse("not connected: " + said);
        r.set("said", said);
        return r;
      }
      if (op == "wifi_forget") {
        const i32 rc = robotd_system::run({"nmcli", "connection", "delete", "id", m["ssid"].as_string()}, out, 15);
        if (rc != 0) return refuse(trim(out));
        return r;
      }
      // the hotspot: the duck's own network when no Wi-Fi is around (net.py: the image's netcheck does it at boot)
      if (m["on"].truthy()) {
        char host[256] = "duck";
        gethostname(host, sizeof host - 1);
        const std::string psk = m["psk"].is_string() && m["psk"].as_string().size() >= 8 ? m["psk"].as_string() : std::string("microduck");
        const i32 rc = robotd_system::run({"nmcli", "device", "wifi", "hotspot", "con-name", "Kern-Hotspot", "ssid", std::string(host), "password", psk}, out, 30);
        if (rc != 0) return refuse(trim(out));
        r.set("ssid", std::string(host)); r.set("psk", psk); r.set("address", "10.42.0.1");
      } else {
        robotd_system::run({"nmcli", "connection", "down", "Kern-Hotspot"}, out, 15);
      }
      log("wifi", "info", m["on"].truthy() ? "hotspot on" : "hotspot off");
      return r;
    }
    if (op == "ssh_keys" || op == "ssh_add" || op == "ssh_remove") {
      // sshkeys.py: the board user's authorized_keys, one plain key per line, fingerprints as ssh-keygen -l
      using namespace robotd_system;
      const std::string dir = (ssh_home.empty() ? "/home/" + ssh_user : ssh_home) + "/.ssh", file = dir + "/authorized_keys";
      std::vector<std::string> lines = split(slurp(file), '\n');
      if (op == "ssh_add") {
        std::string type, blob, comment, why;
        if (!parse_key(m["key"].as_string(), type, blob, comment, why)) return refuse(why);
        std::string raw;
        b64decode(blob, raw);
        const std::string fp = fingerprint(raw);
        for (const std::string& l : lines) {
          std::string t2, b2, c2, w2, raw2;
          if (parse_key(l, t2, b2, c2, w2) && b64decode(b2, raw2) && fingerprint(raw2) == fp) return refuse("this key is there already");
        }
        mkdirs(dir);
        chmod(dir.c_str(), 0700);
        std::string text = trim(slurp(file));
        text += (text.empty() ? "" : "\n") + type + " " + blob + (comment.empty() ? "" : " " + comment) + "\n";
        if (!write_file_atomic(file, text)) return refuse("cannot write " + file);
        if (!keys_to_their_user(dir, file)) return refuse("the keys are written, but they could not be given to " + ssh_user + ": ssh will refuse them");
        log("ssh", "info", "key added " + fp);
        lines = split(slurp(file), '\n');
      }
      if (op == "ssh_remove") {
        const std::string fp = m["fingerprint"].as_string();
        std::string text;
        bool gone = false;
        for (const std::string& l : lines) {
          std::string t2, b2, c2, w2, raw2;
          if (parse_key(l, t2, b2, c2, w2) && b64decode(b2, raw2) && fingerprint(raw2) == fp) { gone = true; continue; }
          if (!trim(l).empty()) text += l + "\n";
        }
        if (!gone) return refuse("no such key");
        if (!write_file_atomic(file, text)) return refuse("cannot write " + file);
        // (the file is a new one, written by this daemon - root on the duck: left as root's, for root only, the
        // board's user could not read its own keys, and ssh refused every one of them, also those that stayed)
        if (!keys_to_their_user(dir, file)) return refuse("the key is removed, but the keys could not be given to " + ssh_user + ": ssh will refuse them");
        log("ssh", "info", "key removed " + fp);
        lines = split(text, '\n');
      }
      Value keys = Value::array();
      for (const std::string& l : lines) {
        std::string type, blob, comment, why, raw;
        if (!parse_key(l, type, blob, comment, why) || !b64decode(blob, raw)) continue;
        Value k = Value::object();
        k.set("type", type); k.set("comment", comment); k.set("fingerprint", fingerprint(raw));
        keys.push(std::move(k));
      }
      r.set("keys", std::move(keys));
      r.set("user", ssh_user);
      return r;
    }
    if (op == "update_state") {
      // how an update stands: it runs, or it is over - and this is still the daemon from before: its last words
      using namespace robotd_system;
      r.set("running", updating());
      r.set("brought", brought_by_update);
      r.set("build", running_build());
      std::string out;
      if (!r["running"].truthy() && robotd_system::run({"journalctl", "-u", "kern-robot-update", "--no-pager", "-o", "cat", "-n", "4"}, out, 5) == 0) r.set("said", trim(out));
      return r;
    }
    if (op == "update_check" || op == "update_apply") {
      // Kern's updates: the CI's build on kernengine.de (build.json's commit) against the one that runs here
      using namespace robotd_system;
      std::string out;
      if (op == "update_apply") {
        // (the installer ends this daemon and starts the new one: never under a duck that stands or moves on it)
        if (!can_update()) return refuse("the virtual duck is not updated");
        if (brain.on) return refuse("the duck is on its controller: stop it first");
        if (guide.active()) return refuse("the calibration is running");
        if (updating()) return refuse("an update is being installed");
        if (const std::string why = still_holds(); !why.empty()) return refuse(why);
      }
      const Value here = running_build();
      Value there;
      if (robotd_system::run({"curl", "-fsSL", "--max-time", "15", site + "/editor/build.json"}, out, 20) != 0 || !json::parse(out, there)) return refuse("kernengine.de is not reachable from the duck");
      r.set("installed", here.is_object() ? here["sha"] : Value());
      r.set("available", there["sha"]);
      r.set("newer", !here.is_object() || here["sha"].as_string() != there["sha"].as_string());
      if (op == "update_apply") {
        // (asked again: while kernengine.de answered the duck may have been started)
        if (brain.on) return refuse("the duck is on its controller: stop it first");
        if (guide.active()) return refuse("the calibration is running");
        if (updating()) return refuse("an update is being installed");
        if (const std::string why = still_holds(); !why.empty()) return refuse(why);
        update_started = true;
        // the installer as its own systemd unit: it replaces this daemon and starts it again
        const i32 rc = robotd_system::run({"systemd-run", "--unit", "kern-robot-update", "--collect", "sh", "-c", "curl -fsSL " + site + "/robot/install.sh | bash"}, out, 15);
        if (rc != 0) { update_started = false; return refuse("the update did not start: " + trim(out)); }
        update_started = true;
        brought_by_update = false;   // (this one is the daemon from before now)
        log("update", "info", "update to " + there["sha"].as_string() + " started");
      }
      return r;
    }
    if (op == "voice" || op == "speak" || op == "audio" || op == "mic_level") {
      using namespace robotd_system;
      std::string out;
      if (op == "audio") {
        robotd_system::run({"aplay", "-l"}, out, 5);
        r.set("speakers", trim(out));
        robotd_system::run({"arecord", "-l"}, out, 5);
        r.set("microphones", trim(out));
        r.set("device", audio_device);
        if (m["device"].is_string()) { audio_device = m["device"].as_string(); r.set("device", audio_device); }
        return r;
      }
      if (op == "mic_level") {
        // one second from the microphone: its level in dBFS
        if (robotd_system::run({"arecord", "-q", "-D", audio_device, "-d", "1", "-f", "S16_LE", "-r", "16000", "-c", "1", "-t", "raw"}, out, 5, "", false) != 0 || out.size() < 2) return refuse("no microphone answered");
        f64 sum = 0;
        const std::size_t n = out.size() / 2;
        for (std::size_t i = 0; i < n; ++i) { const f64 v = static_cast<int16_t>(static_cast<u8>(out[2 * i]) | static_cast<u8>(out[2 * i + 1]) << 8) / 32768.0; sum += v * v; }
        r.set("dbfs", std::round(10 * std::log10(std::max(1e-10, sum / static_cast<f64>(n))) * 10) / 10);
        return r;
      }
      std::string wav;
      if (op == "voice") {
        // the duck's own voice (kern/audio/duck_voice: Pollen's synthesiser), as robotd plays it
        const std::string tag = m["tag"].is_string() ? m["tag"].as_string() : std::string("greet");
        const u32 variants = kern::audio::duck_variant_count(tag);
        if (!variants) return refuse("no such sound: " + tag);
        std::vector<f32> pcm;
        const u32 seed = kern::audio::duck_seed_from_id(ssh_user);
        if (!kern::audio::render_duck_voice(tag, seed, static_cast<u32>(mono_ms()) % variants, 22050, pcm)) return refuse("the voice did not render");
        wav = wav_bytes(pcm, 22050);
      } else {
        const std::string text = m["text"].as_string();
        if (text.empty() || text.size() > 600) return refuse("a text to say: 1 to 600 characters");
        if (robotd_system::run({"espeak-ng", "-v", m["lang"].is_string() ? m["lang"].as_string() : std::string("de"), "--stdout", text}, wav, 20, "", false) != 0) return refuse("no speech (espeak-ng) on the duck");
      }
      if (robotd_system::run({"aplay", "-q", "-D", audio_device, "-"}, out, 30, wav) != 0) return refuse("the speaker did not play: " + trim(out));
      return r;
    }
    if (op == "ai_config" || op == "ai_chat") return ai(op, m);
    if (op == "power") {
      // shutdown / reboot of the board: the duck sits down first when it is on its controller, then lets go
      const std::string a = m["action"].as_string();
      if (a != "shutdown" && a != "reboot") return refuse("action: shutdown or reboot");
      if (is_virtual) return refuse("the virtual duck is not shut down");
      power_action = a;
      if (brain.on) { brain.world->walker_skill(brain.duck, "sit"); power_at = mono_ms() + 3000; }
      else power_at = mono_ms();
      log("power", "warn", a + ": the servos let go, then the board " + (a == "shutdown" ? "shuts down" : "reboots"));
      return r;
    }
    if (op == "bt_scan" || op == "bt_pair" || op == "bt_forget" || op == "pad_state") {
      // the pad on the duck: Bluetooth through BlueZ (bluetoothctl), then read as a joystick (padd / btd)
      using namespace robotd_system;
      std::string out;
      if (op == "pad_state") {
        r.set("connected", js_fd >= 0);
        r.set("name", js_name);
        Value ax = Value::array();
        for (f32 a : js_axis) ax.push(std::round(a * 100) / 100);
        r.set("axes", std::move(ax));
        r.set("buttons", static_cast<f64>(js_buttons));
        return r;
      }
      if (!have("bluetoothctl")) return refuse("BlueZ (bluetoothctl) is not on this board");
      if (op == "bt_scan") {
        robotd_system::run({"bluetoothctl", "--timeout", "8", "scan", "on"}, out, 12);
        robotd_system::run({"bluetoothctl", "devices"}, out, 5);
        Value devs = Value::array();
        for (const std::string& line : split(trim(out), '\n')) {
          // "Device AA:BB:CC:DD:EE:FF Name"
          if (line.rfind("Device ", 0) != 0 || line.size() < 24) continue;
          Value d = Value::object();
          d.set("mac", line.substr(7, 17));
          d.set("name", trim(line.substr(24)));
          devs.push(std::move(d));
        }
        r.set("devices", std::move(devs));
        return r;
      }
      const std::string mac = m["mac"].as_string();
      bool ok_mac = mac.size() == 17;
      for (std::size_t i = 0; i < mac.size() && ok_mac; ++i) ok_mac = (i % 3 == 2) ? mac[i] == ':' : std::isxdigit(static_cast<unsigned char>(mac[i])) != 0;
      if (!ok_mac) return refuse("a Bluetooth address: AA:BB:CC:DD:EE:FF");
      if (op == "bt_forget") { robotd_system::run({"bluetoothctl", "remove", mac}, out, 10); return r; }
      for (const char* step : {"pair", "trust", "connect"}) {
        if (robotd_system::run({"bluetoothctl", "--timeout", "15", step, mac}, out, 20) != 0 && std::string(step) != "pair") return refuse(std::string(step) + ": " + trim(out));
      }
      log("pad", "info", "paired " + mac);
      js_retry = 0;
      return r;
    }
    if (op == "policy") {
      // a network of the policy set replaced (a walking network the Lehrer trained: velstand.onnx, alpha_walking.onnx ...)
      Value man;
      json::parse(game::micro_duck_manifest(), man);
      const std::string file = m["file"].as_string();
      bool known = false;
      for (const Value& p : man["policies"].items()) known = known || p["file"].as_string() == file;
      if (!known) return refuse("not a file of the policy set: " + file);
      std::string bytes, why;
      if (!base64_decode(m["onnx"].as_string(), bytes) || bytes.empty()) return refuse("onnx: the network's bytes, base64");
      auto pol = std::make_shared<game::WalkerPolicy>();
      if (!game::parse_onnx_policy(Span<const u8>(reinterpret_cast<const u8*>(bytes.data()), bytes.size()), *pol, &why)) return refuse("not a network the duck runs: " + why);
      // (what a start would not take from --policies is not put there: load_policies)
      if (const std::string wrong = network_wrong(file, *pol); !wrong.empty() && lehrers(*pol)) return refuse(wrong);
      if ((file == "alpha_walking.onnx" || file == "alpha_stand.onnx" || file == "velstand.onnx") && !lehrers(*pol)) return refuse(file + ": not a network Kern's Lehrer trained (Pollen's is for XL330 servos; this duck has HD-1910)");
      pol->file = file;
      mkdirs(policies_dir);
      if (!write_file_atomic(policies_dir + "/" + file, bytes)) return refuse("cannot write " + policies_dir);
      game::register_walker_policy(pol);
      if (file == "velstand.onnx") velstand_from = "file";
      if (file == "alpha_walking.onnx") alpha_walking_from = "file";
      if (file == "alpha_stand.onnx") alpha_stand_from = "file";
      log("policy", "info", file + " replaced (" + std::to_string(bytes.size()) + " bytes)");
      if (brain.on) { end_brain("restarting with the new network", false); const std::string w2 = start_brain(); if (!w2.empty()) return refuse(w2); }
      return r;
    }
    if (op == "gait") {
      const std::string g = m["gait"].as_string();
      if (g != "velstand" && g != "alpha") return refuse("gait: velstand or alpha");
      gait = g;
      if (brain.on) { end_brain("restarting with the other gait", false); const std::string w2 = start_brain(); if (!w2.empty()) return refuse(w2); }
      r.set("gait", gait);
      return r;
    }
    if (op == "pickup") {
      const std::string p = m["pickup"].as_string();
      if (p != "auto" && p != "on" && p != "off") return refuse("pickup: auto, on or off");
      pickup = p;
      if (brain.on) { end_brain("restarting with the other pick-up setting", false); const std::string w2 = start_brain(); if (!w2.empty()) return refuse(w2); }
      r.set("pickup", pickup);
      return r;
    }
    if (op == "poses") { r.set("poses", list_poses()); return r; }
    if (op == "save_pose") {
      std::vector<ServoState> st;
      std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(present), st);
      Value rows = Value::array();
      std::vector<u8> missing;
      for (std::size_t k = 0; k < got.size(); ++k) {
        if (!got[k].second) { missing.push_back(got[k].first); continue; }
        Value row = Value::object();
        row.set("id", static_cast<i32>(got[k].first));
        if (const JointCalibration* j = cal.joint(got[k].first)) row.set("joint", j->name);
        row.set("pos", st[k].pos);
        row.set("deg", std::round((st[k].pos - 2048) * 3600.0 / 4096) / 10);
        rows.push(std::move(row));
      }
      std::string safe;
      for (char ch : m["name"].as_string()) if (!std::strchr("\\/:*?\"<>|", ch)) safe += ch;
      while (!safe.empty() && safe.back() == ' ') safe.pop_back();
      while (!safe.empty() && safe.front() == ' ') safe.erase(0, 1);
      if (safe.size() > 40) safe.resize(40);
      if (safe.empty()) safe = "pose";
      time_t now = time(nullptr);
      char day[16], stamp[24];
      std::strftime(day, sizeof day, "%Y-%m-%d", localtime(&now));
      std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M", localtime(&now));
      Value pose = Value::object();
      pose.set("name", safe); pose.set("time", std::string(stamp)); pose.set("rows", std::move(rows));
      mkdirs(poses_dir());
      const std::string fn = safe + "-" + day + ".json";
      if (!write_file_atomic(poses_dir() + "/" + fn, json::stringify(pose, 1))) return refuse("cannot write " + poses_dir());
      log("pose", missing.empty() ? "info" : "warn", "pose saved " + fn + (missing.empty() ? "" : " (some servos did not answer)"));
      r.set("file", fn);
      r.set("poses", list_poses());
      return r;
    }
    if (op == "delete_pose") {
      const std::string fn = m["file"].as_string();
      if (fn.empty() || fn.find('/') != std::string::npos || fn.size() < 6 || fn.compare(fn.size() - 5, 5, ".json") != 0) return refuse("no such pose file");
      mkdirs(poses_dir() + "/.trash");
      time_t now = time(nullptr);
      char stamp[24];
      std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&now));
      // not deleted: into the bin, a wrong one can be taken back
      if (std::rename((poses_dir() + "/" + fn).c_str(), (poses_dir() + "/.trash/" + stamp + "-" + fn).c_str()) != 0) return refuse("no such pose: " + fn);
      log("pose", "info", "pose deleted: " + fn + " (moved to the bin)");
      r.set("poses", list_poses());
      return r;
    }
    if (op == "go_pose") {
      if (const std::string why = motion_open(); !why.empty()) return refuse(why);
      if (ops->halted) return refuse("everything was released: hold again (torque on) first");
      const Value poses = list_poses();
      for (const Value& p : poses.items()) {
        if (p["file"].as_string() != m["file"].as_string()) continue;
        Goals g;
        for (const auto& [k, v] : p["goals"].members()) g.push_back({static_cast<u8>(std::atoi(k.c_str())), static_cast<i32>(v.as_number())});
        stop_move();
        if (const std::string why = start_move(g, seconds, stream, acc); !why.empty()) return refuse(why);
        log("move", "info", "to pose \"" + p["name"].as_string() + "\"");
        return r;
      }
      return refuse("no such pose: " + m["file"].as_string());
    }
    if (op == "idle") {
      if (!m["on"].truthy()) { idle.on = false; idle.queue.clear(); r.set("idle", false); return r; }
      if (ops->halted) return refuse("everything was released: hold again (torque on) first");
      if (const std::string why = motion_open(); !why.empty()) return refuse(why);
      const u8 head[] = {30, 31, 32, 33, 34};
      std::vector<u8> on;
      for (u8 id : head) if (std::find(present.begin(), present.end(), id) != present.end()) on.push_back(id);
      if (on.size() < 3) return refuse("the head's servos are not on the bus");
      if (const TorqueResult t = ops->hold(Span<const u8>(on)); !t.bad.empty()) {
        ops->free(Span<const u8>(on));
        return refuse("servo " + std::to_string(t.bad.begin()->first) + " does not take hold: " + t.bad.begin()->second);
      }
      std::vector<ServoState> st;
      std::vector<std::pair<u8, bool>> got = bus->states(Span<const u8>(on), st);
      idle.center.clear();
      for (std::size_t k = 0; k < got.size(); ++k) if (got[k].second) idle.center[got[k].first] = st[k].pos;
      stop_move();
      idle.on = true;
      idle.queue.clear();
      idle.next = mono_ms();
      log("move", "info", "Lebendigkeit on");
      r.set("idle", true);
      return r;
    }
    if (op == "set_dir") {
      const JointCalibration* j = cal.joint(static_cast<u8>(m["id"].as_number()));
      if (!j) return refuse("no such joint");
      for (JointCalibration& jj : cal.joints) if (jj.id == j->id) jj.direction = m["dir"].as_number() < 0 ? -1 : 1;
      std::string why;
      if (!save_calibration_file(&why)) return refuse(why);
      log("direction", "info", "direction " + std::to_string(static_cast<i32>(m["id"].as_number())) + " -> " + (m["dir"].as_number() < 0 ? "-1" : "+1"));
      r.set("text", format_calibration(cal));
      return r;
    }
    if (op == "info") {
      // the register table (feetech.py REGISTERS) and what is dangerous to write (servo_ops.py DANGER)
      static const struct { i32 addr, size; const char* name; const char* area; } regs[] = {
          {0, 1, "firmware major", "read only"}, {1, 1, "firmware minor", "read only"}, {2, 1, "byte order (0 = little)", "read only"},
          {3, 1, "servo major", "read only"}, {4, 1, "servo minor", "read only"}, {5, 1, "ID", "EEPROM"}, {6, 1, "baud rate (0 = 1M)", "EEPROM"},
          {7, 1, "reserved (no answer delay on STS)", "EEPROM"}, {8, 1, "status return level", "EEPROM"}, {9, 2, "min angle limit", "EEPROM"},
          {11, 2, "max angle limit", "EEPROM"}, {13, 1, "max temperature", "EEPROM"}, {14, 1, "max input voltage", "EEPROM"},
          {15, 1, "min input voltage", "EEPROM"}, {16, 2, "max torque", "EEPROM"}, {18, 1, "phase", "EEPROM"}, {19, 1, "unload conditions", "EEPROM"},
          {20, 1, "LED alarm conditions", "EEPROM"}, {21, 1, "position P", "EEPROM"}, {22, 1, "position D", "EEPROM"}, {23, 1, "position I", "EEPROM"},
          {24, 1, "min starting torque", "EEPROM"}, {25, 1, "integral limit", "EEPROM"}, {26, 1, "dead band +", "EEPROM"}, {27, 1, "dead band -", "EEPROM"},
          {28, 2, "protection current", "EEPROM"}, {30, 1, "angle resolution", "EEPROM"}, {31, 2, "position offset", "EEPROM"}, {33, 1, "mode", "EEPROM"},
          {34, 1, "holding torque", "EEPROM"}, {35, 1, "protection time", "EEPROM"}, {36, 1, "overload torque", "EEPROM"}, {37, 1, "speed P", "EEPROM"},
          {38, 1, "overcurrent time", "EEPROM"}, {39, 1, "speed I", "EEPROM"}, {40, 1, "torque switch", "SRAM"}, {41, 1, "acceleration", "SRAM"},
          {42, 2, "goal position", "SRAM"}, {44, 2, "PWM open-loop speed", "SRAM"}, {46, 2, "running speed", "SRAM"}, {48, 2, "torque limit", "SRAM"},
          {50, 1, "position P (running)", "SRAM"}, {51, 1, "position D (running)", "SRAM"}, {52, 1, "position I (running)", "SRAM"}, {55, 1, "lock flag", "SRAM"},
          {56, 2, "present position", "feedback"}, {58, 2, "present speed", "feedback"}, {60, 2, "present load", "feedback"}, {62, 1, "voltage (0.1 V)", "feedback"},
          {63, 1, "temperature (C)", "feedback"}, {64, 1, "async write flag", "feedback"}, {65, 1, "status bits", "feedback"}, {66, 1, "moving", "feedback"},
          {67, 2, "goal (read back)", "feedback"}, {69, 2, "current (6.5 mA)", "feedback"}, {80, 1, "moving speed threshold", "factory"},
          {81, 1, "DTs (ms)", "factory"}, {82, 1, "speed unit", "factory"}, {83, 1, "min speed limit", "factory"}, {84, 1, "max speed limit", "factory"},
          {85, 1, "acceleration limit", "factory"}, {86, 1, "acceleration multiple", "factory"}};
      Value rg = Value::array();
      for (const auto& x : regs) { Value o = Value::object(); o.set("addr", x.addr); o.set("size", x.size); o.set("name", x.name); o.set("area", x.area); rg.push(std::move(o)); }
      r.set("registers", std::move(rg));
      Value danger = Value::object();
      danger.set("5", "ID: a changed id may clash - only this one servo on the bus when changing it");
      danger.set("6", "baud rate: changed, the servo is lost");
      danger.set("8", "status return level: at 0 writes are not answered");
      danger.set("9", "min angle limit");
      danger.set("11", "max angle limit");
      danger.set("19", "unload conditions (protections): switched off, it does not let go when hot or over current");
      danger.set("33", "mode: in speed mode the servo turns on and on");
      danger.set("40", "torque switch: use the switch on the page, not this");
      r.set("danger", std::move(danger));
      Value bits = Value::object();
      bits.set("0", "voltage"); bits.set("1", "magnetic encoder"); bits.set("2", "temperature"); bits.set("3", "current"); bits.set("5", "load");
      r.set("status_bits", std::move(bits));
      return r;
    }
    if (op == "imu_record") {
      // one step of the mounting calibration: readings while the person tilts and holds (10 Hz)
      const std::string step = m["step"].as_string();
      if (step != "still" && step != "fwd" && step != "back" && step != "left" && step != "right") return refuse("step: still, fwd, back, left or right");
      if (m["on"].truthy()) { imu_samples[step].clear(); imu_recording = step; }
      else if (imu_recording == step) imu_recording.clear();
      r.set("n", static_cast<i32>(imu_samples[step].size()));
      return r;
    }
    if (op == "imu_solve") {
      ImuSolveOptions o;
      o.mode = m["mode"].as_string() == "coarse" ? "coarse" : "full";
      o.has_old_mount = true;
      for (int i = 0; i < 4; ++i) o.old_mount[i] = cal.imu_mount_quat[i];
      o.old_verified = cal.imu_mount_verified;
      o.old_source = m["old_source"].as_string();
      Value res = solve_imu_mount(imu_samples, o);
      res.set("seq", m["seq"]);
      return res;
    }
    if (op == "imu_apply") {
      // the new mount into the calibration file; the page asked the person to confirm every "confirm"
      const Value& q = m["mount"];
      if (!q.is_array() || q.size() != 4) return refuse("mount: [w, x, y, z]");
      f64 n = 0;
      for (std::size_t i = 0; i < 4; ++i) n += q[i].as_number() * q[i].as_number();
      if (!(n > 0.98 && n < 1.02)) return refuse("mount: a unit quaternion");
      for (std::size_t i = 0; i < 4; ++i) cal.imu_mount_quat[i] = q[i].as_number();
      cal.imu_mount_verified = m["verified"].truthy() || !m.has("verified");
      imu = ImuDecoder(cal.imu_mount_quat);
      std::string why;
      if (!save_calibration_file(&why)) return refuse(why);
      log("imu", "info", "IMU mount written");
      r.set("text", format_calibration(cal));
      return r;
    }
    if (op == "virtual_imu") {
      // the virtual duck only (tests, a dry run): its IMU board as one that has a fault - {status} the block's status
      // byte, {reserved} its reserved byte, {stuck} its sensor stopped (the sample counter stands), {zero} no
      // orientation; {ms} time that passes on its bus
      if (!is_virtual) return refuse("only the virtual duck");
      VirtualImu& board = *virt->imu();
      if (m.has("status")) board.r[69] = static_cast<u8>(m["status"].as_number());
      if (m.has("reserved")) board.r[70] = static_cast<u8>(m["reserved"].as_number());
      if (m.has("stuck")) board.sensor(!m["stuck"].truthy(), virt->now_ms());
      if (m.has("ms")) virt->sleep_ms(m["ms"].as_number());   // (the bus's clock goes on: that long without a packet)
      if (m.has("zero")) {
        const f64 gyro[3] = {0, 0, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
        board.set(gyro, q, board.r[68]);
        if (m["zero"].truthy()) for (i32 at = 62; at < 68; ++at) board.r[at] = 0;
      }
      return r;
    }
    if (op == "virtual_volts") {
      // the virtual duck only (tests, a dry run): its battery, as every servo reads it
      if (!is_virtual) return refuse("only the virtual duck");
      const f64 v = m["volts"].as_number();
      if (!(v >= 0 && v <= 25.5)) return refuse("volts: 0-25.5");
      for (VirtualServo& sv : virt->servos()) sv.r[kRegVoltage] = static_cast<u8>(std::lround(v * 10));
      return r;
    }
    if (op == "virtual_patience") {
      // the virtual duck only (tests): {ms}: how long a guided calibration waits for the device that guides it
      if (!is_virtual) return refuse("only the virtual duck");
      guide_alone_ms = m["ms"].as_number(kGuideAloneMs);
      return r;
    }
    if (op == "virtual_fault") {
      // the virtual duck only (tests): {id, bits, stays}: the fault a servo reports with every answer (its register 65); stays: a new goal does not clear it
      if (!is_virtual) return refuse("only the virtual duck");
      VirtualServo* sv = virt->servo(static_cast<u8>(m["id"].as_number()));
      if (!sv) return refuse("no such servo");
      sv->r[kRegStatus] = static_cast<u8>(m["bits"].as_number());
      sv->fault_stays = m["stays"].truthy();
      return r;
    }
    if (op == "virtual_hand") {
      // the virtual duck only (tests, a dry run): a hand on its joints. {pos: {id: raw}}: a joint without torque is
      // turned to where it reads that; one that is held does not give way. The answer says where every joint reads.
      if (!is_virtual) return refuse("only the virtual duck");
      Value at = Value::object();
      for (const auto& [k, v] : m["pos"].members())
        if (VirtualServo* sv = virt->servo(static_cast<u8>(std::atoi(k.c_str()))); sv && !sv->r[kRegTorque]) sv->set_present(v.as_number());
      for (u8 id : kJointIds) at.set(std::to_string(id), virt->servo(id)->pos());
      r.set("pos", std::move(at));
      return r;
    }
    if (op == "virtual_stall") {
      // the virtual duck only (tests): {ms, ticks}: so many ticks of the controller take that much longer
      if (!is_virtual) return refuse("only the virtual duck");
      stall_ms = m["ms"].as_number();
      stall_ticks = static_cast<i32>(m["ticks"].as_number());
      return r;
    }
    if (op == "virtual_silent") {
      // the virtual duck only (tests): {ids}: these servos are off the wire (none: all are back)
      if (!is_virtual) return refuse("only the virtual duck");
      virt->silent.clear();
      for (const Value& id : m["ids"].items()) virt->silent.push_back(static_cast<u8>(id.as_number()));
      return r;
    }
    if (op == "virtual_stuck") {
      // the virtual duck only (tests): {ids}: these servos miss every switch of their torque (none: all do it again)
      if (!is_virtual) return refuse("only the virtual duck");
      for (u8 id : kJointIds) if (VirtualServo* sv = virt->servo(id)) sv->stuck = false;
      for (const Value& id : m["ids"].items()) if (VirtualServo* sv = virt->servo(static_cast<u8>(id.as_number()))) sv->stuck = true;
      return r;
    }
    if (op == "virtual_runs") {
      // the virtual duck only (tests): {ids}: these servos run off as soon as their torque is on
      if (!is_virtual) return refuse("only the virtual duck");
      for (u8 id : kJointIds) if (VirtualServo* sv = virt->servo(id)) sv->runs = false;
      for (const Value& id : m["ids"].items()) if (VirtualServo* sv = virt->servo(static_cast<u8>(id.as_number()))) sv->runs = true;
      return r;
    }
    if (op == "virtual_tilt") {
      // the virtual duck only (tests, a dry run): its trunk tilted `deg` about its body axis `axis` ("pitch" / "roll")
      if (!is_virtual) return refuse("only the virtual duck");
      const f64 a = m["deg"].as_number() * 3.14159265358979323846 / 360;
      const bool roll = m["axis"].as_string() == "roll";
      // trunk attitude t (about y for pitch, x for roll), the board reads t * mount
      const f64 t[4] = {std::cos(a), roll ? std::sin(a) : 0, roll ? 0 : std::sin(a), 0};
      const f64 mo[4] = {cal.imu_mount_quat[0], cal.imu_mount_quat[1], cal.imu_mount_quat[2], cal.imu_mount_quat[3]};
      const f64 q[4] = {t[0] * mo[0] - t[1] * mo[1] - t[2] * mo[2] - t[3] * mo[3], t[0] * mo[1] + t[1] * mo[0] + t[2] * mo[3] - t[3] * mo[2],
                        t[0] * mo[2] - t[1] * mo[3] + t[2] * mo[0] + t[3] * mo[1], t[0] * mo[3] + t[1] * mo[2] - t[2] * mo[1] + t[3] * mo[0]};
      // (the gyro: the board's own frame; the default mount turns the body's y onto the board's y)
      const f64 gyro[3] = {roll ? m["gyro"].as_number() : 0, roll ? 0 : m["gyro"].as_number(), 0};
      virt->imu()->set(gyro, q, static_cast<u8>(++virtual_counter));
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
      log("register", same ? "info" : "warn", "#" + std::to_string(static_cast<i32>(m["id"].as_number())) + " register " + std::to_string(static_cast<i32>(m["addr"].as_number())) + ": " + std::to_string(o) + " -> " + std::to_string(static_cast<i32>(m["value"].as_number())) + ", reads back " + std::to_string(n));
      r.set("old", o); r.set("new", n); r.set("same", same);
      return r;
    }
    if (op == "reboot") { ops->reboot(static_cast<u8>(m["id"].as_number())); return r; }
    if (op == "set_id") {
      std::string why;
      const i32 o = static_cast<i32>(m["old"].as_number(-1)), n = static_cast<i32>(m["new"].as_number(-1));
      if (o < 0 || o > 253 || n < 0 || n > 253) return refuse("ids are 0-253");
      if (!ops->set_id(static_cast<u8>(o), static_cast<u8>(n), &why)) { log("register", "warn", "id " + std::to_string(o) + " -> " + std::to_string(n) + ": " + why); return refuse(why); }
      log("register", "info", "id " + std::to_string(o) + " -> " + std::to_string(n) + ": the new id answers");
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
    std::string path = head.substr(sp1 + 1, sp2 - sp1 - 1), query;
    if (const std::size_t q = path.find('?'); q != std::string::npos) { query = path.substr(q + 1); path.resize(q); }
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
    if (path == "/robot/here") {
      // "this page comes from a duck": Kern Studio served by the duck opens its Roboter panel on it
      char host[256] = "duck";
      gethostname(host, sizeof host - 1);
      Value v = Value::object();
      v.set("duck", true); v.set("name", std::string(host)); v.set("virtual", is_virtual); v.set("key", !trusted(c));
      const std::string body = json::stringify(v);
      c.out += "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
      return;
    }
    if (path == "/robot/camera.jpg") {
      if (!trusted(c)) {
        std::string said;
        for (std::size_t at = 0; at < query.size();) {
          const std::size_t end = std::min(query.find('&', at), query.size());
          if (query.compare(at, 4, "key=") == 0) said = query.substr(at + 4, end - at - 4);
          at = end + 1;
        }
        if (!key_is(said)) { c.out += "HTTP/1.1 403 Forbidden\r\nContent-Type: text/plain\r\nAccess-Control-Allow-Origin: *\r\nContent-Length: 12\r\n\r\nthe duck's key"; return; }
      }
      // (not in the control loop: a camera takes its time)
      if (!outside(c.id, [this] {
      std::string out, jpeg, why;
      if (!camera_still(jpeg, why)) { out += "HTTP/1.1 503 Service Unavailable\r\nContent-Type: text/plain\r\nAccess-Control-Allow-Origin: *\r\nContent-Length: " + std::to_string(why.size()) + "\r\n\r\n" + why; return out; }
      out += "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nCross-Origin-Resource-Policy: cross-origin\r\nContent-Length: " + std::to_string(jpeg.size()) + "\r\n\r\n" + jpeg;
      return out;
      })) c.out += "HTTP/1.1 503 Service Unavailable\r\nAccess-Control-Allow-Origin: *\r\nContent-Length: 0\r\n\r\n";
      return;
    }
    if (path == "/robot/trust") {
      // the one visit that makes the browser trust the duck's certificate (from Kern Studio on https)
      const std::string body = "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'><title>Micro Duck</title>"
                               "<body style='font:16px system-ui;background:#1b1b1d;color:#eee;padding:24px'><h2>Micro Duck: verbunden</h2>"
                               "<p>Der Browser vertraut der Ente jetzt. Dieser Tab kann zu; Kern Studio verbindet sich von selbst.</p>"
                               "<p>The browser trusts the duck now. Close this tab; Kern Studio connects by itself.</p>"
                               "<script>try{opener&&opener.postMessage('kern-robot-trusted','*')}catch(e){}setTimeout(()=>{try{close()}catch(e){}},1500)</script>";
      c.out += "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
      return;
    }
    // The duck's own Kern Studio: the deployed single file (install_robotd.sh: web/editor), else the module page.
    // "/" leads there - to its folder, not to its bytes under another address: what lies beside the page (the Micro
    // Duck's networks, the Lehrer's module, its build) is addressed from the page's folder, and the Blueprints' classes
    // and their compiler from the one beside it (web/generated). The browser keeps what follows # (the key).
    if (path == "/") {
      std::string probe;
      // (what was asked goes along as it came, if it is nothing but printable characters: it becomes a header's line)
      const bool plain = std::all_of(query.begin(), query.end(), [](char ch) { return ch > 0x20 && ch < 0x7f; });
      const std::string to = std::string(read_file(web + "/editor/index.html", probe) ? "/editor/" : "/studio/") + (query.empty() || !plain ? "" : "?" + query);
      c.out += "HTTP/1.1 302 Found\r\nLocation: " + to + "\r\nCache-Control: no-store\r\nContent-Length: 0\r\n\r\n";
      return;
    }
    if (path.back() == '/') path += "index.html";
    std::string body;
    const bool bad_path = path.find("..") != std::string::npos;
    if (bad_path || !read_file(web + path, body)) {
      c.out += "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\nContent-Length: 9\r\n\r\nnot found";
      return;
    }
    // Kern Studio as a duck serves it says so in the page itself (window.kernDuck): the page opens its Roboter panel
    // on the duck it comes from. (In the page, not a request of the page's: Kern Studio from anywhere else has nothing
    // to ask for and nothing that fails; not a cookie: that would hold for every port of this host.)
    if (path.size() >= 11 && path.compare(path.size() - 11, 11, "/index.html") == 0)
      if (const std::size_t head = body.find("<head>"); head != std::string::npos) body.insert(head + 6, "<script>window.kernDuck=true</script>");
    // (the page's isolation only where a browser takes it - an origin it trusts: https, or the board itself, which is
    // also where Tailscale Serve hands on; on plain http in the network it ignores the header and says so as an error)
    const char* isolated = c.tls || c.local ? "\r\nCross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: require-corp" : "";
    c.out += "HTTP/1.1 200 OK\r\nContent-Type: " + std::string(mime(path)) + "\r\nContent-Length: " + std::to_string(body.size()) +
             "\r\nCache-Control: no-cache" + isolated + "\r\n\r\n" + body;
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
      if (len > (32u << 20)) { c.closing = true; return; }   // (a network from the Lehrer: a few MB)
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
        const std::string op = m["op"].as_string();
        c.heard_ms = mono_ms();
        if (op == "hello" && m["key"].is_string() && key_is(m["key"].as_string())) c.keyed = true;
        if (!trusted(c)) {
          // (nothing of the duck for a device that has not said its key: not its state, not its log)
          reply = Value::object();
          reply.set("ok", false);
          reply.set("need_key", true);
          reply.set("error", m["key"].is_string() && !m["key"].as_string().empty() ? "that is not this duck's key" : "this duck asks for its key");
          // (but the way that needs none: its name in its owner's tailnet, where only the owner's devices get to)
          if (!address.empty()) reply.set("address", address);
        } else {
          if (op == "telemetry") c.telemetry = m["on"].truthy();
          if (op == "twin") c.twin = m["on"].truthy();
          if (driver && !connected(driver)) hand_controls(0, "the device that had the duck's controls is gone: they are free");
          if (op == "take") hand_controls(c.id, "another device took the duck's controls");
          const bool free = reads_or_stops(op, m);
          if (!free && driver && driver != c.id) {
            reply = Value::object();
            reply.set("ok", false);
            reply.set("controls", "other");
            reply.set("error", "another device has the duck's controls: take over on the card, or stop it");
          } else {
            if ((!interlocked || op=="pad" || op=="walk") && !free && !driver) hand_controls(c.id, "a device has the duck's controls");
            if (!interlocked && goes_outside(op)) {
              const bool taken = outside(c.id, [this, m, op] {
                Value said = op == "access" ? access(m) : handle(m);
                if (m.has("seq")) said.set("seq", m["seq"]);
                return ws_frame(json::stringify(said));
              });
              if (taken) continue;
              reply = Value::object();
              reply.set("ok", false);
              reply.set("error", "too much at once: wait until the duck has answered");
              if (m.has("seq")) reply.set("seq", m["seq"]);
              c.out += ws_frame(json::stringify(reply));
              continue;
            }
            reply = op == "take" ? Value::object() : interlocked ? handle(m) : op == "secure" ? secure(m, c) : op == "access" ? access(m) : handle(m);
            if (op == "take") reply.set("ok", true);
          }
          if (op == "hello" || op == "take") { reply.set("you", static_cast<f64>(c.id)); reply.set("driver", static_cast<f64>(driver)); }
          if (op == "hello" && reply["ok"].truthy()) {
            Value a = Value::object();
            a.set("key", key);            // (for the link to another device: who is here may drive the duck anyway)
            a.set("address", address);
            a.set("through", c.local ? "board" : key.empty() ? "open" : "key");
            reply.set("access", std::move(a));
          }
        }
      }
      if (m.is_object() && m.has("seq")) reply.set("seq", m["seq"]);
      c.out += ws_frame(json::stringify(reply));
    }
  }

  SSL_CTX* tls = nullptr;
  int https_port = 8443;

  static int listen_on(int port, int& bound) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<u16>(port));
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(fd, 16) != 0) { ::close(fd); return -1; }
    socklen_t len = sizeof addr;
    getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    bound = ntohs(addr.sin_port);
    return fd;
  }

  static inline volatile std::sig_atomic_t ended_by_signal = 0;
  int run(int http_port) {
    signal(SIGPIPE, SIG_IGN);
    // (the service is stopped, updated by hand, the board shuts down: nobody would watch a duck that stays stiff)
    struct sigaction end {};
    end.sa_handler = [](int) { ended_by_signal = 1; };
    sigaction(SIGTERM, &end, nullptr);
    sigaction(SIGINT, &end, nullptr);
    int tls_bound = 0, tfd = -1;
    if (https_port >= 0) {
      std::string why;
      tls = tls_context(state_dir + "/tls", why);
      if (!tls) std::fprintf(stderr, "kern_robotd: no https (%s)\n", why.c_str());
      else if ((tfd = listen_on(https_port, tls_bound)) < 0) std::fprintf(stderr, "kern_robotd: port %d: %s\n", https_port, std::strerror(errno));
    }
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
    if (tfd >= 0) std::printf("kern_robotd: https://0.0.0.0:%d/ (wss for Kern Studio on https)\n", tls_bound);
    std::fflush(stdout);
    if(interlocked){
      js_device="none";
      const auto why=start_brain();
      if(!why.empty()){std::fprintf(stderr,"%s\n",why.c_str());return 5;}
    }
    f64 next_tick = mono_ms(), next_walk = mono_ms();
    std::unique_lock<std::mutex> lock(whole);
    for (;;) {
      std::vector<pollfd> fds = {{lfd, POLLIN, 0}, {tfd, POLLIN, 0}};
      for (Client& c : clients) fds.push_back({c.fd, static_cast<short>(POLLIN | (c.out.empty() ? 0 : POLLOUT)), 0});
      if (!brain.on && !guide.active()) next_walk = mono_ms();   // (else their tick is due every 20 ms, not every time around)
      const int wait = static_cast<int>(std::max(0.0, std::min(next_tick, brain.on || guide.active() ? next_walk : next_tick) - mono_ms()));
      lock.unlock();   // (the one moment the threads outside have the state)
      poll(fds.data(), fds.size(), wait);
      lock.lock();
      if (ended_by_signal) {
        if (guide.active()) guide_end("the duck's daemon ends");
        stop_move();
        if (brain.on) end_brain("the duck's daemon ends", false);
        release_all();
        std::string open;
        for (u8 id : guard.open) open += " " + std::to_string(id);
        std::printf("kern_robotd: ended - %s\n", open.empty() ? "all 15 servos released" : ("not confirmed the release:" + open).c_str());
        std::fflush(stdout);
        _exit(0);   // (threads may still wait for a program outside)
      }
      const std::size_t base = fds.size() - clients.size();
      for (int l = 0; l < 2; ++l) {
        if (!(fds[l].revents & POLLIN)) continue;
        sockaddr_in from{};
        socklen_t from_len = sizeof from;
        const int cfd = accept(l == 0 ? lfd : tfd, reinterpret_cast<sockaddr*>(&from), &from_len);
        if (cfd < 0) continue;
        fcntl(cfd, F_SETFL, O_NONBLOCK);
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        Client c;
        c.fd = cfd;
        c.id = ++next_client;
        c.local = from.sin_family == AF_INET && (ntohl(from.sin_addr.s_addr) >> 24) == 127;
        if (l == 1) { c.tls = SSL_new(tls); SSL_set_fd(c.tls, cfd); }
        clients.push_back(c);
      }
      for (std::size_t i = 0; i < clients.size() && base + i < fds.size(); ++i) {
        Client& c = clients[i];
        if (fds[base + i].revents & (POLLIN | POLLHUP | POLLERR) || (c.tls && !c.handshaken)) {
          char buf[16384];
          for (;;) {   // (TLS keeps decrypted bytes of its own: read until it has none)
            const ssize_t k = client_read(c, buf, sizeof buf);
            if (k < 0) { c.closing = true; c.out.clear(); break; }
            if (k == 0) break;
            c.in.append(buf, static_cast<std::size_t>(k));
            if (!c.tls) break;
          }
          if (!c.closing && !c.in.empty()) { if (c.ws) websocket(c); else http(c); }
        }
      }
      if (guide.active() && mono_ms() >= next_walk) {
        next_walk += 20;
        if (mono_ms() > next_walk + 100) next_walk = mono_ms() + 20;
        tick_guide();
      }
      if (brain.on && mono_ms() >= next_walk) {
        // 50 Hz, as trained. A tick that came late is not made up for: two ticks close on each other would tell the
        // network twice as much time as has passed.
        const f64 began = mono_ms();
        const bool missed = began - next_walk > 20;   // (a whole tick late: under the interlock that ends it)
        next_walk += 20;
        if (next_walk < began + 14) next_walk = began + 20;
        if (brain.last_tick > 0 && began - brain.last_tick >= 500 && (!is_virtual || stall_ms > 0)) {
          brain_released("the controller stood still for " + std::to_string(std::lround(began - brain.last_tick)) + " ms: released");
          stall_ms = 0;
          continue;
        }
        brain.last_tick = began;
        if (stall_ms > 0 && stall_ticks > 0) { --stall_ticks; usleep(static_cast<useconds_t>(stall_ms * 1000)); }
        brain.twin_wanted = false;
        for (const Client& c : clients) brain.twin_wanted |= c.ws && c.twin && !c.closing;
        if(interlocked&&missed)end_brain("interlock deadline",true);
        else tick_brain();
        keep_pace(began, mono_ms());
        if (!brain.twin.empty()) {   // (this tick, to those who asked for the twin; one that does not keep up skips ticks)
          const std::string frame = ws_frame(brain.twin);
          for (Client& c : clients) if (c.ws && c.twin && !c.closing && c.out.size() < (1u << 18)) c.out += frame;
          brain.twin.clear();
        }
        if (twist_mag > 0 && mono_ms() > twist_until) drive(0, 0, 0);   // (nobody said it again)
      }
      if (mono_ms() >= next_tick) {
        next_tick = mono_ms() + 50;   // 20 Hz: the Studio's page polls at 10, the puppet wants more
        if(interlocked&&!brain.on)return 6;
        if(!interlocked)tick_guard();
        if(!interlocked)tick_move();
        if(!interlocked)tick_idle();
        if(!interlocked)tick_joystick();
        if (power_at >= 0 && mono_ms() >= power_at) {
          power_at = -1;
          if (brain.on) end_brain("the board " + power_action, true);
          else release_all();
          std::string out;
          robotd_system::run({"systemctl", power_action == "reboot" ? "reboot" : "poweroff"}, out, 10);
        }
        ++telemetry_ticks;
        bool want = false;
        for (Client& c : clients) want |= c.ws && c.telemetry && !c.closing;
        if (want) {
          const std::string s = ws_frame(json::stringify(state()));
          for (Client& c : clients) if (c.ws && c.telemetry && !c.closing && trusted(c) && c.out.size() < (1u << 20)) c.out += s;
        }
      }
      for (Client& c : clients) {
        while (!c.out.empty()) {
          const ssize_t k = client_write(c, c.out.data(), c.out.size());
          if (k < 0) { c.closing = true; c.out.clear(); break; }
          if (k == 0) break;
          c.out.erase(0, static_cast<std::size_t>(k));
        }
      }
      for (std::size_t i = clients.size(); i-- > 0;)
        if (clients[i].closing && clients[i].out.empty()) { if (clients[i].tls) SSL_free(clients[i].tls); ::close(clients[i].fd); clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i)); }
      // (the device that had the controls is gone - its page closed, its network lost: the duck stands at once, not at
      // the next thing someone asks)
      if (driver && !connected(driver)) hand_controls(0, "the device that had the duck's controls is gone: they are free");
    }
  }
};

}  // namespace

// The drives (BAM's logs, as text, with their names) against the servo's model (kern/lehrer/kalibrierung.h):
// prints the judgement. 0: the servo fits the model or is borderline, 3: it differs, 1: a log cannot be read.
static int judge_drives(const std::vector<std::pair<std::string, std::string>>& logs, const std::string& profile) {
  kern::game::ServoProfile servo;
  if (!kern::game::servo_profile_named(profile, servo)) {
    // (not a servo Kern has built in: a servo profile file, one's own fit among them - kern_lehrer --servo-aus-fit)
    std::string text, err;
    if (!read_file(profile, text) || !kern::game::servo_profile_from_json(text, servo, &err)) {
      std::fprintf(stderr, "kern_robotd: no servo model \"%s\" (hd1910, hd1910-b, xl330, or a servo profile file)%s%s\n", profile.c_str(), err.empty() ? "" : ": ", err.c_str());
      return 1;
    }
  }
  std::vector<kern::lehrer::BamDrive> drives;
  for (const auto& [name, text] : logs) {
    kern::lehrer::BamDrive d;
    std::string err;
    if (!kern::lehrer::parse_bam_drive(text, d, &err)) {
      std::fprintf(stderr, "kern_robotd: cannot read the drive %s: %s\n", name.c_str(), err.c_str());
      return 1;
    }
    const std::size_t slash = name.find_last_of('/');
    d.name = slash == std::string::npos ? name : name.substr(slash + 1);
    drives.push_back(std::move(d));
  }
  kern::lehrer::BamJudgement j;
  std::string err;
  if (!kern::lehrer::judge_bam_drives(servo, drives, j, &err)) {
    std::fprintf(stderr, "kern_robotd: %s\n", err.c_str());
    return 1;
  }
  std::fputs(kern::lehrer::bam_judgement_text(j, servo).c_str(), stdout);
  // The same servo has more than one fit (docs/kalibrierung.md: hd1910, hd1910-b - two measurements of the
  // HD-1910, neither on this robot's own servos): the drives against each of them, and which is nearest.
  const kern::game::ServoMotor* motor = kern::game::servo_motor(servo.motor);
  std::string nearest = profile;
  kern::f32 nearest_mean = j.mean;
  bool nearest_differs = j.verdict == kern::lehrer::BamVerdict::differs;
  std::string lines;
  for (const std::string_view name : kern::game::servo_profile_names()) {
    kern::game::ServoProfile other;
    if (!kern::game::servo_profile_named(name, other)) continue;
    const kern::game::ServoMotor* m = kern::game::servo_motor(other.motor);
    if (!motor || !m || std::string_view(m->device) != motor->device) continue;
    kern::lehrer::BamJudgement k = j;
    if (name != profile && !kern::lehrer::judge_bam_drives(other, drives, k, nullptr)) continue;
    char line[160];
    std::snprintf(line, sizeof line, "  %-10.*s %6.2f deg from the drives (zero %+.2f deg)\n", static_cast<int>(name.size()), name.data(),
                  static_cast<double>(k.mean) * 57.29577951308232, static_cast<double>(k.offset) * 57.29577951308232);
    lines += line;
    if (k.mean < nearest_mean) { nearest_mean = k.mean; nearest = std::string(name); nearest_differs = k.verdict == kern::lehrer::BamVerdict::differs; }
  }
  if (lines.find('\n') != lines.rfind('\n')) {   // (more than one fit of this servo)
    std::printf("the fits Kern has of this servo:\n%snearest: %s", lines.c_str(), nearest.c_str());
    if (nearest_differs) std::printf(" - and it differs too: none of them is this servo\n");
    else std::printf(" - to train on it: \"servo\": \"%s\" in the standing order\n", nearest.c_str());
  }
  return j.verdict == kern::lehrer::BamVerdict::differs ? 3 : 0;
}

// --messfahrt-pruefen DIR: the logs of earlier drives (DIR/*.json), judged - on the duck's own board,
// without any other tool.
static int messfahrt_pruefen(int argc, char** argv) {
  std::string dir, profile = "hd1910";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--messfahrt-pruefen" && i + 1 < argc) dir = argv[++i];
    else if (a == "--profil" && i + 1 < argc) profile = argv[++i];
    else {
      std::fprintf(stderr, "usage: kern_robotd --messfahrt-pruefen DIR [--profil hd1910|hd1910-b]\n");
      return 2;
    }
  }
  std::vector<std::string> names;
  if (DIR* d = opendir(dir.c_str())) {
    while (const dirent* e = readdir(d)) {
      const std::string name = e->d_name;
      if (name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0) names.push_back(dir + "/" + name);
    }
    closedir(d);
  }
  std::sort(names.begin(), names.end());
  if (names.empty()) {
    std::fprintf(stderr, "kern_robotd --messfahrt-pruefen: no logs (*.json) in %s\n", dir.c_str());
    return 1;
  }
  std::vector<std::pair<std::string, std::string>> logs;
  for (const std::string& name : names) {
    std::string text;
    if (!read_file(name, text)) {
      std::fprintf(stderr, "kern_robotd --messfahrt-pruefen: cannot read %s\n", name.c_str());
      return 1;
    }
    logs.push_back({name, std::move(text)});
  }
  return judge_drives(logs, profile);
}

// --messfahrt: BAM's identification drive (docs/roboter.md "Messfahrt"): one servo on a pendulum, the
// trajectories of bam/trajectory.py, one log per drive in BAM's format into --logs (named as record.py
// names it: the time). Then bam.fit makes the servo's model from them - and, right here, the drives are
// held against the model Kern trains with (judge_drives): is this the servo the network is for?
static int messfahrt(int argc, char** argv) {
  BamRecording r;
  std::string port = "/dev/ttyUSB0", logs, trajectory = "lift_and_drop";
  bool is_virtual = false, have_mass = false, have_length = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--messfahrt") continue;
    else if (a == "--port") port = next();
    else if (a == "--virtual") is_virtual = true;
    else if (a == "--id") r.id = static_cast<u8>(std::atoi(next().c_str()));
    else if (a == "--masse") { r.mass = std::atof(next().c_str()); have_mass = true; }
    else if (a == "--laenge") { r.length = std::atof(next().c_str()); have_length = true; }
    else if (a == "--armmasse") r.arm_mass = std::atof(next().c_str());
    else if (a == "--kp") r.kp = std::atoi(next().c_str());
    else if (a == "--vin") r.vin = std::atof(next().c_str());
    else if (a == "--motor") r.motor = next();
    else if (a == "--null") r.zero_raw = std::atoi(next().c_str());
    else if (a == "--trajektorie") trajectory = next();
    else if (a == "--logs") logs = next();
    else {
      std::fprintf(stderr, "usage: kern_robotd --messfahrt --id N --masse KG --laenge M --logs DIR [--trajektorie %s | alle] [--kp 32] [--vin 7.4] "
                           "[--armmasse KG] [--motor hd1910] [--null 2048] [--port /dev/ttyUSB0 | --virtual]\n",
                   [] { std::string n; for (const std::string& t : bam_trajectories()) n += (n.empty() ? "" : "|") + t; return n; }().c_str());
      return 2;
    }
  }
  if (!have_mass || !have_length || logs.empty()) {
    std::fprintf(stderr, "kern_robotd --messfahrt: --masse, --laenge and --logs are needed\n");
    return 2;
  }
  mkdirs(logs);
  std::unique_ptr<VirtualBus> virt;
  SerialPort serial;
  Transport* wire = nullptr;
  if (is_virtual) {
    const u8 one[] = {r.id};
    virt = std::make_unique<VirtualBus>(Span<const u8>(one, 1));
    virt->latency_ms = 1.5;
    wire = virt.get();
  } else {
    std::string why;
    if (!serial.open_port(port, why)) {
      std::fprintf(stderr, "kern_robotd --messfahrt: %s\n  The measuring drive needs the bus for itself: sudo systemctl stop kern-robotd, and start it again afterwards.\n", why.c_str());
      return 1;
    }
    wire = &serial;
  }
  Bus bus(*wire);
  r.trajectory = trajectory;
  std::string why;
  std::vector<Value> runs;
  if (trajectory == "alle") {
    runs = bam_record_all(bus, r, &why);
  } else {
    Value one = bam_record(bus, r, &why);
    if (!one.is_null()) runs.push_back(std::move(one));
  }
  std::vector<std::pair<std::string, std::string>> written;
  for (std::size_t k = 0; k < runs.size(); ++k) {
    // record.py: <logdir>/<YYYY-MM-DD_HHhMMmSS>.json (a second per drive and more: no two alike; the
    // virtual bus has no wall time, so its drives are numbered)
    char name[64];
    const std::time_t now = std::time(nullptr);
    std::strftime(name, sizeof name, "%Y-%m-%d_%Hh%Mm%S", std::localtime(&now));
    std::string file = logs + "/" + name + (runs.size() > 1 || is_virtual ? "_" + std::to_string(k + 1) : std::string()) + ".json";
    std::string text = json::stringify(runs[k]);
    std::ofstream(file) << text;
    written.push_back({file, std::move(text)});
    std::printf("%s: kp %d, %s, %d readings\n", file.c_str(), static_cast<int>(runs[k]["kp"].as_number()), runs[k]["trajectory"].as_string().c_str(),
                static_cast<int>(runs[k]["entries"].size()));
  }
  if (!why.empty()) {
    std::fprintf(stderr, "kern_robotd --messfahrt: %s\n", why.c_str());
    return 1;
  }
  if (is_virtual) {
    // (the virtual servo answers on the wire as an HD-1910 does; it is not the motor's model - it
    // stands at its goal - so there is nothing to judge)
    std::printf("virtual servo: the drives are not held against the servo's model (kern_robotd --messfahrt-pruefen %s does it for real ones)\n", logs.c_str());
    return 0;
  }
  if (r.motor != "hd1910") return 0;   // (another servo: Kern has no model of it to hold the drives against)
  // The drive itself went well: its exit code stays 0 whatever the judgement says (--messfahrt-pruefen gives it).
  std::printf("holding the drives against the servo's model (a minute or two on the duck's board) ...\n");
  std::fflush(stdout);
  judge_drives(written, "hd1910");
  return 0;
}

/// One daemon has the duck: its state directory is one daemon's. The lock (flock on <state>/daemon.lock, held
/// for as long as the process lives - the kernel gives it back when the process ends, however it ends) holds
/// the pid of who has it. False: someone has it, `holder` its pid (0 when it does not say).
static bool take_the_duck(const std::string& state_dir, long& holder) {
  mkdirs(state_dir);
  const std::string path = state_dir + "/daemon.lock";
  const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  holder = 0;
  if (fd < 0) return true;   // (a state directory that cannot be written: the bus's own lock still holds)
  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    char text[32] = {};
    if (pread(fd, text, sizeof text - 1, 0) > 0) holder = std::atol(text);
    ::close(fd);
    return false;
  }
  const std::string pid = std::to_string(static_cast<long>(getpid())) + "\n";
  if (ftruncate(fd, 0) == 0 && pwrite(fd, pid.data(), pid.size(), 0) < 0) { /* the lock holds without its text */ }
  return true;   // (the descriptor stays open: it is the lock)
}

/// `kern_robotd --where [--conf FILE] [--state DIR]`: where this duck is reached - the links to open on a phone or
/// a computer - and whether its daemon runs. Reads the duck's settings (/etc/kern-robot.conf: as root, the key is
/// in there); starts nothing.
static int where(int argc, char** argv) {
  std::string conf = "/etc/kern-robot.conf", state = "/var/lib/kern-robot";
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::string(argv[i]) == "--conf") conf = argv[i + 1];
    if (std::string(argv[i]) == "--state") state = argv[i + 1];
  }
  std::map<std::string, std::string> set;
  std::string text;
  const bool read = read_file(conf, text);
  for (std::size_t at = 0; at < text.size();) {
    const std::size_t end = std::min(text.find('\n', at), text.size());
    const std::string line = text.substr(at, end - at);
    if (const std::size_t eq = line.find('='); eq != std::string::npos && line[0] != '#') set[line.substr(0, eq)] = line.substr(eq + 1);
    at = end + 1;
  }
  const std::string http = set.count("KERN_ROBOT_HTTP") ? set["KERN_ROBOT_HTTP"] : "8080", key = set["KERN_ROBOT_KEY"], address = set["KERN_ROBOT_ADDRESS"];
  char host[256] = "duck";
  gethostname(host, sizeof host - 1);
  long pid = 0;
  bool runs = false;
  if (const int fd = ::open((state + "/daemon.lock").c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
      runs = true;
      char t[32] = {};
      if (pread(fd, t, sizeof t - 1, 0) > 0) pid = std::atol(t);
    }
    ::close(fd);
  }
  const std::string tail = key.empty() ? "/" : "/#key=" + key;
  std::printf("The duck %s\n\n", host);
  if (runs) std::printf("  runs (pid %ld). It starts with the board; nothing is started by hand.\n\n", pid);
  else std::printf("  does NOT run.  Start it:  sudo systemctl start kern-robotd     (its log: journalctl -u kern-robotd -e)\n\n");
  std::printf("Open Kern Studio on it - on a phone or a computer:\n\n");
  if (!address.empty()) std::printf("  https://%s/\n      from anywhere, for the devices of your tailnet (Tailscale) - no key\n\n", address.c_str());
  bool any = false;
  for (const std::string& a : local_addresses()) {
    if (a.rfind("127.", 0) == 0 || a.rfind("100.", 0) == 0) continue;   // (itself; the tailnet's own address: the name above)
    std::printf("  http://%s:%s%s\n", a.c_str(), http.c_str(), tail.c_str());
    any = true;
  }
  std::printf("  http://%s.local:%s%s\n      in the same network%s\n", host, http.c_str(), tail.c_str(),
              key.empty() ? " - open: anyone in it can drive the duck. Secure it in Kern Studio (Roboter, Connection), or: sudo kern-duck key"
                          : " - the link carries this duck's key");
  if (!any) std::printf("      (the board has no address in a network yet)\n");
  if (!read) std::printf("\n(%s could not be read: run it as root - sudo kern-duck - to see the key in the links)\n", conf.c_str());
  return 0;
}

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--version") {
    std::printf("kern_robotd %d %s %s\n", kBuildVersion, *kBuildDate ? kBuildDate : "-", *kBuildSha ? kBuildSha : "-");
    return 0;
  }
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--where") return where(argc, argv);
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--messfahrt") {
      // The bench tool opens its own bus before the daemon parses its options.
      // An interlocked service must never reach that path.
      const char* conf = std::getenv("KERN_ROBOT_CONF");
      std::ifstream in(conf && *conf ? conf : "/etc/kern-robot.conf");
      std::string profile, uart;
      if (std::getenv("KERN_REQUIRE_INTERLOCK") ||
          (in && (!interlock::settings(in, profile, uart) || !profile.empty()))) return 4;
      return messfahrt(argc, argv);
    }
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--messfahrt-pruefen") return messfahrt_pruefen(argc, argv);
  Daemon d;
  // (from the environment - the service's EnvironmentFile -, not from the command line: a key there shows in the process list)
  if (const char* k = getenv("KERN_ROBOT_KEY")) d.key = k;
  if (const char* a = getenv("KERN_ROBOT_ADDRESS")) d.address = a;
  if (const char* f = getenv("KERN_ROBOT_CONF")) d.conf_path = f;
  if (const char* p = getenv("KERN_ROBOT_PAD")) d.js_device = p;
  int http_port = 8080;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--port") d.port_name = next();
    else if (a == "--virtual") d.is_virtual = true;
    else if (a == "--http") http_port = std::atoi(next().c_str());
    else if (a == "--policies") d.policies_dir = next();
    else if (a == "--ssh-user") d.ssh_user = next();
    else if (a == "--ssh-home") d.ssh_home = next();      // (default /home/<ssh-user>)
    else if (a == "--camera") d.camera_cmd = next();      // the still's command, its arguments separated by spaces
    else if (a == "--audio") d.audio_device = next();     // ALSA device for speaker and microphone
    else if (a == "--site") d.site = next();
    else if (a == "--https") d.https_port = std::atoi(next().c_str());   // -1: none
    else if (a == "--web") d.web = next();
    else if (a == "--state") d.state_dir = next();
    else if (a == "--calibration") { d.cal_path = next(); d.virtual_file = true; }
    else {
      // (which one, first: a unit or a drop-in written for another daemon's options is found by this line)
      if (a != "--help" && a != "-h") std::fprintf(stderr, "kern_robotd: unknown option %s\n", a.c_str());
      std::fprintf(stderr, "usage: kern_robotd [--port /dev/ttyUSB0 | --virtual] [--http 8080] [--https 8443] [--web dir] [--state dir] [--calibration file] [--policies dir] [--ssh-user radxa] [--camera cmd] [--audio dev] [--site url]\n");
      return 2;
    }
  }
  if (d.conf_path.empty()) d.conf_path = d.is_virtual ? d.state_dir + "/kern-robot.conf" : "/etc/kern-robot.conf";
  std::string path,configured;
  std::ifstream config(d.conf_path);
  if(config&&!interlock::settings(config,path,configured))return 4;
  const bool profile = !path.empty();
  d.interlocked = profile;
  if(std::getenv("KERN_REQUIRE_INTERLOCK")&&(!profile||d.conf_path!="/etc/kern-robot.conf"))return 4;
  if(profile){
    if(d.is_virtual||!interlock::load_profile(path.c_str()))return 4;
    if(d.port_name.empty())d.port_name=configured;
  }
  if (!getenv("KERN_ROBOT_KEY")) {
    // (a key made from the panel since the service read its environment, or a daemon that has no service)
    std::string text;
    read_file(d.conf_path, text);
    for (std::size_t at = 0; at < text.size();) {
      const std::size_t end = std::min(text.find('\n', at), text.size());
      if (text.compare(at, 15, "KERN_ROBOT_KEY=") == 0) d.key = text.substr(at + 15, end - at - 15);
      at = end + 1;
    }
  }
  if (long holder = 0; !take_the_duck(d.state_dir, holder)) {
    std::fprintf(stderr,
                 "kern_robotd: this duck's daemon is running already%s.\n"
                 "  One daemon has the duck, and it starts with the board (the service kern-robotd): there is nothing to start by hand.\n"
                 "  Is it up?    sudo systemctl status kern-robotd\n"
                 "  Restart it:  sudo systemctl restart kern-robotd\n"
                 "  Its log:     journalctl -u kern-robotd -f\n",
                 holder > 0 ? (" (pid " + std::to_string(holder) + ")").c_str() : "");
    return 3;
  }
  // (a set-up of the access that an earlier daemon started and did not see end - it ended with that daemon)
  if (d.access_busy()) {
    const std::string log_path = d.state_dir + "/access.log";
    write_file_atomic(log_path, robotd_system::slurp(log_path) + "\nthe duck's daemon was restarted meanwhile\nKERN-ACCESS-DONE 1\n");
  }
  if (d.is_virtual) {
    d.virt = std::make_unique<VirtualBus>(Span<const u8>(kJointIds), true);
    d.virt->latency_ms = 1.5;   // a round trip on the real bus (URT-2): 1-2 ms
    const f64 gyro[3] = {0, 0, 0}, q[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
    d.virt->imu()->set(gyro, q, 1);
    // (the virtual duck's board as one of the real ones - tests, a dry run: KERN_VIRTUAL_IMU=first is the FT6 board as
    // its firmware's source has it (VirtualImu::be_ft6: answers only as the sync read's first id, samples by the
    // clock, says itself when its sample is old), =last the replica's firmware, which does not answer first)
    if (const char* place = getenv("KERN_VIRTUAL_IMU")) {
      if (std::string(place) == "first") d.virt->imu()->be_ft6();
      else d.virt->imu()->answers = std::string(place) == "last" ? VirtualImu::Answers::not_first : VirtualImu::Answers::anywhere;
    }
    d.wire = d.virt.get();
    d.port_name = "virtual";
  } else {
    if (profile) {
      // Resolve device aliases too. ttyS2 is reserved even if a profile is misconfigured.
      struct stat port{}, console{};
      if (d.port_name != configured || stat(configured.c_str(), &port) || !S_ISCHR(port.st_mode)) return 4;
      for (const char* reserved : {interlock::cfg.console.c_str(), "/dev/ttyS2"}) {
        if (configured == reserved || (!stat(reserved, &console) && port.st_rdev == console.st_rdev)) return 4;
      }
    }
    if (d.port_name.empty()) d.port_name = "/dev/ttyUSB0";
    std::string why;
    if (!d.serial.open_port(d.port_name, why)) { std::fprintf(stderr, "kern_robotd: %s\n", why.c_str()); return 1; }
    d.wire = &d.serial;
  }
  d.bus = std::make_unique<Bus>(*d.wire);
  d.ops = std::make_unique<ServoOps>(*d.bus);
  if (!profile) d.middles_recover();
  d.brought_by_update = d.updating();
  d.load_calibration();
  d.load_motions();
  std::printf("kern_robotd: %d networks of the policy set (%s)\n", d.load_policies(), d.policies_dir.c_str());
  if (!d.is_virtual) d.ops->read_phase(kJointIds[0]);
  d.find_imu();
  return d.run(http_port);
}
