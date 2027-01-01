#pragma once

#include "codec/volume/PhVolumeCodec.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumeSolver.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Files of volumes, one after another, as smoke to be shown (PhSmokeRecord):
// read and packed on threads, ahead of what is asked for, and kept for as long
// as there is room, so that a loop is read once.
class PH_API PhVolumeReel {
public:
  // What is kept, packed: a few hundred frames of most smoke.
  static constexpr size_t DefaultRoom = size_t(1) << 30;

  struct Plan {
    std::vector<std::string> files; // a frame each
    PhVolumeRequest request;        // of each
    PhVector3f up{0.0f, 1.0f, 0.0f};

    bool operator==(const Plan &) const = default;
    // What its frames are shown in. The warmth is as fine as the smoke up to
    // PhVolumeSolver::MaxCells, and half that where there is more.
    PhVolumeSolver::Grid grid() const;
  };
  struct Packed {
    std::vector<uint8_t> bytes; // PhSmokeRecord::packOf's
    float warmest = 0.0f;       // of the heat in it
  };
  using Frame = std::shared_ptr<const Packed>;

  PhVolumeReel();
  // Waits for what is being read.
  ~PhVolumeReel();
  PhVolumeReel(const PhVolumeReel &) = delete;
  PhVolumeReel &operator=(const PhVolumeReel &) = delete;

  // Another one begins with nothing read.
  void setPlan(Plan plan);
  const Plan &plan() const;
  void setRoom(size_t bytes);

  // Null while it is on its way, and for good when it cannot be read
  // (isBroken). Those after it are read next: before it with `isBackwards`, and
  // past the end the beginning with `goesRound`.
  Frame frame(size_t index, bool isBackwards = false, bool goesRound = false);
  // As above, without asking for anything.
  Frame findFrame(size_t index) const;
  bool isBroken(size_t index) const;
  // Why the first one that could not be read could not.
  std::string error() const;
  size_t heldBytes() const;
  // Lets go of all of it. The next frame() begins again.
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
