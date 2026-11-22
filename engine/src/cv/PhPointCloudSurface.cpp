#include "cv/PhPointCloudSurface.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

namespace {

std::vector<PhProviderServer::Lease<PhSurfaceProvider>> surfaceProviders() {
  auto *server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
  return server ? server->leaseAll<PhSurfaceProvider>()
                : std::vector<PhProviderServer::Lease<PhSurfaceProvider>>{};
}

} // namespace

std::vector<PhSurfaceMethod> phSurfaceMethods() {
  std::vector<PhSurfaceMethod> found;
  for (const auto &provider : surfaceProviders())
    for (PhSurfaceMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::vector<std::string> phSurfaceMethodNames() {
  std::vector<std::string> names;
  for (const PhSurfaceMethod &method : phSurfaceMethods())
    names.push_back(method.name);
  return names;
}

bool phBuildSurface(const PhPointCloud &points,
                    const PhSurfaceSettings &settings, std::stop_token stop,
                    PhMesh3d &out, std::string &error) {
  for (const auto &provider : surfaceProviders())
    for (const PhSurfaceMethod &offered : provider->methods()) {
      if (!settings.method.empty() && offered.name != settings.method)
        continue;
      PhSurfaceSettings chosen = settings;
      chosen.method = offered.name;
      PhProviderCallStop halt(
          PhEngine::getInstance().getSubsystem<PhProviderServer>(),
          PhSurfaceProvider::kKind, provider->name(), stop);
      out = PhMesh3d();
      if (provider->build(points, chosen, halt.token(), out, error))
        return true;
      if (error.empty() && !halt.stopRequested())
        error = "'" + offered.name + "' made no surface.";
      return false;
    }
  error = settings.method.empty()
              ? std::string("Nothing can make a surface from points: enable "
                            "the plugin that can (Open3D).")
              : "Nothing is called '" + settings.method +
                    "': enable the plugin that has it (Open3D).";
  return false;
}

PH_REGISTRATION {
  PhModule("CV")
      .function("surfaceMethodNames", &phSurfaceMethodNames)
      .meta(PhMeta::Description,
            "The ways of making a surface through a cloud of points. The "
            "plugins that bring them: ProviderServer.getNames(\"surface\").");
}
