#include "cv/PhStructureFromMotion.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

#include <atomic>

namespace {

std::vector<PhProviderServer::Lease<PhSfmProvider>> sfmProviders() {
  auto *server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
  return server ? server->leaseAll<PhSfmProvider>()
                : std::vector<PhProviderServer::Lease<PhSfmProvider>>{};
}

} // namespace

int PhSfmReconstruction::placedCount() const {
  int placed = 0;
  for (const PhSfmView &view : views)
    placed += view.placed;
  return placed;
}

float PhSfmReconstruction::meanError() const {
  if (points.empty())
    return 0.0f;
  double sum = 0.0;
  for (const PhSfmPoint &point : points)
    sum += point.error;
  return float(sum / double(points.size()));
}

std::vector<PhSfmMethod> phSfmMethods() {
  std::vector<PhSfmMethod> found;
  for (const auto &provider : sfmProviders())
    for (PhSfmMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::vector<std::string> phSfmMethodNames() {
  std::vector<std::string> names;
  for (const PhSfmMethod &method : phSfmMethods())
    names.push_back(method.name);
  return names;
}

bool phReconstruct(const std::vector<PhSfmPhoto> &photos,
                   const PhSfmSettings &settings,
                   const std::function<void(const PhSfmProgress &)> &progress,
                   std::stop_token stop, PhSfmReconstruction &out,
                   std::string &error) {
  for (const auto &provider : sfmProviders())
    for (const PhSfmMethod &offered : provider->methods()) {
      if (!settings.method.empty() && offered.name != settings.method)
        continue;
      PhSfmSettings chosen = settings;
      chosen.method = offered.name;
      // Unloading its plugin waits for this call to end: make it end.
      std::stop_source halt;
      std::stop_callback asked(stop, [&halt] { halt.request_stop(); });
      auto &server = PhEngine::getInstance().getSubsystem<PhProviderServer>();
      const std::string name = provider->name();
      const auto listening = server.removed().connect(
          [&halt, name](const PhProviderRemovedEvent &event) {
            if (event.kind == PhSfmProvider::kKind && event.name == name)
              halt.request_stop();
          });
      out = {};
      const bool made = provider->reconstruct(photos, chosen, progress,
                                              halt.get_token(), out, error);
      server.removed().disconnect(listening);
      if (!made) {
        if (error.empty() && !halt.stop_requested())
          error = "'" + offered.name + "' placed none of the photos.";
        return false;
      }
      phNormalizeReconstruction(out);
      return true;
    }
  error = settings.method.empty()
              ? std::string("Nothing can work out where photos were taken: "
                            "enable the plugin that can (OpenMVG).")
              : "Nothing is called '" + settings.method +
                    "': enable the plugin that has it (OpenMVG).";
  return false;
}

void phNormalizeReconstruction(PhSfmReconstruction &reconstruction) {
  const PhSfmView *first = nullptr;
  for (const PhSfmView &view : reconstruction.views)
    if (view.placed) {
      first = &view;
      break;
    }
  if (!first)
    return;
  const Eigen::Matrix4f toFirst = first->pose.toEigen().inverse();
  for (PhSfmView &view : reconstruction.views)
    if (view.placed)
      view.pose = PhMatrix4f(Eigen::Matrix4f(toFirst * view.pose.toEigen()));
  const Eigen::Matrix3f turn = toFirst.topLeftCorner<3, 3>();
  const Eigen::Vector3f shift = toFirst.topRightCorner<3, 1>();
  for (PhSfmPoint &point : reconstruction.points)
    point.position =
        PhVector3f(Eigen::Vector3f(turn * point.position.toEigen() + shift));
}

PH_REGISTRATION {
  PhModule("CV")
      .function("sfmMethodNames", &phSfmMethodNames)
      .meta(PhMeta::Description,
            "The ways of working out where photos were taken and what they "
            "show. A Photo Reconstruction names one. The plugins that bring "
            "them: ProviderServer.getNames(\"sfm\").");
}
