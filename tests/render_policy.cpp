#include <gameboy/RenderPolicy.h>
#include <cstdio>
#include <cstdlib>

using gameboy::renderNeeded;
using gameboy::kRenderMarginUs;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "%s:%d %s\n", __FILE__, __LINE__, #condition); std::exit(1); } } while (0)

int main() {
  constexpr int64_t period = 33334, cost = 8000, frame = 16743;
  const int64_t start = 1000000;
  // Unknown sample time, unknown cost, or a sample already due: draw.
  CHECK(renderNeeded(0, start, start + frame, cost, period));
  CHECK(renderNeeded(start + 50000, start, start + frame, 0, period));
  CHECK(renderNeeded(start, start, start + frame, cost, period));
  CHECK(renderNeeded(start - 1, start, start + frame, cost, period));
  // The next frame still lands well before the sample: this one can be skipped.
  CHECK(!renderNeeded(start + 33000, start, start + frame, cost, period));
  // The next frame would finish after the sample: this one is the last that can serve it.
  CHECK(renderNeeded(start + frame + cost + kRenderMarginUs - 1, start, start + frame, cost, period));
  CHECK(!renderNeeded(start + frame + cost + kRenderMarginUs, start, start + frame, cost, period));
  // A frame that itself would finish after the sample is judged against the following one.
  CHECK(!renderNeeded(start + cost - 1, start, start + frame, cost, period));
  // A late next frame is held back by this frame's own cost.
  CHECK(renderNeeded(start + 2 * cost + kRenderMarginUs - 1, start, start - 5, cost, period));
  CHECK(!renderNeeded(start + 2 * cost + kRenderMarginUs, start, start - 5, cost, period));
  std::puts("PASS: render policy");
}
