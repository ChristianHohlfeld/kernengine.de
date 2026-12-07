#include "constref.h"
namespace cases {
// A row of the grid named once, its segments in a loop by const reference: in a value (KERN_PURE) they stay names
// for their places - const Row& row = ..., const Seg& s = ... - as in the source.
f32 total(const Grid& g, int at) {
  if (at < 0 || static_cast<std::size_t>(at) >= g.rows.size()) return 0;
  const Row& row = g.rows[static_cast<std::size_t>(at)];
  f32 t = 0;
  for (const Seg& s : row.items) t += s.a * s.b;
  return t;
}
f32 heads(const std::vector<Row>& rows) {
  f32 t = 0;
  for (const Row& r : rows) {
    if (r.items.empty()) continue;
    const Seg& h = r.items[0];
    t += h.a - h.b;
  }
  return t;
}
// A step (it changes its input): its const references are the places, written out where they are read.
void scale(std::vector<Row>& rows, f32 k) {
  for (Row& r : rows)
    for (const Seg& s : r.items) r.items[0].a += s.b * k;
}
}
