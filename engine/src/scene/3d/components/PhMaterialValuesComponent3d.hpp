#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhGraphMaterial3dResource;

// Sets values of a graph's material for this node and what is under it alone:
// one of many that share a material in another colour, or a value a timeline
// moves, which cannot reach the material itself, an asset.
//
// The mesh renderers there draw with a copy of the material that has these
// values laid over its own (PhMeshRendererComponent3d::setLiveMaterialAt). The
// material stays as it is, and what is changed on it is seen here, too, where
// no value of this is over it. A node further down with one of these for the
// same material goes by its own.
class PH_API PhMaterialValuesComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaterialValuesComponent3d();
  ~PhMaterialValuesComponent3d() override;

  PhMaterialValuesComponent3d(const PhMaterialValuesComponent3d &) = delete;
  PhMaterialValuesComponent3d &
  operator=(const PhMaterialValuesComponent3d &) = delete;

  // Whose values they are; none for the first drawn with a graph that is found
  // from this node down.
  PhRef<PhGraphMaterial3dResource> material() const;
  void setMaterial(PhRef<PhGraphMaterial3dResource> material);

  // As a graph material's (PhGraphMaterial3dResource). One left out is the
  // material's.
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  void setValue(const std::string &name, const PhVariant &value);
  // What `values` can hold, the material's own as the default of each.
  PhVariant parameters() const;

  PhDiagnostic status() const;

  // Late: after what a timeline or a script set in this step.
  void lateUpdateContent() override;

protected:
  void onOwnerChanged() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
