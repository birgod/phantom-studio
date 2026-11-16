#include "gpu/PhGpuSharedSwapchain.hpp"

#include "core/PhLog.hpp"
#include "gpu/PhGpuDevice.hpp"

#include <atomic>
#include <mutex>

#include <SDL3/SDL_error.h>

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

struct PhGpuSharedSwapchainWriter::Impl {
  std::shared_ptr<PhGpuSharedSwapchain> swapchain;
  std::vector<std::unique_ptr<PhGpuTexture>> textures;
  // The texture begin() handed out, until commit() or cancel().
  int drawing = -1;
  // The one committed, until the GPU has finished it and it is published.
  int pending = -1;
  uint64_t pendingFrameIndex = 0;
  uint64_t publishedFrameIndex = 0;
  bool rejected = false;

  void abandon() {
    if (swapchain) {
      if (drawing >= 0)
        swapchain->cancelWrite(drawing);
      if (pending >= 0)
        swapchain->cancelWrite(pending);
    }
    drawing = -1;
    pending = -1;
    // Each waits for a write still on the GPU before it goes (see
    // PhGpuTexture::destroy).
    textures.clear();
  }
};

PhGpuSharedSwapchainWriter::PhGpuSharedSwapchainWriter()
    : _impl(std::make_unique<Impl>()) {}

PhGpuSharedSwapchainWriter::~PhGpuSharedSwapchainWriter() { _impl->abandon(); }

bool PhGpuSharedSwapchainWriter::bind(
    std::shared_ptr<PhGpuSharedSwapchain> swapchain, PhGpuDevice &device) {
  if (_impl->swapchain == swapchain)
    return isOpen();

  _impl->abandon();
  _impl->swapchain = std::move(swapchain);
  if (!_impl->swapchain)
    return false;
  if (_impl->rejected) {
    _impl->swapchain->reject();
    return false;
  }
  if (_impl->swapchain->rejected())
    return false;

  const auto &desc = _impl->swapchain->desc();
  for (const auto &external : desc.textures) {
    auto texture = device.newTexture();
    if (texture) {
      texture->setType(PhGpuTextureType::Texture2D);
      texture->setFormat(desc.format);
      texture->setUsage(desc.usage);
      texture->setSize(desc.width, desc.height);
      texture->setMipLevels(1);
      texture->setExternal(external);
    }
    if (!texture || !texture->create()) {
      // Another adapter than the consumer's, most likely: a shared texture
      // can only be opened by the GPU it was made on.
      PH_LOG_WARN("The GPU device cannot open the textures shared with it "
                  "({}); the pictures are sent as pixels instead",
                  SDL_GetError());
      _impl->textures.clear();
      _impl->swapchain->reject();
      _impl->rejected = true;
      return false;
    }
    _impl->textures.push_back(std::move(texture));
  }
  return isOpen();
}

void PhGpuSharedSwapchainWriter::release() {
  _impl->abandon();
  _impl->swapchain.reset();
}

const std::shared_ptr<PhGpuSharedSwapchain> &
PhGpuSharedSwapchainWriter::swapchain() const {
  return _impl->swapchain;
}

bool PhGpuSharedSwapchainWriter::isOpen() const {
  return _impl->swapchain && !_impl->textures.empty();
}

PhGpuTexture *PhGpuSharedSwapchainWriter::begin() {
  if (!isOpen() || _impl->drawing >= 0 || _impl->pending >= 0)
    return nullptr;
  _impl->drawing = _impl->swapchain->acquireForWrite();
  return _impl->drawing >= 0 ? _impl->textures[_impl->drawing].get() : nullptr;
}

void PhGpuSharedSwapchainWriter::commit(uint64_t frameIndex) {
  if (_impl->drawing < 0)
    return;
  _impl->pending = _impl->drawing;
  _impl->pendingFrameIndex = frameIndex;
  _impl->drawing = -1;
}

void PhGpuSharedSwapchainWriter::cancel() {
  if (_impl->drawing < 0)
    return;
  _impl->swapchain->cancelWrite(_impl->drawing);
  _impl->drawing = -1;
}

bool PhGpuSharedSwapchainWriter::isPending() const {
  return _impl->pending >= 0;
}

bool PhGpuSharedSwapchainWriter::publish(bool wait) {
  if (_impl->pending < 0)
    return false;
  auto &texture = *_impl->textures[_impl->pending];
  if (wait)
    texture.waitForWrite();
  else if (!texture.writeFinished())
    return false;
  _impl->swapchain->publish(_impl->pending, _impl->pendingFrameIndex);
  _impl->publishedFrameIndex = _impl->pendingFrameIndex;
  _impl->pending = -1;
  return true;
}

uint64_t PhGpuSharedSwapchainWriter::publishedFrameIndex() const {
  return _impl->publishedFrameIndex;
}
