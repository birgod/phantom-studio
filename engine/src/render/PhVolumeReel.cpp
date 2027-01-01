#include "render/PhVolumeReel.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhReadAhead.hpp"
#include "render/PhSmokeRecord.hpp"

#include <algorithm>
#include <thread>
#include <utility>

namespace {

constexpr uint32_t kSide = PhVolumeCells::BlockSide;
// Files read at once: each is unpacked by one thread for the most part.
constexpr unsigned kMostReaders = 4;
// What fits in the half floats it is shown from.
constexpr float kMost = 60000.0f;

std::vector<uint8_t> pack(const PhVolumeCells &cells,
                          const PhVolumeReel::Plan &plan) {
  PhSmokeRecord record;
  record.grid = plan.grid();
  record.up = plan.up;
  const auto &blocks = plan.request.blocks;
  const auto number = [&](uint32_t x, uint32_t y, uint32_t z) {
    return x < blocks[0] && y < blocks[1] && z < blocks[2]
               ? (size_t(z) * blocks[1] + y) * blocks[0] + x
               : SIZE_MAX;
  };
  const auto smoke = [&](const std::array<uint32_t, 3> &block,
                         PhSmokeRecord::Block &out) {
    const size_t at = number(block[0], block[1], block[2]);
    const auto *density = cells.density.find(at);
    if (!density)
      return false;
    const auto *color = cells.color.find(at);
    for (size_t i = 0; i < out.size(); ++i) {
      const float much = std::min((*density)[i], kMost);
      const PhVector3f tint =
          color ? (*color)[i] : PhVector3f(1.0f, 1.0f, 1.0f);
      for (int k = 0; k < 3; ++k)
        out[i][k] = std::min(tint[k] * much, kMost);
      out[i][3] = much;
    }
    return true;
  };
  const uint32_t ratio = record.grid.ratio;
  const auto warmth = [&](const std::array<uint32_t, 3> &block,
                          PhSmokeRecord::Block &out) {
    bool isAnything = false;
    // The blocks that are in this one, and the cells of each in its cells.
    for (uint32_t z = 0; z < ratio; ++z)
      for (uint32_t y = 0; y < ratio; ++y)
        for (uint32_t x = 0; x < ratio; ++x) {
          const auto *heat =
              cells.heat.find(number(block[0] * ratio + x, block[1] * ratio + y,
                                     block[2] * ratio + z));
          if (!heat)
            continue;
          isAnything = true;
          const float share = 1.0f / float(ratio * ratio * ratio);
          for (uint32_t k = 0; k < kSide; ++k)
            for (uint32_t j = 0; j < kSide; ++j)
              for (uint32_t i = 0; i < kSide; ++i)
                out[(x * kSide + i) / ratio +
                    kSide * ((y * kSide + j) / ratio +
                             kSide * ((z * kSide + k) / ratio))][3] +=
                    share *
                    std::min((*heat)[i + kSide * (j + kSide * k)], kMost);
        }
    return isAnything;
  };
  return record.packOf(smoke, warmth);
}

float warmestOf(const PhVolumeCells &cells) {
  float warmest = 0.0f;
  for (const auto &block : cells.heat.blocks)
    warmest = std::max(warmest, std::ranges::max(block));
  return warmest;
}

} // namespace

PhVolumeSolver::Grid PhVolumeReel::Plan::grid() const {
  PhVolumeSolver::Grid grid;
  const uint32_t longest = std::ranges::max(request.blocks) * kSide;
  // Without warmth there is one cell of it to a block, for there to be one.
  grid.ratio = request.heat.empty()                 ? kSide
               : longest > PhVolumeSolver::MaxCells ? 2
                                                    : 1;
  for (size_t i = 0; i < 3; ++i) {
    grid.smoke[i] = request.blocks[i] * kSide;
    grid.flow[i] = grid.smoke[i] / grid.ratio;
  }
  grid.flowCell = request.cellSize * float(grid.ratio);
  return grid;
}

struct PhVolumeReel::Impl {
  Plan plan;
  // Each reads and keeps its own.
  std::shared_ptr<PhReadAhead::Pool> pool = std::make_shared<PhReadAhead::Pool>(
      DefaultRoom,
      std::clamp(std::thread::hardware_concurrency() / 3, 1u, kMostReaders));
  PhReadAhead frames{pool};

  static PhReadAhead::Read read(const Plan &plan, size_t index) {
    PhReadAhead::Read read;
    PhVolumeCells cells;
    const std::string &file = plan.files[index];
    const auto *codec = PhVolumeCodecFor(file);
    if (!codec) {
      read.error = "nothing here reads such a file";
    } else if (codec->read(file, plan.request, cells, read.error)) {
      auto packed = std::make_shared<const Packed>(
          Packed{pack(cells, plan), warmestOf(cells)});
      read.bytes = packed->bytes.size();
      read.item = std::move(packed);
    }
    return read;
  }
};

PhVolumeReel::PhVolumeReel() : _impl(std::make_unique<Impl>()) {}
PhVolumeReel::~PhVolumeReel() = default;

void PhVolumeReel::setPlan(Plan plan) {
  if (_impl->plan == plan)
    return;
  _impl->plan = std::move(plan);
  const auto shared = std::make_shared<const Plan>(_impl->plan);
  _impl->frames.setSource(shared->files.size(), [shared](size_t index) {
    return Impl::read(*shared, index);
  });
}
const PhVolumeReel::Plan &PhVolumeReel::plan() const { return _impl->plan; }

void PhVolumeReel::setRoom(size_t bytes) { _impl->pool->setRoom(bytes); }

PhVolumeReel::Frame PhVolumeReel::frame(size_t index, bool isBackwards,
                                        bool goesRound) {
  return std::static_pointer_cast<const Packed>(
      _impl->frames.get(index, isBackwards, goesRound));
}

PhVolumeReel::Frame PhVolumeReel::findFrame(size_t index) const {
  return std::static_pointer_cast<const Packed>(_impl->frames.find(index));
}

bool PhVolumeReel::isBroken(size_t index) const {
  return _impl->frames.isBroken(index);
}

std::string PhVolumeReel::error() const {
  const std::string why = _impl->frames.error();
  return why.empty()
             ? why
             : _impl->plan.files[_impl->frames.brokenIndex()] + ": " + why;
}

size_t PhVolumeReel::heldBytes() const { return _impl->frames.heldBytes(); }

void PhVolumeReel::release() { _impl->frames.release(); }
