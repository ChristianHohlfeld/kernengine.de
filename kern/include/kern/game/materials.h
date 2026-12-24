// The standard materials: looks to put on a mesh - metals, plastics, building and natural surfaces, glass, lights.
// Each is a setting of what the renderer's material has (MaterialDesc: base colour, roughness, metalness, emission,
// opacity); none brings a texture - a surface's relief and grain (normal and roughness maps) are not part of a
// material yet. Kern Studio's Content Drawer shows them (Materials), dragged onto an actor or put on the selection.
#pragma once

#include "kern/core/base.h"
#include "kern/game/level.h"
#include <string_view>

namespace kern::game {

struct MaterialPreset {
  const char* id;      // "gold"
  const char* label;   // "Gold"
  const char* group;   // "Metals"
  MaterialDesc look;
};

/// All of them, in the order the Content Drawer shows: by group, a group's from light to dark or by hue.
Span<const MaterialPreset> material_presets();
const MaterialPreset* material_preset(std::string_view id);
/// Puts a look on a material: its colour, roughness, metalness, emission, opacity and unlit; its texture goes (a look
/// is the whole surface). What belongs to the object rather than its surface stays: shadow casting, two sides, tiling.
void apply_material(MaterialDesc& to, const MaterialDesc& look);

}  // namespace kern::game
