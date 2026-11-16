#pragma once

#include <core/PhImage.hpp>
#include <core/PhTimecode.hpp>
#include <reflection/PhApi.hpp>

#include <cstdint>
#include <memory>
#include <optional>

// A frame can be split across separate allocations (Hap Q Alpha carries its
// colour and its alpha as two block-compressed planes).
inline constexpr int PhVideoMaxPlanes = 3;

// What is behind a frame's pixels.
//
// One value today, and that is the point of naming it rather than assuming:
// every consumer is written to ask instead of reaching for planeData, so the
// day a frame arrives already in video memory (hardware decode, GPUDirect) the
// ones that cannot use it say so instead of reading a null pointer. Adding that
// case later is a new enumerator and a new field -- not an audit of everyone
// who ever touched a frame.
enum class PhVideoFrameMemory {
  Cpu, // planeData points at readable bytes owned by `storage`
};

// One video frame, in flight.
//
// `storage` owns the pixels and is whatever the producer found convenient -- a
// buffer, a lease from a PhVideoFramePool, an SDK frame with its own release
// call wired into the deleter. The frame is valid for exactly as long as it is
// held, which is why there is no release call to pair with producing it:
// dropping the frame is the release.
//
// This is what every media source hands out, not just a codec. It carries the
// two things PhImage does not and a stream cannot do without: a presentation
// time, and the ability to borrow memory somebody else owns.
struct PhVideoFrame {
  int width = 0;
  int height = 0;
  PhPixelFormat format = PhPixelFormat::Unknown;
  double ptsSec = 0.0;
  // For a live picture: its place in the stream, and when it was taken, on
  // PhFrameStamp::now()'s clock -- what lets something measured at the same
  // moment be told from something measured a frame later. 0 when the source
  // does not say.
  uint64_t sequence = 0;
  int64_t captureTimeNs = 0;
  // The timecode the signal carried with this frame: SDI's RP 188 or VITC,
  // NDI's frame timecode. Its rate is the signal's; a 50 or 60 frame signal
  // may count its labels at half that (a label a pair of frames). Empty when
  // the signal carried none.
  std::optional<PhTimecode> timecode;
  PhVideoFrameMemory memory = PhVideoFrameMemory::Cpu;
  int planeCount = 0;
  const uint8_t *planeData[PhVideoMaxPlanes]{};
  int planeStride[PhVideoMaxPlanes]{};
  int planeOffset[PhVideoMaxPlanes]{};
  int dataSize = 0;
  // Whatever owns the bytes. Opaque because it is not always ours: an SDK frame
  // released by its own call, a lease from a pool, a plain buffer.
  std::shared_ptr<void> storage;
  // The same thing, typed, when the storage happens to be a PhImage -- which is
  // what a pool hands out. It is the fast path for everything that already
  // knows how to take an image (the texture upload, with its block-compressed
  // and YCoCg cases), so that logic is not written a second time for frames.
  // Null when the frame borrows memory of another shape.
  std::shared_ptr<const PhImage> image;

  bool isValid() const {
    return width > 0 && height > 0 && format != PhPixelFormat::Unknown;
  }

  // Whether the pixels can be read from here. Ask before reaching for
  // planeData: a frame that lives elsewhere answers no.
  bool isCpu() const { return memory == PhVideoFrameMemory::Cpu; }
};

// Describe an image that already exists as a frame, without copying it. For
// producers that do not allocate through a pool -- a decoder handing on what it
// decoded, a still standing in for a stream.
inline PhVideoFrame phVideoFrameFromImage(std::shared_ptr<const PhImage> image,
                                          double ptsSec = 0.0) {
  PhVideoFrame frame;
  if (!image || !image->isValid())
    return frame;
  frame.width = image->width();
  frame.height = image->height();
  frame.format = image->format();
  frame.ptsSec = ptsSec;
  frame.memory = PhVideoFrameMemory::Cpu;
  frame.planeCount = 1;
  frame.planeData[0] = image->data();
  frame.planeStride[0] =
      static_cast<int>(phImageRowBytes(image->width(), image->format()));
  frame.dataSize = static_cast<int>(image->totalBytes());
  frame.image = image;
  frame.storage = std::const_pointer_cast<PhImage>(image);
  return frame;
}
