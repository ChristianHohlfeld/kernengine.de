#include "kern/game/net_game.h"

#include <algorithm>
#include <cmath>

namespace kern::game {

namespace {

constexpr int kReliable = 0, kUnreliable = 1;
enum Msg : u16 { kWelcome = 1, kRefuse, kPawn, kUnpawn, kAlive, kInput, kSnapshot, kCues, kShots, kProperty, kSpawn };
constexpr f32 kWorldBound = 8192;    // metres from the origin a networked pose may be
constexpr int kMaxEntities = 255;
constexpr int kMaxCommands = 32;     // per input packet: the client's newest unconfirmed commands
constexpr f32 kSnapDistance = 2;      // metres a confirmation may move the own soldier smoothly (more: it jumps)
constexpr f64 kCorrectionTime = 0.1;  // seconds the difference to the server's movement fades over

// ---- messages ----

struct WelcomeMsg {
  u32 checksum = 0;
  i32 slot = 0;
  f32 tick_hz = 30;
  template <class S>
  bool serialize(S& s) { return net::serialize_u32(s, checksum) && net::serialize_int(s, slot, 0, 254) && net::serialize_float(s, tick_hz); }
};

struct RefuseMsg {
  std::string reason;
  template <class S>
  bool serialize(S& s) { return net::serialize_string(s, reason, 200); }
};

struct PawnMsg {
  i32 slot = 0;  // 255 = the host's own pawn
  u32 actor = 0;
  std::string template_name;  // the template the pawn is a copy of ("": the level's own player)
  template <class S>
  bool serialize(S& s) { return net::serialize_int(s, slot, 0, 255) && net::serialize_u32(s, actor) && net::serialize_string(s, template_name, 200); }
};

/// The template a pawn is a copy of ("": the level's own player).
std::string pawn_template(const GameWorld& w, ActorId pawn) {
  const ActorId source = w.pawn_source(pawn);
  if (!source || source == pawn) return {};
  const Actor* t = w.templates().find(source);
  return t ? t->name : std::string();
}

struct ActorMsg {
  u32 actor = 0;
  bool alive = true;
  template <class S>
  bool serialize(S& s) { return net::serialize_u32(s, actor) && net::serialize_bool(s, alive); }
};

struct PropertyMsg {
  u32 actor = 0;
  std::string path, value;  // value: JSON text
  template <class S>
  bool serialize(S& s) { return net::serialize_u32(s, actor) && net::serialize_string(s, path, 200) && net::serialize_string(s, value, 1000); }
};

struct SpawnMsg {
  std::string template_name;   // (GameWorld::spawn: a template of the level, by its name)
  u32 id = 0;
  Vec3 position, rotation, scale{1, 1, 1};
  template <class S>
  bool serialize(S& s) {
    return net::serialize_string(s, template_name, 200) && net::serialize_u32(s, id) && net::serialize_compressed_vec3(s, position, kWorldBound, 0.001f) &&
           net::serialize_compressed_vec3(s, rotation, 720, 0.01f) && net::serialize_compressed_vec3(s, scale, 1e4f, 0.001f);
  }
};

template <class S>
bool serialize_input(S& s, PlayInput& in) {
  using namespace net;
  return serialize_compressed_float(s, in.move_x, -1, 1, 1.0f / 127) && serialize_compressed_float(s, in.move_y, -1, 1, 1.0f / 127) &&
         serialize_compressed_float(s, in.up, -1, 1, 1.0f / 127) && serialize_bool(s, in.jump) && serialize_bool(s, in.boost) &&
         serialize_compressed_float(s, in.view_yaw, -360, 360, 0.1f) && serialize_compressed_float(s, in.view_pitch, -90, 90, 0.05f) &&
         serialize_bool(s, in.fire) && serialize_bool(s, in.aim) && serialize_bool(s, in.reload) && serialize_bool(s, in.crouch) &&
         serialize_bool(s, in.interact) && serialize_compressed_float(s, in.speed_scale, 0, 2.5f, 1.0f / 100);
}

/// The input as the other end reads it: a client predicts with exactly the numbers the server will run.
PlayInput as_sent(const PlayInput& in) {
  PlayInput copy = in, out;
  u32 buf[32] = {};
  net::WriteStream w(buf, sizeof(buf));
  if (!serialize_input(w, copy)) return in;
  w.flush();
  net::ReadStream r(buf, sizeof(buf));
  if (!serialize_input(r, out)) return in;
  out.has_view_yaw = in.has_view_yaw;
  return out;
}

template <class S>
bool serialize_vec(S& s, Vec3& v) { return net::serialize_float(s, v.x) && net::serialize_float(s, v.y) && net::serialize_float(s, v.z); }

template <class S>
bool serialize_motion(S& s, PawnMotion& m) {
  using namespace net;
  // Full floats: the client goes on from exactly here.
  i32 queued = static_cast<i32>(min_of<u32>(m.queued, 255)), starved = static_cast<i32>(min_of<u32>(m.starved, 255));
  if (!serialize_u32(s, m.sequence) || !serialize_int(s, queued, 0, 255) || !serialize_int(s, starved, 0, 255) || !serialize_bool(s, m.walks)) return false;
  m.queued = static_cast<u32>(queued);
  m.starved = static_cast<u32>(starved);
  if (m.walks) {
    if (!serialize_vec(s, m.mover.position) || !serialize_vec(s, m.mover.velocity) || !serialize_float(s, m.mover.pogo) ||
        !serialize_bool(s, m.mover.on_ground) || !serialize_float(s, m.height))
      return false;
  } else {
    if (!serialize_vec(s, m.pose.position) || !serialize_float(s, m.pose.rotation.x) || !serialize_float(s, m.pose.rotation.y) ||
        !serialize_float(s, m.pose.rotation.z) || !serialize_float(s, m.pose.rotation.w) || !serialize_vec(s, m.linear) || !serialize_vec(s, m.angular))
      return false;
  }
  for (f32* f : {&m.crouch, &m.coyote, &m.jump_buffer, &m.clock, &m.facing, &m.boost, &m.boost_hold, &m.lift_hold, &m.boost_pulse, &m.fall_speed,
                 &m.flip, &m.flip_dir, &m.tap_time, &m.tap_dir, &m.grip, &m.steer_vis, &m.pitch_vis, &m.last_forward})
    if (!serialize_float(s, *f)) return false;
  for (bool* b : {&m.jump_latch, &m.boost_latch, &m.lifting, &m.steer_released, &m.airborne, &m.was_boosting, &m.faces})
    if (!serialize_bool(s, *b)) return false;
  return true;
}

template <class S>
bool serialize_soldier(S& s, SoldierState& f) {
  using namespace net;
  i32 hits = f.hits, damages = f.damages;
  if (!serialize_compressed_float(s, f.health, 0, 1000, 0.1f) || !serialize_compressed_float(s, f.max_health, 0, 1000, 0.1f) ||
      !serialize_compressed_float(s, f.armor, 0, 1000, 0.1f) || !serialize_int(s, f.ammo, -1, 1000) || !serialize_int(s, f.magazine, 0, 1000) ||
      !serialize_int(s, f.reserve, 0, 100000) || !serialize_compressed_float(s, f.reload, -1, 1, 1.0f / 255) ||
      !serialize_compressed_float(s, f.spread, 0, 30, 0.01f) || !serialize_compressed_float(s, f.respawn_in, -1, 60, 0.05f) ||
      !serialize_int(s, hits, 0, 255) || !serialize_int(s, damages, 0, 255) || !serialize_bool(s, f.hit_head) || !serialize_bool(s, f.hit_kill) ||
      !serialize_bool(s, f.dead) || !serialize_compressed_float(s, f.damage_yaw, -360, 360, 0.5f))
    return false;
  f.hits = static_cast<u8>(hits);
  f.damages = static_cast<u8>(damages);
  return true;
}

struct InputMsg {
  u32 first = 0;                    // the sequence of commands[0]; the others count on from it
  std::vector<PlayInput> commands;  // oldest first
  template <class S>
  bool serialize(S& s) {
    i32 n = static_cast<i32>(commands.size());
    if (!net::serialize_u32(s, first) || !net::serialize_int(s, n, 1, kMaxCommands)) return false;
    if constexpr (S::kReading) commands.resize(static_cast<std::size_t>(n));
    for (PlayInput& in : commands)
      if (!serialize_input(s, in)) return false;
    return true;
  }
};

struct EntityState {
  u32 actor = 0;
  Vec3 position;
  Quat rotation;
};

struct SnapshotMsg {
  u32 tick = 0;
  f32 time = 0;                 // server simulation time
  i32 status = 0;
  f32 score = 0, elapsed = 0, remaining = -1, boost = -1, message_age = 0;
  i32 pickups = 0, pickups_total = 0;
  std::string message;
  std::vector<EntityState> entities;
  bool has_soldier = false;      // the receiving client's own soldier
  SoldierState soldier;
  bool has_motion = false;       // its movement after its last command the server ran
  PawnMotion motion;
  template <class S>
  bool serialize(S& s) {
    using namespace net;
    if (!serialize_u32(s, tick) || !serialize_float(s, time) || !serialize_int(s, status, 0, 3) || !serialize_float(s, score) ||
        !serialize_float(s, elapsed) || !serialize_float(s, remaining) || !serialize_compressed_float(s, boost, -1, 1, 1.0f / 255) ||
        !serialize_compressed_float(s, message_age, 0, 60, 0.05f) || !serialize_int(s, pickups, 0, 65535) || !serialize_int(s, pickups_total, 0, 65535) ||
        !serialize_string(s, message, 120) || !serialize_bool(s, has_soldier))
      return false;
    if (has_soldier && !serialize_soldier(s, soldier)) return false;
    if (!serialize_bool(s, has_motion) || (has_motion && !serialize_motion(s, motion))) return false;
    i32 n = static_cast<i32>(entities.size());
    if (!serialize_int(s, n, 0, kMaxEntities)) return false;
    if constexpr (S::kReading) entities.resize(static_cast<std::size_t>(n));
    for (EntityState& e : entities)
      if (!serialize_bits(s, e.actor, 24) || !serialize_compressed_vec3(s, e.position, kWorldBound, 0.001f) || !serialize_quat(s, e.rotation, 11))
        return false;
    return true;
  }
};

constexpr int kEntityBits = 24 + 3 * 24 + 2 + 3 * 11;  // id, position (8 km at 1 mm), smallest-three quaternion

struct CueMsg {
  std::vector<SoundCue> cues;
  template <class S>
  bool serialize(S& s) {
    using namespace net;
    i32 n = static_cast<i32>(cues.size());
    if (!serialize_int(s, n, 0, 32)) return false;
    if constexpr (S::kReading) cues.resize(static_cast<std::size_t>(n));
    for (SoundCue& c : cues) {
      i32 bus = static_cast<i32>(c.bus);
      if (!serialize_string(s, c.sound, 64) || !serialize_compressed_vec3(s, c.position, kWorldBound, 0.05f) ||
          !serialize_compressed_float(s, c.volume, 0, 4, 1.0f / 255) || !serialize_compressed_float(s, c.pitch, 0, 8, 1.0f / 255) ||
          !serialize_bool(s, c.spatial) || !serialize_int(s, bus, 0, static_cast<i32>(audio::Bus::count) - 1) || !serialize_bits(s, c.actor, 32))
        return false;
      if constexpr (S::kReading) c.bus = static_cast<audio::Bus>(bus);
    }
    return true;
  }
};

struct ShotsMsg {
  std::vector<ShotEvent> shots;
  template <class S>
  bool serialize(S& s) {
    using namespace net;
    i32 n = static_cast<i32>(shots.size());
    if (!serialize_int(s, n, 0, 16)) return false;
    if constexpr (S::kReading) shots.resize(static_cast<std::size_t>(n));
    for (ShotEvent& e : shots)
      if (!serialize_compressed_vec3(s, e.from, kWorldBound, 0.01f) || !serialize_compressed_vec3(s, e.to, kWorldBound, 0.01f) ||
          !serialize_bits(s, e.shooter, 32) || !serialize_bits(s, e.hit, 32) || !serialize_bool(s, e.impact) || !serialize_bool(s, e.head) ||
          !serialize_compressed_float(s, e.normal.x, -1, 1, 1.0f / 127) || !serialize_compressed_float(s, e.normal.y, -1, 1, 1.0f / 127) ||
          !serialize_compressed_float(s, e.normal.z, -1, 1, 1.0f / 127))
        return false;
      else {
        u32 surface = e.surface;
        if (!serialize_bits(s, surface, 2)) return false;
        e.surface = static_cast<u8>(surface);
      }
    return true;
  }
};

net::ClientServerConfig net_config(const NetSettings& s) {
  net::ClientServerConfig c;
  c.max_clients = clamp(s.max_players, 1, 64);
  // Reliable events, unreliable state: both may carry whole snapshots.
  net::ChannelConfig reliable;
  reliable.type = net::ChannelType::reliable_ordered;
  net::ChannelConfig unreliable;
  unreliable.type = net::ChannelType::unreliable_unordered;
  unreliable.max_message_size = 2048;
  c.connection.channels = {reliable, unreliable};
  c.connection.max_packet_size = 2400;
  return c;
}

Quat nlerp(Quat a, Quat b, f32 t) {
  if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = Quat{-b.x, -b.y, -b.z, -b.w};
  Quat q{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
  const f32 l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return l > 1e-6f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : a;
}

}  // namespace

u32 level_checksum(const Level& level) {
  Level copy = level;
  copy.camera = {};  // the editor camera is not part of the game
  const std::string text = to_text(copy, -1);
  return net::crc32(text.data(), text.size());
}

// ---------------------------------------------------------------------------

struct NetGame::Remote {
  bool active = false;
  ActorId pawn = 0;
  std::unordered_map<ActorId, f32> priority;
  std::unordered_map<ActorId, EntityState> last_sent;
};

struct NetGame::Entity {
  struct Sample { f64 time; Vec3 position; Quat rotation; };
  std::vector<Sample> samples;  // ascending time
};

NetGame::NetGame(GameWorld& world) : world_(world) {}
NetGame::~NetGame() { stop(); }

bool NetGame::host(const Level& level, net::Transport& transport, const NetSettings& settings, u64 seed) {
  stop();
  settings_ = settings;
  level_ = level;
  checksum_ = level_checksum(level);
  if (!world_.start(level, SimMode::play)) return false;
  server_ = std::make_unique<net::Server>(transport, net_config(settings), seed);
  server_->start(clamp(settings.max_players, 1, 64));
  remotes_.clear();
  for (int i = 0; i < server_->max_clients(); ++i) remotes_.push_back(std::make_unique<Remote>());
  role_ = NetRole::server;
  local_slot_ = 255;
  tick_ = 0;
  tick_accum_ = 0;
  stats_ = NetStats{};
  return true;
}

bool NetGame::join(const Level& level, net::Transport& transport, net::Address server, const NetSettings& settings, u64 seed) {
  stop();
  settings_ = settings;
  level_ = level;
  checksum_ = level_checksum(level);
  client_ = std::make_unique<net::Client>(transport, net_config(settings), seed);
  server_address_ = server;
  connect_pending_ = true;
  role_ = NetRole::client;
  welcomed_ = false;
  local_slot_ = -1;
  clock_valid_ = false;
  entities_.clear();
  pending_.clear();
  next_command_ = 1;
  predicting_ = authority_new_ = false;
  command_accum_ = 0;
  carry_ = PlayInput{};
  correction_ = {};
  turn_correction_ = Quat{};
  pose_before_ = pose_now_ = physics::Pose{};
  rate_ = 1;
  queued_ = 2;
  refused_.clear();
  stats_ = NetStats{};
  return true;
}

void NetGame::stop() {
  if (server_) server_->stop();
  if (client_) client_->disconnect();
  server_.reset();
  client_.reset();
  remotes_.clear();
  entities_.clear();
  if (role_ != NetRole::none && world_.running()) world_.stop();
  role_ = NetRole::none;
  welcomed_ = false;
}

bool NetGame::connected() const {
  if (role_ == NetRole::server) return server_ && server_->running();
  return client_ && client_->connected();
}

ActorId NetGame::local_pawn() const { return world_.player(); }

std::string NetGame::status() const {
  if (role_ == NetRole::server) return "Hosting - " + std::to_string(stats_.players) + " player" + (stats_.players == 1 ? "" : "s") + " connected";
  if (role_ == NetRole::client) {
    if (!refused_.empty()) return "Refused: " + refused_;
    if (!client_) return "Not connected";
    if (client_->connected()) return welcomed_ ? "Connected (slot " + std::to_string(local_slot_ + 1) + ")" : "Connected - waiting for the server";
    return std::string("Client ") + net::client_state_name(client_->state());
  }
  return "Offline";
}

void NetGame::update(f64 time, f32 dt, const PlayInput& input) {
  time_ = time;
  if (role_ == NetRole::server) server_update(time, dt, input);
  else if (role_ == NetRole::client) client_update(time, dt, input);
}

// ---------------------------------------------------------------------------
// server

void NetGame::server_update(f64 time, f32 dt, const PlayInput& input) {
  server_->advance_time(time);
  server_->receive_packets();
  for (const auto& [slot, joined] : server_->take_events()) {
    Remote& r = *remotes_[static_cast<std::size_t>(slot)];
    if (joined) {
      r = Remote{};
      r.active = true;
      WelcomeMsg w;
      w.checksum = checksum_;
      w.slot = slot;
      w.tick_hz = settings_.tick_hz;
      server_->send(slot, kReliable, kWelcome, w);
      // Existing pawns (the host's and other clients'), then this client's own.
      if (world_.player()) server_->send(slot, kReliable, kPawn, PawnMsg{255, static_cast<u32>(world_.player()), pawn_template(world_, world_.player())});
      for (std::size_t i = 0; i < remotes_.size(); ++i)
        if (remotes_[i]->active && remotes_[i]->pawn) server_->send(slot, kReliable, kPawn, PawnMsg{static_cast<i32>(i), static_cast<u32>(remotes_[i]->pawn), pawn_template(world_, remotes_[i]->pawn)});
      // What logic changed so far: spawned actors, then property changes (in order).
      {
        std::vector<GameWorld::PropertyChange> props;
        std::vector<GameWorld::SpawnChange> spawns;
        world_.replicated_state(props, spawns);
        for (const auto& sp : spawns) server_->send(slot, kReliable, kSpawn, SpawnMsg{sp.template_name, static_cast<u32>(sp.id), sp.at.position, sp.at.rotation, sp.at.scale});
        for (const auto& p : props) server_->send(slot, kReliable, kProperty, PropertyMsg{static_cast<u32>(p.actor), p.path, json::stringify(p.value)});
      }
      for (ActorId dead : world_.dead_actors()) server_->send(slot, kReliable, kAlive, ActorMsg{static_cast<u32>(dead), false});
      // (the level names the template of a joining player's pawn: world.pawnTemplate; none - a level for one player)
      r.pawn = world_.level().world.pawn_template.empty() ? 0 : world_.add_pawn(world_.level().world.pawn_template);
      if (!r.pawn) log(LogLevel::error, "net: player %d joined without a pawn: %s", slot,
                       world_.level().world.pawn_template.empty() ? "the level names no template for joining players (world.pawnTemplate)" : last_error());
      if (r.pawn) server_->broadcast(kReliable, kPawn, PawnMsg{slot, static_cast<u32>(r.pawn), pawn_template(world_, r.pawn)});
    } else {
      if (r.pawn) {
        world_.remove_pawn(r.pawn);
        server_->broadcast(kReliable, kUnpawn, ActorMsg{static_cast<u32>(r.pawn), false});
      }
      r = Remote{};
    }
  }
  // Commands: each runs once, in order (GameWorld::queue_pawn_commands).
  for (int slot = 0; slot < server_->max_clients(); ++slot) {
    Remote& r = *remotes_[static_cast<std::size_t>(slot)];
    if (!r.active) continue;
    while (auto m = server_->receive(slot, kUnreliable)) {
      if (m->type != kInput) continue;
      InputMsg in;
      if (!net::read(*m, in) || in.commands.empty()) continue;
      // Lag compensation: the client saw the others one-way trip plus its interpolation delay ago.
      // (how far the client sees back: real seconds, in the world's simulated time - WorldSettings::time_scale)
      f32 rewind = 0;
      if (net::Connection* c = server_->connection(slot)) rewind = clamp((c->stats().rtt_ms * 0.0005f + settings_.delay()) * world_.level().world.clock_scale(), 0.0f, 0.5f);
      std::vector<PawnCommand> commands(in.commands.size());
      for (std::size_t k = 0; k < in.commands.size(); ++k) {
        commands[k].sequence = in.first + static_cast<u32>(k);
        commands[k].input = in.commands[k];
        commands[k].input.has_view_yaw = true;
        commands[k].input.rewind = rewind;
      }
      if (r.pawn) world_.queue_pawn_commands(r.pawn, commands);
    }
    while (server_->receive(slot, kReliable)) {}  // clients send nothing reliable yet
  }
  // Collected pickups and used triggers reach every client reliably.
  const std::vector<SoundCue> cues = world_.sound_cues();  // GameAudio drains them after us
  const std::size_t shots_before = world_.shots().size();
  std::vector<std::pair<ActorId, bool>> changes;
  world_.take_alive_changes(changes);
  world_.step(dt, input);
  world_.take_alive_changes(changes);
  {
    std::vector<GameWorld::PropertyChange> props;
    std::vector<GameWorld::SpawnChange> spawns;
    world_.take_replicated_changes(props, spawns);
    for (const auto& sp : spawns) server_->broadcast(kReliable, kSpawn, SpawnMsg{sp.template_name, static_cast<u32>(sp.id), sp.at.position, sp.at.rotation, sp.at.scale});
    for (const auto& p : props) server_->broadcast(kReliable, kProperty, PropertyMsg{static_cast<u32>(p.actor), p.path, json::stringify(p.value)});
  }
  for (const auto& [id, alive] : changes) server_->broadcast(kReliable, kAlive, ActorMsg{static_cast<u32>(id), alive});
  // Shots fired this frame (tracers and impacts on every client).
  {
    const std::vector<ShotEvent>& all = world_.shots();
    const std::size_t from = shots_before <= all.size() ? shots_before : 0;
    for (std::size_t i = from; i < all.size(); i += 8) {
      ShotsMsg m;
      m.shots.assign(all.begin() + static_cast<std::ptrdiff_t>(i), all.begin() + static_cast<std::ptrdiff_t>(min_of(all.size(), i + 8)));
      server_->broadcast(kUnreliable, kShots, m);
    }
  }
  // Sound cues produced this frame.
  {
    std::vector<SoundCue> fresh(world_.sound_cues().begin() + static_cast<std::ptrdiff_t>(min_of(cues.size(), world_.sound_cues().size())), world_.sound_cues().end());
    for (std::size_t i = 0; i < fresh.size(); i += 8) {
      CueMsg m;  // 8 cues stay well below one packet
      m.cues.assign(fresh.begin() + static_cast<std::ptrdiff_t>(i), fresh.begin() + static_cast<std::ptrdiff_t>(min_of(fresh.size(), i + 8)));
      server_->broadcast(kUnreliable, kCues, m);
    }
  }
  tick_accum_ += dt;
  const f64 tick = 1.0 / clamp(settings_.tick_hz, 5.0f, 120.0f);
  if (tick_accum_ >= tick) {
    tick_accum_ = std::fmod(tick_accum_, tick);
    ++tick_;
    server_send_snapshots();
  }
  server_->send_packets();
  stats_.players = server_->connected_clients() + 1;
  for (int slot = 0; slot < server_->max_clients(); ++slot)
    if (net::Connection* c = server_->connection(slot)) {
      stats_.rtt_ms = c->stats().rtt_ms;
      stats_.packet_loss = c->stats().packet_loss;
      stats_.sent_kbps = c->stats().sent_kbps;
      stats_.received_kbps = c->stats().received_kbps;
    }
}

void NetGame::server_send_snapshots() {
  const Hud& h = world_.hud();
  std::vector<ActorId> moving;
  world_.networked_actors(moving);
  for (int slot = 0; slot < server_->max_clients(); ++slot) {
    Remote& r = *remotes_[static_cast<std::size_t>(slot)];
    if (!r.active || !server_->client_connected(slot)) continue;
    SnapshotMsg s;
    s.tick = tick_;
    s.time = world_.sim_time();
    s.status = static_cast<i32>(h.status);
    s.score = h.score;
    s.elapsed = h.elapsed;
    s.remaining = h.remaining;
    s.boost = clamp(h.boost, -1.0f, 1.0f);
    s.message = h.message.substr(0, 120);
    s.message_age = clamp(h.message_age, 0.0f, 60.0f);
    s.pickups = static_cast<i32>(min_of<u32>(h.pickups, 65535));
    s.pickups_total = static_cast<i32>(min_of<u32>(h.pickups_total, 65535));
    if (r.pawn) s.has_soldier = world_.soldier_state(r.pawn, s.soldier);
    if (r.pawn) s.has_motion = world_.pawn_motion(r.pawn, s.motion);
    // Priority accumulator: what changed grows fast, the client's own pawn always goes first.
    std::vector<std::pair<f32, EntityState>> candidates;
    for (ActorId id : moving) {
      Mat4 m;
      if (!world_.actor_matrix(id, m) || id > 0xFFFFFF) continue;
      if (s.has_motion && id == r.pawn) continue;  // (its own soldier: the client moves it from the motion)
      EntityState e;
      e.actor = static_cast<u32>(id);
      e.position = m.translation();
      e.rotation = euler_to_quat(matrix_transform(m).rotation);
      f32& p = r.priority[id];
      const auto last = r.last_sent.find(id);
      const bool changed = last == r.last_sent.end() || distance(last->second.position, e.position) > 0.001f ||
                           std::fabs(last->second.rotation.x * e.rotation.x + last->second.rotation.y * e.rotation.y + last->second.rotation.z * e.rotation.z +
                                     last->second.rotation.w * e.rotation.w) < 0.99999f;
      p += changed ? 10.0f : 0.25f;
      const f32 key = id == r.pawn ? 1e9f : p;
      candidates.push_back({key, e});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const int budget = settings_.snapshot_budget * 8;
    int bits = 0;
    for (const auto& [key, e] : candidates) {
      if (bits + kEntityBits > budget || static_cast<int>(s.entities.size()) >= kMaxEntities) break;
      s.entities.push_back(e);
      bits += kEntityBits;
      r.priority[e.actor] = 0;
      r.last_sent[e.actor] = e;
    }
    server_->send(slot, kUnreliable, kSnapshot, s);
    ++stats_.snapshots_sent;
    stats_.entities_last_snapshot = static_cast<u32>(s.entities.size());
  }
}

// ---------------------------------------------------------------------------
// client

void NetGame::client_update(f64 time, f32 dt, const PlayInput& input) {
  const f64 scale = static_cast<f64>(world_.level().world.clock_scale());  // the world's simulated seconds per real second
  if (connect_pending_) {
    client_->connect(server_address_, time);
    connect_pending_ = false;
  }
  client_->advance_time(time);
  client_->receive_packets();
  if (client_->connected()) {
    while (auto m = client_->receive(kReliable)) {
      switch (m->type) {
        case kWelcome: {
          WelcomeMsg w;
          if (!net::read(*m, w)) break;
          if (w.checksum != checksum_) {
            refused_ = "the server plays a different level";
            client_->disconnect();
            return;
          }
          local_slot_ = w.slot;
          settings_.tick_hz = w.tick_hz;
          if (!world_.start_replica(level_)) { refused_ = last_error(); client_->disconnect(); return; }
          welcomed_ = true;
          break;
        }
        case kPawn: {
          PawnMsg p;
          if (!net::read(*m, p) || !welcomed_) break;
          if (!p.template_name.empty()) world_.add_pawn(p.template_name, static_cast<ActorId>(p.actor));   // (empty: the level's player, known)
          if (p.slot == local_slot_) world_.set_local_pawn(static_cast<ActorId>(p.actor));
          break;
        }
        case kUnpawn: {
          ActorMsg a;
          if (net::read(*m, a) && welcomed_) { world_.remove_pawn(static_cast<ActorId>(a.actor)); entities_.erase(static_cast<ActorId>(a.actor)); }
          break;
        }
        case kAlive: {
          ActorMsg a;
          if (net::read(*m, a) && welcomed_) world_.set_alive(static_cast<ActorId>(a.actor), a.alive);
          break;
        }
        case kSpawn: {
          SpawnMsg sp;
          if (net::read(*m, sp) && welcomed_ && !world_.level().find(static_cast<ActorId>(sp.id)))
            world_.spawn(sp.template_name, Transform{sp.position, sp.rotation, sp.scale}, static_cast<ActorId>(sp.id));
          break;
        }
        case kProperty: {
          PropertyMsg p;
          json::Value v;
          if (net::read(*m, p) && welcomed_ && json::parse(p.value, v)) world_.set_property(static_cast<ActorId>(p.actor), p.path, v);
          break;
        }
        default: break;
      }
    }
    while (auto m = client_->receive(kUnreliable)) {
      if (!welcomed_) continue;
      if (m->type == kSnapshot) {
        SnapshotMsg s;
        if (!net::read(*m, s)) continue;
        ++stats_.snapshots_received;
        stats_.entities_last_snapshot = static_cast<u32>(s.entities.size());
        // Clock: server time ~= local time + offset (the smallest offset seen is the least delayed packet).
        // The server's time is its world's simulated time: a real second brings time_scale of it.
        const f64 sample = static_cast<f64>(s.time) - time * scale;
        if (!clock_valid_) { clock_offset_ = sample; clock_valid_ = true; }
        else clock_offset_ = sample > clock_offset_ ? clock_offset_ + (sample - clock_offset_) * 0.02 : clock_offset_ + (sample - clock_offset_) * 0.2;
        server_time_ = std::max(server_time_, static_cast<f64>(s.time));
        Hud& h = world_.hud_mut();
        h.status = static_cast<GameStatus>(s.status);
        h.score = s.score;
        h.elapsed = s.elapsed;
        h.remaining = s.remaining;
        h.boost = s.boost;
        if (h.message != s.message || s.message_age < h.message_age) { h.message = s.message; }
        h.message_age = s.message_age;
        h.pickups = static_cast<u32>(s.pickups);
        h.pickups_total = static_cast<u32>(s.pickups_total);
        if (s.has_soldier) world_.apply_soldier_state(s.soldier);
        // (the first, then only newer ones: snapshots may arrive out of order)
        const bool first = !predicting_ && !authority_new_;
        if (s.has_motion && (first || s.motion.sequence > authority_.sequence)) {
          authority_ = s.motion;
          authority_new_ = true;
        }
        for (const EntityState& e : s.entities) {
          auto& ent = entities_[static_cast<ActorId>(e.actor)];
          if (!ent) ent = std::make_unique<Entity>();
          auto& v = ent->samples;
          if (!v.empty() && v.back().time >= s.time) continue;  // late or duplicate
          v.push_back({static_cast<f64>(s.time), e.position, e.rotation});
          if (v.size() > 32) v.erase(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() - 32));
        }
      } else if (m->type == kShots) {
        ShotsMsg sm;
        if (!net::read(*m, sm)) continue;
        for (ShotEvent& e : sm.shots) world_.shots().push_back(e);
      } else if (m->type == kCues) {
        CueMsg c;
        if (!net::read(*m, c)) continue;
        for (SoundCue& cue : c.cues)
          if (!(predicting_ && world_.predicted_cue(cue))) world_.sound_cues().push_back(std::move(cue));  // (its own steps it heard already)
      }
    }
  }
  if (welcomed_) client_predict(dt, input);
  // Commands to the server as they are made: all it has not confirmed yet (the newest kMaxCommands).
  if (welcomed_ && new_commands_) {
    ++tick_;
    if (!pending_.empty()) {
      const std::size_t from = pending_.size() > static_cast<std::size_t>(kMaxCommands) ? pending_.size() - kMaxCommands : 0;
      InputMsg msg;
      msg.first = pending_[from].sequence;
      for (std::size_t k = from; k < pending_.size(); ++k) msg.commands.push_back(pending_[k].input);
      client_->send(kUnreliable, kInput, msg);
    }
  }
  client_->send_packets();
  if (welcomed_) {
    const f64 render_time = (time - settings_.delay()) * scale + clock_offset_;
    apply_snapshot_buffer(render_time);
    present_predicted();
    world_.step_replica(dt, static_cast<f32>(render_time), input);
    stats_.buffer_ms = static_cast<f32>((server_time_ - render_time) / scale * 1000.0);  // real milliseconds
  }
  if (client_) {
    const net::EndpointStats& es = client_->connection().stats();
    stats_.rtt_ms = es.rtt_ms;
    stats_.packet_loss = es.packet_loss;
    stats_.sent_kbps = es.sent_kbps;
    stats_.received_kbps = es.received_kbps;
    stats_.players = 0;
  }
}

void NetGame::client_predict(f32 dt, const PlayInput& input) {
  const f64 scale = static_cast<f64>(world_.level().world.clock_scale());
  const f32 h = 1.0f / clamp(world_.level().world.step_hz, 15.0f, 480.0f);
  const bool can = world_.predicts_local();
  // A confirmation: from the server's movement, the commands after it again.
  if (authority_new_ && can) {
    authority_new_ = false;
    physics::Pose before;
    const bool had = predicting_ && world_.local_pose(before);
    if (world_.set_local_motion(authority_)) {
      std::size_t done = 0;
      while (done < pending_.size() && pending_[done].sequence <= authority_.sequence) ++done;
      pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(done));
      for (const PawnCommand& c : pending_) world_.predict_local(c.input, h, false);
      physics::Pose after;
      world_.local_pose(after);
      // The picture stays where it was; the difference fades (a teleport or a respawn jumps).
      const Vec3 moved = had ? before.position - after.position : Vec3{};
      const Quat turned = had ? before.rotation * Quat{-after.rotation.x, -after.rotation.y, -after.rotation.z, after.rotation.w} : Quat{};
      stats_.correction_mm = length(moved) * 1000;
      if (had && length(correction_ + moved) < kSnapDistance) {
        correction_ = correction_ + moved;
        turn_correction_ = nlerp(Quat{}, turn_correction_ * turned, 1);
        pose_before_.position = pose_before_.position - moved;
      } else {
        correction_ = {};
        turn_correction_ = Quat{};
        pose_before_ = after;
      }
      pose_now_ = after;
      predicting_ = true;
    }
    // Time dilation: about two of its commands waiting on the server - none missing, none late.
    queued_ += (static_cast<f64>(authority_.queued) - queued_) * 0.1;
    const f64 want = authority_.starved > 0 ? 1.05 : 1.0 + clamp((2.0 - queued_) * 0.02, -0.05, 0.05);
    rate_ += (want - rate_) * 0.2;
  }
  // This frame's commands: one per fixed step of the world's time, run here at once.
  PlayInput frame = input;
  frame.jump |= carry_.jump, frame.fire |= carry_.fire, frame.reload |= carry_.reload, frame.interact |= carry_.interact;
  frame.has_view_yaw = true;
  frame.view_yaw = std::remainder(world_.camera_yaw(), 360.0f);
  frame.view_pitch = clamp(world_.camera_pitch(), -90.0f, 90.0f);
  command_accum_ += static_cast<f64>(clamp(dt, 0.0f, 0.25f)) * scale * (can ? rate_ : 1.0);
  int made = 0;
  while (command_accum_ >= h && made < 25) {
    command_accum_ -= h;
    ++made;
    PawnCommand c;
    c.sequence = next_command_++;
    c.input = as_sent(frame);
    pending_.push_back(c);
    if (predicting_ && can) {
      pose_before_ = pose_now_;
      world_.predict_local(c.input, h, true);
      world_.local_pose(pose_now_);
    }
  }
  if (made == 25) command_accum_ = 0;  // (a long stall: no backlog of steps to make up)
  carry_ = PlayInput{};
  if (!made) carry_.jump = frame.jump, carry_.fire = frame.fire, carry_.reload = frame.reload, carry_.interact = frame.interact;
  // Unconfirmed for long (no server): the oldest go, the server could not run them any more.
  if (pending_.size() > 256) pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(pending_.size() - 256));
  const f32 fade = static_cast<f32>(std::exp(-static_cast<f64>(dt) / kCorrectionTime));
  correction_ = correction_ * fade;
  turn_correction_ = nlerp(Quat{}, turn_correction_, fade);
  stats_.unconfirmed = static_cast<u32>(pending_.size());
  new_commands_ = made > 0;
}

void NetGame::present_predicted() {
  if (!predicting_ || !world_.predicts_local()) return;
  // Between the last two predicted steps (as far as the time to the next is gone), plus what is left of
  // the last corrections.
  const f32 alpha = static_cast<f32>(clamp(command_accum_ * static_cast<f64>(clamp(world_.level().world.step_hz, 15.0f, 480.0f)), 0.0, 1.0));
  physics::Pose shown;
  shown.position = pose_before_.position + (pose_now_.position - pose_before_.position) * alpha + correction_;
  shown.rotation = turn_correction_ * nlerp(pose_before_.rotation, pose_now_.rotation, alpha);
  world_.present_local(shown);
}

void NetGame::apply_snapshot_buffer(f64 render_time) {
  const ActorId own = predicting_ ? world_.player() : 0;
  for (auto& [id, ent] : entities_) {
    auto& v = ent->samples;
    if (v.empty() || id == own) continue;
    // Drop samples older than the one just before the render time.
    while (v.size() > 2 && v[1].time <= render_time) v.erase(v.begin());
    Vec3 p;
    Quat q;
    if (render_time <= v.front().time || v.size() == 1) {
      p = v.front().position;
      q = v.front().rotation;
    } else if (render_time >= v.back().time) {
      // Past the newest sample: extrapolate briefly along the last motion, then hold.
      const auto& a = v[v.size() - 2];
      const auto& b = v.back();
      const f64 span = b.time - a.time;
      const f64 over = std::min(render_time - b.time, 0.25);
      p = span > 1e-6 ? b.position + (b.position - a.position) * static_cast<f32>(over / span) : b.position;
      q = b.rotation;
    } else {
      const auto& a = v[0];
      const auto& b = v[1];
      const f32 t = static_cast<f32>((render_time - a.time) / std::max(1e-6, b.time - a.time));
      p = a.position + (b.position - a.position) * t;
      q = nlerp(a.rotation, b.rotation, t);
    }
    world_.set_replica_pose(id, p, q);
  }
}

}  // namespace kern::game
