#pragma once

#include "kern/core/base.h"

namespace kern::detail {

// Per-renderer controller for optional work in the existing HDR resolve.
// Only presented frames advance it. GPU timings are asynchronous and optional.
class FrameBudget {
 public:
  bool edges() const { return level_ >= 1; }
  bool reflections() const { return level_ >= 2; }

  void pause() {
    previous_ = 0;
    pressure_ = spare_ = 0;
  }

  void observe(f64 now, f64 gpu_ms) {
    constexpr f64 target = 1000.0 / 60.0;
    const f64 dt = now - previous_;
    if (previous_ <= 0 || dt <= 0 || dt > 1000) {
      pause();
      previous_ = now;
      return;
    }
    previous_ = now;
    // Allow vsync jitter. A lone missed refresh must not toggle the image.
    if (dt > target * 1.18 || gpu_ms > target * 0.94) {
      spare_ = 0;
      if (level_ && ++pressure_ >= 4) {
        --level_;
        pressure_ = 0;
        // A failed probe gets progressively longer cooldowns, up to 16 s.
        if (now - promoted_ < 1000 && promoted_ > 0 && delay_ < 16000) delay_ *= 2;
        promoted_ = 0;
      }
      return;
    }
    if (pressure_) --pressure_;
    if (dt > target * 1.06 || gpu_ms > target * 0.75) {
      spare_ = 0;
      return;
    }
    spare_ += dt;
    if (spare_ >= delay_ && level_ < 2) {
      ++level_;
      promoted_ = now;
      spare_ = 0;
    }
    if (spare_ > 16000) delay_ = 2000;
  }

 private:
  i32 level_ = 2, pressure_ = 0;
  f64 previous_ = 0, spare_ = 0, promoted_ = 0, delay_ = 2000;
};

}  // namespace kern::detail
