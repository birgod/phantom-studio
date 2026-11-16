#include "cv/PhBoxTrackingServer.hpp"

#include "core/PhProvided.hpp"
#include "cv/PhHeldSteps.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>
#include <shared_mutex>

namespace {

using HeldTracker = PhHeldSteps::HeldOf<PhBoxTrackerStep>;

// What the server hands out in place of a provider's step (PhHeldSteps).
class PhServedTracker final : public PhBoxTrackerStep {
  std::shared_ptr<HeldTracker> _held;

public:
  explicit PhServedTracker(std::shared_ptr<HeldTracker> held)
      : _held(std::move(held)) {}
  bool start(const PhImage &picture, const PhRectf &box,
             std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->step)
      return _held->step->start(picture, box, error);
    error = _held->gone();
    return false;
  }
  bool follow(const PhImage &picture, PhRectf &box, float &score, bool &found,
              std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->step)
      return _held->step->follow(picture, box, score, found, error);
    error = _held->gone();
    return false;
  }
};

} // namespace

struct PhBoxTrackingServer::Impl {
  // Held shared through a question to a provider, so unregistering (a plugin
  // going, with its code) waits for the ones under way.
  mutable std::shared_mutex mutex;
  std::vector<std::shared_ptr<PhBoxTrackingProvider>> providers;
  mutable PhHeldSteps held;
};

PhBoxTrackingServer::PhBoxTrackingServer() : _impl(std::make_unique<Impl>()) {}

PhBoxTrackingServer::~PhBoxTrackingServer() = default;

bool PhBoxTrackingServer::initialize() { return true; }

void PhBoxTrackingServer::finalize() {
  std::unique_lock lock(_impl->mutex);
  for (const auto &provider : _impl->providers)
    _impl->held.drop(provider->name());
  _impl->providers.clear();
}

void PhBoxTrackingServer::registerProvider(
    std::shared_ptr<PhBoxTrackingProvider> provider) {
  if (!provider || provider->name().empty())
    return;
  std::unique_lock lock(_impl->mutex);
  const std::string name = provider->name();
  // Projects name the methods, not the provider.
  PhProvided::note("boxTracking", name);
  for (const auto &method : provider->methods())
    PhProvided::note("boxTracking", method.name);
  for (auto &existing : _impl->providers)
    if (existing->name() == name) {
      _impl->held.drop(name);
      existing = std::move(provider);
      return;
    }
  _impl->providers.push_back(std::move(provider));
}

void PhBoxTrackingServer::unregisterProvider(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  _impl->held.drop(name);
  std::erase_if(_impl->providers,
                [&](const auto &provider) { return provider->name() == name; });
}

std::vector<std::string> PhBoxTrackingServer::getProviderNames() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<std::string> names;
  for (const auto &provider : _impl->providers)
    names.push_back(provider->name());
  return names;
}

std::vector<PhBoxMethod> PhBoxTrackingServer::getMethods() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<PhBoxMethod> found;
  for (const auto &provider : _impl->providers)
    for (PhBoxMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::optional<PhBoxMethod>
PhBoxTrackingServer::findMethod(const std::string &name) const {
  for (PhBoxMethod &method : getMethods())
    if (method.name == name)
      return std::move(method);
  return std::nullopt;
}

std::vector<std::string> PhBoxTrackingServer::getMethodNames() const {
  std::vector<std::string> names;
  for (const PhBoxMethod &method : getMethods())
    names.push_back(method.name);
  return names;
}

std::string PhBoxTrackingServer::defaultMethod() const {
  for (const PhBoxMethod &method : getMethods())
    if (method.models.empty())
      return method.name;
  return {};
}

std::unique_ptr<PhBoxTrackerStep>
PhBoxTrackingServer::createStep(const std::string &method,
                                const std::vector<std::string> &modelFiles,
                                std::string &error) const {
  std::shared_lock lock(_impl->mutex);
  for (const auto &provider : _impl->providers)
    for (const PhBoxMethod &offered : provider->methods()) {
      if (offered.name != method)
        continue;
      for (size_t i = 0; i < offered.models.size(); ++i)
        if (i >= modelFiles.size() || modelFiles[i].empty()) {
          error = "'" + method + "' needs its " + offered.models[i] + " model.";
          return nullptr;
        }
      auto step = provider->createStep(method, modelFiles, error);
      if (!step) {
        if (error.empty())
          error = "'" + method + "' could not be made.";
        return nullptr;
      }
      return std::make_unique<PhServedTracker>(
          _impl->held.hold(std::move(step), provider->name(), method));
    }
  error = "No way of following a box is called '" + method +
          "': enable the plugin that has it (OpenCV).";
  return nullptr;
}

PH_REGISTRATION {
  PhType<PhBoxTrackingServer>("BoxTrackingServer")
      .module("CV")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getProviderNames", &PhBoxTrackingServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The plugins that bring ways of following a box (OpenCV).")
      .method("getMethodNames", &PhBoxTrackingServer::getMethodNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The ways of following one thing's box through pictures. A "
            "Track Box node names one.")
      .method("unregisterProvider", &PhBoxTrackingServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true);
}
