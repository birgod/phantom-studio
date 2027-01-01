#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "core/PhReadAhead.hpp"
#include "core/PhUvPlacement.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhMesh3d;

// Where the moments of a mesh that moves by itself are
// (Ph3dDecodePrimitive::moves).
struct PhMeshMotion {
  std::string file;
  Ph3dDecodeParams params; // it was decoded with
  std::string key;         // of the primitive
  std::vector<double> times;
  // Of one that no light shines on, as phMeshFromDecoded has it.
  std::optional<PhUvPlacement> unlit;
};

// Those moments, one after another: read on
// threads, ahead of what is asked for, and kept for as long as there is room
// (PhReadAhead). All that play share the threads and 1 GB.
class PH_API PhMeshReel {
public:
  // Either is there, as in Ph3dDecodeMoment.
  struct Moment {
    std::vector<PhVector3f> positions, normals;
    std::shared_ptr<PhMesh3d> mesh; // ⚠️ not to be changed
  };
  using Frame = std::shared_ptr<const Moment>;
  using Source = std::shared_ptr<const PhMeshMotion>;

  PhMeshReel();
  // Waits for what is being read.
  ~PhMeshReel();
  PhMeshReel(const PhMeshReel &) = delete;
  PhMeshReel &operator=(const PhMeshReel &) = delete;

  // Another one begins with nothing read.
  void setSource(Source source);
  const Source &source() const;

  // As PhReadAhead has them; past the end comes the beginning.
  Frame frame(size_t index, bool isBackwards = false);
  Frame findFrame(size_t index) const;
  bool isBroken(size_t index) const;
  std::string error() const;
  void release();

  // What they share, for as long as anything plays.
  static std::shared_ptr<PhReadAhead::Pool> sharedPool();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
