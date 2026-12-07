// SpawnCity's map data, fetched through the engine (map_feed.h).
#include "map_feed.h"

#include <cstdio>

namespace sc {

std::string tile_address(const std::string& templ, const TileKey& key) {
  std::string out;
  std::size_t at = 0;
  while (at < templ.size()) {
    if (templ[at] == '{' && at + 2 < templ.size() && templ[at + 2] == '}') {
      const char c = templ[at + 1];
      if (c == 'z' || c == 'x' || c == 'y') {
        out += std::to_string(c == 'z' ? key.z : c == 'x' ? key.x : key.y);
        at += 3;
        continue;
      }
    }
    out += templ[at];
    ++at;
  }
  return out;
}

std::string tilejson_tiles(const std::string& json) {
  // ("tiles": ["https://.../{z}/{x}/{y}.pbf", ...] - the first of them)
  const std::size_t key = json.find("\"tiles\"");
  if (key == std::string::npos) return "";
  const std::size_t open = json.find('[', key);
  if (open == std::string::npos) return "";
  const std::size_t first = json.find('"', open);
  const std::size_t close = json.find(']', open);
  if (first == std::string::npos || (close != std::string::npos && close < first)) return "";
  const std::size_t end = json.find('"', first + 1);
  if (end == std::string::npos) return "";
  return json.substr(first + 1, end - first - 1);
}

void MapFeed::start(kern::net::Fetches& fetches, const MapSources& sources, bool offline, f64 now_ms) {
  for (const MapFetch& m : tiles_) fetches.forget(m.id);
  for (const MapFetch& m : dems_) fetches.forget(m.id);
  for (const MapFetch& m : images_) fetches.forget(m.id);
  if (template_id_) fetches.forget(template_id_);
  sources_ = sources;
  offline_ = offline;
  failed_ = false;
  template_ = sources.tiles;
  template_id_ = 0;
  template_tries_ = 0;
  template_again_ = now_ms;
  tile_queue_.clear();
  dem_queue_.clear();
  image_queue_.clear();
  tiles_.clear();
  dems_.clear();
  images_.clear();
  done_ = 0;
}

void MapFeed::ask_template(kern::net::Fetches& fetches, f64 now_ms) {
  if (template_id_ || now_ms < template_again_) return;
  ++template_tries_;
  template_id_ = fetches.bytes(sources_.tilejson.c_str(), 8000, false);
}

void MapFeed::take_template(kern::net::Fetches& fetches, CityStream& city, f64 now_ms) {
  const kern::net::Got got = fetches.state(template_id_);
  if (got == kern::net::Got::waiting) return;
  std::vector<u8> bytes;
  const i32 status = fetches.status(template_id_);
  if (got == kern::net::Got::done && fetches.take(template_id_, bytes) && (status == 0 || (status >= 200 && status < 300)))
    template_ = tilejson_tiles(std::string(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
  else fetches.forget(template_id_);
  template_id_ = 0;
  if (!template_.empty()) return;
  // the map service's address: asked three times before the stand-in town is built (one lost request must not cost the
  // real world)
  if (template_tries_ >= 3) {
    failed_ = true;
    city.go_offline();
    return;
  }
  template_again_ = now_ms + 1200.0 * template_tries_;
}

void MapFeed::step(kern::net::Fetches& fetches, CityStream& city, f64 now_ms) {
  if (offline_ || city.offline()) {
    tile_queue_.clear();
    // (offline: nothing is asked - what the city asks is dropped, the ground keeps its own colour)
    city.take_requests();
    city.terrain().take_requests();
    city.terrain().take_image_requests();
    return;
  }
  for (const TileKey& k : city.take_requests()) tile_queue_.push_back(k);
  for (const TileKey& k : city.terrain().take_requests()) dem_queue_.push_back(k);
  for (const TileKey& k : city.terrain().take_image_requests()) image_queue_.push_back(k);
  // the tiles' template: given, or the TileJSON's
  if (template_.empty() && !failed_) {
    if (template_id_) take_template(fetches, city, now_ms);
    if (template_.empty() && !failed_) ask_template(fetches, now_ms);
  }
  // what came: handed to the city
  std::vector<MapFetch> waiting;
  for (const MapFetch& m : tiles_) {
    const kern::net::Got got = fetches.state(m.id);
    if (got == kern::net::Got::waiting) { waiting.push_back(m); continue; }
    const i32 status = fetches.status(m.id);
    std::vector<u8> bytes;
    if (got == kern::net::Got::done && fetches.take(m.id, bytes)) {
      if (status == 204 || status == 404) {
        bytes.clear();   // (no data there: the sea, outside the planet)
        city.provide(m.key, kern::Span<const u8>(bytes));
        ++done_;
      } else if (status == 0 || (status >= 200 && status < 300)) {
        city.provide(m.key, kern::Span<const u8>(bytes));
        ++done_;
      } else city.fail(m.key);
    } else {
      fetches.forget(m.id);
      city.fail(m.key);
    }
  }
  tiles_.swap(waiting);
  waiting.clear();
  for (const MapFetch& m : dems_) {
    const kern::net::Got got = fetches.state(m.id);
    if (got == kern::net::Got::waiting) { waiting.push_back(m); continue; }
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    if (got == kern::net::Got::done && fetches.take(m.id, rgba, &w, &h)) city.terrain().provide(m.key, kern::Span<const u8>(rgba), w, h);
    else {
      fetches.forget(m.id);
      city.terrain().fail(m.key);
    }
  }
  dems_.swap(waiting);
  waiting.clear();
  for (const MapFetch& m : images_) {
    const kern::net::Got got = fetches.state(m.id);
    if (got == kern::net::Got::waiting) { waiting.push_back(m); continue; }
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    if (got == kern::net::Got::done && fetches.take(m.id, rgba, &w, &h)) city.terrain().provide_image(m.key, kern::Span<const u8>(rgba), w, h);
    else {
      fetches.forget(m.id);
      city.terrain().fail_image(m.key);   // (the ground keeps its fallback colour)
    }
  }
  images_.swap(waiting);
  // what is asked next: at most kAtOnce of a kind at a time, in the order the city asked
  if (!template_.empty() && !failed_) {
    std::vector<TileKey> rest;
    for (const TileKey& k : tile_queue_) {
      if (tiles_.size() < kAtOnce) tiles_.push_back(MapFetch{fetches.bytes(tile_address(template_, k).c_str(), 15000, true), k});
      else rest.push_back(k);
    }
    tile_queue_.swap(rest);
  }
  std::vector<TileKey> rest;
  for (const TileKey& k : dem_queue_) {
    if (dems_.size() < kAtOnce) dems_.push_back(MapFetch{fetches.image(tile_address(sources_.dem, k).c_str(), 0, 0, 12000), k});
    else rest.push_back(k);
  }
  dem_queue_.swap(rest);
  rest.clear();
  // (a small mosaic: 64 pixels a tile is enough for the ground's 10 m cells - the original draws it so)
  for (const TileKey& k : image_queue_) {
    if (images_.size() < kAtOnce) images_.push_back(MapFetch{fetches.image(tile_address(sources_.imagery, k).c_str(), 64, 64, 9000), k});
    else rest.push_back(k);
  }
  image_queue_.swap(rest);
}

std::string MapFeed::json() const {
  std::string s = "{\"template\":";
  if (template_.empty()) s += "null";
  else {
    s += '"';
    for (const char c : template_) {
      if (c == '"' || c == '\\') s += '\\';
      s += c;
    }
    s += '"';
  }
  char b[128];
  std::snprintf(b, sizeof b, ",\"queue\":%u,\"active\":%u,\"failed\":%s,\"done\":%u}", static_cast<u32>(tile_queue_.size()), static_cast<u32>(tiles_.size()),
                failed_ ? "true" : "false", done_);
  return s + b;
}

}  // namespace sc
