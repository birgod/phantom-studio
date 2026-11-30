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
  PhRef<PhVrmContainer3dResource> getModel() const;
  void setModel(PhRef<PhVrmContainer3dResource> model);
  // What VRM says about the avatar; null without a VRM.
  std::shared_ptr<const PhVrmModel> getVrm() const;

  std::string getSpecVersion() const;
  std::string getName() const;
  std::string getVersion() const;
  std::vector<std::string> getAuthors() const;
  std::string getContactInformation() const;
  std::vector<std::string> getReferences() const;
  std::map<std::string, std::string> getTerms() const;
  PhDiagnostic getStatus() const;

private:
  PhRef<PhVrmContainer3dResource> _model;
};
