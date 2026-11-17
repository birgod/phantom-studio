#include "cv/PhFaceProvider.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

namespace {

using HeldStep = PhProviderServer::HeldOf<PhFaceStep>;

// A provider's step as it is handed out: the step itself is kept by the
// provider server and destroyed when its provider goes
// (PhProviderServer::hold).
class PhServedFaceStep final : public PhFaceStep {
public:
  explicit PhServedFaceStep(std::shared_ptr<HeldStep> held)
      : _held(std::move(held)) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->run(image, faces, error);
    error = _held->gone();
    return false;
  }

private:
  std::shared_ptr<HeldStep> _held;
};

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
}

// Each leased while it is asked: its plugin going meanwhile waits.
std::vector<PhProviderServer::Lease<PhFaceProvider>> faceProviders() {
  auto *server = providers();
  return server ? server->leaseAll<PhFaceProvider>()
                : std::vector<PhProviderServer::Lease<PhFaceProvider>>{};
}

} // namespace

std::vector<PhFaceMethod> phFaceMethods(PhFaceStage stage) {
  std::vector<PhFaceMethod> found;
  for (const auto &provider : faceProviders())
    for (PhFaceMethod &method : provider->methods())
      if (method.stage == stage)
        found.push_back(std::move(method));
  return found;
}

std::optional<PhFaceMethod> phFindFaceMethod(const std::string &name) {
  for (const auto &provider : faceProviders())
    for (PhFaceMethod &method : provider->methods())
      if (method.name == name)
        return std::move(method);
  return std::nullopt;
}

std::vector<std::string> phFaceMethodNames(PhFaceStage stage) {
  std::vector<std::string> names;
  for (const PhFaceMethod &method : phFaceMethods(stage))
    names.push_back(method.name);
  return names;
}

std::unique_ptr<PhFaceStep> phCreateFaceStep(const std::string &method,
                                             const std::string &modelFile,
                                             const PhFaceStepOptions &options,
                                             std::string &error) {
  for (const auto &provider : faceProviders())
    for (const PhFaceMethod &offered : provider->methods()) {
      if (offered.name != method)
        continue;
      if (offered.needsModel && modelFile.empty()) {
        error = "'" + method + "' needs a model.";
        return nullptr;
      }
      auto step = provider->createStep(method, modelFile, options, error);
      if (!step) {
        if (error.empty())
          error = "'" + method + "' could not be made.";
        return nullptr;
      }
      return std::make_unique<PhServedFaceStep>(providers()->hold(
          PhFaceProvider::kKind, provider->name(), method, std::move(step)));
    }
  error = "No way of finding faces is called '" + method +
          "': enable the plugin that has it (dlib, OpenCV).";
  return nullptr;
}

PH_REGISTRATION {
  PhEnum<PhFaceStage>("FaceStage")
      .module("CV")
      .value("Detect", PhFaceStage::Detect)
      .value("Landmarks", PhFaceStage::Landmarks)
      .value("Describe", PhFaceStage::Describe);

  PhModule("CV")
      .function("faceMethodNames", &phFaceMethodNames)
      .params({"stage"})
      .meta(PhMeta::Description,
            "The ways there are of one step of finding faces: Detect (where "
            "they are), Landmarks (the points on them), Describe (what tells "
            "people apart). A Face Tracker or a Detect Faces node names one "
            "for each. The plugins that bring them: "
            "ProviderServer.getNames(\"face\").");
}
