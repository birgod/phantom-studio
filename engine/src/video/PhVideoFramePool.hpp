#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"
#include "video/PhVideoFrame.hpp"

#include <memory>

/**
 * @brief Recycled video frame buffers for a live source
 *
 * A capture produces a frame every 16ms forever. Allocating one each time means
 * megabytes of allocation and release per second (a 1080p RGBA frame is 8MB),
 * which is paid on the producer's thread and again by the allocator when the
 * consumer lets go. Nothing about the frames differs between iterations, so
 * they are handed back and used again.
 *
 * The frame is still a plain `shared_ptr<PhImage>`: consumers hold it for as
 * long as they like and know nothing about pooling. Returning it is what
 * releasing it does.
 *
 * Video only, deliberately: audio does not need this. It flows through the
 * preallocated ring of a PhAudioTap, so nothing on that path allocates per
 * block, and a "media" pool would promise a generality nobody uses.
 *
 * Thread-safe. The producer acquires; the release happens on whichever thread
 * drops the last reference, which is usually a different one.
 */
class PH_API PhVideoFramePool {
public:
  // `capacity` is how many buffers are kept for reuse. Beyond it, frames are
  // allocated and freed normally -- a consumer that hoards frames costs memory
  // rather than starving the producer, because a capture that has to wait for a
  // buffer would drop a frame instead.
  explicit PhVideoFramePool(size_t capacity = 4);
  ~PhVideoFramePool();

  PhVideoFramePool(const PhVideoFramePool &) = delete;
  PhVideoFramePool &operator=(const PhVideoFramePool &) = delete;

  // A frame of this shape, reused when one is free. Its contents are whatever
  // the previous user left: a producer overwrites every pixel it hands on.
  //
  // The frame is ready to fill and to publish: storage, the typed image view
  // and plane 0 all point at the same recycled buffer.
  PhVideoFrame acquire(int width, int height, PhPixelFormat format);

  // The buffer alone, for a producer that has no frame to describe yet.
  std::shared_ptr<PhImage> acquireImage(int width, int height,
                                        PhPixelFormat format);

  // Buffers currently held for reuse (not the ones in flight).
  size_t available() const;

private:
  struct Impl;
  // Shared, not unique: a frame outliving its pool must still be able to say so
  // when it is released, and a dangling deleter is not a thing that can be
  // debugged after the fact.
  std::shared_ptr<Impl> _impl;
};
