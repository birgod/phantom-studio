#include "device/sensor/PhTrackedObjects.hpp"

#include "core/PhMesh3d.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>

std::shared_ptr<PhPointCloud> phSensorPoints(const PhObjectFrame &frame,
                                             const PhSensorViewParams &) {
  auto cloud = std::make_shared<PhPointCloud>();
  std::vector<PhPointCloud::Point> points;
  points.reserve(frame.objects.size());
  for (const PhTrackedObject &object : frame.objects) {
    PhPointCloud::Point point;
    point.position = object.position;
    point.intensity = object.seen ? 1.0f : 0.5f;
    points.push_back(point);
  }
  cloud->setPoints(points);
  return cloud;
}

PhColor phObjectLabelColour(std::string_view label) {
  if (label.empty())
    return PhColor(0.75f, 0.75f, 0.75f);
  // A hue from the name, bright and saturated.
  const float hue =
      static_cast<float>(std::hash<std::string_view>{}(label) % 360) / 60.0f;
  const float x = 1.0f - std::abs(std::fmod(hue, 2.0f) - 1.0f);
  const int sector = static_cast<int>(hue) % 6;
  const std::array<std::array<float, 3>, 6> rgb = {
      {{1, x, 0}, {x, 1, 0}, {0, 1, x}, {0, x, 1}, {x, 0, 1}, {1, 0, x}}};
  const auto &c = rgb[sector];
  return PhColor(0.2f + 0.8f * c[0], 0.2f + 0.8f * c[1], 0.2f + 0.8f * c[2]);
}

std::shared_ptr<const PhMesh3d> phSensorMesh(const PhObjectFrame &frame) {
  constexpr float kBar = 0.015f; // half a bar's thickness, metres
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  // A box from `low` to `high` in the object's own axes, carried by `turn`
  // (its yaw) and `base`; each face wound so (b - a) x (c - a) is out.
  const auto addBox = [&](const Eigen::Vector3f &low,
                          const Eigen::Vector3f &high,
                          const Eigen::Matrix3f &turn,
                          const Eigen::Vector3f &base, const PhColor &colour) {
    for (int axis = 0; axis < 3; ++axis)
      for (int side = 0; side < 2; ++side) {
        Eigen::Vector3f normal = Eigen::Vector3f::Zero();
        normal[axis] = side ? 1.0f : -1.0f;
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        std::array<Eigen::Vector3f, 4> corner;
        for (int k = 0; k < 4; ++k) {
          Eigen::Vector3f p;
          p[axis] = side ? high[axis] : low[axis];
          p[u] = (k == 1 || k == 2) ? high[u] : low[u];
          p[v] = k >= 2 ? high[v] : low[v];
          corner[k] = turn * p + base;
        }
        const Eigen::Vector3f out = turn * normal;
        const bool flip =
            (corner[1] - corner[0]).cross(corner[2] - corner[0]).dot(out) <
            0.0f;
        const auto first = static_cast<uint32_t>(vertices.size());
        for (const Eigen::Vector3f &c : corner) {
          PhMesh3d::Vertex vertex{};
          vertex.position = PhVector3f(c);
          vertex.normal = PhVector3f(out);
          vertex.color = colour;
          vertex.texCoord = PhVector2f(0.0f, 0.0f);
          vertices.push_back(vertex);
        }
        const std::array<uint32_t, 6> quad =
            flip ? std::array<uint32_t, 6>{0, 2, 1, 0, 3, 2}
                 : std::array<uint32_t, 6>{0, 1, 2, 0, 2, 3};
        for (const uint32_t q : quad)
          indices.push_back(first + q);
      }
  };
  for (const PhTrackedObject &object : frame.objects) {
    const Eigen::Vector3f half(0.5f * object.width,
                               0.5f * std::max(object.height, 0.0f),
                               0.5f * object.depth);
    // Yaw as a node's: its x is (cos, 0, -sin).
    const float c = std::cos(object.yaw), s = std::sin(object.yaw);
    Eigen::Matrix3f turn;
    turn << c, 0, s, 0, 1, 0, -s, 0, c;
    const Eigen::Vector3f base =
        object.position.toEigen() + Eigen::Vector3f(0.0f, half.y(), 0.0f);
    const PhColor colour = phObjectLabelColour(object.label);
    // The twelve edges: along each axis, at the four corners across it.
    for (int axis = 0; axis < 3; ++axis) {
      const int u = (axis + 1) % 3, v = (axis + 2) % 3;
      for (int k = 0; k < 4; ++k) {
        Eigen::Vector3f low, high;
        low[axis] = -half[axis] - kBar;
        high[axis] = half[axis] + kBar;
        const float atU = (k & 1) ? half[u] : -half[u];
        const float atV = (k & 2) ? half[v] : -half[v];
        low[u] = atU - kBar;
        high[u] = atU + kBar;
        low[v] = atV - kBar;
        high[v] = atV + kBar;
        addBox(low, high, turn, base, colour);
      }
    }
  }
  auto mesh = std::make_shared<PhMesh3d>();
  if (indices.empty())
    return mesh;
  PhByteArray vertexData(vertices.size() * sizeof(PhMesh3d::Vertex));
  std::memcpy(vertexData.data(), vertices.data(), vertexData.size());
  PhByteArray indexData(indices.size() * sizeof(uint32_t));
  std::memcpy(indexData.data(), indices.data(), indexData.size());
  mesh->setVertexData(std::move(vertexData),
                      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(std::move(indexData),
                     static_cast<uint32_t>(indices.size()));
  mesh->addSubMesh({0, static_cast<uint32_t>(indices.size()), 0, 0});
  return mesh;
}

std::optional<double> phTrackedObjectValue(const PhTrackedObject &object,
                                           std::string_view name) {
  if (name == "id")
    return object.id;
  if (name == "x")
    return object.position.x();
  if (name == "y")
    return object.position.y();
  if (name == "z")
    return object.position.z();
  if (name == "vx")
    return object.velocity.x();
  if (name == "vz")
    return object.velocity.z();
  if (name == "width")
    return object.width;
  if (name == "depth")
    return object.depth;
  if (name == "height")
    return object.height;
  if (name == "radius")
    return 0.5 * std::max(object.width, object.depth);
  if (name == "motion")
    return static_cast<int>(object.motion);
  if (name == "seen")
    return object.seen ? 1.0 : 0.0;
  if (name == "age")
    return object.age;
  if (name == "zone")
    return object.zone;
  if (name == "u")
    return object.spot.x();
  if (name == "v")
    return object.spot.y();
  if (name == "dwell")
    return object.dwell;
  if (name == "dwelling")
    return object.dwelling ? 1.0 : 0.0;
  if (name == "score")
    return object.score;
  if (name == "yaw")
    return object.yaw;
  return std::nullopt;
}

PH_REGISTRATION {
  PhEnum<PhObjectMotion>("ObjectMotion")
      .module("Device")
      .value("Moving", PhObjectMotion::Moving)
      .value("Settling", PhObjectMotion::Settling)
      .value("Stopped", PhObjectMotion::Stopped);
}
