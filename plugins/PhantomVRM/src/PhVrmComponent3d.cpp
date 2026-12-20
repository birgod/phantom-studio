#include "PhVrmComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/PhSceneMeta.hpp>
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
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Kinematics")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "The root of a VRM avatar: which VRM it is, and who made it "
                "on what terms.")
      .property("model", &PhVrmComponent3d::model, &PhVrmComponent3d::setModel)
      .meta(PhMeta::Description, "The .vrm asset the avatar is built from.")
      .readOnlyProperty("specVersion", &PhVrmComponent3d::specVersion)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The VRM version the file was written in (0.0, 1.0).")
      .readOnlyProperty("name", &PhVrmComponent3d::name)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The avatar's name.")
      .readOnlyProperty("version", &PhVrmComponent3d::version)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The avatar's own version.")
      .readOnlyProperty("authors", &PhVrmComponent3d::authors)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Who made the avatar.")
      .readOnlyProperty("contactInformation",
                        &PhVrmComponent3d::contactInformation)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How to reach the authors.")
      .readOnlyProperty("references", &PhVrmComponent3d::references)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "What the avatar is based on.")
      .readOnlyProperty("terms", &PhVrmComponent3d::terms)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The terms of use, in the words of the VRM version the file was "
            "written in.")
      .readOnlyProperty("status", &PhVrmComponent3d::status)
      .meta(PhMeta::Transient);
}
