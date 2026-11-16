#include "video/PhVideoFramePool.hpp"

#include <mutex>
#include <vector>

struct PhVideoFramePool::Impl {
  std::mutex mutex;
  std::vector<std::unique_ptr<PhImage>> free;
  size_t capacity = 4;

  // Take a buffer of this shape, or nothing when none matches. Shape is
  // matched rather than resized: a source that changes resolution should let
  // the old buffers go rather than reallocate the same one repeatedly.
  std::unique_ptr<PhImage> take(int width, int height, PhPixelFormat format) {
    std::lock_guard lock(mutex);
    for (auto it = free.begin(); it != free.end(); ++it) {
      PhImage &image = **it;
      if (image.width() == width && image.height() == height &&
          image.format() == format) {
        auto found = std::move(*it);
        free.erase(it);
        return found;
      }
    }
    return nullptr;
  }

  void give(std::unique_ptr<PhImage> image) {
    std::lock_guard lock(mutex);
    if (free.size() >= capacity)
      return; // dropped: the allocator takes it from here
    free.push_back(std::move(image));
  }
};

PhVideoFramePool::PhVideoFramePool(size_t capacity)
    : _impl(std::make_shared<Impl>()) {
  _impl->capacity = capacity > 0 ? capacity : 1;
}

PhVideoFramePool::~PhVideoFramePool() = default;

std::shared_ptr<PhImage> PhVideoFramePool::acquireImage(int width, int height,
                                                        PhPixelFormat format) {
  if (width <= 0 || height <= 0)
    return nullptr;

  std::unique_ptr<PhImage> image = _impl->take(width, height, format);
  if (!image) {
    image = std::make_unique<PhImage>();
    image->resize(width, height, format);
  }

  // The deleter is what returns the buffer. It holds the pool weakly, so a
  // frame that outlives its pool is simply freed instead of handed to nothing.
  std::weak_ptr<Impl> pool = _impl;
  return std::shared_ptr<PhImage>(image.release(), [pool](PhImage *raw) {
    std::unique_ptr<PhImage> owned(raw);
    if (auto alive = pool.lock())
      alive->give(std::move(owned));
  });
}

size_t PhVideoFramePool::available() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->free.size();
}

PhVideoFrame PhVideoFramePool::acquire(int width, int height,
                                       PhPixelFormat format) {
  PhVideoFrame frame;
  auto image = acquireImage(width, height, format);
  if (!image)
    return frame;

  frame.width = image->width();
  frame.height = image->height();
  frame.format = image->format();
  frame.memory = PhVideoFrameMemory::Cpu;
  frame.planeCount = 1;
  frame.planeData[0] = image->data();
  frame.planeStride[0] =
      static_cast<int>(phImageRowBytes(image->width(), image->format()));
  frame.dataSize = static_cast<int>(image->totalBytes());
  frame.image = image;
  frame.storage = std::move(image);
  return frame;
}
