#include "render/PhVolumeReel.hpp"

#include "codec/PhCodecs.hpp"
#include "render/PhSmokeRecord.hpp"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <stop_token>
#include <thread>
#include <utility>

namespace {

constexpr uint32_t kSide = PhVolumeCells::BlockSide;
// Files read at once: each is unpacked by one thread for the most part.
constexpr unsigned kMostReaders = 4;
// Frames ahead at most: past that it is room taken for nothing.
constexpr size_t kAhead = 240;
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
  size_t room = DefaultRoom;

  mutable std::mutex mutex;
  std::condition_variable_any wake;
  std::shared_ptr<const Plan> shared; // `plan`, for the threads
  std::map<size_t, Frame> held;
  size_t heldBytes = 0;
  std::set<size_t> reading, broken;
  std::string error;
  std::vector<size_t> wanted; // the soonest first
  // Last, to be over before the rest goes.
  std::vector<std::jthread> readers;

  size_t next() const {
    for (const size_t index : wanted)
      if (!held.contains(index) && !reading.contains(index) &&
          !broken.contains(index))
        return index;
    return SIZE_MAX;
  }

  void read(const std::stop_token &stop) {
    std::unique_lock lock(mutex);
    while (wake.wait(lock, stop, [&] { return next() != SIZE_MAX; }) &&
           !stop.stop_requested()) {
      const size_t index = next();
      const auto now = shared;
      reading.insert(index);
      lock.unlock();
      Frame frame;
      std::string why;
      try {
        PhVolumeCells cells;
        const std::string &file = now->files[index];
        const auto *codec = PhVolumeCodecFor(file);
        if (!codec)
          why = "nothing here reads such a file";
        else if (codec->read(file, now->request, cells, why))
          frame = std::make_shared<const Packed>(
              Packed{pack(cells, *now), warmestOf(cells)});
      } catch (const std::exception &failed) {
        why = failed.what();
      }
      lock.lock();
      if (now != shared)
        continue; // and `reading` has been emptied
      reading.erase(index);
      if (frame) {
        heldBytes += frame->bytes.size();
        held.emplace(index, std::move(frame));
        makeRoom();
      } else {
        if (broken.empty())
          error = now->files[index] + ": " + why;
        broken.insert(index);
      }
    }
  }

  // Without what is wanted last, or not at all; never the first two.
  void makeRoom() {
    while (heldBytes > room && held.size() > 2) {
      size_t last = SIZE_MAX, worst = 0;
      for (const auto &[index, frame] : held) {
        const size_t rank = static_cast<size_t>(
            std::ranges::find(wanted, index) - wanted.begin());
        if (last == SIZE_MAX || rank > worst) {
          last = index;
          worst = rank;
        }
      }
      if (worst < 2)
        return;
      heldBytes -= held[last]->bytes.size();
      held.erase(last);
      // What comes after it has no room either.
      if (worst < wanted.size())
        wanted.resize(worst);
    }
  }

  void empty() {
    shared.reset();
    held.clear();
    heldBytes = 0;
    reading.clear();
    broken.clear();
    wanted.clear();
    error.clear();
  }
};

PhVolumeReel::PhVolumeReel() : _impl(std::make_unique<Impl>()) {}

PhVolumeReel::~PhVolumeReel() {
  for (auto &reader : _impl->readers)
    reader.request_stop();
  _impl->readers.clear();
}

void PhVolumeReel::setPlan(Plan plan) {
  if (_impl->plan == plan)
    return;
  const std::lock_guard lock(_impl->mutex);
  _impl->empty();
  _impl->plan = std::move(plan);
}
const PhVolumeReel::Plan &PhVolumeReel::plan() const { return _impl->plan; }

void PhVolumeReel::setRoom(size_t bytes) {
  const std::lock_guard lock(_impl->mutex);
  _impl->room = bytes;
}

PhVolumeReel::Frame PhVolumeReel::frame(size_t index, bool isBackwards,
                                        bool goesRound) {
  Impl &d = *_impl;
  const size_t count = d.plan.files.size();
  if (index >= count)
    return nullptr;
  Frame found;
  {
    const std::lock_guard lock(d.mutex);
    if (!d.shared)
      d.shared = std::make_shared<const Plan>(d.plan);
    if (const auto it = d.held.find(index); it != d.held.end())
      found = it->second;
    // As many as there will be room for, if they are like those there are; and
    // not quite, or the last would be read and dropped again and again.
    const size_t each =
        d.held.empty() ? 0 : std::max<size_t>(d.heldBytes / d.held.size(), 1);
    const size_t fit = each ? d.room / each * 4 / 5 : kMostReaders;
    const size_t most = std::min({count, kAhead, std::max<size_t>(fit, 2)});
    d.wanted.clear();
    for (size_t step = 0; step < most; ++step) {
      if (!goesRound && (isBackwards ? step > index : index + step >= count))
        break;
      d.wanted.push_back(isBackwards ? (index + count - step) % count
                                     : (index + step) % count);
    }
    if (d.next() == SIZE_MAX)
      return found;
  }
  if (d.readers.empty()) {
    const unsigned threads =
        std::clamp(std::thread::hardware_concurrency() / 3, 1u, kMostReaders);
    for (unsigned i = 0; i < std::min<size_t>(threads, count); ++i)
      d.readers.emplace_back(
          [&d](const std::stop_token &stop) { d.read(stop); });
  }
  d.wake.notify_all();
  return found;
}

PhVolumeReel::Frame PhVolumeReel::findFrame(size_t index) const {
  const std::lock_guard lock(_impl->mutex);
  const auto it = _impl->held.find(index);
  return it != _impl->held.end() ? it->second : nullptr;
}

bool PhVolumeReel::isBroken(size_t index) const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->broken.contains(index);
}

std::string PhVolumeReel::error() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->error;
}

size_t PhVolumeReel::heldBytes() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->heldBytes;
}

void PhVolumeReel::release() {
  const std::lock_guard lock(_impl->mutex);
  _impl->empty();
}
