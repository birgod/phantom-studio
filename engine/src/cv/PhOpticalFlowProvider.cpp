#include "cv/PhOpticalFlowProvider.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "reflection/PhReflection.hpp"

namespace {

using HeldDense = PhProviderServer::HeldOf<PhDenseFlowStep>;
using HeldPoints = PhProviderServer::HeldOf<PhPointFlowStep>;

// A provider's steps as they are handed out: the steps themselves are kept by
// the provider server and destroyed when their provider goes.
class PhServedDense final : public PhDenseFlowStep {
  std::shared_ptr<HeldDense> _held;

public:
  explicit PhServedDense(std::shared_ptr<HeldDense> held)
      : _held(std::move(held)) {}
  bool run(const PhImage &previous, const PhImage &next, bool continues,
           PhImage &flow, std::string &error) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->run(previous, next, continues, flow, error);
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
    if (_held->made)
      return _held->made->run(previous, next, points, moved, found, error);
    error = _held->gone();
    return false;
  }
};

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
}

// Each leased while it is asked: its plugin going meanwhile waits.
std::vector<PhProviderServer::Lease<PhOpticalFlowProvider>> flowProviders() {
  auto *server = providers();
  return server ? server->leaseAll<PhOpticalFlowProvider>()
                : std::vector<PhProviderServer::Lease<PhOpticalFlowProvider>>{};
}

// The provider offering `method`, and the way as it offers it.
PhProviderServer::Lease<PhOpticalFlowProvider>
offering(const std::string &method, const std::string &modelFile,
         PhFlowMethod &offered, std::string &error) {
  for (auto &provider : flowProviders())
    for (PhFlowMethod &way : provider->methods()) {
      if (way.name != method)
        continue;
      if (way.needsModel && modelFile.empty()) {
        error = "'" + method + "' needs a model.";
        return {};
      }
      offered = std::move(way);
      return std::move(provider);
    }
  error = "No way of finding optical flow is called '" + method +
          "': enable the plugin that has it (OpenCV).";
  return {};
}

} // namespace

std::vector<PhFlowMethod> phFlowMethods() {
  std::vector<PhFlowMethod> found;
  for (const auto &provider : flowProviders())
    for (PhFlowMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::optional<PhFlowMethod> phFindFlowMethod(const std::string &name) {
  for (PhFlowMethod &method : phFlowMethods())
    if (method.name == name)
      return std::move(method);
  return std::nullopt;
}

std::vector<std::string> phFlowMethodNames() {
  std::vector<std::string> names;
  for (const PhFlowMethod &method : phFlowMethods())
    names.push_back(method.name);
  return names;
}

std::string phDefaultFlowMethod(PhFlowKind kind) {
  for (const PhFlowMethod &method : phFlowMethods())
    if (method.kind == kind && !method.needsModel)
      return method.name;
  return {};
}

std::unique_ptr<PhDenseFlowStep>
phCreateDenseFlow(const std::string &method, const std::string &modelFile,
                  const PhFlowStepOptions &options, std::string &error) {
  PhFlowMethod offered;
  auto provider = offering(method, modelFile, offered, error);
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
  return std::make_unique<PhServedDense>(providers()->hold(
      PhOpticalFlowProvider::kKind, provider->name(), method, std::move(step)));
}

std::unique_ptr<PhPointFlowStep>
phCreatePointFlow(const std::string &method, const std::string &modelFile,
                  const PhFlowStepOptions &options, std::string &error) {
  PhFlowMethod offered;
  auto provider = offering(method, modelFile, offered, error);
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
  return std::make_unique<PhServedPoints>(providers()->hold(
      PhOpticalFlowProvider::kKind, provider->name(), method, std::move(step)));
}

PH_REGISTRATION {
  PhModule("CV")
      .function("flowMethodNames", &phFlowMethodNames)
      .meta(PhMeta::Description,
            "The ways of finding optical flow there are. An Optical Flow "
            "asset, an Optical Flow node or a Track Points node names one. "
            "What brings them: ProviderServer.getNames(\"opticalFlow\") -- the "
            "engine (a network as an ONNX model) and plugins (OpenCV).");
}
