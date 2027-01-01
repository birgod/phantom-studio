#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhMesh3dResource;
class PhMeshMotion3dResource;

// Moves this node's mesh (PhMeshComponent3d) the way the file it came from has
// it, point by point: a simulation or a creature worked out in another program
// (Alembic). `time` says where in it, and the clip that comes with the model
// moves that, so it plays, stops and is blended like any other animation.
//
// The mesh component keeps its mesh; what is drawn is the moved copy, or
// another mesh altogether where the file has one for each moment. Read on
// threads ahead of the time (PhMeshReel): what is not there yet is left out,
// but in a movie, which waits for it.
class PH_API PhMovingMeshComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMovingMeshComponent3d();
  ~PhMovingMeshComponent3d() override;

  PhMovingMeshComponent3d(const PhMovingMeshComponent3d &) = delete;
  PhMovingMeshComponent3d &operator=(const PhMovingMeshComponent3d &) = delete;

  bool changesMesh() const override { return true; }

  PhRef<PhMeshMotion3dResource> motion() const;
  void setMotion(PhRef<PhMeshMotion3dResource> motion);
  double time() const; // seconds
  void setTime(double time);
  // Goes from one moment to the next in between, where both have the same
  // points.
  bool isSmooth() const;
  void setSmooth(bool smooth);
  double duration() const;
  PhDiagnostic status() const;

  // The mesh at that time; null before there is one, and the mesh component's
  // own is drawn.
  PhMesh3dResource *movedMesh() const;
  // Brings it up to the time. Done in the late content pass, and by what
  // changes the mesh after it.
  void move();

  bool hasLiveContent() const override;
  void lateUpdateContent() override { move(); }
  void onActiveInHierarchyChanged(bool active) override;

protected:
  void onUnload() override;
};
