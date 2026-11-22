#include "cv/PhPointCloudRegistration.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

namespace {

std::vector<PhProviderServer::Lease<PhRegistrationProvider>>
registrationProviders() {
  auto *server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
  return server
             ? server->leaseAll<PhRegistrationProvider>()
             : std::vector<PhProviderServer::Lease<PhRegistrationProvider>>{};
}

} // namespace

std::vector<PhRegistrationMethod> phRegistrationMethods() {
  std::vector<PhRegistrationMethod> found;
  for (const auto &provider : registrationProviders())
    for (PhRegistrationMethod &method : provider->methods())
      found.push_back(std::move(method));
  return found;
}

std::vector<std::string> phRegistrationMethodNames() {
  std::vector<std::string> names;
  for (const PhRegistrationMethod &method : phRegistrationMethods())
    names.push_back(method.name);
  return names;
}

bool phAlignPointClouds(const PhPointCloud &source, const PhPointCloud &target,
                        const PhRegistrationSettings &settings,
                        std::stop_token stop, PhRegistration &out,
                        std::string &error) {
  for (const auto &provider : registrationProviders())
    for (const PhRegistrationMethod &offered : provider->methods()) {
      if (!settings.method.empty() && offered.name != settings.method)
        continue;
      PhRegistrationSettings chosen = settings;
      chosen.method = offered.name;
      PhProviderCallStop halt(
          PhEngine::getInstance().getSubsystem<PhProviderServer>(),
          PhRegistrationProvider::kKind, provider->name(), stop);
      out = {};
      return provider->align(source, target, chosen, halt.token(), out, error);
    }
  error = settings.method.empty()
              ? std::string("Nothing can align point clouds from scratch: "
                            "enable the plugin that can (Open3D).")
              : "Nothing is called '" + settings.method +
                    "': enable the plugin that has it (Open3D).";
  return false;
}

PH_REGISTRATION {
  PhModule("CV")
      .function("registrationMethodNames", &phRegistrationMethodNames)
      .meta(PhMeta::Description,
            "The ways of finding where one point cloud lies in another with "
            "nothing to start from. The plugins that bring them: "
            "ProviderServer.getNames(\"registration\").");
}
