#include "cv/PhBoxTrackingProvider.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

namespace {

using HeldTracker = PhProviderServer::HeldOf<PhBoxTrackerStep>;

// A provider's tracker as it is handed out: the tracker itself is kept by the
// provider server and destroyed when its provider goes.
class PhServedTracker final : public PhBoxTrackerStep {
  std::shared_ptr<HeldTracker> _held;

public:
  explicit PhServedTracker(std::shared_ptr<HeldTracker> held)
      : _held(std::move(held)) {}
  bool start(const PhImage &picture, const PhRectf &box,
             std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->start(picture, box, error);
    error = _held->gone();
    return false;
  }
  bool follow(const PhImage &picture, PhRectf &box, float &score, bool &found,
              std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->follow(picture, box, score, found, error);
    error = _held->gone();
    return false;
  }
};

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
}

// Each leased while it is asked: its plugin going meanwhile waits.
std::vector<PhProviderServer::Lease<PhBoxTrackingProvider>> boxProviders() {
  auto *server = providers();
  return server ? server->leaseAll<PhBoxTrackingProvider>()
                : std::vector<PhProviderServer::Lease<PhBoxTrackingProvider>>{};
}

} // namespace

std::vector<PhBoxMethod> phBoxMethods() {
  std::vector<PhBoxMethod> found;
  for (const auto &provider : boxProviders())
    for (PhBoxMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::optional<PhBoxMethod> phFindBoxMethod(const std::string &name) {
  for (PhBoxMethod &method : phBoxMethods())
    if (method.name == name)
      return std::move(method);
  return std::nullopt;
}

std::vector<std::string> phBoxMethodNames() {
  std::vector<std::string> names;
  for (const PhBoxMethod &method : phBoxMethods())
    names.push_back(method.name);
  return names;
}

std::string phDefaultBoxMethod() {
  for (const PhBoxMethod &method : phBoxMethods())
    if (method.models.empty())
      return method.name;
  return {};
}

std::unique_ptr<PhBoxTrackerStep>
phCreateBoxTracker(const std::string &method,
                   const std::vector<std::string> &modelFiles,
                   std::string &error) {
  for (const auto &provider : boxProviders())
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
          providers()->hold(PhBoxTrackingProvider::kKind, provider->name(),
                            method, std::move(step)));
    }
  error = "No way of following a box is called '" + method +
          "': enable the plugin that has it (OpenCV).";
  return nullptr;
}

PH_REGISTRATION {
  PhModule("CV")
      .function("boxMethodNames", &phBoxMethodNames)
      .meta(PhMeta::Description,
            "The ways of following one thing's box through pictures. A Track "
            "Box node names one. The plugins that bring them: "
            "ProviderServer.getNames(\"boxTracking\").");
}
