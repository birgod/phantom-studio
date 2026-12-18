#include "PhVrmComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include "PhVrmContainer3dResource.hpp"

PhRef<PhVrmContainer3dResource> PhVrmComponent3d::model() const {
  return _model;
}

void PhVrmComponent3d::setModel(PhRef<PhVrmContainer3dResource> model) {
  _model = std::move(model);
}

std::shared_ptr<const PhVrmModel> PhVrmComponent3d::vrm() const {
  const auto *model = _model.get();
  return model ? model->vrm() : nullptr;
}

std::string PhVrmComponent3d::specVersion() const {
  const auto loaded = vrm();
  return loaded ? loaded->specVersion : std::string{};
}

std::string PhVrmComponent3d::name() const {
  const auto loaded = vrm();
  return loaded ? loaded->meta.name : std::string{};
}

std::string PhVrmComponent3d::version() const {
  const auto loaded = vrm();
  return loaded ? loaded->meta.version : std::string{};
}

std::vector<std::string> PhVrmComponent3d::authors() const {
  const auto loaded = vrm();
  return loaded ? loaded->meta.authors : std::vector<std::string>{};
}

std::string PhVrmComponent3d::contactInformation() const {
  const auto loaded = vrm();
  return loaded ? loaded->meta.contactInformation : std::string{};
}

std::vector<std::string> PhVrmComponent3d::references() const {
  const auto loaded = vrm();
  return loaded ? loaded->meta.references : std::vector<std::string>{};
}

std::map<std::string, std::string> PhVrmComponent3d::terms() const {
  const auto loaded = vrm();
  return loaded ? loaded->meta.terms : std::map<std::string, std::string>{};
}

PhDiagnostic PhVrmComponent3d::status() const {
  if (!_model)
    return PhDiagnostic::info("No VRM: set the model to a .vrm asset.");
  const auto loaded = vrm();
  if (!loaded)
    return PhDiagnostic::error("The model has no VRM in it.");
  if (loaded->legacy)
    return PhDiagnostic::ok("VRM " + loaded->specVersion +
                            ", read as VRM 1.0.");
  return PhDiagnostic::ok("VRM " + loaded->specVersion + ".");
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
      .property("model", &PhVrmComponent3d::model, &PhVrmComponent3d::setModel)
      .meta(PhMeta::Description, "The .vrm asset the avatar is built from.")
      .readonly_property("specVersion", &PhVrmComponent3d::specVersion)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The VRM version the file was written in (0.0, 1.0).")
      .readonly_property("name", &PhVrmComponent3d::name)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The avatar's name.")
      .readonly_property("version", &PhVrmComponent3d::version)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The avatar's own version.")
      .readonly_property("authors", &PhVrmComponent3d::authors)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Who made the avatar.")
      .readonly_property("contactInformation",
                         &PhVrmComponent3d::contactInformation)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How to reach the authors.")
      .readonly_property("references", &PhVrmComponent3d::references)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "What the avatar is based on.")
      .readonly_property("terms", &PhVrmComponent3d::terms)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The terms of use, in the words of the VRM version the file was "
            "written in.")
      .readonly_property("status", &PhVrmComponent3d::status)
      .meta(PhMeta::Transient, true);
}
