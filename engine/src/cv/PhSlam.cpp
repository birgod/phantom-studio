#include "cv/PhSlam.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

namespace {

using HeldSession = PhProviderServer::HeldOf<PhSlamSession>;

// A provider's session as it is handed out: the session itself is kept by the
// provider server and destroyed when its provider goes.
class PhServedSlam final : public PhSlamSession {
  std::shared_ptr<HeldSession> _held;

public:
  explicit PhServedSlam(std::shared_ptr<HeldSession> held)
      : _held(std::move(held)) {}
  bool process(const PhSlamFrame &frame, PhSlamResult &result,
               std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->process(frame, result, error);
    error = _held->gone();
    return false;
  }
  std::vector<PhSlamKeyframe> keyframes() const override {
    std::lock_guard lock(_held->mutex);
    return _held->made ? _held->made->keyframes()
                       : std::vector<PhSlamKeyframe>{};
  }
  bool keyframeFrame(int64_t id, PhSlamFrame &frame) const override {
    std::lock_guard lock(_held->mutex);
    return _held->made && _held->made->keyframeFrame(id, frame);
  }
  bool save(const std::string &path, std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->save(path, error);
    error = _held->gone();
    return false;
  }
};

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
}

std::vector<PhProviderServer::Lease<PhSlamProvider>> slamProviders() {
  auto *server = providers();
  return server ? server->leaseAll<PhSlamProvider>()
                : std::vector<PhProviderServer::Lease<PhSlamProvider>>{};
}

} // namespace

std::vector<PhSlamMethod> phSlamMethods() {
  std::vector<PhSlamMethod> found;
  for (const auto &provider : slamProviders())
    for (PhSlamMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::vector<std::string> phSlamMethodNames() {
  std::vector<std::string> names;
  for (const PhSlamMethod &method : phSlamMethods())
    names.push_back(method.name);
  return names;
}

std::optional<PhSlamMethod> phFindSlamMethod(const std::string &name) {
  for (PhSlamMethod &method : phSlamMethods())
    if (name.empty() || method.name == name)
      return std::move(method);
  return std::nullopt;
}

std::unique_ptr<PhSlamSession>
phCreateSlamSession(const PhSlamSettings &settings, std::string &error) {
  for (const auto &provider : slamProviders())
    for (const PhSlamMethod &offered : provider->methods()) {
      if (!settings.method.empty() && offered.name != settings.method)
        continue;
      PhSlamSettings chosen = settings;
      chosen.method = offered.name;
      auto session = provider->createSession(chosen, error);
      if (!session) {
        if (error.empty())
          error = "'" + offered.name + "' could not start.";
        return nullptr;
      }
      return std::make_unique<PhServedSlam>(
          providers()->hold(PhSlamProvider::kKind, provider->name(),
                            offered.name, std::move(session)));
    }
  error = settings.method.empty()
              ? std::string("No SLAM is there: enable the plugin that has one "
                            "(RTAB-Map).")
              : "No SLAM is called '" + settings.method +
                    "': enable the plugin that has it (RTAB-Map).";
  return nullptr;
}

PH_REGISTRATION {
  PhModule("CV")
      .function("slamMethodNames", &phSlamMethodNames)
      .meta(PhMeta::Description,
            "The ways of mapping a place while finding where a camera is in "
            "it. A SLAM asset names one. The plugins that bring them: "
            "ProviderServer.getNames(\"slam\").");
}
