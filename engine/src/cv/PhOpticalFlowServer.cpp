#include "cv/PhOpticalFlowServer.hpp"

#include "core/PhProvided.hpp"
#include "cv/PhFlowModel.hpp"
#include "cv/PhHeldSteps.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>
#include <shared_mutex>

namespace {

using HeldDense = PhHeldSteps::HeldOf<PhDenseFlowStep>;
using HeldPoints = PhHeldSteps::HeldOf<PhPointFlowStep>;

// What the server hands out in place of a provider's step (PhHeldSteps).
class PhServedDense final : public PhDenseFlowStep {
  std::shared_ptr<HeldDense> _held;

public:
  explicit PhServedDense(std::shared_ptr<HeldDense> held)
      : _held(std::move(held)) {}
  bool run(const PhImage &previous, const PhImage &next, bool continues,
           PhImage &flow, std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->step)
      return _held->step->run(previous, next, continues, flow, error);
    error = _held->gone();
    return false;
  }
};

class PhServedPoints final : public PhPointFlowStep {
  std::shared_ptr<HeldPoints> _held;

public:
  explicit PhServedPoints(std::shared_ptr<HeldPoints> held)
      : _held(std::move(held)) {}
  bool run(const PhImage &previous, const PhImage &next,
           const std::vector<PhVector2f> &points,
           std::vector<PhVector2f> &moved, std::vector<uint8_t> &found,
           std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->step)
      return _held->step->run(previous, next, points, moved, found, error);
    error = _held->gone();
    return false;
  }
};

} // namespace

struct PhOpticalFlowServer::Impl {
  // Held shared through a question to a provider, so unregistering (a plugin
  // going, with its code) waits for the ones under way.
  mutable std::shared_mutex mutex;
  std::vector<std::shared_ptr<PhOpticalFlowProvider>> providers;
  mutable PhHeldSteps held;

  // The provider of a way, and the way; null with the reason when there is
  // none, or it needs a model it was not given.
  std::shared_ptr<PhOpticalFlowProvider> find(const std::string &method,
                                              const std::string &modelFile,
                                              PhFlowMethod &offered,
                                              std::string &error) const {
    for (const auto &provider : providers)
      for (PhFlowMethod &way : provider->methods()) {
        if (way.name != method)
          continue;
        if (way.needsModel && modelFile.empty()) {
          error = "'" + method + "' needs a model.";
          return nullptr;
        }
        offered = std::move(way);
        return provider;
      }
    error = "No way of finding optical flow is called '" + method +
            "': enable the plugin that has it (OpenCV).";
    return nullptr;
  }
};

PhOpticalFlowServer::PhOpticalFlowServer() : _impl(std::make_unique<Impl>()) {}

PhOpticalFlowServer::~PhOpticalFlowServer() = default;

bool PhOpticalFlowServer::initialize() {
  // The engine's own way: a network the ML backends run.
  registerProvider(phCreateModelFlowProvider());
  return true;
}

void PhOpticalFlowServer::finalize() {
  std::unique_lock lock(_impl->mutex);
  for (const auto &provider : _impl->providers)
    _impl->held.drop(provider->name());
  _impl->providers.clear();
}

void PhOpticalFlowServer::registerProvider(
    std::shared_ptr<PhOpticalFlowProvider> provider) {
  if (!provider || provider->name().empty())
    return;
  std::unique_lock lock(_impl->mutex);
  const std::string name = provider->name();
  // Projects name the methods, not the provider.
  PhProvided::note("opticalFlow", name);
  for (const auto &method : provider->methods())
    PhProvided::note("opticalFlow", method.name);
  for (auto &existing : _impl->providers)
    if (existing->name() == name) {
      _impl->held.drop(name);
      existing = std::move(provider);
      return;
    }
  _impl->providers.push_back(std::move(provider));
}

void PhOpticalFlowServer::unregisterProvider(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  _impl->held.drop(name);
  std::erase_if(_impl->providers,
                [&](const auto &provider) { return provider->name() == name; });
}

std::vector<std::string> PhOpticalFlowServer::getProviderNames() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<std::string> names;
  for (const auto &provider : _impl->providers)
    names.push_back(provider->name());
  return names;
}

std::vector<PhFlowMethod> PhOpticalFlowServer::getMethods() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<PhFlowMethod> found;
  for (const auto &provider : _impl->providers)
    for (PhFlowMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::optional<PhFlowMethod>
PhOpticalFlowServer::findMethod(const std::string &name) const {
  for (PhFlowMethod &method : getMethods())
    if (method.name == name)
      return std::move(method);
  return std::nullopt;
}

std::vector<std::string> PhOpticalFlowServer::getMethodNames() const {
  std::vector<std::string> names;
  for (const PhFlowMethod &method : getMethods())
    names.push_back(method.name);
  return names;
}

std::string PhOpticalFlowServer::defaultMethod(PhFlowKind kind) const {
  for (const PhFlowMethod &method : getMethods())
    if (method.kind == kind && !method.needsModel)
      return method.name;
  return {};
}

std::unique_ptr<PhDenseFlowStep> PhOpticalFlowServer::createDense(
    const std::string &method, const std::string &modelFile,
    const PhFlowStepOptions &options, std::string &error) const {
  std::shared_lock lock(_impl->mutex);
  PhFlowMethod offered;
  auto provider = _impl->find(method, modelFile, offered, error);
  if (!provider)
    return nullptr;
  if (offered.kind != PhFlowKind::Dense) {
    error = "'" + method + "' follows points; it finds no flow picture.";
    return nullptr;
  }
  auto step = provider->createDense(method, modelFile, options, error);
  if (!step) {
    if (error.empty())
      error = "'" + method + "' could not be made.";
    return nullptr;
  }
  return std::make_unique<PhServedDense>(
      _impl->held.hold(std::move(step), provider->name(), method));
}

std::unique_ptr<PhPointFlowStep> PhOpticalFlowServer::createPoints(
    const std::string &method, const std::string &modelFile,
    const PhFlowStepOptions &options, std::string &error) const {
  std::shared_lock lock(_impl->mutex);
  PhFlowMethod offered;
  auto provider = _impl->find(method, modelFile, offered, error);
  if (!provider)
    return nullptr;
  std::unique_ptr<PhPointFlowStep> step;
  if (offered.kind == PhFlowKind::Points)
    step = provider->createPoints(method, modelFile, options, error);
  else if (auto dense =
               provider->createDense(method, modelFile, options, error))
    step = phPointsThroughFlow(std::move(dense));
  if (!step) {
    if (error.empty())
      error = "'" + method + "' could not be made.";
    return nullptr;
  }
  return std::make_unique<PhServedPoints>(
      _impl->held.hold(std::move(step), provider->name(), method));
}

PH_REGISTRATION {
  PhType<PhOpticalFlowServer>("OpticalFlowServer")
      .module("CV")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getProviderNames", &PhOpticalFlowServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "What brings ways of finding optical flow: the engine (a network "
            "as an ONNX model) and plugins (OpenCV).")
      .method("getMethodNames", &PhOpticalFlowServer::getMethodNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The ways of finding optical flow there are. An Optical Flow "
            "asset, an Optical Flow node or a Track Points node names one.")
      .method("unregisterProvider", &PhOpticalFlowServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true);
}
