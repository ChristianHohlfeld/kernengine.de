// The real robot beside its simulation: the Micro Duck's digital twin, live.
//
// kern_robotd sends every control tick of the real duck (op "twin"): what it measured - joints, their
// speeds, attitude, gyro - and what its servos were told. A Twin shows the real duck as a figure, set
// where the measurements have it, and runs its ghost: the simulated duck, told the same commands and
// put into the real duck's body at the start of every window (GameWorld::set_walker_body). What the
// ghost does differently until the next window is what the simulation has wrong; a Twin keeps that
// difference per joint and per axis, by how many ticks the ghost had run on its own.
//
// Where the real duck is in the room it does not measure. Until a camera says (docs/roboter.md,
// "Zwilling"), it is where its resting point was plus how that point moved under it
// (GameWorld::walker_support): right while something of it rests on the floor without sliding.
#pragma once

#include <string>
#include <vector>

#include "kern/game/runtime.h"

namespace kern::game {

/// One control tick of the real robot, as its daemon sends it.
struct TwinTick {
  u32 tick = 0;                         // the daemon's count; a gap is a tick that did not arrive
  f32 joint[14] = {}, speed[14] = {};   // the model's 14 joints: MJCF angles (rad), rad/s
  f32 target[14] = {};                  // what the servos were told (rad)
  f32 gain = 1;                         // their P as a share of the running one
  Quat attitude;                        // trunk -> world
  Vec3 gyro;                            // trunk frame, rad/s
};

/// How far the ghost was from the real robot after `ticks` ticks on its own: ghost minus real, over
/// all windows. Mean (which way the simulation is wrong), root mean square and the largest.
struct TwinSpread {
  f32 mean = 0, rms = 0, most = 0;
};
struct TwinDifference {
  i32 ticks = 0;            // ... on its own since it was put into the real body
  i32 windows = 0;          // how many windows reached this far
  TwinSpread joint[14];     // rad
  TwinSpread tilt[3];       // roll, pitch, yaw of the ghost against the real trunk, in the real trunk's frame (rad)
  TwinSpread gyro[3];       // rad/s, each in its own trunk's frame
  TwinSpread place[3];      // m, world: against where the real duck is by its support
};

class Twin {
 public:
  static constexpr i32 kWindow = 25;     // control ticks the ghost runs on its own: half a second
  static constexpr i32 kLongestWindow = 500;

  /// The twin's level: the ground the duck's networks train on, the real duck's figure and its ghost,
  /// half transparent. `servos`: the robot ("hd1910", "xl330": its servo model); `robot_mass`: what it
  /// weighs (kg; 0: as its servo model has it).
  static Level stage(const std::string& servos, f32 robot_mass, ActorId& figure, ActorId& ghost);

  /// `world` runs stage()'s level (started, simulating); from here on only tick() moves it.
  bool begin(GameWorld& world, ActorId figure, ActorId ghost, i32 window = kWindow);
  bool running() const { return world_ != nullptr; }
  void end();

  /// One tick of the real robot: its figure goes where it is, the ghost is measured against it, put
  /// into its body when a window ends (or a tick was lost), told what the robot's servos were told,
  /// and the world moves one control tick. False for a tick that is not all numbers.
  bool tick(const TwinTick& t);

  /// The difference by ticks on its own: [0] after one tick ... [window - 1] after a whole window.
  std::vector<TwinDifference> differences() const;
  /// The last window, tick by tick: what the panel draws. Row h: the ghost minus the real robot after
  /// h + 1 ticks - 14 joints, 3 tilt, 3 place.
  const std::vector<std::vector<f32>>& last_window() const { return last_; }
  i32 window() const { return window_; }
  i32 windows() const { return windows_; }
  i32 ticks() const { return ticks_; }
  i32 lost() const { return lost_; }
  /// Where the real duck is by its support (the figure's trunk), and the ghost.
  const GameWorld::WalkerBody& real() const { return real_; }
  /// Forgets the differences (the place stays).
  void clear();

 private:
  static constexpr i32 kValues = 14 + 3 + 3 + 3;
  struct Sum { f64 sum = 0, squares = 0; f32 most = 0; };
  GameWorld* world_ = nullptr;
  ActorId figure_ = 0, ghost_ = 0;
  i32 window_ = kWindow;
  i32 since_ = -1;           // ticks the ghost has run since it was put into the real body; -1: not yet
  i32 windows_ = 0, ticks_ = 0, lost_ = 0;
  u32 last_tick_ = 0;
  bool placed_ = false;
  i32 support_ = -1;         // the point the real duck rested on a tick ago ...
  Vec3 resting_;             // ... and where that was
  GameWorld::WalkerBody real_;
  std::vector<std::vector<Sum>> sums_;   // [ticks on its own - 1][value]
  std::vector<i32> reached_;
  std::vector<std::vector<f32>> last_, current_;
};

}  // namespace kern::game
