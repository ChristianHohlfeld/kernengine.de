#include "kern/robot/robot.h"
#include "motion_interlock.h"
#include <cassert>
#include <iostream>
using namespace kern;
using namespace kern::robot;
// Use the same on-disk contract and datagrams as the service. Synthetic ticks
// make the dwell test independent of how fast the CI runner schedules us.
static void supervisor(const std::string& dir) {
  namespace gate = interlock;
  const std::string socket_path = dir + "/status";
  gate::cfg.permit = dir + "/permit";
  gate::cfg.pose = dir + "/pose";
  {
    std::ofstream pose(gate::cfg.pose);
    pose << gate::cfg.fmt << " 1023 .15 .10\n1 0 0 0\n";
    for (int id : gate::ids)
      pose << id << " 0 0\n";
  }
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  assert(socket_path.size() < sizeof address.sun_path);
  std::strcpy(address.sun_path, socket_path.c_str());
  int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  assert(fd >= 0 && bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0);
  assert(setenv("NOTIFY_SOCKET", socket_path.c_str(), 1) == 0);
  auto message = [&]() {
    char buf[256];
    auto n = recv(fd, buf, sizeof buf, 0);
    assert(n > 0);
    return std::string(buf, n);
  };
  auto permit = [&](std::string mode, double dt, std::string arg = "") {
    std::ofstream f(gate::cfg.permit);
    f.precision(17);
    f << mode << ' ' << gate::now() + dt << ' ' << arg << '\n';
  };
  Sensors s{};
  s.imu_ok = true;
  for (int i = 0; i < kJoints; ++i) {
    s.joint_ok[i] = true;
    s.volts[i] = 7.1;
    s.temp[i] = 25;
  }
  gate::Controller c;
  assert(!c.init());
  permit("RUN", -1);
  assert(!c.init());
  permit("EXIT", .6, std::to_string(gate::now() + 5));
  assert(!c.init() && !c.arm(s));
  permit("RUN", .6);
  assert(c.init() && c.arm(s));
  assert(c.tick(s, gate::read_gate(), gate::now()) == gate::run);
  assert(c.done(gate::run));
  assert(message() == "STATUS=M17_RUN\nREADY=1");
  assert(message() == "WATCHDOG=1");
  const std::string tag = "0123456789abcdef";
  permit("SIT", .6, tag);
  assert(!c.arm(s) && !c.live(gate::run));
  auto p = gate::read_gate();
  double t = gate::now() - .4;
  c.last = 0;
  for (int i = 0; i <= 20; ++i)
    assert(c.tick(s, p, t + i * .02) == gate::sit);
  assert(c.seated && c.done(gate::sit));
  assert(message() == "STATUS=M17_SEATED_" + tag);
  permit("SIT", .6, "1111111111111111");
  assert(c.tick(s, gate::read_gate(), t + .42) == gate::sit && !c.seated);
  permit("RUN", .6);
  assert(c.tick(s, gate::read_gate(), t + .44) == gate::sit);
  assert(unlink(gate::cfg.permit.c_str()) == 0);
  assert(!c.live(gate::sit) && !c.done(gate::sit));
  assert(c.tick(s, gate::read_gate(), t + .46) == gate::stop);
  close(fd);
  std::puts("PASS supervisor files, READY, watchdog, seating acknowledgement, nonce, revocation");
}

int main(int argc, char** argv) {
  assert(argc == 4);
  std::string path, uart;
  auto parse = [&](std::string text) {
    std::istringstream f(text);
    return interlock::settings(f, path, uart);
  };
  std::string a = "KERN_INTERLOCK_PROFILE=/etc/robot.profile\n", b = "KERN_INTERLOCK_UART=/dev/ttyS1\n";
  assert(parse("# no profile") && path.empty() && uart.empty());
  assert(!parse(a) && !parse(b) && !parse(a + a + b) && !parse(" " + a + b) && !parse(a + "KERN_INTERLOCK_UART=../x"));
  assert(parse(a + b) && path == "/etc/robot.profile" && uart == "/dev/ttyS1");
  interlock::Controller ct;
  assert(!ct.accept(interlock::sit, interlock::now(), false, 1, 1, 0));
  assert(!ct.accept(interlock::depart, interlock::now(), true, 1, 1, 1));
  assert(!ct.accept(interlock::run, interlock::now(), false, NAN, 0, 0));
  assert(ct.accept(interlock::run, interlock::now(), true, 1, -1, .1));
  assert(ct.command(interlock::run) && ct.direct && ct.axis[0] == .30 && ct.axis[1] == -.30 && ct.axis[2] == .1);
  ct.expires = interlock::now() - 1;
  assert(ct.command(interlock::run) && !ct.direct && ct.axis[0] == 0 && ct.axis[1] == 0);
  assert(ct.accept(interlock::run, interlock::now(), false, .1, .2, 0));
  assert(ct.command(interlock::sit) && ct.axis[0] == 0);
  ct.fault = 1;
  assert(!ct.accept(interlock::run, interlock::now(), true, 0, 0, 1));
  std::puts("PASS Studio accept / clip / expiry / revocation / NaN / EXIT / SIT");
  int legs = 0;
  for (int i = 0; i < kJoints; i++)
    legs += interlock::leg(i);
  assert(legs == 10);
  std::puts("PASS config, model leg mask, duplicate rejection");
  assert(!interlock::load_profile("/does/not/exist"));
  assert(!interlock::load_profile(argv[2]));
  assert(interlock::load_profile(argv[1]));
  supervisor(argv[3]);
  {
    double x[15] = {};
    x[7] = 3;
    x[8] = -1;
    x[9] = 1;
    x[12] = 1.5;
    assert(interlock::limit(x) && x[5] > .296 && x[6] > .244 && x[7] < .524 && x[8] > -.07 && x[9] < .175 &&
           x[12] == 1.5);
    x[5] = NAN;
    assert(!interlock::limit(x));
    std::cout << "PASS 5 profile limits and NaN fail-closed\n";
  }
  for (int i = 0; i < 15; i++)
    assert(interlock::ids[i] == kJointIds[i]);
  std::cout << "PASS profile, invalid and missing files, joint order\n";
  for (bool first : {true, false}) {
    VirtualBus v(Span<const u8>(kJointIds), true);
    Bus b(v);
    Robot r(b, Calibration::factory());
    if (first)
      v.imu()->be_ft6();
    else
      v.imu()->answers = VirtualImu::Answers::not_first;
    const double w[] = {0, 0, 0}, q[] = {.707106781, 0, -.707106781, 0};
    v.imu()->set(w, q, 1);
    r.set_imu_place(first ? ImuPlace::first : ImuPlace::last);
    for (auto& dev : v.servos()) {
      dev.r[62] = 72;
      dev.r[63] = 28;
    }
    Sensors s;
    for (int j = 0; j < 40; j++) {
      v.sleep_ms(20);
      if (!r.read(s)) {
        std::cerr << first << " frame " << j << " " << r.imu().refused() << "\n";
        return 1;
      }
    }
    assert(r.imu().ready());
    for (int i = 0; i < 15; i++)
      assert(s.joint_ok[i] && s.temp[i] == 28 && s.raw[i].temp == 28 && s.raw[i].volt == s.volts[i] &&
             std::abs(s.volts[i] - 7.2) < .01);
    interlock::Controller c;
    for (int i = 0; i < 4; i++)
      c.q[i] = s.imu.quat[i];
    for (int i = 0; i < 15; i++)
      c.seat[i] = s.positions[i];
    double t = 20;
    auto step = [&](interlock::Permit p) {
      t += .02;
      return c.tick(s, p, t);
    };
    {
      auto sample = s;
      auto probe = c;
      sample.volts[11] = 8.5;
      assert(probe.tick(sample, {interlock::run}, t + .02) == interlock::sit);
    }
    assert(step({interlock::depart}) == interlock::depart);
    for (double val : {8.4, 8.4, 7.2, 5.4, 5.4, 7.2, 8.4, 8.4}) {
      s.volts[11] = val;
      assert(step({interlock::run}) == interlock::run);
    }
    assert(step({interlock::run}) == interlock::sit && c.fault == 11);
    s.volts[11] = 7.1;
    s.load[0] = 170;
    interlock::Permit request{interlock::sit, "abcd123456789abc"};
    for (int i = 0; i < 25; i++)
      assert(step(request) == interlock::sit && !c.seated);
    s.load[0] = 0;
    for (int i = 0; i < 25; i++)
      assert(step(request) == interlock::sit);
    assert(c.seated);
    request.tag = "abcdef0123456789";
    assert(step(request) == interlock::sit && !c.seated);
    s.temp[0] = 70;
    assert(step({interlock::run}) == interlock::stop);
    std::cout << "PASS Kern SyncRead 15 + IMU 200, first=" << first << ", SIT and nonce\n";
  }
  for (auto line : {"RUN 2.8", "RUN 2", "SIT 2.6 abc", "EXIT 2.5 18", "RUN 2.1 tail"}) {
    std::istringstream f(line);
    assert(interlock::parse(f, 2).m == interlock::stop);
  }
  std::istringstream f("EXIT 2.6 1.9");
  assert(interlock::parse(f, 2).m == interlock::sit);
}
