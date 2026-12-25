// Offline diffuse transfer for the open Micro Duck room. See bake_duck_room.py.
// Each receiver integrates cosine-weighted rays towards the walls, floor or sky.
#include <algorithm>
#include <cmath>
#include <cstdio>

struct V {
  double x, y, z;
  V operator+(V b) const { return {x + b.x, y + b.y, z + b.z}; }
  V operator-(V b) const { return {x - b.x, y - b.y, z - b.z}; }
  V operator*(V b) const { return {x * b.x, y * b.y, z * b.z}; }
  V operator*(double b) const { return {x * b, y * b, z * b}; }
  double dot(V b) const { return x * b.x + y * b.y + z * b.z; }
};

// Default 9.6 x 9.6 interior at scale 4, sampled every 0.1 units.
// Face order and tangents match duck_room::surface.
constexpr int width = 96, height = 20;
constexpr double h = 4.8, pi = 3.141592653589793;
constexpr V sun{-.511, .126, .809}, sunColor{4.6, 4.05, 3.46};
constexpr V albedo[] = {{.38, .25, .145}, {.71, .674, .604}};
constexpr V zenith{.05, .2, .62}, horizon{.52, .66, .86};
constexpr V normal[] = {{0,0,1}, {0,-1,0}, {1,0,0}, {0,1,0}, {-1,0,0}};
constexpr V ux[] = {{1,0,0}, {1,0,0}, {0,1,0}, {1,0,0}, {0,1,0}};
constexpr V uy[] = {{0,1,0}, {0,0,1}, {0,0,1}, {0,0,1}, {0,0,1}};
constexpr V origin[] = {{-h,-h,0}, {-h,h,0}, {-h,-h,0}, {-h,-h,0}, {h,-h,0}};
using Field = V[5][width+1][width+1];
Field radiance[2], indirect;

int hit(V o, V d, V& point) {
  double distance = 1e7;
  int face = -1;
  for (int f = 0; f < 5; ++f) {
    const double dn = d.dot(normal[f]);
    if (dn >= -1e-10) continue;
    const double t = (origin[f] - o).dot(normal[f]) / dn;
    if (t > 0 && t < distance) {
      face = f;
      distance = t;
    }
  }
  point = o + d * distance;
  return point.z > 2 ? -1 : face;
}

V sample(const Field& field, int f, V point) {
  const V local = point - origin[f];
  const double x = std::clamp(local.dot(ux[f]) * 10, 0., width - .00001);
  const double y = std::clamp(local.dot(uy[f]) * 10, 0., (f ? height : width) - .00001);
  const int i = int(x), j = int(y);
  const double s = x - i, t = y - j;
  const auto& grid = field[f];
  return (grid[j][i] * (1-s) + grid[j][i+1] * s) * (1-t)
       + (grid[j+1][i] * (1-s) + grid[j+1][i+1] * s) * t;
}

int main() {
  // Seed with direct sunlight and the visible sky, then three diffuse bounces.
  for (int step = 0; step < 4; ++step) {
    const int rays = step == 3 ? 2048 : 512;
    for (int f = 0; f < 5; ++f) {
      for (int y = 0; y <= (f ? height : width); ++y) {
        for (int x = 0; x <= width; ++x) {
          V p = origin[f] + ux[f] * (x * .1) + uy[f] * (y * .1);
          p.x = std::clamp(p.x, -h + .001, h - .001);
          p.y = std::clamp(p.y, -h + .001, h - .001);
          p.z = std::clamp(p.z, .001, 1.999);
          V point;
          const V direct = hit(p, sun, point) < 0 ? sunColor * (std::max(0., normal[f].dot(sun)) / pi) : V{};
          V sum{};
          for (int r = 0; r < rays; ++r) {
            const double u = (r + .5) / rays, angle = r * 2.399963229728653;
            const V d = ux[f] * (std::cos(angle) * std::sqrt(u)) + uy[f] * (std::sin(angle) * std::sqrt(u))
                      + normal[f] * std::sqrt(1-u);
            const int g = hit(p, d, point);
            sum = sum + (g < 0 ? (horizon * (1-d.z) + zenith * d.z) * .53 : sample(radiance[step % 2], g, point));
          }
          indirect[f][y][x] = sum * (1. / rays);
          radiance[1 - step % 2][f][y][x] = (indirect[f][y][x] + direct) * albedo[f != 0];
        }
      }
    }
  }
  FILE* file = std::fopen("roomgi.bin", "wb");
  if (!file) return 1;
  const auto written = std::fwrite(indirect, 1, sizeof indirect, file);
  return std::fclose(file) != 0 || written != sizeof indirect;
}
