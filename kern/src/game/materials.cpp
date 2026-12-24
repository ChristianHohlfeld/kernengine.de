#include "kern/game/materials.h"

#include <cmath>
#include <vector>

namespace kern::game {

namespace {

// (a base colour given as measured, linear, to the material's sRGB)
f32 to_srgb(f32 x) { return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f; }

MaterialDesc metal(f32 r, f32 g, f32 b, f32 roughness) {
  MaterialDesc m;
  m.color = {to_srgb(r), to_srgb(g), to_srgb(b)};
  m.metalness = 1;
  m.roughness = roughness;
  return m;
}

// (a surface that is no metal: its albedo, linear, as one grey or a colour)
MaterialDesc surface(f32 r, f32 g, f32 b, f32 roughness) {
  MaterialDesc m;
  m.color = {to_srgb(r), to_srgb(g), to_srgb(b)};
  m.roughness = roughness;
  return m;
}

// (a colour as one picks it, sRGB)
MaterialDesc painted(u32 rgb, f32 roughness) {
  MaterialDesc m;
  m.color = {static_cast<f32>(rgb >> 16 & 255) / 255, static_cast<f32>(rgb >> 8 & 255) / 255, static_cast<f32>(rgb & 255) / 255};
  m.roughness = roughness;
  return m;
}

MaterialDesc glass(u32 rgb, f32 opacity) {
  MaterialDesc m = painted(rgb, 0.05f);
  m.opacity = opacity;
  return m;
}

MaterialDesc light(u32 rgb, f32 strength) {
  MaterialDesc m = painted(rgb, 0.5f);
  m.emissive = m.color;
  m.emissive_strength = strength;
  return m;
}

std::vector<MaterialPreset> all() {
  return {
      // Metals: the measured base colours of the pure metals (linear), as Unreal Engine's documentation lists them
      // ("Physically Based Materials in Unreal Engine", dev.epicgames.com, read 24.12.2026: iron, silver, aluminium,
      // gold, copper, chromium, nickel, titanium, platinum); metalness 1. Polished, brushed and cast differ in
      // roughness alone, which is chosen here, not measured.
      {"silver", "Silver", "Metals", metal(0.972f, 0.960f, 0.915f, 0.2f)},
      {"aluminium", "Aluminium", "Metals", metal(0.913f, 0.921f, 0.925f, 0.3f)},
      {"aluminium_brushed", "Brushed Aluminium", "Metals", metal(0.913f, 0.921f, 0.925f, 0.55f)},
      {"chrome", "Chrome", "Metals", metal(0.550f, 0.556f, 0.554f, 0.08f)},
      {"iron", "Iron", "Metals", metal(0.560f, 0.570f, 0.580f, 0.5f)},
      {"steel_rough", "Cast Steel", "Metals", metal(0.560f, 0.570f, 0.580f, 0.8f)},
      {"titanium", "Titanium", "Metals", metal(0.542f, 0.497f, 0.449f, 0.4f)},
      {"nickel", "Nickel", "Metals", metal(0.660f, 0.609f, 0.526f, 0.3f)},
      {"platinum", "Platinum", "Metals", metal(0.672f, 0.637f, 0.585f, 0.2f)},
      {"gold", "Gold", "Metals", metal(1.000f, 0.766f, 0.336f, 0.2f)},
      {"copper", "Copper", "Metals", metal(0.955f, 0.637f, 0.538f, 0.25f)},
      // Plastic, paint and rubber: a colour one picks, no metal; gloss is the roughness.
      {"plastic_white", "White Plastic", "Plastic and Rubber", painted(0xf2f2f2, 0.4f)},
      {"plastic_black", "Black Plastic", "Plastic and Rubber", painted(0x1a1a1c, 0.4f)},
      {"plastic_red", "Red Plastic", "Plastic and Rubber", painted(0xd0312d, 0.35f)},
      {"plastic_orange", "Orange Plastic", "Plastic and Rubber", painted(0xf07f13, 0.35f)},
      {"plastic_yellow", "Yellow Plastic", "Plastic and Rubber", painted(0xf5c518, 0.35f)},
      {"plastic_green", "Green Plastic", "Plastic and Rubber", painted(0x2e9e4f, 0.35f)},
      {"plastic_blue", "Blue Plastic", "Plastic and Rubber", painted(0x2f6fd0, 0.35f)},
      {"paint_gloss", "Gloss Paint", "Plastic and Rubber", painted(0xc8102e, 0.12f)},
      {"paint_matte", "Matte Paint", "Plastic and Rubber", painted(0x5b7083, 0.85f)},
      {"rubber", "Rubber", "Plastic and Rubber", surface(0.02f, 0.02f, 0.02f, 0.9f)},
      // Building and nature. Where the same page measures the surface, its base colour's intensity (linear) is that -
      // charcoal 0.02, fresh asphalt 0.02, worn asphalt 0.08, bare soil 0.13, green grass 0.21, desert sand 0.36,
      // fresh concrete 0.51, fresh snow 0.81 -, with a tint of the same luminance where the surface has a colour;
      // the others (plaster, brick, wood, ceramic) are colours chosen by eye. Roughness is chosen throughout.
      {"concrete", "Concrete", "Building", surface(0.51f, 0.51f, 0.51f, 0.9f)},
      {"asphalt", "Asphalt", "Building", surface(0.02f, 0.02f, 0.02f, 0.9f)},
      {"asphalt_worn", "Worn Asphalt", "Building", surface(0.08f, 0.08f, 0.08f, 0.85f)},
      {"plaster", "Plaster", "Building", painted(0xe8e4dc, 0.95f)},
      {"brick", "Brick", "Building", painted(0x9c4a36, 0.9f)},
      {"wood_light", "Light Wood", "Building", painted(0xc9a46c, 0.7f)},
      {"wood_dark", "Dark Wood", "Building", painted(0x5a3a22, 0.65f)},
      {"wood_varnished", "Varnished Wood", "Building", painted(0x8a5a2b, 0.25f)},
      {"ceramic", "Ceramic", "Building", painted(0xf4f1ea, 0.1f)},
      {"snow", "Snow", "Nature", surface(0.81f, 0.81f, 0.81f, 0.8f)},
      {"sand", "Sand", "Nature", surface(0.395f, 0.359f, 0.269f, 0.95f)},
      {"grass", "Grass", "Nature", surface(0.13f, 0.25f, 0.07f, 0.95f)},
      {"soil", "Soil", "Nature", surface(0.144f, 0.129f, 0.099f, 0.95f)},
      {"charcoal", "Charcoal", "Nature", surface(0.02f, 0.02f, 0.02f, 0.95f)},
      // Glass and lights: see-through (alpha blended) and emitting.
      {"glass", "Glass", "Glass and Lights", glass(0xdfeff2, 0.25f)},
      {"glass_tinted", "Tinted Glass", "Glass and Lights", glass(0x2a3b47, 0.5f)},
      {"glass_frosted", "Frosted Glass", "Glass and Lights", [] { MaterialDesc m = glass(0xe9f1f2, 0.6f); m.roughness = 0.6f; return m; }()},
      {"light_white", "White Light", "Glass and Lights", light(0xffffff, 3)},
      {"light_warm", "Warm Light", "Glass and Lights", light(0xffc98a, 3)},
      {"light_cyan", "Cyan Light", "Glass and Lights", light(0x40e0ff, 3)},
      {"light_red", "Red Light", "Glass and Lights", light(0xff3b30, 3)},
  };
}

}  // namespace

Span<const MaterialPreset> material_presets() {
  static const std::vector<MaterialPreset> presets = all();
  return Span<const MaterialPreset>(presets.data(), presets.size());
}

const MaterialPreset* material_preset(std::string_view id) {
  for (const MaterialPreset& p : material_presets())
    if (id == p.id) return &p;
  return nullptr;
}

void apply_material(MaterialDesc& to, const MaterialDesc& look) {
  to.color = look.color;
  to.roughness = look.roughness;
  to.metalness = look.metalness;
  to.emissive = look.emissive;
  to.emissive_strength = look.emissive_strength;
  to.opacity = look.opacity;
  to.unlit = look.unlit;
  to.texture.clear();
}

}  // namespace kern::game
