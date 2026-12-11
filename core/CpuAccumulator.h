#ifndef CHAOSKIT_CORE_CPUACCUMULATOR_H
#define CHAOSKIT_CORE_CPUACCUMULATOR_H

#include <cstdint>
#include <memory>
#include "CameraSystem.h"
#include "CameraSystemProcessor.h"
#include "ColorMap.h"
#include "HistogramBuffer.h"
#include "Rng.h"
#include "SystemParticle.h"

namespace chaoskit::core {

// Executes batched CPU particle accumulation into a 2D HistogramBuffer while
// tracking exact plotted iteration counts (excluding warm-up and discarded
// non-finite steps).
class CpuAccumulator {
 public:
  CpuAccumulator(const CameraSystem& system, uint32_t width, uint32_t height,
                 const ColorMap* colorMap = nullptr,
                 std::shared_ptr<Rng> rng = nullptr);

  void setSystem(const CameraSystem& system);
  void setColorMap(const ColorMap* colorMap);
  void setSize(uint32_t width, uint32_t height);
  void reset();

  // Executes a fixed budget of `stepCount` simulation ticks and returns how
  // many produced a plotted iteration (0..stepCount). Warm-up ticks (before
  // `minLifetime`) and non-finite camera outputs (NaN/Inf) are skipped; finite
  // non-warmup outputs outside the viewport still count toward
  // `plottedIterations()` for density normalization.
  //
  // Prefer this over `accumulatePlotted()` when bounded work per call matters
  // (e.g. interactive UI batches in CpuAccumulatorDriver).
  uint64_t accumulate(uint64_t stepCount);

  // Loops over `accumulate()` until `targetPlotted` finite non-warmup
  // iterations have been plotted, compensating for warm-up and discarded
  // non-finite ticks. Bails out early if `maxConsecutiveUnplottedTicks()`
  // consecutive ticks produce zero plotted iterations (e.g. a degenerate
  // formula that always emits NaN/Inf).
  //
  // Prefer this over `accumulate()` for offline/batch renders (e.g. CLI) that
  // need an exact plotted iteration budget / target IPP.
  uint64_t accumulatePlotted(uint64_t targetPlotted);

  // Sums another accumulator's histogram and plotted iterations into this
  // accumulator. Dimensions must match.
  void merge(const CpuAccumulator& other);

  // Returns the degenerate-system bailout threshold: how many consecutive
  // simulation ticks may produce zero plotted points before a target-plotted
  // loop (CPU `accumulatePlotted()` or CLI GPU dispatch) gives up instead of
  // spinning forever. Scales with `minLifetime` so long warm-ups aren't cut
  // short.
  [[nodiscard]] static uint64_t maxConsecutiveUnplottedTicks(
      int minLifetime) noexcept;

  [[nodiscard]] const HistogramBuffer& histogram() const { return buffer_; }
  [[nodiscard]] uint64_t plottedIterations() const {
    return plottedIterations_;
  }
  [[nodiscard]] uint32_t width() const {
    return static_cast<uint32_t>(buffer_.width());
  }
  [[nodiscard]] uint32_t height() const {
    return static_cast<uint32_t>(buffer_.height());
  }
  [[nodiscard]] double iterationsPerPixel() const;

 private:
  CameraSystemProcessor processor_;
  SystemParticle particle_;
  const ColorMap* colorMap_ = nullptr;
  HistogramBuffer buffer_;
  uint64_t plottedIterations_ = 0;
};

}  // namespace chaoskit::core

#endif  // CHAOSKIT_CORE_CPUACCUMULATOR_H
