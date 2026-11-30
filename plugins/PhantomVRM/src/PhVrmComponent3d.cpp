#include "PhVrmComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include "PhVrmContainer3dResource.hpp"

PhRef<PhVrmContainer3dResource> PhVrmComponent3d::getModel() const {
  return _model;
}

void PhVrmComponent3d::setModel(PhRef<PhVrmContainer3dResource> model) {
  _model = std::move(model);
}

std::shared_ptr<const PhVrmModel> PhVrmComponent3d::getVrm() const {
  const auto *model = _model.get();
  return model ? model->getVrm() : nullptr;
}

std::string PhVrmComponent3d::getSpecVersion() const {
  const auto vrm = getVrm();
  return vrm ? vrm->specVersion : std::string{};
}

std::string PhVrmComponent3d::getName() const {
  const auto vrm = getVrm();
  return vrm ? vrm->meta.name : std::string{};
}

std::string PhVrmComponent3d::getVersion() const {
  const auto vrm = getVrm();
  return vrm ? vrm->meta.version : std::string{};
}

std::vector<std::string> PhVrmComponent3d::getAuthors() const {
  const auto vrm = getVrm();
  return vrm ? vrm->meta.authors : std::vector<std::string>{};
}

std::string PhVrmComponent3d::getContactInformation() const {
  const auto vrm = getVrm();
  return vrm ? vrm->meta.contactInformation : std::string{};
}

std::vector<std::string> PhVrmComponent3d::getReferences() const {
  const auto vrm = getVrm();
  return vrm ? vrm->meta.references : std::vector<std::string>{};
}

std::map<std::string, std::string> PhVrmComponent3d::getTerms() const {
  const auto vrm = getVrm();
  return vrm ? vrm->meta.terms : std::map<std::string, std::string>{};
}

PhDiagnostic PhVrmComponent3d::getStatus() const {
  if (!_model)
    return PhDiagnostic::info("No VRM: set the model to a .vrm asset.");
  const auto vrm = getVrm();
  if (!vrm)
    return PhDiagnostic::error("The model has no VRM in it.");
  if (vrm->legacy)
    return PhDiagnostic::ok("VRM " + vrm->specVersion + ", read as VRM 1.0.");
  return PhDiagnostic::ok("VRM " + vrm->specVersion + ".");
}

PH_REGISTRATION {
  PhType<PhVrmComponent3d>("VrmComponent3d")
      .module("VRM")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "The root of a VRM avatar: which VRM it is, and who made it "
                 "on what terms.")
      .property("model", &PhVrmComponent3d::getModel,
                &PhVrmComponent3d::setModel)
      .meta(PhMeta::Description, "The .vrm asset the avatar is built from.")
      .readonly_property("specVersion", &PhVrmComponent3d::getSpecVersion)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The VRM version the file was written in (0.0, 1.0).")
      .readonly_property("name", &PhVrmComponent3d::getName)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The avatar's name.")
      .readonly_property("version", &PhVrmComponent3d::getVersion)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The avatar's own version.")
      .readonly_property("authors", &PhVrmComponent3d::getAuthors)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Who made the avatar.")
      .readonly_property("contactInformation",
                         &PhVrmComponent3d::getContactInformation)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How to reach the authors.")
      .readonly_property("references", &PhVrmComponent3d::getReferences)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "What the avatar is based on.")
      .readonly_property("terms", &PhVrmComponent3d::getTerms)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The terms of use, in the words of the VRM version the file was "
            "written in.")
      .readonly_property("status", &PhVrmComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
