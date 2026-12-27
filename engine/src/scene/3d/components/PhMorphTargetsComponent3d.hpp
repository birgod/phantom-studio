#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhMesh3dResource;

// Moves this node's mesh (PhMeshComponent3d) by its blend shapes
// (PhMesh3d::MorphTarget), each as far as its weight: a smile, a blink, a
// muscle. `weights` lists every target of the mesh by name; a target never set
// is at the weight the mesh gives it.
//
// The mesh component keeps its mesh; what is drawn is the moved copy, and a
// skin on the same node bends the moved copy (morph, then skin -- the targets
// are offsets of the bound mesh). Moved on the CPU in the late content pass,
// only when a weight or the mesh changes; all at zero, the mesh as it is.
class PH_API PhMorphTargetsComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMorphTargetsComponent3d();
  ~PhMorphTargetsComponent3d() override;

  PhMorphTargetsComponent3d(const PhMorphTargetsComponent3d &) = delete;
  PhMorphTargetsComponent3d &
  operator=(const PhMorphTargetsComponent3d &) = delete;

  bool changesMesh() const override { return true; }

  // Every target of the mesh and its weight; names the mesh does not have
  // (yet) as they were set.
  std::map<std::string, double> weights() const;
  void setWeights(const std::map<std::string, double> &weights);
  double getWeight(const std::string &target) const;
  void setWeight(const std::string &target, double weight);
  // Weights laid over the ones set, and never saved: what something live
  // drives (a face tracker's expressions). Replaced whole; empty, none.
  void setLiveWeights(std::map<std::string, double> weights);

  // The mesh as the weights move it; null when they move nothing (or there
  // is nothing to move), and the mesh is drawn as it is.
  PhMesh3dResource *morphedMesh() const;
  // Brings the moved mesh up to the weights. Done in the late content pass,
  // and by a skin before it bends.
  void morph();
  void lateUpdateContent() override { morph(); }

  PhDiagnostic status() const;

protected:
  void onUnload() override;
};
