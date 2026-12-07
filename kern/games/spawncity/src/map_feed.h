// SpawnCity's map data, fetched by the game itself through the engine (kern/net/fetch.h - the page's fetch in the game
// and in the editor alike): the vector tiles the city asks for (OpenFreeMap, (c) OpenStreetMap contributors), the
// elevation tiles of the ground (Terrarium PNGs, AWS Open Data Terrain Tiles - their pixels, the heights are the
// game's) and the aerial images of the ground's colour (Esri World Imagery, 64 x 64 pixels a tile). At most four of a
// kind at a time; what does not come is the city's to ask again (CityStream::fail). No map service - the TileJSON does
// not come after three tries - is the stand-in town (CityStream::go_offline).
//
// The sources follow the launch arguments, as the original's page took them: tiles=<template> (no TileJSON then),
// tilejson=<address>, demtiles=<template>, imagery=<template>; offline=1 asks for nothing.
#pragma once

#include <string>
#include <vector>

#include "kern/net/fetch.h"
#include "city_stream.h"

namespace sc {

struct MapSources {
  std::string tilejson = "https://tiles.openfreemap.org/planet";
  std::string tiles;  // (a template {z}/{x}/{y} of the tiles: none - the TileJSON's first)
  std::string dem = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png";
  std::string imagery = "https://services.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}";
};

/// A request on its way: its id with the engine and the tile it is for.
struct MapFetch {
  u32 id = 0;
  TileKey key;
};

class MapFeed {
 public:
  static constexpr u32 kAtOnce = 4;   // (requests of one kind at a time - host.mjs SC_MAX_FETCHES)
  /// A new world: the sources, and whether it asks for nothing (offline). What waited is forgotten.
  void start(kern::net::Fetches& fetches, const MapSources& sources, bool offline, f64 now_ms);
  /// Each frame, after the city's update: what it asks for is asked, what came is handed to it.
  void step(kern::net::Fetches& fetches, CityStream& city, f64 now_ms);
  /// {"template":..,"queue":n,"active":n,"failed":b,"done":n} - what the page showed of its tiles.
  std::string json() const;
  const std::string& tile_template() const { return template_; }

 private:
  void ask_template(kern::net::Fetches& fetches, f64 now_ms);
  void take_template(kern::net::Fetches& fetches, CityStream& city, f64 now_ms);
  MapSources sources_;
  bool offline_ = false;
  bool failed_ = false;       // (no map service: the stand-in town)
  std::string template_;
  u32 template_id_ = 0;
  u32 template_tries_ = 0;
  f64 template_again_ = 0;    // (when the TileJSON is asked again)
  std::vector<TileKey> tile_queue_, dem_queue_, image_queue_;
  std::vector<MapFetch> tiles_, dems_, images_;
  u32 done_ = 0;
};

/// A template's address of one tile: {z} {x} {y} replaced.
std::string tile_address(const std::string& templ, const TileKey& key);
/// The first address of the "tiles" of a TileJSON ("": none).
std::string tilejson_tiles(const std::string& json);

}  // namespace sc
