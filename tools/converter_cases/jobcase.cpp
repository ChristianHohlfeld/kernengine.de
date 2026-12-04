#include "jobcase.h"
#include "kern/core/jobs.h"
namespace cases {
namespace {
constexpr kern::u32 kSum = 3;
/// The job: the bytes it is given, summed into four bytes (little-endian).
void sum_job(kern::Span<const kern::u8> in, std::vector<kern::u8>& out) {
  kern::u32 s = 0;
  for (std::size_t i = 0; i < in.size; ++i) s += in[i];
  out.clear();
  for (kern::u32 k = 0; k < 4; ++k) out.push_back(static_cast<kern::u8>((s >> (8 * k)) & 255u));
}
KERN_JOB(kSum, sum_job);
}  // namespace
kern::u32 sum_by_job(const std::vector<kern::u8>& bytes) {
  const kern::u32 id = kern::jobs::submit(kSum, bytes);
  std::vector<kern::u8> out;
  while (!kern::jobs::take(id, out)) kern::jobs::pump(1);
  kern::u32 s = 0;
  for (std::size_t k = 0; k < out.size() && k < 4; ++k) s |= static_cast<kern::u32>(out[k]) << (8 * k);
  return s;
}
}
