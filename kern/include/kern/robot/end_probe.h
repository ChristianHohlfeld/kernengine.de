// Where a duck's joints really stand, found at the ends its own parts give them (docs/selbstkalibrierung.md).
//
// Every joint that can be found so is pressed gently against a place where two printed parts touch, with the other
// joints held so that this place does not depend on them (measured on the parts' meshes, tools/referenz/anschlaege.py).
// What is known beforehand - the calibration file - says where that place is, give or take; a joint never goes further
// than where it can be at most. Nothing is turned round to look for an end: a joint that has none is not moved (the
// head's turn and tilt, the hips' turn).
//
// The same moves drive the simulated duck (lehrer/nullpunkte.h) and the real one (kern_robotd), at 50 Hz.
#pragma once

#include "kern/core/base.h"

namespace kern::robot {

constexpr i32 kEndJoints = 14;   // the model's joints: legs 0-4 and 9-13, neck and head 5-8

class EndProbe {
 public:
  /// One place where parts touch: joint `joint` moving `way` stands at `angle` (rad, the model's), with up to two
  /// others at theirs. The rest of the duck is straight: every joint at 0.
  struct End {
    i32 joint, way;
    f32 angle;
    i32 with[2];
    f32 at[2];
  };
  static constexpr i32 kEnds = 14;
  static const End kEnd[kEnds];
  /// The goal runs at most this far ahead of the reading (rad): the force. An end is pressed twice, the second time
  /// harder: parts that touch stay where they are, a cable or a hand gives way.
  static constexpr f32 kLeads[2] = {0.35f, 0.50f};
  static constexpr f32 kGives = 0.026f;    // 1.5 degrees: more between the two, and it was no end
  static constexpr f32 kAgree = 0.035f;    // 2 degrees between the errors a joint's two ends give

  enum class Result : u8 {
    kept,       // not moved: nothing ends its travel where it could be used
    open,       // not measured yet
    good,
    gave_way,   // it stood, but pressed harder it went on: no part, something soft
    disagree,   // its two ends say different things: the parts are not the model's, or something was in the way
    missed,     // no end up to where it can be at most
  };

  /// `present`: the joints as reported. `error`: how far each is off as far as is known (reported less true; 0: as the
  /// calibration file has it), `within`: how sure that is (rad).
  void begin(const f32 present[kEndJoints], const f32 error[kEndJoints], const f32 within[kEndJoints]);
  /// One tick: reported in, goals out. False: done, or a joint left its bounds (out()).
  bool tick(const f32 reported[kEndJoints], f32 goal[kEndJoints]);

  i32 joint() const { return end_ < kEnds && !done_ ? kEnd[end_].joint : -1; }
  f32 progress() const { return done_ ? 1.0f : static_cast<f32>(end_ * 2 + press_) / (2.0f * kEnds); }
  /// Both legs say the same of a joint that has one end only: their parts end elsewhere than Pollen's, it is not their
  /// zeros. (Mirrored, more than kTwins, and alike to kGives: two horns put on by hand are not that alike.)
  bool twins(i32& left) const;
  static constexpr f32 kTwins = 0.052f;    // 3 degrees
  Result result(i32 j) const { return result_[j]; }
  f32 error(i32 j) const { return error_[j]; }
  /// What the ends said, each for itself (rad; reported less where the parts touch in the model). `found` false: missed.
  struct Seen { bool found = false; f32 reported[2] = {}, error = 0; };
  const Seen& seen(i32 end) const { return seen_[end]; }
  bool all_good() const;

  /// The furthest a joint may be reported at, and the furthest goal it is given: the daemon holds every goal to it.
  f32 least(i32 j) const { return least_[j]; }
  f32 most(i32 j) const { return most_[j]; }

 private:
  enum class Phase : u8 { pose, press, back };
  void next();
  void finish(i32 j);
  f32 goal_[kEndJoints] = {}, error_[kEndJoints] = {}, within_[kEndJoints] = {}, least_[kEndJoints] = {}, most_[kEndJoints] = {};
  Result result_[kEndJoints] = {};
  Seen seen_[kEnds];
  f32 mark_ = 0, sum_ = 0;
  i32 end_ = 0, press_ = 0, ticks_ = 0, still_ = 0;
  Phase phase_ = Phase::pose;
  bool done_ = true;
};

/// Where the parts end each joint, for the ducks of the tests and studies (rad; the head's turn: nowhere, as far as a
/// hinge goes; the hips' swing with the leg bent as the probe bends it).
extern const f32 kPartsLow[kEndJoints], kPartsHigh[kEndJoints];

}  // namespace kern::robot
