#pragma once

#include "codec/3d/PhMeshReel.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>

// How a mesh of a model's file moves by itself, for PhMovingMeshComponent3d: a
// simulation or a creature written out point by point. Here is where to find
// it; the file is read as it plays (PhMeshReel). An imported model makes these
// and makes them again from its file each time it opens, so they are never
// saved.
class PH_API PhMeshMotion3dResource : public PhResource {
public:
  using Source = PhMeshMotion;
  // Whole: a model that is read again replaces it. Null before there is one.
  const std::shared_ptr<const Source> &source() const { return _source; }
  void setSource(std::shared_ptr<const Source> source);

  int count() const;
  double duration() const; // seconds

private:
  std::shared_ptr<const Source> _source;
};
