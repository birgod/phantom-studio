#include "cv/PhStructureFromMotion.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>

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
      PhProviderCallStop halt(
          PhEngine::getInstance().getSubsystem<PhProviderServer>(),
          PhSfmProvider::kKind, provider->name(), stop);
      out = {};
      const bool made = provider->reconstruct(photos, chosen, progress,
                                              halt.token(), out, error);
      if (!made) {
        if (error.empty() && !halt.stopRequested())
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

PhSfmScale phSfmScaleFromBoard(const PhSfmReconstruction &reconstruction,
                               const std::vector<PhBoardDetection> &detections,
                               const PhCalibrationBoard &board) {
  PhSfmScale out;
  // Each board point's rays: from a placed camera, through where it was seen.
  struct Ray {
    Eigen::Vector3f from, along;
  };
  std::map<int, std::vector<Ray>> rays;
  for (const PhSfmView &view : reconstruction.views) {
    if (!view.placed || view.photo < 0 ||
        size_t(view.photo) >= detections.size() || view.lens < 0 ||
        size_t(view.lens) >= reconstruction.lenses.size())
      continue;
    const PhBoardDetection &found = detections[size_t(view.photo)];
    if (found.ids.empty())
      continue;
    ++out.photos;
    const PhCameraIntrinsics &lens = reconstruction.lenses[size_t(view.lens)];
    const float sx = found.width > 0 ? float(lens.width) / found.width : 1.0f;
    const float sy =
        found.height > 0 ? float(lens.height) / found.height : 1.0f;
    const Eigen::Matrix4f pose = view.pose.toEigen();
    for (size_t i = 0; i < found.ids.size() && i < found.pixels.size(); ++i) {
      const PhVector3f optical =
          lens.rayThrough(found.pixels[i].x() * sx, found.pixels[i].y() * sy);
      // The camera's scene axes are its optical ones with y flipped.
      const Eigen::Vector3f local(optical.x(), -optical.y(), optical.z());
      rays[found.ids[i]].push_back(
          {pose.topRightCorner<3, 1>(),
           (pose.topLeftCorner<3, 3>() * local).normalized()});
    }
  }
  // Where each point's rays come nearest to meeting, by least squares; only
  // rays a few degrees apart say where along them it is.
  std::vector<std::pair<int, Eigen::Vector3f>> placed;
  for (const auto &[id, seen] : rays) {
    if (seen.size() < 2)
      continue;
    float widest = 0.0f;
    for (size_t a = 0; a < seen.size(); ++a)
      for (size_t b = a + 1; b < seen.size(); ++b)
        widest = std::max(widest, seen[a].along.cross(seen[b].along).norm());
    if (widest < std::sin(2.0f * 3.14159265f / 180.0f))
      continue;
    Eigen::Matrix3f a = Eigen::Matrix3f::Zero();
    Eigen::Vector3f b = Eigen::Vector3f::Zero();
    for (const Ray &ray : seen) {
      const Eigen::Matrix3f across =
          Eigen::Matrix3f::Identity() - ray.along * ray.along.transpose();
      a += across;
      b += across * ray.from;
    }
    placed.emplace_back(id, a.ldlt().solve(b));
  }
  out.points = int(placed.size());
  if (placed.size() < 4)
    return out;
  std::vector<float> ratios;
  for (size_t i = 0; i < placed.size(); ++i)
    for (size_t j = i + 1; j < placed.size(); ++j) {
      const float measured = (placed[i].second - placed[j].second).norm();
      const float known = (board.pointPosition(placed[i].first).toEigen() -
                           board.pointPosition(placed[j].first).toEigen())
                              .norm();
      if (measured > 1e-9f)
        ratios.push_back(known / measured);
    }
  if (ratios.empty())
    return out;
  std::ranges::sort(ratios);
  const auto at = [&](float fraction) {
    return ratios[std::min(ratios.size() - 1,
                           size_t(fraction * float(ratios.size())))];
  };
  out.scale = at(0.5f);
  out.spread = (at(0.75f) - at(0.25f)) / out.scale;
  out.found = out.spread < 0.1f;
  return out;
}

void phScaleReconstruction(PhSfmReconstruction &reconstruction, float scale) {
  for (PhSfmView &view : reconstruction.views)
    if (view.placed) {
      Eigen::Matrix4f pose = view.pose.toEigen();
      pose.topRightCorner<3, 1>() *= scale;
      view.pose = PhMatrix4f(pose);
    }
  for (PhSfmPoint &point : reconstruction.points)
    point.position = PhVector3f(point.position.toEigen() * scale);
}

PH_REGISTRATION {
  PhModule("CV")
      .function("sfmMethodNames", &phSfmMethodNames)
      .meta(PhMeta::Description,
            "The ways of working out where photos were taken and what they "
            "show. A Photo Reconstruction names one. The plugins that bring "
            "them: ProviderServer.getNames(\"sfm\").");
}
