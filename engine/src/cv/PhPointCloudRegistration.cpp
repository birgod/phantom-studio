#include "cv/PhPointCloudRegistration.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

// The turn about y nearest to `found`'s, about the source's middle so the
// source stays where it was put.
void level(const PhPointCloud &source, float maxTilt, PhRegistration &found) {
  const Eigen::Matrix4f m = found.transform.toEigen();
  const Eigen::Matrix3f turn = m.block<3, 3>(0, 0);
  const Eigen::Vector3f up = turn * Eigen::Vector3f::UnitY();
  const float tilt = std::acos(std::clamp(up.y(), -1.0f, 1.0f)) * 180.0f /
                     std::numbers::pi_v<float>;
  if (tilt > maxTilt)
    found.found = false;
  const Eigen::Vector3f forward = turn * Eigen::Vector3f::UnitZ();
  const Eigen::Matrix3f yaw =
      Eigen::AngleAxisf(std::atan2(forward.x(), forward.z()),
                        Eigen::Vector3f::UnitY())
          .toRotationMatrix();
  Eigen::Vector3f middle = Eigen::Vector3f::Zero();
  const uint32_t count = source.getPointCount();
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f p;
    source.readPosition(i, p);
    middle += Eigen::Vector3f(p.x(), p.y(), p.z());
  }
  if (count > 0)
    middle /= static_cast<float>(count);
  Eigen::Matrix4f levelled = Eigen::Matrix4f::Identity();
  levelled.block<3, 3>(0, 0) = yaw;
  levelled.block<3, 1>(0, 3) =
      turn * middle + m.block<3, 1>(0, 3) - yaw * middle;
  found.transform = PhMatrix4f(levelled);
}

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
      if (!provider->align(source, target, chosen, halt.token(), out, error))
        return false;
      if (settings.upright)
        level(source, settings.maxTilt, out);
      return true;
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
