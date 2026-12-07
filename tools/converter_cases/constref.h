#pragma once
#include <cstddef>
#include <vector>
namespace cases {
using f32 = float;
struct Seg { f32 a = 0, b = 0; };
struct Row { std::vector<Seg> items; };
struct Grid { std::vector<Row> rows; };
f32 total(const Grid& g, int at);
f32 heads(const std::vector<Row>& rows);
void scale(std::vector<Row>& rows, f32 k);
}
