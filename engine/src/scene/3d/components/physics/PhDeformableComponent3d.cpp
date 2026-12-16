#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhMesh3d.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace {

std::vector<uint32_t> surfaceTextureCoordinateIndices(
    const PhPhysicsDeformableDesc &deformable,
    const std::vector<uint32_t> &elementCoordinates) {
  if (elementCoordinates.size() != deformable.elements.size())
    return {};
  if (deformable.dimension == 2)
    return elementCoordinates;
  if (deformable.dimension != 3 || deformable.elements.size() % 4 != 0)
    return {};

  struct Face {
    std::array<uint32_t, 3> coordinates{};
    int count = 0;
  };
  std::map<std::array<uint32_t, 3>, Face> faces;
  const auto addFace = [&](uint32_t a, uint32_t b, uint32_t c,
                           uint32_t opposite, uint32_t ta, uint32_t tb,
                           uint32_t tc) {
    if (a >= deformable.vertices.size() || b >= deformable.vertices.size() ||
        c >= deformable.vertices.size() ||
        opposite >= deformable.vertices.size())
      return;
    const auto &pa = deformable.vertices[a];
    if ((deformable.vertices[b] - pa)
            .cross(deformable.vertices[c] - pa)
            .dot(deformable.vertices[opposite] - pa) > 0.0f) {
      std::swap(b, c);
      std::swap(tb, tc);
    }
    std::array<uint32_t, 3> key{a, b, c};
    std::sort(key.begin(), key.end());
    auto &face = faces[key];
    if (face.count == 0)
      face.coordinates = {ta, tb, tc};
    ++face.count;
  };

  for (size_t i = 0; i < deformable.elements.size(); i += 4) {
    const uint32_t a = deformable.elements[i];
    const uint32_t b = deformable.elements[i + 1];
    const uint32_t c = deformable.elements[i + 2];
    const uint32_t d = deformable.elements[i + 3];
    const uint32_t ta = elementCoordinates[i];
    const uint32_t tb = elementCoordinates[i + 1];
    const uint32_t tc = elementCoordinates[i + 2];
    const uint32_t td = elementCoordinates[i + 3];
    addFace(a, c, b, d, ta, tc, tb);
    addFace(a, b, d, c, ta, tb, td);
    addFace(a, d, c, b, ta, td, tc);
    addFace(b, c, d, a, tb, tc, td);
  }

  std::vector<uint32_t> result;
  for (const auto &[_, face] : faces) {
    if (face.count != 1)
      continue;
    result.insert(result.end(), face.coordinates.begin(),
                  face.coordinates.end());
  }
  return result;
}

} // namespace

struct PhDeformableComponent3d::Impl {
  PhPhysicsDeformableDesc desc;
  std::vector<PhVector3f> displayVertices;
  std::vector<PhVector2f> textureCoordinates;
  std::vector<uint32_t> elementTextureCoordinates;
  std::shared_ptr<PhMesh3dResource> renderMesh;
};

PhDeformableComponent3d::PhDeformableComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhDeformableComponent3d::~PhDeformableComponent3d() = default;

#define PH_DEFORMABLE_VALUE_ACCESSORS(Type, Name, Field)                       \
  Type PhDeformableComponent3d::get##Name() const {                            \
    return _impl->desc.Field;                                                  \
  }                                                                            \
  void PhDeformableComponent3d::set##Name(Type value) {                        \
    if (_impl->desc.Field == value)                                            \
      return;                                                                  \
    _impl->desc.Field = value;                                                 \
    notifyPropertyChanged(#Field);                                             \
  }

PH_DEFORMABLE_VALUE_ACCESSORS(float, Mass, mass)
PH_DEFORMABLE_VALUE_ACCESSORS(uint32_t, Layer, layer)
PH_DEFORMABLE_VALUE_ACCESSORS(uint32_t, Mask, mask)
PH_DEFORMABLE_VALUE_ACCESSORS(int, ContactDimensions, contactDimensions)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ContactMargin, contactMargin)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ContactGap, contactGap)
PH_DEFORMABLE_VALUE_ACCESSORS(int, ContactPriority, contactPriority)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, InternalCollision, internalCollision)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, IntersectionFreeContact,
                              intersectionFreeContact)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSide, AdhesionSide,
                              adhesionSide)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSelfCollision, SelfCollision,
                              selfCollision)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableEquality, Equality, equality)
PH_DEFORMABLE_VALUE_ACCESSORS(float, EdgeStiffness, edgeStiffness)
PH_DEFORMABLE_VALUE_ACCESSORS(float, EdgeDamping, edgeDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Young, young)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Poisson, poisson)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Thickness, thickness)
PH_DEFORMABLE_VALUE_ACCESSORS(float, ElasticDamping, elasticDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(float, VertexDamping, vertexDamping)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableElastic2d, Elastic2d,
                              elastic2d)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableSection, Section, section)
PH_DEFORMABLE_VALUE_ACCESSORS(float, Shear, shear)
PH_DEFORMABLE_VALUE_ACCESSORS(PhPhysicsDeformableDof, Dof, dof)
PH_DEFORMABLE_VALUE_ACCESSORS(bool, Planar, planar)

#undef PH_DEFORMABLE_VALUE_ACCESSORS

float PhDeformableComponent3d::getAdhesion() const {
  return _impl->desc.adhesion;
}

void PhDeformableComponent3d::setAdhesion(float adhesion) {
  adhesion = std::max(0.0f, adhesion);
  if (_impl->desc.adhesion == adhesion)
    return;
  _impl->desc.adhesion = adhesion;
  notifyPropertyChanged("adhesion");
}

PhVector2f PhDeformableComponent3d::getSectionSize() const {
  return _impl->desc.sectionSize;
}

void PhDeformableComponent3d::setSectionSize(const PhVector2f &size) {
  const PhVector2f clamped(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f));
  if (_impl->desc.sectionSize == clamped)
    return;
  _impl->desc.sectionSize = clamped;
  notifyPropertyChanged("sectionSize");
}

PhVector2f PhDeformableComponent3d::getYieldStrain() const {
  return _impl->desc.yieldStrain;
}

void PhDeformableComponent3d::setYieldStrain(const PhVector2f &strain) {
  const PhVector2f clamped(std::max(strain.x(), 0.0f),
                           std::max(strain.y(), 0.0f));
  if (_impl->desc.yieldStrain == clamped)
    return;
  _impl->desc.yieldStrain = clamped;
  notifyPropertyChanged("yieldStrain");
}

PhVector3i PhDeformableComponent3d::getCellCount() const {
  return _impl->desc.cellCount;
}
void PhDeformableComponent3d::setCellCount(const PhVector3i &count) {
  const PhVector3i clamped(std::max(count.x(), 1), std::max(count.y(), 1),
                           std::max(count.z(), 1));
  if (_impl->desc.cellCount == clamped)
    return;
  _impl->desc.cellCount = clamped;
  notifyPropertyChanged("cellCount");
}

int PhDeformableComponent3d::getDimension() const {
  return _impl->desc.dimension;
}
void PhDeformableComponent3d::setDimension(int dimension) {
  dimension = std::clamp(dimension, 1, 3);
  if (_impl->desc.dimension == dimension)
    return;
  _impl->desc.dimension = dimension;
  notifyPropertyChanged("dimension");
  refreshRenderMesh();
}

float PhDeformableComponent3d::getRadius() const { return _impl->desc.radius; }
void PhDeformableComponent3d::setRadius(float radius) {
  radius = std::max(0.0f, radius);
  if (_impl->desc.radius == radius)
    return;
  _impl->desc.radius = radius;
  notifyPropertyChanged("radius");
  refreshRenderMesh();
}

const std::vector<PhVector3f> &PhDeformableComponent3d::getVertices() const {
  return _impl->desc.vertices;
}

void PhDeformableComponent3d::setVertices(std::vector<PhVector3f> vertices) {
  _impl->desc.vertices = std::move(vertices);
  _impl->displayVertices = _impl->desc.vertices;
  notifyPropertyChanged("vertices");
  refreshRenderMesh();
}

const std::vector<PhVector3f> &
PhDeformableComponent3d::getRestVertices() const {
  return _impl->desc.restVertices;
}

void PhDeformableComponent3d::setRestVertices(
    std::vector<PhVector3f> vertices) {
  _impl->desc.restVertices = std::move(vertices);
  notifyPropertyChanged("restVertices");
}

const std::vector<uint32_t> &PhDeformableComponent3d::getElements() const {
  return _impl->desc.elements;
}

void PhDeformableComponent3d::setElements(std::vector<uint32_t> elements) {
  _impl->desc.elements = std::move(elements);
  notifyPropertyChanged("elements");
  refreshRenderMesh();
}

const std::vector<uint32_t> &PhDeformableComponent3d::getFixedVertices() const {
  return _impl->desc.fixedVertices;
}

void PhDeformableComponent3d::setFixedVertices(std::vector<uint32_t> vertices) {
  _impl->desc.fixedVertices = std::move(vertices);
  notifyPropertyChanged("fixedVertices");
}

const std::vector<uint32_t> &PhDeformableComponent3d::getSoftPins() const {
  return _impl->desc.softPins;
}

void PhDeformableComponent3d::setSoftPins(std::vector<uint32_t> vertices) {
  std::ranges::sort(vertices);
  vertices.erase(std::unique(vertices.begin(), vertices.end()), vertices.end());
  _impl->desc.softPins = std::move(vertices);
  notifyPropertyChanged("softPins");
}

const std::vector<PhPhysicsDeformablePin> &
PhDeformableComponent3d::getPins() const {
  return _impl->desc.pins;
}

void PhDeformableComponent3d::setPins(
    std::vector<PhPhysicsDeformablePin> pins) {
  _impl->desc.pins = std::move(pins);
  notifyPropertyChanged("pins");
}

const std::vector<PhPhysicsDeformableControlPin> &
PhDeformableComponent3d::getControlPins() const {
  return _impl->desc.controlPins;
}

void PhDeformableComponent3d::setControlPins(
    std::vector<PhPhysicsDeformableControlPin> pins) {
  _impl->desc.controlPins = std::move(pins);
  notifyPropertyChanged("controlPins");
}

const std::vector<uint32_t> &
PhDeformableComponent3d::getSoftControlPins() const {
  return _impl->desc.softControlPins;
}

void PhDeformableComponent3d::setSoftControlPins(
    std::vector<uint32_t> controlPoints) {
  std::ranges::sort(controlPoints);
  controlPoints.erase(std::unique(controlPoints.begin(), controlPoints.end()),
                      controlPoints.end());
  _impl->desc.softControlPins = std::move(controlPoints);
  notifyPropertyChanged("softControlPins");
}

const std::vector<PhVector2f> &
PhDeformableComponent3d::getTextureCoordinates() const {
  return _impl->textureCoordinates;
}

void PhDeformableComponent3d::setTextureCoordinates(
    std::vector<PhVector2f> coordinates) {
  _impl->textureCoordinates = std::move(coordinates);
  notifyPropertyChanged("textureCoordinates");
  refreshRenderMesh();
}

const std::vector<uint32_t> &
PhDeformableComponent3d::getElementTextureCoordinates() const {
  return _impl->elementTextureCoordinates;
}

void PhDeformableComponent3d::setElementTextureCoordinates(
    std::vector<uint32_t> coordinates) {
  _impl->elementTextureCoordinates = std::move(coordinates);
  notifyPropertyChanged("elementTextureCoordinates");
  refreshRenderMesh();
}

PhVector3f PhDeformableComponent3d::getFriction() const {
  return _impl->desc.friction;
}
void PhDeformableComponent3d::setFriction(const PhVector3f &friction) {
  _impl->desc.friction = friction;
  notifyPropertyChanged("friction");
}

std::array<float, 2> PhDeformableComponent3d::getContactSolref() const {
  return _impl->desc.contactSolref;
}
void PhDeformableComponent3d::setContactSolref(
    const std::array<float, 2> &value) {
  _impl->desc.contactSolref = value;
  notifyPropertyChanged("contactSolref");
}

std::array<float, 5> PhDeformableComponent3d::getContactSolimp() const {
  return _impl->desc.contactSolimp;
}
void PhDeformableComponent3d::setContactSolimp(
    const std::array<float, 5> &value) {
  _impl->desc.contactSolimp = value;
  notifyPropertyChanged("contactSolimp");
}

std::array<float, 2> PhDeformableComponent3d::getEdgeSolref() const {
  return _impl->desc.edgeSolref;
}
void PhDeformableComponent3d::setEdgeSolref(const std::array<float, 2> &value) {
  _impl->desc.edgeSolref = value;
  notifyPropertyChanged("edgeSolref");
}

std::array<float, 2> PhDeformableComponent3d::getSoftPinSolref() const {
  return _impl->desc.softPinSolref;
}
void PhDeformableComponent3d::setSoftPinSolref(
    const std::array<float, 2> &value) {
  _impl->desc.softPinSolref = value;
  notifyPropertyChanged("softPinSolref");
}

std::array<float, 5> PhDeformableComponent3d::getSoftPinSolimp() const {
  return _impl->desc.softPinSolimp;
}
void PhDeformableComponent3d::setSoftPinSolimp(
    const std::array<float, 5> &value) {
  _impl->desc.softPinSolimp = value;
  notifyPropertyChanged("softPinSolimp");
}

std::array<float, 5> PhDeformableComponent3d::getEdgeSolimp() const {
  return _impl->desc.edgeSolimp;
}
void PhDeformableComponent3d::setEdgeSolimp(const std::array<float, 5> &value) {
  _impl->desc.edgeSolimp = value;
  notifyPropertyChanged("edgeSolimp");
}

PhPhysicsDeformableDesc PhDeformableComponent3d::buildPhysicsDesc() const {
  PhPhysicsDeformableDesc result = _impl->desc;
  result.deformableId = getId();
  if (auto *node = getNode()) {
    result.nodeId = node->getId();
    result.worldTransform = PhTransformf(node->getWorldMatrix());
  }
  return result;
}

void PhDeformableComponent3d::applyWorldVertices(
    const std::vector<PhVector3f> &vertices) {
  if (!getNode() || vertices.size() != _impl->desc.vertices.size())
    return;
  const PhMatrix4f inverse = getNode()->getWorldMatrix().inverse();
  _impl->displayVertices.resize(vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i) {
    const auto &p = vertices[i];
    const PhVector4f local(inverse * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
    _impl->displayVertices[i] = {local.x(), local.y(), local.z()};
  }
  refreshRenderMesh();
}

void PhDeformableComponent3d::refreshRenderMesh() {
  auto *node = getNode();
  auto *meshComponent =
      node ? node->getComponent<PhMeshComponent3d>() : nullptr;
  const std::vector<uint32_t> surfaceElements =
      phPhysicsDeformableSurfaceTriangles(_impl->desc);
  if (!meshComponent || _impl->desc.vertices.empty() ||
      (_impl->desc.dimension != 1 && surfaceElements.size() < 3))
    return;
  if (!_impl->renderMesh)
    _impl->renderMesh = std::make_shared<PhMesh3dResource>();
  PhMesh3dResource *resource = _impl->renderMesh.get();

  const auto &points =
      _impl->displayVertices.size() == _impl->desc.vertices.size()
          ? _impl->displayVertices
          : _impl->desc.vertices;
  if (_impl->desc.dimension == 1) {
    constexpr int radialSegments = 8;
    const float radius = std::max(0.0001f, _impl->desc.radius);
    std::vector<PhMesh3d::Vertex> vertices;
    std::vector<uint32_t> indices;
    vertices.reserve(_impl->desc.elements.size() * radialSegments * 2);
    indices.reserve(_impl->desc.elements.size() * radialSegments * 3);
    for (size_t i = 0; i + 1 < _impl->desc.elements.size(); i += 2) {
      const uint32_t a = _impl->desc.elements[i];
      const uint32_t b = _impl->desc.elements[i + 1];
      if (a >= points.size() || b >= points.size())
        continue;
      const PhVector3f segment = points[b] - points[a];
      if (segment.squaredNorm() <= 1.0e-12f)
        continue;
      const PhVector3f direction = segment.normalized();
      const PhVector3f reference =
          std::abs(direction.dot(PhVector3f::UnitY())) < 0.9f
              ? PhVector3f::UnitY()
              : PhVector3f::UnitX();
      const PhVector3f tangent = direction.cross(reference).normalized();
      const PhVector3f bitangent = direction.cross(tangent).normalized();
      for (int side = 0; side < radialSegments; ++side) {
        const float angle =
            2.0f * std::numbers::pi_v<float> * side / radialSegments;
        const float nextAngle =
            2.0f * std::numbers::pi_v<float> * (side + 1) / radialSegments;
        const PhVector3f normal =
            std::cos(angle) * tangent + std::sin(angle) * bitangent;
        const PhVector3f nextNormal =
            std::cos(nextAngle) * tangent + std::sin(nextAngle) * bitangent;
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        for (const auto &[position, vertexNormal] :
             std::array<std::pair<PhVector3f, PhVector3f>, 4>{
                 std::pair{points[a] + radius * normal, normal},
                 std::pair{points[b] + radius * normal, normal},
                 std::pair{points[b] + radius * nextNormal, nextNormal},
                 std::pair{points[a] + radius * nextNormal, nextNormal}}) {
          PhMesh3d::Vertex vertex;
          vertex.position = position;
          vertex.normal = vertexNormal;
          vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
          vertices.push_back(vertex);
        }
        indices.insert(indices.end(),
                       {base, base + 1, base + 2, base, base + 2, base + 3});
      }
    }
    if (vertices.empty())
      return;
    auto mesh = std::make_shared<PhMesh3d>();
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(vertices.size()));
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                    indices.size() * sizeof(uint32_t)),
        static_cast<uint32_t>(indices.size()));
    PhMesh3d::PhSubMesh3d subMesh;
    subMesh.indexCount = static_cast<uint32_t>(indices.size());
    mesh->addSubMesh(subMesh);
    resource->setMesh(std::move(mesh));
    resource->prepareGpuResources();
    return;
  }

  std::vector<PhVector3f> normals(points.size(), PhVector3f::Zero());
  for (size_t i = 0; i + 2 < surfaceElements.size(); i += 3) {
    const uint32_t ia = surfaceElements[i];
    const uint32_t ib = surfaceElements[i + 1];
    const uint32_t ic = surfaceElements[i + 2];
    if (ia >= normals.size() || ib >= normals.size() || ic >= normals.size())
      continue;
    const PhVector3f n =
        (points[ib] - points[ia]).cross(points[ic] - points[ia]);
    normals[ia] += n;
    normals[ib] += n;
    normals[ic] += n;
  }

  const size_t pointCount = points.size();
  for (auto &normal : normals) {
    if (normal.squaredNorm() <= 1e-12f)
      normal = PhVector3f::UnitY();
    else
      normal.normalize();
  }
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  indices.reserve(surfaceElements.size() * 2);
  struct Edge {
    uint32_t frontFrom = 0;
    uint32_t frontTo = 0;
    uint32_t backFrom = 0;
    uint32_t backTo = 0;
    int count = 0;
  };
  std::map<std::pair<uint32_t, uint32_t>, Edge> edges;
  auto addEdge = [&](uint32_t from, uint32_t to, uint32_t frontFrom,
                     uint32_t frontTo, uint32_t backFrom, uint32_t backTo) {
    const auto key = std::minmax(from, to);
    auto &edge = edges[{key.first, key.second}];
    if (edge.count == 0) {
      edge.frontFrom = frontFrom;
      edge.frontTo = frontTo;
      edge.backFrom = backFrom;
      edge.backTo = backTo;
    }
    ++edge.count;
  };

  const std::vector<uint32_t> surfaceTextureCoordinates =
      surfaceTextureCoordinateIndices(_impl->desc,
                                      _impl->elementTextureCoordinates);
  const bool textured =
      !_impl->textureCoordinates.empty() &&
      surfaceTextureCoordinates.size() == surfaceElements.size();
  if (textured) {
    vertices.reserve(surfaceElements.size() * 2);
    for (size_t i = 0; i + 2 < surfaceElements.size(); i += 3) {
      const std::array<uint32_t, 3> point = {
          surfaceElements[i], surfaceElements[i + 1], surfaceElements[i + 2]};
      const std::array<uint32_t, 3> texture = {
          surfaceTextureCoordinates[i], surfaceTextureCoordinates[i + 1],
          surfaceTextureCoordinates[i + 2]};
      if (std::ranges::any_of(
              point,
              [pointCount](uint32_t index) { return index >= pointCount; }) ||
          std::ranges::any_of(texture, [this](uint32_t index) {
            return index >= _impl->textureCoordinates.size();
          }))
        continue;

      const uint32_t base = static_cast<uint32_t>(vertices.size());
      for (int corner = 0; corner < 3; ++corner) {
        PhMesh3d::Vertex vertex;
        vertex.position =
            points[point[corner]] + normals[point[corner]] * _impl->desc.radius;
        vertex.normal = normals[point[corner]];
        vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
        vertex.texCoord = _impl->textureCoordinates[texture[corner]];
        vertices.push_back(vertex);
      }
      for (int corner = 0; corner < 3; ++corner) {
        PhMesh3d::Vertex vertex;
        vertex.position =
            points[point[corner]] - normals[point[corner]] * _impl->desc.radius;
        vertex.normal = -normals[point[corner]];
        vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
        vertex.texCoord = _impl->textureCoordinates[texture[corner]];
        vertices.push_back(vertex);
      }
      indices.insert(indices.end(),
                     {base, base + 1, base + 2, base + 5, base + 4, base + 3});
      addEdge(point[0], point[1], base, base + 1, base + 3, base + 4);
      addEdge(point[1], point[2], base + 1, base + 2, base + 4, base + 5);
      addEdge(point[2], point[0], base + 2, base, base + 5, base + 3);
    }
  } else {
    vertices.resize(pointCount * 2);
    for (size_t i = 0; i < pointCount; ++i) {
      vertices[i].position = points[i] + normals[i] * _impl->desc.radius;
      vertices[i].normal = normals[i];
      vertices[i].color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
      vertices[pointCount + i].position =
          points[i] - normals[i] * _impl->desc.radius;
      vertices[pointCount + i].normal = -normals[i];
      vertices[pointCount + i].color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
    }
    for (size_t i = 0; i + 2 < surfaceElements.size(); i += 3) {
      const uint32_t a = surfaceElements[i];
      const uint32_t b = surfaceElements[i + 1];
      const uint32_t c = surfaceElements[i + 2];
      if (a >= pointCount || b >= pointCount || c >= pointCount)
        continue;
      const uint32_t backA = static_cast<uint32_t>(pointCount + a);
      const uint32_t backB = static_cast<uint32_t>(pointCount + b);
      const uint32_t backC = static_cast<uint32_t>(pointCount + c);
      indices.insert(indices.end(), {a, b, c, backC, backB, backA});
      addEdge(a, b, a, b, backA, backB);
      addEdge(b, c, b, c, backB, backC);
      addEdge(c, a, c, a, backC, backA);
    }
  }
  for (const auto &[_, edge] : edges) {
    if (edge.count != 1)
      continue;
    indices.insert(indices.end(), {edge.frontFrom, edge.frontTo, edge.backTo,
                                   edge.frontFrom, edge.backTo, edge.backFrom});
  }

  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  PhMesh3d::PhSubMesh3d subMesh;
  subMesh.indexCount = static_cast<uint32_t>(indices.size());
  mesh->addSubMesh(subMesh);
  resource->setMesh(std::move(mesh));
  resource->prepareGpuResources();
}

PhMesh3dResource *PhDeformableComponent3d::getDeformedMesh() const {
  return _impl->renderMesh.get();
}

void PhDeformableComponent3d::onLoad() {
  _impl->renderMesh.reset();
  refreshRenderMesh();
}

PH_REGISTRATION {
  PhEnum<PhPhysicsDeformableSelfCollision>("PhysicsDeformableSelfCollision")
      .module("Scene3d")
      .value("None", PhPhysicsDeformableSelfCollision::None)
      .value("Narrow", PhPhysicsDeformableSelfCollision::Narrow)
      .value("Bvh", PhPhysicsDeformableSelfCollision::Bvh)
      .value("Sap", PhPhysicsDeformableSelfCollision::Sap)
      .value("Automatic", PhPhysicsDeformableSelfCollision::Automatic);
  PhEnum<PhPhysicsDeformableElastic2d>("PhysicsDeformableElastic2d")
      .module("Scene3d")
      .value("None", PhPhysicsDeformableElastic2d::None)
      .value("Bend", PhPhysicsDeformableElastic2d::Bend)
      .value("Stretch", PhPhysicsDeformableElastic2d::Stretch)
      .value("Both", PhPhysicsDeformableElastic2d::Both);
  PhEnum<PhPhysicsDeformableSection>("PhysicsDeformableSection")
      .module("Scene3d")
      .value("Circle", PhPhysicsDeformableSection::Circle)
      .value("Box", PhPhysicsDeformableSection::Box);
  PhEnum<PhPhysicsDeformableSide>("PhysicsDeformableSide")
      .module("Scene3d")
      .value("Both", PhPhysicsDeformableSide::Both)
      .value("Front", PhPhysicsDeformableSide::Front)
      .value("Back", PhPhysicsDeformableSide::Back);
  PhEnum<PhPhysicsDeformableDof>("PhysicsDeformableDof")
      .module("Scene3d")
      .value("Vertex", PhPhysicsDeformableDof::Vertex)
      .value("Radial", PhPhysicsDeformableDof::Radial)
      .value("Trilinear", PhPhysicsDeformableDof::Trilinear)
      .value("Quadratic", PhPhysicsDeformableDof::Quadratic);
  PhEnum<PhPhysicsDeformableEquality>("PhysicsDeformableEquality")
      .module("Scene3d")
      .value("None", PhPhysicsDeformableEquality::None)
      .value("Edge", PhPhysicsDeformableEquality::Edge)
      .value("Vertex", PhPhysicsDeformableEquality::Vertex)
      .value("Strain", PhPhysicsDeformableEquality::Strain);
  PhType<PhDeformableComponent3d>("DeformableComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Deformable")
      .type_meta(PhMeta::PresetCategory, "Physics")
      .type_meta(PhMeta::RequiresFeature, "Deformables")
      .property("dimension", &PhDeformableComponent3d::getDimension,
                &PhDeformableComponent3d::setDimension)
      .property("dof", &PhDeformableComponent3d::getDof,
                &PhDeformableComponent3d::setDof)
      .property("cellCount", &PhDeformableComponent3d::getCellCount,
                &PhDeformableComponent3d::setCellCount)
      .property("planar", &PhDeformableComponent3d::getPlanar,
                &PhDeformableComponent3d::setPlanar)
      .property("vertices", &PhDeformableComponent3d::getVertices,
                &PhDeformableComponent3d::setVertices)
      .property("restVertices", &PhDeformableComponent3d::getRestVertices,
                &PhDeformableComponent3d::setRestVertices)
      .property("elements", &PhDeformableComponent3d::getElements,
                &PhDeformableComponent3d::setElements)
      .property("fixedVertices", &PhDeformableComponent3d::getFixedVertices,
                &PhDeformableComponent3d::setFixedVertices)
      .property("pins", &PhDeformableComponent3d::getPins,
                &PhDeformableComponent3d::setPins)
      .property("softPins", &PhDeformableComponent3d::getSoftPins,
                &PhDeformableComponent3d::setSoftPins)
      .property("controlPins", &PhDeformableComponent3d::getControlPins,
                &PhDeformableComponent3d::setControlPins)
      .property("softControlPins", &PhDeformableComponent3d::getSoftControlPins,
                &PhDeformableComponent3d::setSoftControlPins)
      .property(
          "softPinSolref",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getSoftPinSolref();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getSoftPinSolref();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setSoftPinSolref(result);
          })
      .property(
          "softPinSolimp",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getSoftPinSolimp();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getSoftPinSolimp();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setSoftPinSolimp(result);
          })
      .property("textureCoordinates",
                &PhDeformableComponent3d::getTextureCoordinates,
                &PhDeformableComponent3d::setTextureCoordinates)
      .property("elementTextureCoordinates",
                &PhDeformableComponent3d::getElementTextureCoordinates,
                &PhDeformableComponent3d::setElementTextureCoordinates)
      .property("mass", &PhDeformableComponent3d::getMass,
                &PhDeformableComponent3d::setMass)
      .property("radius", &PhDeformableComponent3d::getRadius,
                &PhDeformableComponent3d::setRadius)
      .property("layer", &PhDeformableComponent3d::getLayer,
                &PhDeformableComponent3d::setLayer)
      .property("mask", &PhDeformableComponent3d::getMask,
                &PhDeformableComponent3d::setMask)
      .property("contactDimensions",
                &PhDeformableComponent3d::getContactDimensions,
                &PhDeformableComponent3d::setContactDimensions)
      .property("friction", &PhDeformableComponent3d::getFriction,
                &PhDeformableComponent3d::setFriction)
      .property(
          "contactSolref",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getContactSolref();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getContactSolref();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setContactSolref(result);
          })
      .property(
          "contactSolimp",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getContactSolimp();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getContactSolimp();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setContactSolimp(result);
          })
      .property("contactMargin", &PhDeformableComponent3d::getContactMargin,
                &PhDeformableComponent3d::setContactMargin)
      .property("contactGap", &PhDeformableComponent3d::getContactGap,
                &PhDeformableComponent3d::setContactGap)
      .property("contactPriority", &PhDeformableComponent3d::getContactPriority,
                &PhDeformableComponent3d::setContactPriority)
      .property("internalCollision",
                &PhDeformableComponent3d::getInternalCollision,
                &PhDeformableComponent3d::setInternalCollision)
      .property("intersectionFreeContact",
                &PhDeformableComponent3d::getIntersectionFreeContact,
                &PhDeformableComponent3d::setIntersectionFreeContact)
      .property("adhesion", &PhDeformableComponent3d::getAdhesion,
                &PhDeformableComponent3d::setAdhesion)
      .property("adhesionSide", &PhDeformableComponent3d::getAdhesionSide,
                &PhDeformableComponent3d::setAdhesionSide)
      .property("selfCollision", &PhDeformableComponent3d::getSelfCollision,
                &PhDeformableComponent3d::setSelfCollision)
      .property("equality", &PhDeformableComponent3d::getEquality,
                &PhDeformableComponent3d::setEquality)
      .property(
          "edgeSolref",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getEdgeSolref();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getEdgeSolref();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setEdgeSolref(result);
          })
      .property(
          "edgeSolimp",
          [](const PhDeformableComponent3d &c) {
            const auto value = c.getEdgeSolimp();
            return std::vector<float>(value.begin(), value.end());
          },
          [](PhDeformableComponent3d &c, const std::vector<float> &value) {
            auto result = c.getEdgeSolimp();
            for (size_t i = 0; i < result.size() && i < value.size(); ++i)
              result[i] = value[i];
            c.setEdgeSolimp(result);
          })
      .property("edgeStiffness", &PhDeformableComponent3d::getEdgeStiffness,
                &PhDeformableComponent3d::setEdgeStiffness)
      .property("edgeDamping", &PhDeformableComponent3d::getEdgeDamping,
                &PhDeformableComponent3d::setEdgeDamping)
      .property("young", &PhDeformableComponent3d::getYoung,
                &PhDeformableComponent3d::setYoung)
      .property("poisson", &PhDeformableComponent3d::getPoisson,
                &PhDeformableComponent3d::setPoisson)
      .property("thickness", &PhDeformableComponent3d::getThickness,
                &PhDeformableComponent3d::setThickness)
      .property("elasticDamping", &PhDeformableComponent3d::getElasticDamping,
                &PhDeformableComponent3d::setElasticDamping)
      .property("vertexDamping", &PhDeformableComponent3d::getVertexDamping,
                &PhDeformableComponent3d::setVertexDamping)
      .property("elastic2d", &PhDeformableComponent3d::getElastic2d,
                &PhDeformableComponent3d::setElastic2d)
      .property("section", &PhDeformableComponent3d::getSection,
                &PhDeformableComponent3d::setSection)
      .property("sectionSize", &PhDeformableComponent3d::getSectionSize,
                &PhDeformableComponent3d::setSectionSize)
      .property("shear", &PhDeformableComponent3d::getShear,
                &PhDeformableComponent3d::setShear)
      .property("yieldStrain", &PhDeformableComponent3d::getYieldStrain,
                &PhDeformableComponent3d::setYieldStrain);
}
