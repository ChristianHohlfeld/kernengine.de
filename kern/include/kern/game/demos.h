// Built-in levels: templates for File > New and the example scenes.
#pragma once

#include "kern/core/base.h"
#include "kern/game/level.h"
#include <string_view>

namespace kern::game {

/// Orb Run as a level: procedural city with traffic, a Box3D hover car with a
/// chase camera, 24 energy orbs to collect, day turning into night.
Level orb_run_level();
/// Every joint type and body motion in one place: stacks, a pendulum, a
/// hinged door, a breakable rope bridge, a motorised turntable, a slider
/// lift, a self-driving car on wheel joints, and a rolling ball to play with.
Level physics_lab_level();
/// First-person shooter range: a replicated Soldier (rifle, health, respawn),
/// target dummies at 10-60 m, cover, crates to shoot around, a tower to climb.
/// Score 150 points to win; works as is with several players.
Level shooting_range_level();
/// Micro Duck (the walking robot, autonomous) in a room at its scale with furniture and a ball;
/// the level blueprint quacks when its head camera sees the ball.
Level micro_duck_level();
/// A floor, daylight and nothing else.
Level basic_level();
/// Nothing at all.
Level empty_level();

/// The built-in levels as File > New offers them, in its order: the id a command names ("microDuck"), the card's label
/// and line, and the level. What the editor shows and what its build compiles the Blueprints of
/// (kern/tools/template_levels.cpp: their classes ship beside the editor, so Play starts at once) is this one list.
struct LevelTemplate {
  const char* id;
  const char* label;
  const char* help;
  Level (*make)();
};
Span<const LevelTemplate> level_templates();
/// The template of that id; an unknown id is the Basic level.
Level template_level(std::string_view id);

}  // namespace kern::game
