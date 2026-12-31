#include "physics/PhCollisionShapeSize.hpp"

#include "core/PhMesh3d.hpp"
#include "render/PhHeightField.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <utility>
#include <vector>

#include <Eigen/Dense>

namespace {

const PhVector3f kOwnSize{1.0f, 1.0f, 1.0f};

// Not another size for each rounding on the way to it.
float rounded(float size) {
  constexpr float kSteps = 65536.0f;
  int exponent = 0;
  const float part = std::frexp(size, &exponent);
  return std::ldexp(std::round(part * kSteps) / kSteps, exponent);
}

} // namespace

PhVector3f phPhysicsRounded(const PhVector3f &size) {
  return {rounded(size.x()), rounded(size.y()), rounded(size.z())};
}

PhTransformf phPhysicsPlace(const PhMatrix4f &matrix,
                            const PhQuaternionf &turned) {
  PhTransformf place(matrix);
  PhVector3f size = place.scale();
  Eigen::Matrix3f axes = matrix.toEigen().topLeftCorner<3, 3>();
  const bool isFlat = !(size.toEigen().minCoeff() > 1e-9f);
  if (!isFlat)
    for (int axis = 0; axis < 3; ++axis)
      axes.col(axis) /= size(axis);
  const bool isMirrored = !isFlat && axes.determinant() < 0.0f;
  if (isMirrored) {
    axes.col(0) *= -1.0f;
    size(0) *= -1.0f;
  }
  const bool isSquare = !isFlat && (axes.transpose() * axes).isIdentity(1e-4f);
  if (!isSquare) {
    const Eigen::Matrix3f turn = turned.toEigen().toRotationMatrix();
    // Unless it was turned by being mirrored, too.
    if (isFlat ||
        (!isMirrored && (turn.transpose() * axes).diagonal().minCoeff() > 0.0f))
      place.setRotation(turned);
    else {
      const Eigen::JacobiSVD<Eigen::Matrix3f> svd(
          axes, Eigen::ComputeFullU | Eigen::ComputeFullV);
      place.setRotation(PhQuaternionf(Eigen::Quaternionf(
          Eigen::Matrix3f(svd.matrixU() * svd.matrixV().transpose()))));
    }
  } else if (isMirrored) {
    place.setRotation(PhQuaternionf(Eigen::Quaternionf(axes)));
  }
  place.setScale(phPhysicsRounded(size));
  return place;
}

bool phPhysicsResize(PhCollisionShapeDesc &shape, const PhVector3f &size) {
  const PhVector3f by(Eigen::Vector3f(size.toEigen().cwiseAbs()));
  switch (shape.type) {
  case PhCollisionShapeType::Box:
  case PhCollisionShapeType::Ellipsoid:
    shape.halfExtents = shape.halfExtents.cwiseProduct(by);
    return true;
  case PhCollisionShapeType::Sphere:
    shape.radius *= by.toEigen().maxCoeff();
    return true;
  case PhCollisionShapeType::Capsule:
  case PhCollisionShapeType::Cylinder:
    shape.radius *= std::max(by.x(), by.z());
    shape.height *= by.y();
    return true;
  case PhCollisionShapeType::Plane:
    return true;
  case PhCollisionShapeType::ConvexHull:
  case PhCollisionShapeType::TriangleMesh:
  case PhCollisionShapeType::HeightField:
    break;
  }
  return false;
}

std::shared_ptr<const PhMesh3d> phPhysicsResized(const PhMesh3d &mesh,
                                                 const PhVector3f &size) {
  std::vector<PhMesh3d::Vertex> vertices(mesh.vertices().begin(),
                                         mesh.vertices().end());
  for (PhMesh3d::Vertex &vertex : vertices)
    vertex.position = vertex.position.cwiseProduct(size);
  auto made = std::make_shared<PhMesh3d>(mesh);
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      mesh.vertexCount());
  // Mirrored, its triangles would face inwards.
  if (size.toEigen().prod() < 0.0f && mesh.indexCount() >= 3 &&
      mesh.topology() == PhMesh3d::Topology::Triangles) {
    const auto *index =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    std::vector<uint32_t> indices(index, index + mesh.indexCount());
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
      std::swap(indices[i + 1], indices[i + 2]);
    made->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                    indices.size() * sizeof(uint32_t)),
        mesh.indexCount());
  }
  return made;
}

std::shared_ptr<const PhHeightField>
phPhysicsResized(const PhHeightField &ground, const PhVector3f &size) {
  const Eigen::Vector3f by = size.toEigen().cwiseAbs();
  auto made = std::make_shared<PhHeightField>(ground);
  made->half = PhVector2f(ground.half.x() * by.x(), ground.half.y() * by.z());
  made->range =
      PhVector2f(ground.range.x() * by.y(), ground.range.y() * by.y());
  for (float &height : made->values)
    height *= by.y();
  if (size.x() < 0.0f)
    for (uint32_t row = 0; row < made->rows; ++row) {
      const auto first = made->values.begin() + size_t{row} * made->columns;
      std::reverse(first, first + made->columns);
    }
  made->measure();
  return made;
}

void PhCollisionShapeSize::keepFor(const PhVector3f &size) {
  if (_size == size)
    return;
  *this = {};
  _size = size;
}

std::shared_ptr<const PhMesh3d>
PhCollisionShapeSize::mesh(const std::shared_ptr<const PhMesh3d> &of,
                           const PhVector3f &size) {
  if (!of || size == kOwnSize)
    return of;
  keepFor(size);
  if (_meshOf != of) {
    _mesh = phPhysicsResized(*of, size);
    _meshOf = of;
  }
  return _mesh;
}

std::shared_ptr<const PhHeightField>
PhCollisionShapeSize::ground(const std::shared_ptr<const PhHeightField> &of,
                             const PhVector3f &size) {
  if (!of || size == kOwnSize)
    return of;
  keepFor(size);
  if (_groundOf != of) {
    _ground = phPhysicsResized(*of, size);
    _groundOf = of;
  }
  return _ground;
}

void PhCollisionShapeSize::apply(PhCollisionShapeDesc &shape,
                                 const PhVector3f &size) {
  if (size == kOwnSize)
    return;
  if (!phPhysicsResize(shape, size)) {
    shape.mesh = mesh(shape.mesh, size);
    shape.heights = ground(shape.heights, size);
  }
  shape.shapeId += std::format("@{},{},{}", size.x(), size.y(), size.z());
}
