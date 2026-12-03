#pragma once

#include <stdint.h>

namespace gameboy {

// Covers tick-rounded pacing wakes and preemption by other tasks on the emulator core.
constexpr int64_t kRenderMarginUs = 2000;

// Frame n may skip drawing only if frame n+1, paced like the loop and costing as much as the last
// rendered frame, completes before the first display sample frame n itself could have served.
// sampleUs is the display's next sample time (0 when unknown); nextPacedUs is when frame n+1 is
// due on the emulation clock.
inline bool renderNeeded(int64_t sampleUs, int64_t startUs, int64_t nextPacedUs,
                         int64_t renderedCostUs, int64_t samplePeriodUs) {
  if (!sampleUs || !renderedCostUs || startUs >= sampleUs) return true;
  if (startUs + renderedCostUs > sampleUs) sampleUs += samplePeriodUs;
  int64_t next = nextPacedUs;
  if (next < startUs + renderedCostUs) next = startUs + renderedCostUs;
  return next + renderedCostUs + kRenderMarginUs > sampleUs;
}

}
