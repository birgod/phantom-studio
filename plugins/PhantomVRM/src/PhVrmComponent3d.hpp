#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include "PhVrmModel.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhVrmContainer3dResource;

// The root of a VRM avatar: which VRM it is, and who made it on what terms.
// Put there when the avatar is built from its asset (PhVrmContainer3dResource);
// what VRM says about the avatar is read from that asset, not saved with the
// scene.
class PhVrmComponent3d : public PhComponent3d {
public:
  PhRef<PhVrmContainer3dResource> model() const;
  void setModel(PhRef<PhVrmContainer3dResource> model);
  // What VRM says about the avatar; null without a VRM.
  std::shared_ptr<const PhVrmModel> vrm() const;

  std::string specVersion() const;
  std::string name() const;
  std::string version() const;
  std::vector<std::string> authors() const;
  std::string contactInformation() const;
  std::vector<std::string> references() const;
  std::map<std::string, std::string> terms() const;
  PhDiagnostic status() const;

private:
  PhRef<PhVrmContainer3dResource> _model;
};
