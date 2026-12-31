#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

// Whose frames they are.
struct PhFrameCacheTrack {
  std::string id;
  std::string name; // the same for people
  std::string kind; // what its bytes are, for whoever wrote them
  // Its frames are 32-bit whole numbers, so many to an element, and each is
  // near what it was a frame before: that is what they are packed by. 0 for
  // bytes of any other kind, packed as they are.
  uint32_t stride = 0;
};

// Frames of many things over time, in one file. Some frames after one another
// are packed together, on a thread, so that a file of any length is written and
// read a little at a time.
//
// Nothing is under the file's name until finish().
class PH_API PhFrameCacheWriter {
public:
  struct Part {
    size_t track = 0;
    std::vector<uint8_t> bytes;
    // Makes of `bytes` what is to be kept, on the thread.
    std::function<void(std::vector<uint8_t> &)> pack;
    size_t held = 0; // bytes that this holds on to until then
  };

  explicit PhFrameCacheWriter(const std::string &path);
  // What was not finished is thrown away.
  ~PhFrameCacheWriter();
  PhFrameCacheWriter(const PhFrameCacheWriter &) = delete;
  PhFrameCacheWriter &operator=(const PhFrameCacheWriter &) = delete;

  // One that comes later than the first frame was not there before.
  size_t addTrack(PhFrameCacheTrack track);
  size_t trackCount() const;
  // `seconds` later than the last. A track without a part is not there then.
  // Waits when the thread is far behind. False once anything has failed.
  bool add(double seconds, std::vector<Part> parts);
  bool finish();
  std::string error() const;

  size_t frameCount() const;
  // As packed so far, and before it was.
  uint64_t packedBytes() const;
  uint64_t rawBytes() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// Reads one, ahead of what is asked for, on a thread.
class PH_API PhFrameCacheReader {
public:
  // Null, and why in `error`, when it is not there, none, or damaged.
  static std::unique_ptr<PhFrameCacheReader> open(const std::string &path,
                                                  std::string *error = nullptr);
  ~PhFrameCacheReader();
  PhFrameCacheReader(const PhFrameCacheReader &) = delete;
  PhFrameCacheReader &operator=(const PhFrameCacheReader &) = delete;

  const std::vector<PhFrameCacheTrack> &tracks() const;
  size_t frameCount() const;
  double secondsOf(size_t frame) const;
  // Of the last frame.
  double duration() const;
  // The last one that is not later than `seconds`; else the first.
  size_t frameAt(double seconds) const;

  // What a frame holds, for as long as this is kept.
  class PH_API Frame {
  public:
    explicit operator bool() const { return _group != nullptr; }
    // Empty for one that was not there.
    std::span<const uint8_t> of(size_t track) const;

  private:
    friend class PhFrameCacheReader;
    std::shared_ptr<const struct PhFrameCacheGroup> _group;
    size_t _at = 0;
  };
  // Nothing while it is still being read, unless told to wait. What comes after
  // it is read next: before it with `isBackwards`, and past the end the
  // beginning with `goesRound`. `next` is the one that comes later, if there is
  // one and it has been read.
  Frame frame(size_t index, bool waits, bool isBackwards = false,
              bool goesRound = false, Frame *next = nullptr);
  // Something of it could not be read.
  std::string error() const;

private:
  struct Impl;
  explicit PhFrameCacheReader(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> _impl;
};
