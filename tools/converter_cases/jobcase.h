#pragma once
#include <vector>
#include "kern/core/base.h"
namespace cases {
/// What the program asks a job of the engine for (kern/core/jobs.h): the sum of the bytes, by the job of kind 3.
kern::u32 sum_by_job(const std::vector<kern::u8>& bytes);
}
