// The IMU board's firmware (its real protocol.c and control_table.c, compiled for the host) on one bus with
// Kern's HD-1910 servos (VirtualBus), mastered by Kern's Bus and read by Kern's Robot - the bus the duck has:
// the board listens to the servos' answers and takes its turn after them (protocol spec sec. 5).
//   kern/firmware/imu_board/host/run.sh
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include "board.h"
#include "control_table.h"
#include "imu.h"
#include "protocol.h"
}
#include "kern/robot/robot.h"

// the board around the firmware's protocol: its clock and its IMU, as the firmware's own host shim has them
board_diagnostics_t board_diagnostics;
static imu_snapshot_t g_snapshot;
static uint32_t g_millis;
extern "C" uint32_t board_millis(void) { return g_millis; }
extern "C" void imu_get_snapshot(imu_snapshot_t* out) { *out = g_snapshot; }
extern "C" void imu_request_reinit(void) {}

namespace {
using namespace kern;
using namespace kern::robot;
int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

struct Firmware {
  proto_context ctx;
  std::vector<u8> sent;
  static void capture(void* user, const uint8_t* p, uint16_t n) {
    Firmware* f = static_cast<Firmware*>(user);
    f->sent.assign(p, p + n);
  }
};
Firmware* g_fw = nullptr;
uint8_t read_table(void* user, uint16_t address, uint16_t length, uint8_t* out) { return control_table_read(&g_fw->ctx, address, length, out); }

/// The half-duplex bus at 1 Mbit/s: every byte the master sends and every answer of a servo passes the
/// board's receiver (10 us a byte); the board answers when its protocol says it is its turn.
class SharedBus : public Transport {
 public:
  VirtualBus servos;
  Firmware fw;
  u32 t_us = 1000;
  std::vector<u8> rx;
  explicit SharedBus(Span<const u8> ids) : servos(ids) {
    g_fw = &fw;
    proto_init(&fw.ctx, read_table, &Firmware::capture, &fw);
  }
  void reset_input() override { rx.clear(); servos.reset_input(); }
  void feed(Span<const u8> bytes) { for (u8 b : bytes) { proto_feed(&fw.ctx, b, t_us); t_us += 10; } }
  void write(Span<const u8> bytes) override {
    feed(bytes);
    servos.write(bytes);
    u8 buf[4096];
    const i32 n = servos.read(buf, sizeof buf, 0);
    if (n > 0) { t_us += 50; feed(Span<const u8>(buf, static_cast<std::size_t>(n))); rx.insert(rx.end(), buf, buf + n); }
    // the board's turn: poll its protocol as its main loop does, up to its transaction timeout
    fw.sent.clear();
    for (u32 k = 0; k < 3000 && fw.sent.empty(); ++k) {
      proto_poll(&fw.ctx, t_us);
      if (fw.ctx.pending == PROTO_IDLE && fw.sent.empty() && k > 300) break;
      t_us += 10;
    }
    if (!fw.sent.empty()) { rx.insert(rx.end(), fw.sent.begin(), fw.sent.end()); t_us += 10 * static_cast<u32>(fw.sent.size()); }
    g_millis = t_us / 1000;
  }
  i32 read(u8* out, i32 n, i32) override {
    const i32 k = std::min<i32>(n, static_cast<i32>(rx.size()));
    std::memcpy(out, rx.data(), static_cast<std::size_t>(k));
    rx.erase(rx.begin(), rx.begin() + k);
    return k;
  }
  void sleep_ms(f64 ms) override { t_us += static_cast<u32>(ms * 1000); }
  f64 now_ms() override { return t_us / 1000.0; }
};
}  // namespace

int main() {
  // the sensor's state: upright under Pollen's default mount (the chip reads the mount), turning at -1000 counts
  std::memset(&g_snapshot, 0, sizeof g_snapshot);
  g_snapshot.ready = g_snapshot.configured = 1;
  g_snapshot.who_am_i = 0x70;
  g_snapshot.gyro[0] = -1000;
  const f64 mount[4] = {0.70710678118654752440, 0, 0.70710678118654752440, 0};
  g_snapshot.quat_fp16[0] = f64_to_half(mount[1]);
  g_snapshot.quat_fp16[1] = f64_to_half(mount[2]);
  g_snapshot.quat_fp16[2] = f64_to_half(mount[3]);
  g_snapshot.sample_count = 1;

  SharedBus wire{Span<const u8>(kJointIds)};
  Bus bus(wire);
  // the board answers Kern's ping and read as a device of the bus (id 200, model 0x4D44, firmware 0.2)
  CHECK(bus.ping(kImuId) == 0);
  Reply v = bus.read(kImuId, 0, 5);
  CHECK(v.ok() && v.params[0] == PROTO_FW_MAJOR && v.params[1] == PROTO_FW_MINOR && (v.params[3] | v.params[4] << 8) == PROTO_MODEL_NUMBER);
  // Kern's search of the bus finds the 15 servos and the board, and knows the board for what it is
  ServoOps ops(bus);
  std::vector<Found> found = ops.find(0, 253);
  CHECK(found.size() == 16);
  CHECK(!found.empty() && found.back().id == kImuId && found.back().imu && found.back().versions);
  // Kern's tick: one sync read, the 15 servos then the board - 500 ticks, the board on its turn every time
  Robot robot(bus, Calibration::factory());
  Sensors s;
  i32 good = 0;
  for (i32 tick = 0; tick < 500; ++tick) {
    g_snapshot.sample_count += 4;   // the SFLP at 240 Hz between two 50 Hz ticks
    if (robot.read(s) && s.imu_ok) ++good;
  }
  std::printf("  500 ticks: %d with every servo and the board; board: %u answers, %u cancelled, %u slots skipped, %u checksum errors\n", good,
              g_fw->ctx.tx_packets, g_fw->ctx.cancelled_replies, g_fw->ctx.skipped_slots, g_fw->ctx.crc_errors);
  CHECK(good == 500);
  CHECK(g_fw->ctx.cancelled_replies == 0 && g_fw->ctx.crc_errors == 0);
  CHECK(robot.imu().ready());
  CHECK(std::fabs(s.imu.gravity[2] + 1) < 1e-3 && std::fabs(s.imu.gravity[0]) < 1e-3);
  const f64 gyro = std::sqrt(s.imu.gyro[0] * s.imu.gyro[0] + s.imu.gyro[1] * s.imu.gyro[1] + s.imu.gyro[2] * s.imu.gyro[2]);
  CHECK(std::fabs(gyro - 1000 * 0.0175 * 3.14159265358979323846 / 180) < 1e-9);
  // REBOOT 0x08: no answer, the firmware asks its main loop for the reset (sec. 8)
  bus.reboot(kImuId);
  CHECK(g_fw->ctx.reboot_requested);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
