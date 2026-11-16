#include "cv/PhFaceServer.hpp"

#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>
#include <shared_mutex>

namespace {

// A provider's step as the server hands it out. The step is the provider's
// code -- a plugin's, unmapped when it goes -- and whoever asked for it keeps
// it for as long as it likes (a tracker holds its own), so the server keeps the
// step itself and destroys it when the provider is unregistered. What was
// handed out then says the way is gone.
struct HeldStep {
  std::mutex mutex;
  std::unique_ptr<PhFaceStep> step;
  std::string provider;
  std::string method;
};

class PhServedFaceStep final : public PhFaceStep {
public:
  explicit PhServedFaceStep(std::shared_ptr<HeldStep> held)
      : _held(std::move(held)) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->step)
      return _held->step->run(image, faces, error);
    error = "'" + _held->method + "' is gone: its plugin was unloaded.";
    return false;
  }

private:
  std::shared_ptr<HeldStep> _held;
};

} // namespace

struct PhFaceServer::Impl {
  // Held shared through a question to a provider, so unregistering (a plugin
  // going, with its code) waits for the ones under way.
  mutable std::shared_mutex mutex;
  std::vector<std::shared_ptr<PhFaceProvider>> providers;
  mutable std::mutex servedMutex;
  mutable std::vector<std::weak_ptr<HeldStep>> served;

  // Every step of the provider of this name destroyed (a run under way first
  // finishes).
  void dropSteps(const std::string &name) {
    std::lock_guard lock(servedMutex);
    std::erase_if(served, [](const auto &weak) { return weak.expired(); });
    for (const auto &weak : served)
      if (auto held = weak.lock(); held && held->provider == name) {
        std::lock_guard stepLock(held->mutex);
        held->step.reset();
      }
  }
};

PhFaceServer::PhFaceServer() : _impl(std::make_unique<Impl>()) {}

PhFaceServer::~PhFaceServer() = default;

bool PhFaceServer::initialize() { return true; }

void PhFaceServer::finalize() {
  std::unique_lock lock(_impl->mutex);
  for (const auto &provider : _impl->providers)
    _impl->dropSteps(provider->name());
  _impl->providers.clear();
}

void PhFaceServer::registerProvider(std::shared_ptr<PhFaceProvider> provider) {
  if (!provider || provider->name().empty())
    return;
  std::unique_lock lock(_impl->mutex);
  const std::string name = provider->name();
  // Projects name the methods, not the provider.
  PhProvided::note("face", name);
  for (const auto &method : provider->methods())
    PhProvided::note("face", method.name);
  for (auto &existing : _impl->providers)
    if (existing->name() == name) {
      _impl->dropSteps(name);
      existing = std::move(provider);
      return;
    }
  _impl->providers.push_back(std::move(provider));
}

void PhFaceServer::unregisterProvider(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  _impl->dropSteps(name);
  std::erase_if(_impl->providers,
                [&](const auto &provider) { return provider->name() == name; });
}

std::vector<std::string> PhFaceServer::getProviderNames() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<std::string> names;
  for (const auto &provider : _impl->providers)
    names.push_back(provider->name());
  return names;
}

std::vector<PhFaceMethod> PhFaceServer::getMethods(PhFaceStage stage) const {
  std::shared_lock lock(_impl->mutex);
  std::vector<PhFaceMethod> found;
  for (const auto &provider : _impl->providers)
    for (PhFaceMethod &method : provider->methods())
      if (method.stage == stage)
        found.push_back(std::move(method));
  return found;
}

std::optional<PhFaceMethod>
PhFaceServer::findMethod(const std::string &name) const {
  std::shared_lock lock(_impl->mutex);
  for (const auto &provider : _impl->providers)
    for (PhFaceMethod &method : provider->methods())
      if (method.name == name)
        return std::move(method);
  return std::nullopt;
}

std::vector<std::string> PhFaceServer::getMethodNames(PhFaceStage stage) const {
  std::vector<std::string> names;
  for (const PhFaceMethod &method : getMethods(stage))
    names.push_back(method.name);
  return names;
}

std::unique_ptr<PhFaceStep> PhFaceServer::createStep(
    const std::string &method, const std::string &modelFile,
    const PhFaceStepOptions &options, std::string &error) const {
  std::shared_lock lock(_impl->mutex);
  for (const auto &provider : _impl->providers)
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
      auto held = std::make_shared<HeldStep>();
      held->step = std::move(step);
      held->provider = provider->name();
      held->method = method;
      {
        std::lock_guard servedLock(_impl->servedMutex);
        std::erase_if(_impl->served,
                      [](const auto &weak) { return weak.expired(); });
        _impl->served.push_back(held);
      }
      return std::make_unique<PhServedFaceStep>(std::move(held));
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

  PhType<PhFaceServer>("FaceServer")
      .module("CV")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getProviderNames", &PhFaceServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The plugins that bring ways of finding faces.")
      .method("getMethodNames", &PhFaceServer::getMethodNames)
      .params({"stage"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The ways there are of one step of finding faces: Detect (where "
            "they are), Landmarks (the points on them), Describe (what tells "
            "people apart). A Face Tracker or a Detect Faces node names one "
            "for each.")
      .method("unregisterProvider", &PhFaceServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true);
}
