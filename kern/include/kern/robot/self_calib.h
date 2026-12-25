// A duck finds its own joint zeros and how its IMU is mounted (docs/selbstkalibrierung.md).
//
// The servos report against their own zeros, so they cannot say what is wrong with them. Two things about the duck
// are known without them: where each joint's travel ends (its stop, or the duck's own body in the way) and where
// down is. StopProbe presses one joint after the other gently against both ends of its travel, lying on its back;
// mount_from_gravity turns gravity, read lying on its back and standing, into the IMU's mounting.
//
// StopProbe is the one description of the moves: the simulated duck (lehrer/nullpunkte.h, where the expected ends
// come from) and the real one (kern_robotd) are both driven by it, tick by tick at 50 Hz.
#pragma once

#include <string>

#include "kern/core/base.h"

namespace kern::robot {

constexpr i32 kProbeJoints = 14;  // the model's joints (without the beak): legs 0-4 and 9-13, neck and head 5-8

/// What the simulated duck measures (rad, the model's angles): the ends of each joint's travel by these very moves
/// with every zero right, how its joints lie at rest on its back, and gravity in the trunk's frame lying there and
/// standing in the home pose. Written by kern_lehrer --nullpunkte-tabelle; the test
/// lehrer_self_calibration_table_is_the_models holds it against the model.
struct StopTable {
  f32 low[kProbeJoints], high[kProbeJoints], rest[kProbeJoints];
  f32 gravity_back[3], gravity_standing[3];
};
extern const StopTable kStopTable;

class StopProbe {
 public:
  /// How far a joint's goal may run ahead of its reading (rad). The servo pushes in proportion to that distance,
  /// so this is the force, whatever stands in the way. Every joint is tried gently first; only one whose ends do
  /// not agree - it hung in its friction, or could not lift what it carries (the neck: the head) - is tried again
  /// with more, up to the last. Measured on the simulated duck: docs/selbstkalibrierung.md.
  static constexpr i32 kPasses = 5;
  static constexpr f32 kLeads[kPasses] = {0.35f, 0.35f, 0.45f, 0.55f, 0.65f};
  /// The two ends of a joint may disagree about its zero by this much; more, and they are not the model's ends.
  static constexpr f32 kAgree = 0.035f;  // 2 degrees
  enum class Result : u8 { open, good, disagree, no_end, kept };

  /// `present`: the joints as reported now. `probed`: which joints to move against their ends (the others hold
  /// still, their result is `kept`). `held`: where those are held (as reported; none: where they are) - they go
  /// there first: with the head turned aside the neck's ends are not the model's.
  void begin(const f32 present[kProbeJoints], const bool probed[kProbeJoints], const StopTable& table = kStopTable, const f32* held = nullptr);
  /// One tick: the joints as reported in, what they are told out (both in what the servos understand: the angle
  /// plus its error). False: done - every joint at rest, the goals hold it there.
  bool tick(const f32 reported[kProbeJoints], f32 goal[kProbeJoints]);

  /// Joint `j`'s servo counts from another middle now: everything reported of it is `by` rad more than before.
  void shift(i32 j, f32 by);

  i32 joint() const { return joint_; }           // which one moves (-1: none)
  f32 progress() const;                          // 0..1
  Result result(i32 j) const { return result_[j]; }
  f32 error(i32 j) const { return error_[j]; }   // rad: reported less true
  f32 mismatch(i32 j) const { return mismatch_[j]; }
  f32 low(i32 j) const { return low_[j]; }       // as reported
  f32 high(i32 j) const { return high_[j]; }
  bool all_good() const;

 private:
  enum class Phase : u8 { settle, to_low, to_high, back, done };
  void next_joint();
  bool press(f32 reported, f32 way, f32& end);
  StopTable table_{};
  bool probed_[kProbeJoints] = {};
  f32 goal_[kProbeJoints] = {}, held_[kProbeJoints] = {}, error_[kProbeJoints] = {}, mismatch_[kProbeJoints] = {}, low_[kProbeJoints] = {}, high_[kProbeJoints] = {};
  Result result_[kProbeJoints] = {};
  f32 mark_ = 0, sum_ = 0;
  i32 joint_ = -1, pass_ = 0, ticks_ = 0, still_ = 0, steps_ = 0, all_ = 1;
  bool missed_ = false;
  Phase phase_ = Phase::done;
};

/// The IMU's mounting (sensor -> trunk, [w x y z]) from gravity as read through the present mounting `old_mount`,
/// lying on its back and standing. `off_deg`: how far the angle between the two readings is from the model's (a
/// check: no mounting changes that angle). False: the two readings are not two attitudes.
bool mount_from_gravity(const f64 back[3], const f64 standing[3], const StopTable& table, const f64 old_mount[4], f64 mount[4], f64& off_deg);

}  // namespace kern::robot
