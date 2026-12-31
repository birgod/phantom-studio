#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

// A component that is worked out step by step, and that a Simulation Cache can
// write down and show again without that: a body, smoke, particles.
class PH_API PhCachedSimulation3d {
public:
  // One moment of it, and what makes of that what is kept, on another thread.
  struct Record {
    std::vector<uint8_t> bytes;
    std::function<void(std::vector<uint8_t> &)> pack;
    size_t held = 0; // bytes that `pack` holds on to
    bool isEmpty() const { return bytes.empty() && !pack; }
  };
  // What is shown: `share` of the way from one record to the next, which is
  // `later` seconds after the first.
  struct Replay {
    std::span<const uint8_t> from;
    std::span<const uint8_t> to; // empty: there is no next
    float share = 0.0f;
    float later = 0.0f;
    bool isOther = true; // `from` is not what it was last time
    // From the cache's node, as it is now, to the world.
    PhMatrix4f toWorld;
  };

  virtual ~PhCachedSimulation3d() = default;

  // What its records are, and PhFrameCacheTrack::stride of them. The same for
  // as long as they are to be read.
  virtual std::string_view recordKind() const = 0;
  virtual uint32_t recordStride() const { return 0; }
  // The GPU has it: it is what was drawn last until its next content update.
  virtual bool isRecordedFromGpu() const { return false; }
  // Whether there is something of it that moves by itself.
  virtual bool isSimulated() const { return true; }
  // As it is now, by where things are from the cache's node; empty while it is
  // not there. ⚠️ May wait for the GPU.
  virtual Record takeRecord(const PhMatrix4f &fromWorld) = 0;

  // While it is replayed nothing of it is worked out.
  virtual void setReplayed(bool replayed) = 0;
  // Only while it is. False for what is not of it, as it is now.
  virtual bool showRecord(const Replay &replay) = 0;
};

// Places as whole numbers, for records of a stride.
struct PH_API PhRecordedPlaces {
  // 15 micrometres, as far as 32 km either way.
  static constexpr float PerMetre = 65536.0f;
  // What one body takes: whether it is there, where, and how it is turned.
  static constexpr uint32_t PoseStride = 8;

  static void addPoint(std::vector<int32_t> &out, const PhVector3f &point);
  static PhVector3f pointAt(std::span<const uint8_t> bytes, size_t number);

  struct Pose {
    PhVector3f position{0.0f, 0.0f, 0.0f};
    PhQuaternionf rotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool isThere = false;
    // Seen from elsewhere: `matrix` goes there. It is not stretched by it.
    Pose in(const PhMatrix4f &matrix) const;
  };
  static void addPose(std::vector<int32_t> &out, const Pose &pose);
  // Where a replay has the `number`th.
  static Pose poseAt(const PhCachedSimulation3d::Replay &replay, size_t number);

  static std::vector<uint8_t> bytesOf(const std::vector<int32_t> &numbers);
};
