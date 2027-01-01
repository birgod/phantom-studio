#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumeSolver.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuTexture;

// The smoke of a PhVolumeSolver at one moment, to be written down and shown
// again without one (PhRecordedSmoke): what there is of it, its colour and how
// warm it is, but not where its air goes.
struct PH_API PhSmokeRecord {
  // Along a side, at most.
  static constexpr uint32_t MaxCells = 512;

  PhVolumeSolver::Grid grid;
  PhVector3f up{0.0f, 1.0f, 0.0f}; // PhVolumeSolver::Settings::up
  float seconds = 0.0f;            // since it began
  // Four halves for each cell, as the textures have them.
  std::vector<uint16_t> smoke, flow;

  // ⚠️ Waits for the GPU. Nothing when there is no smoke.
  static std::optional<PhSmokeRecord> take(const PhVolumeSolver &solver,
                                           double seconds);
  // Only where there is any, a byte for each number: the root of its part of
  // the most there is within 8 cells.
  std::vector<uint8_t> pack() const;
  // The same without `smoke` and `flow`: from whoever tells what is in each
  // block of 8 cells a side, or that there is nothing. Several are asked for at
  // once. Of the warmth, which goes by the flow's cells, `w` alone counts.
  using Block = std::array<std::array<float, 4>, 512>; // x first, then y
  using Filling =
      std::function<bool(const std::array<uint32_t, 3> &block, Block &cells)>;
  std::vector<uint8_t> packOf(const Filling &smoke,
                              const Filling &warmth) const;
  size_t bytes() const { return (smoke.size() + flow.size()) * 2; }

  // To be read on the processor, a block at a time and several at once: what
  // is there, and how warm it is, the same for a record that is packed or not.
  // None when `packed` is no record. ⚠️ Both are read from where they are.
  struct Cells {
    PhVolumeSolver::Grid grid;
    Filling smoke, warmth;
  };
  Cells cells() const;
  static std::optional<Cells> cellsOf(std::span<const uint8_t> packed);
};

class PH_API PhRecordedSmoke {
public:
  PhRecordedSmoke();
  ~PhRecordedSmoke();
  PhRecordedSmoke(const PhRecordedSmoke &) = delete;
  PhRecordedSmoke &operator=(const PhRecordedSmoke &) = delete;

  // What PhSmokeRecord::pack made. Outside any pass; `commands` or a command
  // buffer of its own. False when it is none, or the GPU would not.
  bool show(std::span<const uint8_t> record,
            PhGpuCommandBuffer *commands = nullptr);
  // As PhVolumeSolver has them; null while there is nothing. Of the flow, how
  // warm it is alone.
  PhGpuTexture *smoke() const;
  PhGpuTexture *flow() const;
  PhGpuTexture *gaps() const;
  uint32_t gapBlock() const;
  const PhVolumeSolver::Grid &grid() const;
  const PhVector3f &up() const;
  float seconds() const;
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
