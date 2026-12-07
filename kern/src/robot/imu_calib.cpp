// The IMU board's mounting, calibrated standing (the replica Studio's software/studio/studio/imu_calib.py,
// pure computation): gravity readings while the duck stands still, then tilted forward, back, left and
// right; from them "up" and "forward" in the reading's frame, the correction to the body frame and the
// new mount. Every rule, threshold and step of the original; the test robot_imu_mount_is_the_studios
// compares both on the same samples (tools/robot_vectors.py).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "kern/robot/robot.h"

namespace kern::robot {

namespace {
using V = std::array<f64, 3>;
using Q = std::array<f64, 4>;
using M = std::array<std::array<f64, 3>, 3>;
constexpr f64 kPi = 3.14159265358979323846;
const V kDown = {0, 0, -1};
const char* const kTilts[4] = {"fwd", "back", "left", "right"};
const char* step_name(const std::string& s) {
  if (s == "still") return "Stand still";
  if (s == "fwd") return "Tilt forward";
  if (s == "back") return "Tilt back";
  if (s == "left") return "Tilt left";
  return "Tilt right";
}
f64 expect_dir(const std::string& s) { return s == "fwd" ? 0 : s == "left" ? 90 : s == "back" ? 180 : -90; }
f64 deg(f64 r) { return r * 180 / kPi; }
f64 rad(f64 d) { return d * kPi / 180; }

V add(V a, V b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V sub(V a, V b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V scale(V a, f64 s) { return {a[0] * s, a[1] * s, a[2] * s}; }
f64 dot(V a, V b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V cross(V a, V b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
f64 norm(V a) { return std::sqrt(dot(a, a)); }
bool unit(V a, V& out) {
  const f64 n = norm(a);
  if (!(std::isfinite(n) && n > 1e-9)) return false;
  out = {a[0] / n, a[1] / n, a[2] / n};
  return true;
}
bool angle_deg(V a, V b, f64& out) {
  V ua, ub;
  if (!unit(a, ua) || !unit(b, ub)) return false;
  out = deg(std::acos(std::max(-1.0, std::min(1.0, dot(ua, ub)))));
  return true;
}
f64 angle0(V a, V b) { f64 d = 0; return angle_deg(a, b, d) ? d : 0.0; }   // Python's "angle_deg(...) or 0.0"
V horiz(V v, V up) { return sub(v, scale(up, dot(v, up))); }
bool signed_angle_deg(V a, V b, V axis, f64& out) {
  V ha, hb;
  if (!unit(horiz(a, axis), ha) || !unit(horiz(b, axis), hb)) return false;
  out = deg(std::atan2(dot(cross(ha, hb), axis), dot(ha, hb)));
  return true;
}
f64 wrap180(f64 d) {   // Python's (d + 180) % 360 - 180: the remainder takes the divisor's sign
  f64 m = std::fmod(d + 180.0, 360.0);
  if (m < 0) m += 360.0;
  return m - 180.0;
}
bool circ_mean_deg(const std::vector<f64>& ds, f64& out) {
  f64 s = 0, c = 0;
  for (f64 d : ds) { s += std::sin(rad(d)); c += std::cos(rad(d)); }
  if (std::fabs(s) < 1e-9 && std::fabs(c) < 1e-9) return false;
  out = deg(std::atan2(s, c));
  return true;
}
M mat_mul(const M& a, const M& b) {
  M r{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
  return r;
}
Q q_normalize(Q q) {
  const f64 n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  for (f64& c : q) c /= n;
  if (q[0] < 0) for (f64& c : q) c = -c;
  return q;
}
Q q_mul(Q a, Q b) {
  return {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
          a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
}
Q q_conj(Q q) { return {q[0], -q[1], -q[2], -q[3]}; }
M mat_from_q(Q q) {
  q = q_normalize(q);
  const f64 w = q[0], x = q[1], y = q[2], z = q[3];
  return M{{{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
            {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
            {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}}};
}
Q q_from_mat(const M& m) {
  const f64 tr = m[0][0] + m[1][1] + m[2][2];
  Q q;
  if (tr > 0) {
    const f64 s = std::sqrt(tr + 1.0) * 2;
    q = {0.25 * s, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s};
  } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
    const f64 s = std::sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2;
    q = {(m[2][1] - m[1][2]) / s, 0.25 * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s};
  } else if (m[1][1] > m[2][2]) {
    const f64 s = std::sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2;
    q = {(m[0][2] - m[2][0]) / s, (m[0][1] + m[1][0]) / s, 0.25 * s, (m[1][2] + m[2][1]) / s};
  } else {
    const f64 s = std::sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2;
    q = {(m[1][0] - m[0][1]) / s, (m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25 * s};
  }
  return q_normalize(q);
}
f64 q_angle_deg(Q q) { return deg(2 * std::acos(std::min(1.0, std::fabs(q_normalize(q)[0])))); }
Q q_between(V a, V b) {
  unit(a, a);
  unit(b, b);
  const f64 c = dot(a, b);
  if (c < -0.999999) {
    V axis;
    if (!unit(cross(a, {1, 0, 0}), axis)) unit(cross(a, {0, 1, 0}), axis);
    return {0.0, axis[0], axis[1], axis[2]};
  }
  const V x = cross(a, b);
  return q_normalize({1.0 + c, x[0], x[1], x[2]});
}

// the 24 mounts with the chip's axes along the body's
std::vector<M> standard_mounts() {
  std::vector<M> out;
  const int perms[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
  for (const auto& p : perms)
    for (int sx : {1, -1})
      for (int sy : {1, -1})
        for (int sz : {1, -1}) {
          M m{};
          const int sg[3] = {sx, sy, sz};
          for (int col = 0; col < 3; ++col) m[p[col]][col] = sg[col];
          const f64 det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                          m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
          if (det > 0) out.push_back(m);
        }
  return out;
}
json::Value describe_mount(Q q) {
  static const std::vector<M> mounts = standard_mounts();
  const M* best = nullptr;
  f64 best_deg = 0;
  for (const M& m : mounts) {
    const f64 d = q_angle_deg(q_mul(q_conj(q_from_mat(m)), q));
    if (!best || d < best_deg) { best = &m; best_deg = d; }
  }
  static const char* axis_name[2][3] = {{"back", "right", "down"}, {"forward", "left", "up"}};
  std::string text;
  for (int col = 0; col < 3; ++col) {
    int row = 0;
    while ((*best)[row][col] == 0) ++row;
    if (col) text += ", ";
    text += std::string("chip ") + "xyz"[col] + " " + axis_name[(*best)[row][col] > 0 ? 1 : 0][row];
  }
  json::Value o = json::Value::object();
  o.set("text", text);
  o.set("off_deg", std::round(best_deg * 100) / 100);
  json::Value qv = json::Value::array();
  for (f64 c : q_from_mat(*best)) qv.push(c);
  o.set("quat", std::move(qv));
  return o;
}

bool mean_dir(const std::vector<V>& vs, V& out) {
  if (vs.empty()) return false;
  V s = {0, 0, 0};
  for (const V& v : vs) s = add(s, v);
  return unit(s, out);
}
f64 spread_deg(const std::vector<V>& vs, V m) {
  f64 mx = 0;
  for (const V& v : vs) mx = std::max(mx, angle0(v, m));
  return mx;
}
f64 spread_p90_deg(const std::vector<V>& vs, V m) {
  if (vs.empty()) return 0;
  std::vector<f64> ds;
  for (const V& v : vs) ds.push_back(angle0(v, m));
  std::sort(ds.begin(), ds.end());
  return ds[static_cast<std::size_t>(0.9 * static_cast<f64>(ds.size() - 1))];
}
bool trimmed_mean_dir(const std::vector<V>& vs, V& out) {
  V m;
  if (!mean_dir(vs, m)) return false;
  const f64 lim = spread_p90_deg(vs, m);
  std::vector<V> keep;
  for (const V& v : vs) if (angle0(v, m) <= lim + 1e-9) keep.push_back(v);
  if (!mean_dir(keep, out)) out = m;
  return true;
}
/// Back from gs[end]: readings within `band` of it; a single stray one in between is skipped.
std::pair<std::vector<std::size_t>, i32> run_back(const std::vector<V>& gs, std::size_t end, f64 band) {
  const V last = gs[end];
  std::vector<std::size_t> idx = {end};
  i32 skipped = 0;
  i64 j = static_cast<i64>(end) - 1;
  while (j >= 0) {
    if (angle0(gs[static_cast<std::size_t>(j)], last) <= band) { idx.push_back(static_cast<std::size_t>(j)); --j; }
    else if (j - 1 >= 0 && angle0(gs[static_cast<std::size_t>(j - 1)], last) <= band) { ++skipped; --j; }
    else break;
  }
  std::sort(idx.begin(), idx.end());
  return {idx, skipped};
}
std::pair<std::vector<std::size_t>, i32> find_hold(const std::vector<V>& gs, const ImuRules& r) {
  if (gs.empty()) return {{}, 0};
  auto best = run_back(gs, gs.size() - 1, r.hold_band_deg);
  if (gs.size() >= 2) {
    auto alt = run_back(gs, gs.size() - 2, r.hold_band_deg);
    if (alt.first.size() > best.first.size() + 1) best = alt;
  }
  return best;
}
bool find_ref(const std::vector<V>& gs, V g0, std::size_t before, const ImuRules& r, V& out) {
  const std::size_t n = static_cast<std::size_t>(r.ref_min_n);
  for (i64 end = static_cast<i64>(before); end >= static_cast<i64>(n); --end) {
    std::vector<V> win(gs.begin() + (end - static_cast<i64>(n)), gs.begin() + end);
    bool level = true;
    for (const V& v : win) level = level && angle0(g0, v) <= r.level_deg;
    if (!level) continue;
    V m;
    if (mean_dir(win, m) && spread_deg(win, m) <= r.ref_spread_deg) { out = m; return true; }
  }
  return false;
}
f64 r2(f64 x) { return std::round(x * 100) / 100; }
std::string fmt(const char* f, f64 a, f64 b = 0) {
  char t[160];
  std::snprintf(t, sizeof t, f, a, b);
  return t;
}
std::vector<V> gravities(const std::vector<ImuSample>& samples) {
  std::vector<V> gs;
  for (const ImuSample& s : samples) {
    V v = {s.g[0], s.g[1], s.g[2]};
    V u;
    if (std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) && unit(v, u)) gs.push_back(u);
  }
  return gs;
}
}  // namespace

json::Value solve_imu_mount(const std::map<std::string, std::vector<ImuSample>>& samples, const ImuSolveOptions& o) {
  const ImuRules& rules = o.rules;
  json::Value res = json::Value::object();
  res.set("ok", false);
  res.set("reason", nullptr);
  json::Value steps = json::Value::object();
  auto get = [&](const char* k) { auto it = samples.find(k); return it == samples.end() ? std::vector<ImuSample>{} : it->second; };
  V hg;
  if (!unit({o.home_gravity[0], o.home_gravity[1], o.home_gravity[2]}, hg)) { res.set("reason", "home_gravity is zero"); return res; }
  const bool full = o.mode != "coarse";
  std::vector<std::string> need = full ? std::vector<std::string>{"fwd", "back", "left", "right"} : std::vector<std::string>{"fwd"};
  std::vector<std::string> optional = full ? std::vector<std::string>{} : std::vector<std::string>{"back"};
  auto fail_with = [&](const std::string& reason, const std::vector<std::string>& redo) {
    res.set("reason", reason);
    json::Value r = json::Value::array();
    for (const std::string& s : redo) r.push(s);
    res.set("redo", std::move(r));
    res.set("steps", steps);
    return res;
  };
  // still
  V g0{};
  bool have_g0 = false;
  {
    const std::vector<ImuSample> raw = get("still");
    const std::vector<V> gs = gravities(raw);
    json::Value st = json::Value::object();
    st.set("step", "still"); st.set("name", step_name("still")); st.set("n", static_cast<i32>(gs.size()));
    st.set("dropped", static_cast<i32>(raw.size() - gs.size())); st.set("ok", false);
    if (static_cast<i32>(gs.size()) < rules.still_min_n) {
      st.set("msg", fmt("Only %.0f readings standing still (at least %.0f): the data broke off, or too short", static_cast<f64>(gs.size()), rules.still_min_n));
    } else if (!trimmed_mean_dir(gs, g0)) {
      st.set("msg", "The still readings add up to zero: no direction");
    } else {
      const f64 spread = spread_p90_deg(gs, g0);
      st.set("spread_deg", r2(spread));
      st.set("max_dev_deg", r2(spread_deg(gs, g0)));
      if (spread > rules.still_max_spread_deg) st.set("msg", fmt("The readings wobbled %.1f degrees standing still (at most %.1f): hold it steady, do not touch the table, again", spread, rules.still_max_spread_deg));
      else { st.set("ok", true); st.set("msg", "steady"); have_g0 = true; }
    }
    steps.set("still", std::move(st));
  }
  std::map<std::string, V> gm, refs;
  std::vector<std::string> order = need;
  for (const std::string& k : optional) order.push_back(k);
  for (const std::string& k : order) {
    if (!have_g0) {
      json::Value st = json::Value::object();
      st.set("step", k); st.set("name", step_name(k)); st.set("ok", false); st.set("msg", "The still step must pass first");
      steps.set(k, std::move(st));
      continue;
    }
    const std::vector<ImuSample> raw = get(k.c_str());
    if (std::find(optional.begin(), optional.end(), k) != optional.end() && raw.empty()) continue;
    const std::vector<V> gs = gravities(raw);
    const std::string name = step_name(k);
    json::Value st = json::Value::object();
    st.set("step", k); st.set("name", name); st.set("n", static_cast<i32>(gs.size()));
    st.set("dropped", static_cast<i32>(raw.size() - gs.size())); st.set("ok", false);
    if (gs.empty()) { st.set("msg", "\"" + name + "\" has no readings"); steps.set(k, std::move(st)); continue; }
    auto [idx, skipped] = find_hold(gs, rules);
    std::vector<V> hold;
    for (std::size_t i : idx) hold.push_back(gs[i]);
    V ref;
    const bool leveled = find_ref(gs, g0, idx[0], rules, ref);
    st.set("ref", leveled ? "held level" : "on the table");
    if (!leveled) ref = g0;
    st.set("ref_offset_deg", r2(angle0(g0, ref)));
    V g;
    const bool has_g = mean_dir(hold, g);
    const f64 tilt = has_g ? angle0(ref, g) : 0;
    f64 tmax = 0;
    for (const V& v : hold) tmax = std::max(tmax, angle0(ref, v));
    st.set("n_used", static_cast<i32>(hold.size())); st.set("skipped", skipped);
    if (has_g) { st.set("tilt_deg", r2(tilt)); st.set("spread_deg", r2(spread_deg(hold, g))); }
    st.set("max_tilt_deg", r2(tmax));
    if (static_cast<i32>(hold.size()) < rules.hold_min_n || !has_g)
      st.set("msg", "\"" + name + "\" did not hold still once tilted (" + std::to_string(hold.size()) + " held readings): tilt, then hold 1 second");
    else if (tilt < rules.tilt_min_deg)
      st.set("msg", "\"" + name + "\" " + fmt("tilted only %.1f degrees, at least %.0f", tilt, rules.tilt_min_deg));
    else if (tmax > rules.tilt_max_deg)
      st.set("msg", "\"" + name + "\" " + fmt("tilted %.0f degrees, too much (at most %.0f): the feet slip, the readings are unsteady", tmax, rules.tilt_max_deg));
    else {
      st.set("ok", true);
      st.set("msg", fmt("tilted %.0f degrees", tilt));
      gm[k] = g;
      refs[k] = ref;
    }
    steps.set(k, std::move(st));
  }
  {
    std::vector<std::string> bad;
    std::string reason;
    auto consider = [&](const std::string& k) {
      const json::Value* st = steps.find(k);
      if (st && !(*st)["ok"].as_bool()) { if (bad.empty()) reason = (*st)["msg"].as_string(); bad.push_back(k); }
    };
    consider("still");
    for (const std::string& k : need) consider(k);
    for (const std::string& k : optional) consider(k);
    if (!bad.empty()) return fail_with(reason, have_g0 ? bad : std::vector<std::string>{"still"});
  }
  const V up = scale(g0, -1.0);
  V axis0;
  if (!unit(horiz({1, 0, 0}, up), axis0)) unit(horiz({0, 1, 0}, up), axis0);
  std::map<std::string, f64> c;
  for (auto& [k, g] : gm) {
    f64 az;
    if (!signed_angle_deg(axis0, horiz(sub(g, refs[k]), up), up, az)) return fail_with("\"" + std::string(step_name(k)) + "\": the direction of the tilt cannot be told: do this step again", {k});
    c[k] = wrap180(az - expect_dir(k));
  }
  json::Value q = json::Value::object();
  auto pair = [&](const char* a, const char* b) {
    if (!c.count(a) || !c.count(b)) return true;
    const f64 d = std::fabs(wrap180(c[a] - c[b]));
    q.set(std::string(a) == "fwd" ? "fb_pair_deg" : "lr_pair_deg", r2(d));
    if (d > rules.pair_max_deg) {
      res.set("quality", q);
      fail_with(std::string(step_name(a)) + " and " + step_name(b) + fmt(" do not agree (%.0f degrees apart, they should be opposite): tilted the same way twice?", d), {a, b});
      return false;
    }
    return true;
  };
  if (!pair("fwd", "back") || !pair("left", "right")) return res;
  f64 psi_fb = 0, psi_lr = 0, crs = 0;
  if (full) {
    circ_mean_deg({c["fwd"], c["back"]}, psi_fb);
    circ_mean_deg({c["left"], c["right"]}, psi_lr);
    crs = std::fabs(wrap180(psi_fb - psi_lr));
    q.set("cross_deg", r2(crs));
    if (crs > 90.0) {
      res.set("quality", q);
      const bool trust = o.old_verified;
      if (trust && std::fabs(wrap180(psi_lr)) > std::fabs(wrap180(psi_fb)))
        return fail_with("Tilt left and tilt right were swapped: left and right are the duck's own (facing you, its left is at your right hand)", {"left", "right"});
      if (trust) return fail_with("Tilt forward and tilt back were swapped: forward is the head going down", {"fwd", "back"});
      return fail_with("One pair was swapped: forward is the head going down; left and right are the duck's own (facing you, its left is at your right hand)", {"fwd", "back", "left", "right"});
    }
  }
  std::vector<f64> all;
  for (auto& [k, v] : c) all.push_back(v);
  // (Python keeps the dict's order of insertion: the steps in the order they were solved)
  all.clear();
  for (const std::string& k : order) if (c.count(k)) all.push_back(c[k]);
  f64 psi = 0;
  circ_mean_deg(all, psi);
  std::string worst;
  f64 worst_abs = -1;
  for (const std::string& k : order) {
    if (!c.count(k)) continue;
    const f64 s = std::fabs(wrap180(c[k] - psi));
    json::Value st = steps[k];
    st.set("skew_deg", r2(s));
    steps.set(k, st);
    if (s > worst_abs) { worst_abs = s; worst = k; }
  }
  q.set("max_skew_deg", r2(worst_abs));
  res.set("quality", q);
  if (worst_abs > rules.skew_max_deg) return fail_with("\"" + std::string(step_name(worst)) + "\" " + fmt("was %.0f degrees askew: tilt the way the arrow in 3D points, do not twist", worst_abs), {worst});
  json::Value notes = json::Value::array(), confirm = json::Value::array();
  if (full) {
    if (crs > rules.cross_max_deg) {
      std::vector<std::string> redo;
      if (o.old_verified) redo = std::fabs(wrap180(psi_lr)) > std::fabs(wrap180(psi_fb)) ? std::vector<std::string>{"left", "right"} : std::vector<std::string>{"fwd", "back"};
      else redo = {"fwd", "back", "left", "right"};
      return fail_with(fmt("Forward-back and left-right are not at right angles (%.0f degrees off, the heading errs by half that): twisted while tilting? Follow the arrows: straight forward, back, left, right", crs), redo);
    }
    q.set("grade", crs <= rules.good_cross_deg && worst_abs <= rules.good_skew_deg ? "good" : "ok");
    q.set("yaw_uncert_deg", r2(std::max(crs / 2, 0.5)));
  } else {
    q.set("grade", "coarse");
    notes.push("Coarse: only still and forward were used, left and right not checked; held in the hands, the stance correction is rough. Calibrate standing once it can stand");
  }
  res.set("quality", q);
  const f64 p = rad(psi);
  const V x_dir = add(scale(axis0, std::cos(p)), scale(cross(up, axis0), std::sin(p)));
  // _finish: up + forward -> three axes -> correction / new mount
  V y;
  unit(cross(up, x_dir), y);
  const V x = cross(y, up);
  const M r_lm = {x, y, up};
  const M r_bl = mat_from_q(q_between(kDown, hg));
  const M r_bm = mat_mul(r_bl, r_lm);
  const Q corr = q_from_mat(r_bm);
  json::Value cv = json::Value::array();
  for (f64 v : corr) cv.push(std::round(v * 1e9) / 1e9);
  res.set("correction", std::move(cv));
  const f64 hp = deg(std::atan2(hg[0], -hg[2])), hroll = deg(std::atan2(hg[1], -hg[2]));
  json::Value parts = json::Value::object();
  parts.set("total_deg", r2(q_angle_deg(corr)));
  f64 yaw = 0, stand = 0;
  const bool body = o.frame == "body";
  if (body) {
    parts.set("pitch_deg", r2(deg(std::atan2(g0[0], -g0[2])) - hp));
    parts.set("roll_deg", r2(deg(std::atan2(g0[1], -g0[2])) - hroll));
    signed_angle_deg({1, 0, 0}, x, up, yaw);
    parts.set("yaw_deg", r2(yaw));
    stand = angle0(g0, hg);
    parts.set("stand_tilt_deg", r2(stand));
  }
  res.set("parts", parts);
  Q mount{};
  bool has_mount = true;
  if (!body) mount = corr;
  else if (o.has_old_mount) mount = q_normalize(q_mul(corr, q_normalize({o.old_mount[0], o.old_mount[1], o.old_mount[2], o.old_mount[3]})));
  else { has_mount = false; notes.push("No old mount was given: only the correction, no new mount"); }
  json::Value standard;
  if (has_mount) {
    json::Value mv = json::Value::array();
    for (f64 v : mount) mv.push(std::round(v * 1e9) / 1e9);
    res.set("mount", std::move(mv));
    standard = describe_mount(mount);
    res.set("standard", standard);
  }
  if (body && o.old_verified) {
    const f64 tot = q_angle_deg(corr);
    const f64 yaw2 = r2(yaw);
    if (std::fabs(yaw2) > rules.flip_deg) {
      if (o.old_source == "coarse") confirm.push(fmt("The heading changes by %+.0f degrees: the last coarse calibration may have been done the wrong way round (it checked only forward). Compare with how the module is mounted before writing", yaw2));
      else confirm.push(fmt("The heading changes by %+.0f degrees. Most likely forward-back and left-right were both swapped (as if the duck had turned round). Write it only if the IMU module really is mounted turned", yaw2));
    } else if (tot > rules.big_change_deg) {
      confirm.push(fmt("%.1f degrees from the present mount, which is a lot: is the module mounted crooked, or mounted differently? Confirm before writing", tot));
    }
  }
  if (body && full) {
    if (r2(stand) > rules.stand_confirm_deg)
      confirm.push(fmt("Standing, the reading is %.1f degrees from the official HOME (the main program allows %.0f upright when it checks the mount): most likely the legs' zeros, an uneven table or a hand on the duck. Confirm the module is mounted crooked before writing", r2(stand), rules.stand_confirm_deg));
    notes.push(fmt("Standing, the reading is %+.1f degrees forward of the official HOME", r2(deg(std::atan2(g0[0], -g0[2])) - hp)) +
               fmt(" and %+.1f degrees to the left; both are folded into the mount (the IMU alone cannot tell a crooked module from legs that tilt the body: calibrate the legs' zeros first)", r2(deg(std::atan2(g0[1], -g0[2])) - hroll)));
  }
  if (!full && has_mount) {
    const f64 off = standard["off_deg"].as_number();
    confirm.push("Coarse result: " + standard["text"].as_string() + (off >= 1 ? fmt(" (%.0f degrees further)", off) : std::string()) +
                 ". Compare with how the module is mounted and write only if it agrees (the main program cannot check left and right)");
  }
  if (has_mount && standard["off_deg"].as_number() > 20)
    notes.push("The new mount is " + fmt("%.0f degrees", standard["off_deg"].as_number()) + " from the nearest standard mount (" + standard["text"].as_string() + "): is the module mounted at a slant?");
  res.set("notes", std::move(notes));
  res.set("confirm", std::move(confirm));
  res.set("steps", steps);
  res.set("redo", json::Value::array());
  res.set("ok", true);
  return res;
}

}  // namespace kern::robot
