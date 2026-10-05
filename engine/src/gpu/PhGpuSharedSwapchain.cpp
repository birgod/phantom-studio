#include "PhGpuSharedSwapchain.hpp"
#include <atomic>
#include <mutex>

namespace {

enum class SlotState : uint8_t {
  Free,     // nobody's
  Writing,  // the producer is drawing it
  Ready,    // published, waiting to be taken
  Shown,    // the consumer is showing it
  Retiring, // shown until the consumer's last frame; free after its next
};

} // namespace

struct PhGpuSharedSwapchain::Impl {
  Desc desc;
  std::function<void()> release;

  mutable std::mutex mutex;
  std::vector<SlotState> slots;
  int ready = -1;
  int shown = -1;
  uint64_t readyFrameIndex = 0;
  uint64_t shownFrameIndex = 0;
  std::atomic<bool> rejected{false};

  bool isSlot(int index) const {
    return index >= 0 && static_cast<size_t>(index) < slots.size();
  }
};

PhGpuSharedSwapchain::PhGpuSharedSwapchain(Desc desc,
                                           std::function<void()> release)
    : _impl(std::make_unique<Impl>()) {
  _impl->desc = std::move(desc);
  _impl->release = std::move(release);
  _impl->slots.assign(_impl->desc.textures.size(), SlotState::Free);
}

PhGpuSharedSwapchain::~PhGpuSharedSwapchain() {
  if (_impl->release)
    _impl->release();
}

const PhGpuSharedSwapchain::Desc &PhGpuSharedSwapchain::desc() const {
  return _impl->desc;
}

uint32_t PhGpuSharedSwapchain::textureCount() const {
  return static_cast<uint32_t>(_impl->slots.size());
}

int PhGpuSharedSwapchain::acquireForWrite() {
  std::lock_guard lock(_impl->mutex);
  for (size_t i = 0; i < _impl->slots.size(); ++i) {
    if (_impl->slots[i] == SlotState::Free) {
      _impl->slots[i] = SlotState::Writing;
      return static_cast<int>(i);
    }
  }
  return -1;
}

void PhGpuSharedSwapchain::cancelWrite(int index) {
  std::lock_guard lock(_impl->mutex);
  if (_impl->isSlot(index) && _impl->slots[index] == SlotState::Writing)
    _impl->slots[index] = SlotState::Free;
}

void PhGpuSharedSwapchain::publish(int index, uint64_t frameIndex) {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->isSlot(index) || _impl->slots[index] != SlotState::Writing)
    return;
  // The consumer never touched the picture this one replaces, so it is free
  // at once: nothing of theirs can still be sampling it.
  if (_impl->ready >= 0)
    _impl->slots[_impl->ready] = SlotState::Free;
  _impl->slots[index] = SlotState::Ready;
  _impl->ready = index;
  _impl->readyFrameIndex = frameIndex;
}

void PhGpuSharedSwapchain::reject() { _impl->rejected.store(true); }

bool PhGpuSharedSwapchain::rejected() const { return _impl->rejected.load(); }

PhGpuSharedSwapchain::Shown PhGpuSharedSwapchain::acquireForRead() {
  std::lock_guard lock(_impl->mutex);

  // What stopped being shown a frame ago has left the consumer's GPU queue by
  // now: the frame that sampled it last was two frames back, and a renderer
  // keeps at most two in flight.
  for (auto &slot : _impl->slots)
    if (slot == SlotState::Retiring)
      slot = SlotState::Free;

  Shown result;
  if (_impl->ready >= 0) {
    if (_impl->shown >= 0)
      _impl->slots[_impl->shown] = SlotState::Retiring;
    _impl->shown = _impl->ready;
    _impl->shownFrameIndex = _impl->readyFrameIndex;
    _impl->slots[_impl->shown] = SlotState::Shown;
    _impl->ready = -1;
    result.changed = true;
  }
  result.index = _impl->shown;
  result.frameIndex = _impl->shownFrameIndex;
  return result;
}
