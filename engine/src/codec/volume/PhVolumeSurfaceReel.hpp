#pragma once

#include "codec/volume/PhVolumeCodec.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhMesh3d;

// The surfaces in files of volumes, one after another, as meshes: made on
// threads, ahead of what is asked for (PhReadAhead). They share the threads and
// the room of the meshes that move by themselves (PhMeshReel).
class PH_API PhVolumeSurfaceReel {
public:
  struct Plan {
    std::vector<std::string> files; // a frame each
    PhVolumeSurfaceRequest request; // of each
    bool isZUp = false;             // in the files; the meshes have Y up
    bool operator==(const Plan &) const = default;
  };
  // ⚠️ Not to be changed. One without vertices where there is no surface.
  using Frame = std::shared_ptr<PhMesh3d>;

  PhVolumeSurfaceReel();
  // Waits for what is being made.
  ~PhVolumeSurfaceReel();
  PhVolumeSurfaceReel(const PhVolumeSurfaceReel &) = delete;
  PhVolumeSurfaceReel &operator=(const PhVolumeSurfaceReel &) = delete;

  // Another one begins with nothing made.
  void setPlan(Plan plan);
  const Plan &plan() const;

  // As PhReadAhead has them.
  Frame frame(size_t index, bool isBackwards = false, bool goesRound = false);
  Frame findFrame(size_t index) const;
  bool isBroken(size_t index) const;
  // With the name of the file.
  std::string error() const;
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
